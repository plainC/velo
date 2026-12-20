<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Generators, coroutines and iterators -- one suspend/resume model and a laziness oracle (design round, gitea #568)

## Current state (2026-10-29): DEC-568-1..10 RULED; ALL SLICES LANDED (S0-S8); DEC-568-8's follow-up gitea #636 LANDED (§4.7)

**A generator's own fault (gitea #1060, #1061, 2026-11-09).** A generator
that faults runs its own armed defers and errdefers before the fault leaves
it, however it runs: spawned (its task's chain), pulled, collected eagerly
or delegated to (the VM's `gen_run` runs the frames' fault chain,
`vm_nested_fault_chain`; natively every fault edge of a step leaves through
`emit_gen_fault_leave`). Its cancel plan carries those obligations (no
park). An ABANDONED instance still runs its defers only on close (S4).

**What this is.** #563 §9's gap family: each backend keeps its own
suspend/resume machine for a generator -- the VM a HEAP SUB-VM per instance
(`velo_lang_gen_t`, `vm.c`; opcodes `vm_ops_gen.inc`), native a step
function over a state struct (`codegen_async_gen.c`) beside the coroutine
walker (`codegen_async_branch.c`). Output parity cannot see laziness,
resume order or an abandoned instance. Census §1, measurement §2, the
ORACLE §3, plan rows and the generator frame as a layout record §4, slices
§5, DECs §6, #372 §7.

**Measured (§2; master `ad958d7f`, 32 probes).** NO divergence, NO emitter
crash. F1 an abandoned instance's armed `defer`s never ran (S4 fixed); F2
#559 (S5); F3 unnamed declines (S3); F4 `t += f(x)!` declined natively
(gitea #655 fixed); F5 a suspended VM instance ~14 KB vs 40 B native (S6);
F6 stale doc (S3); F7 a both-eager revert passes every probe but the
infinite one (S0); F8 `yield` in a defer body (S8); F9 a lazy pull whose
consumer parks declined natively (p28; #636 fixed).

**RULED (user, 2026-10-16): every DEC-568-* takes its recommendation
(§6):** 1 abandoned defers AND errdefers RUN (b); 2 native hooks only under
`--emit-c --trace-gen`; 3 the print stream; 4 the VM record; 5 the live
set, an emitted `NDEBUG` poison; 6 CG_DECLINE every arm; 7 F4 its own
issue; 8 walker unification filed (#636); 9 a per-process instance
counter; 10 `yield` in a defer body is a parse error.

**LANDED.** S0 the trace oracle (§3.5: `gen_trace.{h,c}`, `--trace-gen`,
the `trace_` pins `24_gen_trace.velo`). S1 the generator plan (§4.3:
`gen_plan.{h,c}` over `plan_walk.h`, `--dump-gen-plan`, the recorder
cross-check `tests/unit/gen_plan_xcheck.c`). S3 every gate arm named. S8
`yield` in a defer body a parse error. S5 #559 closed. S2 native reads the
plan (§4.4: the step's `case k` is resume point k, persists only its live
set, poisons the rest under `#if !defined(NDEBUG)`). S4 an ABANDONED
instance runs its armed defers and errdefers (§4.5, BREAKING; the CLOSE row,
exit-plan GEN_CLOSE, VM `gen_close`, native `velo_gen_<g>_close`; not on a
fault, TERMINATE or the reaper; the `trace_close_` pins). S6 the VM record
(§4.6: #567's closure layout, its frame pushed on the CONSUMER's
`vm_state`, a per-chunk free list; p20 12.9 MB -> 46 KB; `gen_record_`
pins). S7 the fuzzer with the trace on (§7 as landed: `tools/fuzz.sh
--gens`, the §7 invariants; the both-eager plant fails 11/15 smoke seeds).

**#636 LANDED (§4.7, DEC-568-8 (b)): ONE numbering, and F9 lowers.** (1)
The coroutine walker numbers its resume states from the gen plan's RESUME
STATES row (`velo_lang_plan_walk_resume` over the cancel plan's park
census; `cg_resume_state` fails the emission on a state out of the row's
order) -- the step walker's `case k` and the run_fn's `_s<k>_label` now
read one plan; `--emit-c` byte-identical over 6,766 programs. (2) A lazy
pull whose consumer PARKS lowers natively (`emit_async_lazy_for`,
`native_park_loop_ok`'s lazy arm): the task frame holds the instance's
handle across the park (`async-frame` storage); pins
`39_gen_parking_consumer.velo` (`lazy_park_`), p28 a both-backend trace pin.
---

## 1. Census (master `ad958d7f`)

Every `file:line` below is from the lane clone at `ad958d7f`.

### 1.1 The surface and the checker (shared by both backends)

- `task g(...) -> yields T [! E]`, `yield e`, `yield from g2(...)`, a bare
  `return` = exhaustion; a valued return, a yield outside a generator and
  a body-less generator are PARSE errors (`docs/lang/README.md` §"Generator
  tasks"). `yield from` is a PARSE-TIME desugar to `for yields___I___it in
  g2(...): yield yields___I___it` (`parser.c:403`, `:2282-2299`; the name
  shows in every native state struct, §1.3) -- neither backend has a
  delegation construct of its own, so laziness of delegation "falls out"
  of the nested lazy pull.
- The checker: a yield is checked against `T`, widening as a return
  (`typecheck_stmt.c:1963-1970`); the bare return is exhaustion (`:1984`);
  a generator body CANNOT SUSPEND, directly or through any call --
  `tc_check_generator_waits` (`typecheck.c:1546-1551`, gitea #411: the same
  transitive walk as the defer-body rule); a `runtime=` extern call
  (`typecheck_sig.c:2076`) and `set_priority()` (`typecheck_call.c:2279`)
  are refused in one; a `coop` loop and a `with Domain()` too. Blocking
  (not parking) calls stay legal. Pinned by the typecheck rows.
- **A `yield` inside a `defer:`/`errdefer:` body is ACCEPTED** (F8; a parse error since S8): the
  parser's `in_defer` (`parser.c:59`, `:3602-3616`) refuses only a nested
  defer, never a yield, and defers are inlined at every exit edge, so one
  AST YIELD becomes N emitted yields (p25: `c 0 c 1 c 99`; p26: an
  errdefer's yield runs on a `!` edge with the partial operand `1000` on
  the operand stack). Native declines both, unnamed. DEC-568-10.
- THE LAZY-SET PREDICATE HAS ONE COPY: `escape.c:679-745` --
  `lazy_pull_decl`, `velo_lang_for_lazy_pull_decl`,
  `velo_lang_iter_lazy_pull_lowered`, `velo_lang_for_lazy_pull_lowered`
  (a bodied, non-variadic generator called flat, module-dotted, or as a
  method on a CONCRETE non-generic struct receiver, positionally complete
  with kwargs/defaults bound, in a non-coop `for` head; a protocol receiver
  and `*args`/`**kwargs` collect). The exit plan's `loops[].lazy` is its
  verdict (`exit_plan.h:204`); the VM's `for_iter_gen_fn` (`compiler.c:5356`)
  is a WITNESS cross-checked against it (`plan_loop_agrees`, `:6268-6275`);
  native's `native_gen_lazy_callee` (`codegen_gate_stmt.c:1208`) simply
  returns the predicate.

### 1.2 The VM machine

| Concern | Where | What it does |
|---|---|---|
| Instance | `vm.c:619-629` `velo_lang_gen_t {vm_state_t sub; bool done; next}` | A HEAP SUB-VM: `calloc` 888 B, plus `vm_state_init`'s 64-slot operand stack (1 KiB), 16 frames (768 B) and a locals arena (`vm.c:1241-1244`). Linked into the minting `vm_state`'s `gens` pool (`:498-508`, `n_gens`). Internal value kind `VELO_LANG_GEN` (`include/velo/lang/value.h:52`) -- never a user value. |
| Mint | `gen_mint` `vm.c:2677-2703` (`GEN_MAKE`, `vm_ops_gen.inc:20`) | Args popped into frame-0 locals, SHARED not copied; `no_park = true`; `pool_owner = vm_pool_root(vm)` (`:561`): the instance ALIASES the pull root's value pools, so a yielded value is consumer-owned from birth (no boundary copy) and nested delegation aliases the same root. |
| Suspend | `GEN_YIELD` `vm_ops_gen.inc:90-97` | Latches `vm->gen_yield_value`, saves `pc`/`sp`/`nframes`, returns `VM_OUTCOME_GEN_YIELD` (`vm.c:598`). What survives: EVERYTHING -- the whole sub-VM (operand stack with the enclosing `for`'s `[iterable, idx]` pair, any inner delegation instance, a `!` edge's partial operands (p26), the frame, the locals arena incl. compiler-hidden slots: the #571 `gen_slot` handle copy, match subject temps, scope-mark slots). The RESUME POINT is `frames[nframes-1].pc`. There is no live set. |
| Resume | `gen_pull` `vm.c:2795-2868` (`GEN_NEXT` `vm_ops_gen.inc:30-89`) | `vm_run_until_suspend(&g->sub)` continues at the saved pc; outcomes `gen_pull_t` VALUE / DONE / FAULT / FAILED / PARK (`:2736-2745`). `fail E` is an ORDINARY RETURN of the error value, told from exhaustion by `lang_eu_classify` at completion (`:2831-2860`); a `!` propagate lands on the same FAILED arm (`:2850`). Each live delegation level is one real C frame per pull -> the shared cap `VELO_GEN_MAX_PULL_DEPTH` 200 (`gen_depth.h:50`, `velo_gen_depth_enter`), refused for the INNER instance (`g->sub.status`) before it runs. |
| Consumer | `compiler.c:6260-6500` (the FOR arm) | Instance-scope mark (#228 S4), receiver + bound args, `GEN_MAKE`, `DUP`+`STORE gen_slot` when a `!` edge must free it (#571), loop top = `GEN_NEXT` (exit patched), `STORE var`, body, `JUMP top`; `gen_on_break`; a fallible pull adds `GEN_JUMP_IF_FAILED` + the propagate block (error-exit defers, `RETURN`). |
| Exits | `emit_return_gen_frees` `compiler.c:5699`, the break/continue structure `:5762-5880` | The exit plan's `GEN_FREE` rows (`exit_plan.h:158`), innermost first, checked level by level against `gen_on_break` (`plan_loop_agrees`); `GEN_FREE` -> `gen_release` (`vm.c:2710`) unlinks and frees the husk. On a `return <expr>` the frees are emitted BEFORE the value is compiled (`:6211`). |
| Close / abandon | `gen_release`; the fini reaper `vm.c:2411-2425` | Every escape out of a consuming loop frees eagerly; a straggler (a fault mid-pull -- `GEN_PULL_FAULT` goes to `done` without `gen_release` -- or a torn-down task) is reaped at `vm_state_fini`. **The instance's armed defers are NOT run** at abandonment (F1): `vm_state_fini` tears the sub-VM down without resuming it. |
| Faults | `GEN_NEXT`'s FAULT arm, `vm_sub_fault_propagate` (`GEN_COLLECT` arm `vm_ops_gen.inc:118`) | The sub-VM's `status`/`diag` carry the fault text and position; the consumer faults at the pull. |
| Eager drivers | `gen_collect_into` `vm.c:2887` (`GEN_COLLECT`, `compiler.c:2726-2731`, `:3907`); `OP_CALL_METHOD`'s runtime `chunk.is_generator` branch (`vm_ops_call.inc:~580`); a SPAWNED generator has no `gen_mint` -- it runs on the child's own `vm_state` and the harness appends each yield to `gen_acc` (`vm.c:5785-5797`) | Every non-`for`-in use collects into a `List[T]` through the same `gen_pull`. |
| Methods | `for_iter_gen_fn`'s METHOD arm (`compiler.c:5404`); self = arg 0 | Every generator chunk is the YIELD form, methods included (the YIELD arm `compiler.c:6200-6207`); `bytecode.h:600-604` still says methods keep the collecting form -- STALE (F6). |
| None receiver | nothing at `GEN_MAKE` | #559: a method instance on a `None` self runs at the LAZY site (p08); the eager form faults `cannot call method 'ticks' on a None value` on both (p27). |
| Generic | per clone | Lazy per monomorphized instantiation (p09). |

### 1.3 The native machine (`codegen_async_gen.c`)

| Concern | Where | What it does |
|---|---|---|
| Lazy set | `gen_collect_lazy` `:207`, `gen_collect_lazy_walk` `:172` | Every generator some `for` pulls lazily, closed under delegation; cap `VELO_GEN_MAX_LAZY` 64 (`cg_fail`, never truncate). `gen_collect_dsites` `:49` (delegation sites) and `gen_collect_rsites` `:144` (yield-bearing plain `for`s) are the ONE enumeration the struct and the walk both read. |
| Instance | the state struct `:1345-1408` | `struct velo_gen_<g> { int velo__state; <every param and local>; velo_gen_<inner>_t *velo__d<i>; int64_t velo__gstop<i> / velo__gidx<i>; }` -- 40 B for `cd(n)` (`p20`: `n`, `i`, `yields___I___it`, one `velo__d0`). The live set is ALL params + `collect_locals` (`:1364-1370`): no liveness. |
| Step | `:1434-1560` | `static velo_gen_outcome_t velo_gen_<g>_step(velo_gen_<g>_t *, velo_arena_t *[, files, chans, sockets, err], ELEM *out[, velo_cgproto *gerr])`; outcomes `DONE=0 / VALUE=1 / FAILED=2` (`:1329`); entry latch guard (`:1502`), restore-all (`:1505-1520`), the dispatch `switch (velo__g->velo__state) case N: goto velo__gsN` filled from the walk's own counter (`:1521-1548`). |
| Suspend | the YIELD arm of `emit_gen_branch` `:665-726` | Persist-all (`gen_persist_locals` `:374`), `velo__state = N`, `*velo__out = e`, latch check, `return VELO_GEN_VALUE`. The RESUME POINT is the integer `N`. |
| Walker | `emit_gen_branch` `:614` | Arms: yield; `if` as a goto machine (`emit_gen_if` `:503`); `match` (`emit_gen_match` `:579`); `while`; `for` over a range (persisted ONCE-evaluated stop, loop var = cursor) or an indexed list/str/set (persisted index) -- the SAME two predicates the coop/park loops use (`for_range_resumable_ok`, `for_indexed_resumable_ok`); DELEGATION `:880-1070` (inner instance `velo_cgalloc`'d in the arena, filled by `cg_gen_fill_params`, `velo_gen_depth_enter` in the OUTER step before the recursive call, `DONE`/`FAILED` routed to `gd<k>_done`/`_failed`, the failed edge's defers from the exit plan); break/continue to the loop context's labels (named targets since #563 S6); bare return; straight-line native. Per-statement fault sites (T2b) and the S0 exit-plan recorder ride along. |
| Gate | `native_gen_body_ok_r` `codegen_gate_stmt.c:1355-1535`, `native_gen_for_ok` `:1537` | Arm for arm with the walker ("the project's #1 trap -- keep them side by side", `codegen_async_gen.c:38`). 13 bare `return false`, 4 named declines (F3). |
| Consumer | `lower_native_for` `codegen_stmt.c:1196-1400` | `velo_gen_<g>_t velo__gsi<k> = {0};` a STACK instance zero-initialised BEFORE its params are bound by `cg_gen_fill_params`, `for (;;) { depth enter; outcome = step(...); depth leave; if (!= VALUE) break; body }`, the fallible propagate path after the loop (`velo__gerr<k>.velo__obj` is the discriminant), the instance-scope rewind. |
| Close / abandon | nothing | The instance dies with its C block; a delegation instance is an ARENA CELL never freed individually (the consuming loop's instance-scope rewind reclaims it when eligible). The plan's `GEN_FREE` is NOTED for the cross-check, not emitted (`codegen_stmt.c:3073`, `lower_async_edge_rewinds`). No reaper exists. Armed defers of an abandoned instance never run (F1, same as the VM). |
| Faults | `velo__err` latch; `emit_gen_head_fault_site` `:487` | A latched step returns `DONE` ("stop", not "finished"); the yield expression's own site is recorded before leaving. |
| Eager drivers | `velo_user_<g>` with `velo__gen_acc` (`codegen_task.c:446-453`, `:519-522`); the async form for a SPAWNED generator (`codegen_async.c:3354-3363`, `:3879-3886`) | One body, two emissions; the step is used only at lazy sites. |
| Methods | `cg_gen_name` `:253` (the MANGLED `velo_gen_<Struct>___S___<m>`, `:247-261`), `cg_method_owner_struct` `:231`; self = param 0 | No None check at the instance fill (F2, lazy site). |

### 1.4 The other suspend/resume machine: coroutines (parks and `coop` loops)

Natively a TASK that parks is a second state machine with the same
transform shape -- restore/persist of persisted locals, `velo__state`-style
dispatch into a resume label (`READY_ENTER`), the walker
`emit_async_branch` (`codegen_async_branch.c`: the `!` hoist, `if`,
`match`, `emit_async_loop` `:2024` for a resumable `for`/`while`/`coop`
loop with a budget-yield state plus one state per body park;
`velo__reductions` `codegen_async.c:3321`; `case VELO_TASK_STATUS_YIELD`
`:2966`). On the VM a `coop` loop's `COOP_TICK` (`vm_ops_async.inc:130-141`)
saves `pc`/`sp`/`nframes` and returns `VM_OUTCOME_YIELD`; a park returns
`VM_OUTCOME_SLEEP`/`CHAN_RECV`/...; the task's whole `vm_state` is heap
resident, so resuming is re-entering the dispatch loop.

The two native walkers already SHARE: `loop_ctx_t` and
`lower_async_edge_rewinds` (`codegen_async_branch.c:41`, read by the gen
walker's delegation and step loops since #563 S6), the pair of resumable
`for` predicates, the exit plan (defers, joins, `GEN_FREE`, `REWIND`), the
fault plan (sites), the S0 recorder. They DIFFER in: what a resume is (a
task re-entered by the scheduler vs a step function called by its
consumer), who owns the state (the task object vs a stack/arena struct),
and -- the K3 residue this round names -- how resume points are NUMBERED
(each walker's own counter) and WHAT is persisted (each walker's own
`collect_locals` call). A generator body cannot park, so a generator's
step is a leaf of a task's state -- but the two machines DO nest the other
way (F9, p28): a lazy pull whose CONSUMER body parks (`for v in g(3):
...; sleep 1ms`) runs lazily on the VM (the instance lives on the task's
heap `vm_state`) and declines natively (`codegen_native.c:461`, "an async
construct not at a top-level park position"): the stack instance would
have to persist in the task's async frame, a fourth STORAGE verdict
(§4.1). Residue for DEC-568-8 -- closed by gitea #636 (§4.7), which also
gave the coroutine walker the plan's numbering.

### 1.5 Where the two generator machines agree and differ

| Axis | VM | Native | Same? |
|---|---|---|---|
| Instance storage | heap sub-VM, ~14 KB | stack struct (lazy site), arena cell (delegation), 40 B; a parking consumer: an arena cell the task frame holds (#636) | no (plan row: STORAGE, §4) |
| Resume point | saved `pc` | `velo__state` integer | representation only (plan row: RESUME POINTS, §4) |
| Live across a yield | everything (hidden slots included) | every param + local | both over-approximate (plan row: LIVE SET, §4) |
| Args | shared (aliased pools) | shared (threaded arena) | yes (lazy-gen 3a) |
| Yielded value crossing | none (aliasing) | `*out` into the consumer's arena | yes |
| Delegation | nested instance on the outer's operand stack; one C frame per pull | arena cell per site; one C frame per pull | yes; cap shared (`gen_depth.h`); the cap's fault is attributed to the inner (VM) vs raised in the outer step (native) -- §3.3 pins one |
| Free on exit | `GEN_FREE` rows, `gen_release` | nothing (noted) | yes by the plan (#563 S4) |
| Abandoned defers | run at close (`GEN_CLOSE`) | run at close (`velo_gen_<g>_close`) | yes -- RULED (b) 2026-10-16, shipped #568 S4 `da1c1c99` (DEC-568-1) |
| Yield in a defer body | runs (N inlined copies) | declines unnamed | VM-only (DEC-568-10) |
| Fault through a body | FAULT outcome, sub-VM diag; husk reaped at fini | latch + per-statement site | yes (p06, #360/#234) |
| `fail` mid-stream | FAILED outcome, error value | `FAILED` + `velo_cgproto` | yes (p07) |
| Methods | YIELD form, self = arg 0 | owner-qualified step, self = param 0 | yes (p17) |
| None receiver (lazy site) | no check | no check | yes -- wrong on both (#559); eager form correct on both |
| Generic | per clone | per clone | yes (p09) |
| Spawned generator | eager `gen_acc` in the child | eager `velo__gen_acc` async form | yes (p18) |
| Consumer parks mid-pull | lazy | lazy (#636, §4.7) | yes |

## 2. Measured (32 probes, `/var/tmp/velo-scratch/gen-probes`)

`tools/parity.sh` per probe (rc 0 = agree, 3 = native declined); VM output
read where the ORDER is the finding; `--emit-c --why-not-native` for every
decline; `tools/parity-asan.sh` (a `build-asan/`) on the 12 lifetime
shapes: 12/12 clean. No rc 5, no rc 6.

| Probe | Shape | rc | Finding |
|---|---|---|---|
| p01 | basic interleave | 0 | `p 0 c 0 p 1 c 1 p 2 c 2 g end` |
| p02 | `break` with a generator `defer` | 0 | **`g defer` never printed** (F1) |
| p03 | `return` out of the pull, both defers | 0 | consumer's defer runs, generator's does not (F1) |
| p04 | `t += check(v)!` in the pull | 3 | declined (lowers since gitea #655); p04c (`v2 = check(v)!; t += v2`) rc 0; p04d (a `range` loop) and the reviewer's straight-line form rc 3: ANY position (F4) |
| p05 | delegation, `break` at the consumer | 0 | neither inner nor outer defer runs; a second instance of the same decl is unaffected |
| p06 | index fault mid-stream | 0 | elements before the fault delivered; fault at the yield line |
| p07 | `fail` mid-stream (fallible) | 0 | `p 0 c 0 p 1 c 1 g defer bad 2` -- the error-exit defer DOES run on `fail` |
| p08 | generator method on a None receiver, lazy | 0 | `t 3` on both (#559, F2); fixed S5: faults at the pull |
| p09 | generic generator, two clones | 0 | lazy per clone |
| p10 | recursive delegation 190 / 205 | 0 | `t 18145` then the shared depth fault |
| p11 | two lazy levels, `break outer` | 0 | `--dump-exit-plan`: `gen-free@13, rewind@13, gen-free@12`; no defer runs (F1) |
| p12 | `break` in a `match` arm inside a yield loop | 3 | named: "this match subject type does not lower in a generator body" (`:1322`); lowers natively since #311 (a sum subject's goto arm test) |
| p13 | eager then lazy of one decl, `len(g(3))` | 0 | eager: all `p` before any `ce`; lazy interleaves |
| p14 | list/str/struct locals live across yields, shared arg mutated per pull | 0 | consumer sees each mutation before the next pull (ASan clean) |
| p15 | yielded structs kept past exhaustion | 0 | ASan clean |
| p16 | infinite generator, `continue` + `break` | 0 | the one probe a both-eager revert cannot pass (it hangs) (F7) |
| p17 | method mutating `self`, two instances nested | 0 | `n 6` |
| p18 | spawned generator | 0 | `spawned` before every `p`, then `len 3` |
| p19 | yield inside a file `with` | 3 | VM lazy, the file's close never runs after `break`; native declines unnamed (F3) |
| p20 | 190 suspended instances, 2000 pulls each | 0 | VM +2.76 MB, native <=320 KB (F5); ASan clean |
| p21 | 200k sequential instances | -- | VM 10.3 MB = baseline, native 7.5 MB: no retention |
| p22 | `sleep` in a generator body | -- | checker error on both |
| p23 | `continue` with a body defer; while + if-yield body | 0 | body defer runs on `continue` |
| p24 | eager collect as a generator ARG; two instances of one decl nested | 0 | |
| p25 | `defer: yield 99` | 3 | VM `c 0 c 1 c 99`; native declines unnamed (F8); a parse error since S8 |
| p26 | `errdefer: yield 77`, `yield 1000 + check(i)!` | 3 | VM `c 1000 c 1001 c 77 bad 2`: the yield runs on the `!` edge mid-expression (F8); a parse error since S8 |
| p27 | #559's EAGER form (`xs = b.ticks(3)`) | 0 | faults `cannot call method 'ticks' on a None value` on both |
| p28 | lazy pull, consumer body `time.sleep(1ms)` | 3 | VM lazy; native declined `codegen_native.c:461` (F9; lowers since #636) |

Suggested issue texts (not filed; for the report):

- **F4 -- `t += f(x)!` declines natively in any position; `v = f(x)!;
  t += v` lowers** (`codegen_gate_stmt.c:923` names only the statement).
  An augmented assignment whose RHS is a `!` propagate is the plain TRYPROP
  hoist the let form already has; admit it in the sync and async walkers,
  pin with codegen-parity rows in a plain statement, a `range` loop AND a
  lazy pull. Labels: Lang, bug, `s m a l l`. **FIXED (gitea #655):** the
  root `!` of a `+=` / `-=` rides the #589 nested hoist; p04's trace pin
  now runs on both backends (`test_codegen_trace_prop_defer`).
- **F6 -- `bytecode.h:600-604` says generator METHODS keep the collecting
  form; they have been the YIELD form since lazy-generators 3b
  (`compiler.c:6200-6207`, `vm_ops_call.inc`'s runtime branch).** Doc-only.
  Labels: Lang, Doc, `s m a l l`.
- **F3** is S3 of this round, **F1** is DEC-568-1/S4, **F2** is S5, **F8**
  is DEC-568-10/S8, **F9** is DEC-568-8's residue.

## 3. The laziness / order oracle: a trace both backends emit

### 3.1 Why a trace, and why through the print stream

Laziness is an ORDER property between a generator's body and its
consumer's body. Parity compares the program's own prints, so it sees the
order only when the program happens to print on both sides of every pull
(the epic's pins print `p`/`c` by hand; the fuzzer's generators print
start/end tags). The trace makes the machine print the events itself, so
EVERY generator in every corpus program and every fuzzer seed carries the
proof, and a both-backends-wrong (both eager, both skipping a close) is
caught by an ABSOLUTE pin, which parity can never give.

The events go to the PROGRAM'S PRINT STREAM (`print_stream.h`'s `FILE *`,
the one `print` writes to), not stderr: the oracle is the INTERLEAVING of
trace lines with the program's lines in ONE sequence, and two streams have
no defined relative order. Within ONE task that interleaving is program
order -- class G1 (`docs/lang/execution-order.md` §2.1), exact on both
backends at ANY `--cores N`; across tasks it is class D at `--cores 1`
(both backends produce the same single-core order; a disagreement is a
divergence to fix) and U above. So `parity.sh` compares the merged stream
exactly at `--cores 1` and as per-task subsequences at N > 1.

### 3.2 The event format

One line per event, the tagged-line discipline `parity.sh`'s G-check
already parses (`@<key>.<step>[:<payload>]`, `tools/parity.sh:513-530`):

```
@g<inst>.<seq>:<ev> <decl>[ <field>=<value> ...]
```

- `<inst>`: the instance ordinal, a per-process counter in MINT order
  (deterministic at `--cores 1` on both backends; across tasks class U at
  N > 1, DEC-568-9). `<seq>`: the instance's own event counter from 1 --
  the G-check then proves, for free, that no instance's events interleave
  out of order and that nothing follows its `free`.
- `<decl>`: the generator's BACKEND-NEUTRAL name from the gen plan's NAME
  row (§4.1; `Box.ticks`, `m.gen`, a clone's `rep[int]`) -- NOT
  `cg_gen_name`'s mangled C identifier, which `vm.c` cannot call.
- Events (the whole set; a new one is a row in the formatter):

| `ev` | When | Payload |
|---|---|---|
| `mint` | AFTER the arguments are bound (VM: `GEN_MAKE`; native: after `cg_gen_fill_params`, not at the zero-init) -- an eager collect as an argument (p24) would otherwise flip the ordinals | `mode=lazy|eager|spawn parent=<inst>|0 site=<line>` |
| `yield` | the value is handed out (`GEN_PULL_VALUE` / `return VELO_GEN_VALUE`) | `k=<ordinal>` |
| `done` | clean exhaustion | |
| `fail` | the FAILED outcome -- a `fail E` OR a propagated `!`; both land on `GEN_PULL_FAILED` (`vm.c:2850`), so the trace does not tell them apart, by design | |
| `fault` | the FAULT outcome (the latch set) | `kind=<faultmsg kind>` |
| `free` | the instance ends | `why=exhaust|break|continue|return|fail|prop|fault|task-end` |

A `done`/`fail`/`fault` is always followed by `free why=exhaust|fail|fault`
emitted AT THE PULL'S OUTCOME ARM on both backends (the VM's
`GEN_PULL_FAULT` arm today reaches `done` without `gen_release`, so the
hook fires there, not in the reaper; native fires at the step's return),
so that the live count (`mint` minus `free`) is ONE invariant: at every
point it is at most the pull nesting depth; at task end it is 0. A `free
why=task-end` (the VM's fini reaper -- native has none) is EXCLUDED from
the exact compare and reported by the leak check only. A `free` with no
matching exit edge (the #571 class) is then visible in the trace without
ASan or an instance-count assertion.

The value itself is NOT in the payload (it is the program's business and
would make the trace type-dependent); `k` is enough for the pin, and the
consumer's own print shows the value beside it.

### 3.3 Where it hooks

ONE OUT-OF-LINE formatter: `include/velo/lang/gen_trace.h` (a sibling of
`gen_depth.h`, declarations only) and `src/velo/lang/gen_trace.c`, the
`velo_lang_fault_print` precedent (`diag.h:172`, `diag.c`) -- shared by
`vm.c` and the generated TU through the runtime library, NOT a `static
inline` doing I/O in a header (reviewer item 14), and not under the
codegen-only `cg` prefix. Each event is ONE `fwrite` of one line under
`velo_lang_print_line_lock` on `velo_lang_print_stream()`
(`print_stream.h:153`; G7 line atomicity). Call sites:

- VM: `GEN_MAKE` after `gen_mint` (`mint mode=lazy`); `gen_collect_into`
  (`mode=eager`); the spawned child's harness `vm.c:5785` (`mode=spawn`,
  no `gen_mint` exists there); `gen_pull`'s four outcome arms (`yield k`
  from a counter in `velo_lang_gen_t`, `done`, `fail`, `fault`) and the
  pull-site arms that consume them (`free why=exhaust|fail|fault`);
  `GEN_FREE` with the reason in its arg (the plan knows which exit kind
  emitted it: `break|continue|return|fail|prop`); the reaper (`task-end`).
- Native: `lower_native_for` after the param fill (`mint`) and its block
  end / exit edges (`free`; the reasons come from the exit edges the plan
  enumerates per loop -- the noted `GEN_FREE` becomes a real statement in
  trace mode), the step's yield arm, its `DONE`/`FAILED` returns and the
  pull site's outcome switch (`free`), the delegation arm (`mint
  parent=`), the eager collect function and the spawned form (`mode=eager|
  spawn`).
- DEPTH-CAP ATTRIBUTION, pinned: the `fault kind=GEN_DEPTH` belongs to the
  PULLER (the instance -- or the consumer task, for the top-level pull --
  whose pull was refused). The VM sets it on the inner's `sub.status`
  (`gen_pull`) but the hook fires for the puller; native already raises it
  in the outer step. The refused inner never `mint`s.
- The hooks are EMITTED only under `--trace-gen` (DEC-568-2): the shipped
  C costs nothing. ONE spelling on both run modes: `velo --trace-gen prog`
  runs the VM with the trace on, `velo --emit-c --trace-gen prog` emits the
  hooks (rows in `include/velo/cli_options.spec`, reviewer item 9);
  `VELO_GEN_TRACE=1` is the env form `parity.sh` and the fuzzer use for
  both. `parity.sh` gains `VELO_PARITY_GEN_TRACE=1` (emits with the flag,
  runs the VM with it, compares exactly at `--cores 1`; at N > 1 the
  sorted mode plus the G-check per key, i.e. per instance).

### 3.4 What the oracle proves, and the pins

- LAZINESS of a lazy site: between `yield k` and `yield k+1` of an
  instance, the consumer's lines for element k appear -- an absolute trace
  pin per shape (`tests/lang_cases/codegen/`, a `trace_` family with the
  expected merged stream as the literal), the VM stream pin `test_vm_gen_
  lazy_stream` generalized.
- EAGERNESS of an eager site: all `yield`s of a `mode=eager` instance are
  contiguous.
- `break` STOPS production: no `yield` after `free why=break`.
- Delegation nesting: the inner `mint parent=<outer>` sits between the
  outer's yields; the depth-cap fault is the puller's `fault
  kind=GEN_DEPTH` at the 201st level.
- Abandonment: `free why=...` with (after S4) the defers' own prints
  between the consumer's last line and the `free`.
- Leaks: the live-count invariant.
- Fault position: `fault` comes from the instance whose body faulted.
- A both-backends regression (eager on both, a skipped close on both) now
  FAILS a pin; the corpus-wide check is `parity.sh` in trace mode over the
  generator-bearing programs (25 `tests/lang_cases` files and 22
  `examples/`) -- recorded expectations, not agreement.

What the trace cannot assert: VALUES (parity's job), and memory (F5 stays a
`/usr/bin/time` row in `bench_report.sh`'s family).

### 3.5 As landed (S0, 2026-10-16): where the trace differs from §3.2-§3.3

- **No `site=` on `mint`, no `kind=` on `fault`.** The VM keeps no per-
  instruction line for `GEN_MAKE` and no fault KIND past the diagnostic's
  text, so neither could be printed identically; the stderr fault line
  (which `parity.sh` compares) carries both. `mint`'s payload is `mode=`
  and `parent=`.
- **`parent=` is set for a LAZY mint only** (the instance whose body pulls,
  0 for a task); an eager or spawned instance prints `parent=0` on both
  backends -- the native collect function cannot know its caller.
- **`<decl>`** is the gen plan's NAME row, `velo_lang_gen_plan_decl_name`
  (S1; formerly `velo_gen_trace_decl_name` in `gen_trace.c`): the decl's
  name, a method as `Struct.method`, a module joint as `.`, a clone's
  `___G___` as `[...]` (`rep[int]`). S1's NAME row took it over.
- **Depth-cap attribution.** The refused inner IS minted (both backends bind
  it before its first pull: the VM's `GEN_MAKE`, native's delegation
  fill), its refused pull writes its own `fault` + `free why=fault`, and
  then each puller faults in turn, innermost first, to the consumer's
  instance (`test_codegen_trace_depth_cap`: `@g201.1:mint ... parent=200`,
  `@g201.2:fault`, `@g201.3:free ... why=fault`, ..., `@g1.203:free cd
  why=fault`). One rule -- every instance whose pull ends in a fault faults
  -- instead of a special puller-only arm.
- **An instance's `free` ends its live delegation levels first**, innermost
  first and with the same `why` (the VM's `gen_trace_close` walks the
  instance's own `gens` pool, newest first; native's emitted
  `velo_gen_<g>_tclose` walks its `velo__d<i>` slots DESCENDING, the slots
  being numbered in preorder): `break` out of `outer` (p05) writes the
  inner's `free why=break` before the outer's
  (`trace_walker_nested_abandon`: two nested levels).
- **An exit edge INSIDE a generator body** (break / return / fail / `!` /
  a named break out of a delegation loop in the step walker) writes the
  inner instance's `free` at the edge with its own `why`, like the VM's
  GEN_FREE (`trace_walker_*`): native emits it wherever the S0 recorder
  notes a GEN_FREE (`loop_ctx_t.gen_di`/`gen_decl`,
  `cg_gen_trace_walker_free`). The exit-kind -> `why` table is one function
  both backends call (`velo_gen_trace_why_of_exit`). A fallible pull's own
  `!` ends the ENCLOSING lazy levels (why=prop) before its chain, and an
  eager collect's `!` joins `velo__gen_leave` under the flag so its `fail`
  and `free` are written (`trace_pull_prop_outer`,
  `trace_walker_pull_prop`, `trace_eager_prop`).
- **Every writer is idempotent per instance** (`freed`): the VM's GEN_NEXT
  FAULT arm writes `free why=fault` and leaves the husk for the reaper,
  which then writes nothing; a `task-end` free is written only for a true
  straggler (a consumer-body fault mid-pull, a torn-down task) and for a
  cancelled spawned instance, and parity drops it.
- **A spawned instance** mints when its body first runs (VM: the child
  harness; native: state 0 of the spawned form) and writes its outcome and
  free at the finish (VM `lang_vm_child_finish`; native the `terminate`
  label).

## 4. Target: shared plan rows, and the generator frame as a layout record

### 4.1 Rows that become ONE copy (`gen_plan.c`, the `exit_plan.c` shape)

The plan already holds the lazy verdict, the `GEN_FREE`/`REWIND`
obligations and the instance scope (#563 S1/S4, #228). `gen_plan.c` walks
through `plan_walk.h` like the other plans (no third walker). Per
generator decl (per clone) it gains:

| Row | Content | Today | Readers after |
|---|---|---|---|
| NAME | the backend-neutral qualified name (`Box.ticks`, `m.gen`, `rep[int]`) from the checker's decl / clone | VM: none; native: the mangled `cg_gen_name` | the trace's `<decl>` (§3.2); `--dump-gen-plan` |
| RESUME POINTS | the YIELD nodes and the delegation `FOR`s in the one walk order, numbered 1..N -- ONE AST yield is one point (DEC-568-10 makes that true: a yield in a defer body would be inlined N times) | native: `emit_gen_branch`'s own `++(*state)`; VM: the pc | native's `case N`/`velo__gsN` numbering; the trace's `yield k` ordinal (both); `--dump-gen-plan`; S0's recorder cross-check (native NOTES each state it numbers; the VM NOTES each `GEN_YIELD` it emits, in order; the unit test compares) |
| LIVE SET per resume point | the params/locals READ after the point before a redefinition (a backward liveness over the checked body) PLUS, from the start, every read of an armed `defer`/`errdefer` body (S4's close edge reads them); loop cursors and delegation handles always live inside their loop; the COMPILER-HIDDEN VM slots named explicitly: the #571 `gen_slot` handle copy, the match subject temp, the scope-mark slots (`frame_scope_slots`) | native: all; VM: all | native persists/restores ONLY the set (S2; `--emit-c` shrinks); the VM record (S6) holds only the set; the emitted poison covers the rest (DEC-568-5) |
| STORAGE | `heap` (VM), `stack` (native lazy site), `arena` (native delegation), `async-frame` (a parking consumer, F9 -- declined today) | implicit in each emitter | the trace's `free` reason and the leak invariant read one verdict; the doc |
| ABANDON OBLIGATIONS (after DEC-568-1) | at each resume point, the instance's own armed defers AND errdefers (the chain `plan_walk.h` already holds at every statement), as `VELO_LANG_EXIT_OB_GEN_CLOSE` rows attached to every consumer exit that frees the instance; arms in BOTH backends' obligation switches (`compiler.c`'s `emit_exit_obs`, `codegen_stmt.c:3073`) | none (nothing runs) | the VM's `GEN_FREE` resumes the instance in CLOSE mode; native emits `velo_gen_<g>_close(state *)` switching on `velo__state` |

The plan is TOTAL in the `-Werror=switch` sense: an unplanned yield-bearing
construct declines before any emitter runs (#563's (b) principle), which
is also how S3's decline names get their one source.

### 4.2 The generator frame as a layout record (#560 / #567)

#567's closure is `velo_lang_closure {owner; layout; fn; slots[]}` with a
`velo_lang_struct_layout_t` interned per lambda from its capture plan. A
generator instance is the same thing plus a resume point:

```
velo_lang_gen_frame { owner; layout; fn; int32_t pc_or_state;
                      uint16_t nstack; slots[]; stack[] }
```

- `layout`: the LIVE SET's types in #560's codec (int/float/bool/char bare,
  a sum/protocol/error-union slot an inline `{tag, obj}` cell, pointers
  bare), interned per (decl, type args) by the gen plan -- the same
  interning #560 S2 does for structs.
- `fn`: the VM chunk / the native step; `pc_or_state`: the resume point.
- `stack[]`: THE SOUNDNESS FACT that makes the VM side bounded: at a
  `GEN_YIELD` the sub-VM has exactly ONE frame (every call made by the
  body has returned; measured on p25/p26 too), and its operand stack depth
  is bounded by the body's loop nesting (the non-lazy `for`s' `[iterable,
  idx]` pairs, the inner delegation handles) PLUS the expression depth at
  the yield (a `!` edge into an errdefer's yield leaves partial operands,
  p26 -- gone once DEC-568-10 lands). S0 asserts `nframes == 1` at
  `GEN_YIELD` (teeth for the claim before S6 relies on it).
- EXECUTION: a resumed record runs on the CONSUMER'S `vm_state`: `GEN_NEXT`
  pushes the generator frame (chunk, pc, locals = the record's slots) onto
  the consumer's frame stack and restores `stack[]`, the yield pops it
  back into the record. `no_park` becomes a PER-FRAME mark (the frame owes
  no park; the checker already guarantees it), and the "one frame"
  invariant reads "the generator frame is the top frame at its yield".
- RECLAIM: the record is `gen_release`d at every exit edge exactly as the
  husk is today (`GEN_FREE`, exhaustion, fail, fault at the pull) -- NOT
  pool-arena minted "like a struct": that retains to task end and would
  regress p21 (200k x ~200 B = 40 MB; the 137 MB husk retention is why
  `gen_release` exists). A per-task free list keeps mint/free O(1).
- The VM today keeps 888 B + 1 KiB + 768 B + an arena per instance (F5);
  the record is a few hundred bytes, and -- because it IS a layout record
  -- a future first-class `Gen[T]` value (`docs/iterators.md` DEC-ITER-6)
  crosses by the same rules a struct does (`crossing.c`'s rows), with no
  new value model (the no-engine-drift rule). S4's CLOSE driver (the
  sub-VM resumed in close mode) is REIMPLEMENTED by S6 over the record;
  the trace pins carry across unchanged.
- Native already has the record (the state struct). S2 makes its member
  list the plan's live set, so the two layouts are the same list in the
  same order: the `--dump-gen-plan` line IS the struct.

Not in this round: resuming a generator from a different task than the one
that minted it (a `Gen[T]` value sent on a channel) -- a crossing row,
after DEC-ITER-6.

### 4.3 As landed (S1, 2026-10-16): where the plan differs from §4.1

- **A delegation `for` is no resume point.** Neither backend suspends at the
  loop itself: the VM's GEN_YIELD and native's `case N` are the body's
  (desugared) `yield`. The points are the YIELDs alone; the delegation loop
  is a SITE (storage `arena`) and a HANDLE entry of every point inside it.
- **A yield in a defer body (F8) was flagged `in-defer`**, its live set every
  param and local (the VM inlined it once per exit edge, out of walk order);
  S8 made it a parse error and retired the flag.
- **The live set is SOUND against the VM bytecode, not only by argument.**
  The cross-check runs a backward liveness over each generator chunk (LOAD /
  COW_LOCAL read, STORE kills; SCOPE_REWIND reads a scope-mark slot,
  SCOPE_MARK kills it) and requires every slot live after a GEN_YIELD to be
  in the plan: a named slot as a LOCAL, an anonymous one as the GEN_SLOT the
  VM noted, a scope-mark slot as its loop's SCOPE_MARK. The plan's locals
  exceed the bytecode's in two deliberate ways only: the armed-defer rule
  (the close edge the bytecode lacks) and native's HEAD RE-READS -- native's
  step re-evaluates an indexed iterable (`for x in xs` reads `xs` at each
  head) and a range's step at each advance, where the VM keeps the
  iterable on its operand stack; the VM witness cannot see that read, so
  native notes it (`VELO_LANG_GEN_REC_REREAD`) and the cross-check requires
  it live at every point inside the loop (review finding, S1). A range's
  CURSOR natively includes the loop variable (a C local the advance reads):
  S2 persists it with the cursor, not from the LOCAL entries. The match
  subject temp is never live at a point (every read is an arm test), and no
  generator loop is an eligible rewind scope today (escape.c: a yield
  escapes the pass), so no SCOPE_MARK entry occurs in the corpus; the row is
  kept, and checked, for the day one is.
- **Storage is per pull SITE, not per generator**: VM `heap` always; native
  `arena` for a lazy `for` whose body holds a resume point, `stack` for any
  other, `async-frame` for a task loop that parks inside (F9); a
  generator's eager collect / spawned form stacks every lazy `for`.
  `async-frame` was pinned by a shape row only until gitea #636 lowered F9
  (§4.7); native's placement now witnesses it in the cross-check.

### 4.4 As landed (S2, 2026-10-16): native's step over the plan

- **Numbering.** `emit_native_gen_machinery` builds every lazily-pulled
  generator's plan once; the YIELD arm's state is the point's ordinal, and
  a walk that lowers a different number of yields than the plan has points
  fails the emission (a missed point would dispatch to an undefined label).
- **What a state keeps** (`gen_point_keeps` in `codegen_async_gen.c`, read
  only through the `gen_keep_t` table): the point's LOCAL entries plus the
  loop variable of each enclosing RANGE `for` (its CURSOR; §4.3). An
  indexed loop's index and a delegation's handle stay struct fields
  (`velo__gidx<n>` / `velo__d<n>`), outside the table.
- **Restore per case, not at entry.** Every param / local is a C local
  declared zeroed (`ct_zero`); `case 0` restores the params, `case k` the
  point's set. A local nothing restores holds the ctype's zero, as a task's
  locals do (for a sum/protocol cell the None tag, where the old zeroed
  member held tag 0) -- unobservable, since the checker forbids reading a
  local before it is assigned.
- **The struct is the params plus every kept local**, in native's
  `collect_locals` order -- not exactly the `--dump-gen-plan` line (§4.2):
  a param no point keeps is still a member, because the pull site fills it.
- **The poison** (DEC-568-5 (a), `gen_poison_dead`): at `case k >= 1` only
  (never the entry); a `bool` is left as declared (0); a float gets the
  signalling NaN `0x7FF4A5A5A5A5A5A5`; everything else -- integers,
  pointers and every by-value aggregate (a sum/protocol cell, an error
  union, a tuple, a closure pair, a range) -- `memset` to `0xA5` bytes, so a
  pointer is a non-canonical address. The guard is emitted text; no
  harness defines `NDEBUG` for generated C, so the corpus runs with it.
  How loud a miss is (the soundness review's planted miss): a pointer
  local traps on first use; an int, float or enum is wrong only VALUE-wise
  -- loud through output, silent in a branch -- and a `bool` is silent by
  design. Their guard is the cross-check against the VM's bytecode liveness,
  blind to a native-only read: such a read needs its own pin.
  **#661 (2026-10-23): a sum/protocol cell is poisoned LOUD.** The cell is
  `{tag = first variant's struct index (0 for a protocol), obj =
  0xA5A5A5A5A5A5A5A5}` (`gen_poison_cell_tag`), no longer a bare 0xA5 fill
  whose tag matched no arm: a `match` on a missed cell enters the first
  variant's arm and dereferences the poison, a protocol call (tag 0, the program's first struct, maybe a non-implementor)
  hits the dispatch `default:` and faults. Planted (a sum local dropped from the
  live set, `gen_sum_protocol_cells_live_across_yield`): native SIGSEGV
  (rc 139) against the VM's output; a dropped protocol local faults, a
  dropped int prints a wrong value. A Debug-only "poisoned" shadow bit per
  slot (trap on a scalar read) was weighed and NOT built: a read of a local
  is an identifier emitted from every expression emitter, so the check would
  have to be threaded through all of them -- not a contained change; the
  value-level kinds keep the VM-liveness cross-check as their guard. The
  step's locals and keep table are built once per generator
  (`emit_gen_machinery_planned`), not once per pass.
- **The cross-check reads both directions**: each native point persists
  every LOCAL entry and range cursor variable of the plan's point
  (`native_persisted`) and nothing else (`native_exact`).
- **Cleanup from #646**: `program_has_gen_delegation` is deleted --
  `program_has_generator` subsumes it (a delegation site lives in a
  generator); `--emit-c` identical over the corpus by that deletion alone.

### 4.5 As landed (S4, 2026-10-16): the close of an abandoned instance

- **The close row is a `return` at the yield.** Each resume point's CLOSE
  row (gen_plan.h) runs what a bare `return` written at that yield would:
  every enclosing delegation's inner instance first (INNER, innermost
  first), then the chain armed there, LIFO -- defers AND errdefers
  (DEC-568-1 (i)). So a defer armed in a delegation loop's body runs AFTER
  the inner instance's close (`ep_nested_generators`: `inner done`, `outer
  step`, `outer done`), the frame-ending edge's order, where a `break` of
  that loop would run the body's defer first. An INNER entry is listed for
  EVERY enclosing lazy level, with `owes` saying whether its generator
  closes too: the VM frees its child instances at the close, so the trace's
  `free` order needs the level even when it runs nothing.
- **One verdict, `velo_lang_gen_owes_close`.** A generator owes a close
  when some point arms a defer or sits in a delegation loop whose generator
  owes one -- reachability over the delegation graph, a visited-set
  worklist (linear; a cycle or a DAG adds nothing; no depth cap). The exit plan's loop table carries it as `closes`, and every
  GEN_FREE of such a loop is preceded by a `VELO_LANG_EXIT_OB_GEN_CLOSE`
  row (`--dump-exit-plan`: `gen-close@L, gen-free@L`); the plan asserts its
  rows agree with the rule. Programs whose generators arm no defer emit
  byte-identical bytecode and C.
- **The VM: the generator plan, not the cancel plan.** A generator's
  cancel plan has no park (it never parks; DEC-DC-8), only the obligations
  its fault chain runs (gitea #1061), so the close landings are the gen
  plan's: `compile_gen_close_landings` compiles each point's defers after
  HALT (in the cancel landings' empty context, one full run per point, then
  `CANCEL_END`) and keys them in the chunk's `cancel_heads` on the
  GEN_YIELD's resume pc. GEN_FREE's operand carries `VELO_GEN_FREE_CLOSE`
  when the plan put a GEN_CLOSE before it; `gen_abandon` -> `gen_close`
  frees the instance's own gens pool newest first (each child closed when
  its chunk's `gen_owes_close`), then runs the landing through
  `lang_vm_cchain_run` -- the #154 S4 cursor, `no_park` kept -- then
  `gen_release` writes the `free`. A fault in a landing is copied out and
  raised at the GEN_FREE: the consumer faults at its exit edge, the rest of
  the close and of the edge skipped.
- **Native: `velo_gen_<g>_close`** per generator that owes one: a switch on
  `velo__state`, each case restoring the point's kept set and POISONING the
  rest (as at a resume), closing each INNER slot that owes (`velo__d<i>`,
  skipped once the latch is set) and writing its trace `free`, then the
  defers (`lower_gen_close_defer`, no recorder key); the state is then -1,
  so nothing runs twice. Every exit edge's level end -- the four GEN_FREE
  sites (`lower_sync_edge_rewinds`, the frame-ending
  `cg_gen_frame_levels_end`, `lower_async_edge_rewinds`, the step
  walker's break arm) -- emits `if (!latch) { close; tclose; }`: the trace
  `free` is now skipped past a fault too, as the VM never reaches a
  GEN_FREE after one (S0 wrote it) -- except the frees of the instance
  whose close faulted and its already-visited children, written as that
  GEN_FREE completes, on both backends.
- **Deviation from DEC-568-1 (ii)'s wording -- for the user to confirm.**
  The close sits at the edge's GEN_FREE position, the ruling's first
  clause; its "BEFORE the consumer's own defers" holds on a frame-ending
  edge (`return` / `fail` / `!`: the GEN_FREEs come before the value and
  the chain) but NOT on a `break` / `continue`, whose GEN_FREE follows the
  defers armed inside the loop it leaves (exit_plan.h's order since #563):
  `body defer 1`, `g defer`, `free why=break`, then the outer scope's
  defer (`trace_close_consumer_defer` pins both edges). Moving the close
  ahead of a break's body defers would split the GEN_FREE from its close
  on one edge kind only; kept at the GEN_FREE.
- **The cross-checks.** Both backends note GEN_CLOSE in the exit-plan
  recorder (the corpus agrees). The S1 cross-check's VM liveness after a
  GEN_YIELD now includes its close landing's: the armed-defer rule has its
  bytecode witness (37 landings over the lang cases).
- **What the corpus says.** Over the 352 generator-bearing programs (every
  lang case, example, system script, rss program and gen-probe), VM output
  changed in exactly the programs that abandon an instance with an armed
  defer -- `trace_{break,return}_defer`, `trace_delegate_break`,
  `trace_nested_named`, `trace_prop_defer`, `ep_nested_generators`,
  `gp_armed_defer`, `gen_decline_consumer_body` and the probes p02, p03,
  p04/p04b/p04c, p05, p11 -- each diff the abandoned instance's defer lines
  inserted before its `free`, nothing else. Trace-mode `parity.sh`: 287
  agree, 63 decline, plus two pre-existing (an eager-collect fault's trace
  ordinal, `fault_position_gen_eager_yield`, DIVERGE on the base build
  too; `extern_out_several` needs its fixture header).

### 4.6 As landed (S6, 2026-10-23): the VM record

Measured first (Release, peak live heap through a malloc-counting preload):
master `f7efbbe0` holds p20's 190 suspended instances in 12.9 MB (~68 KB
each: the 888 B sub-VM, its 64-slot stack + lane, 16 frames and the locals
arena's first chunk); p21 peaks at 194 KB. **After: p20 46 KB for the 190
held (~240 B each, incl. the consumer's 190 pushed frames during a pull),
p21 133 KB = the no-generator baseline (flat: one record reused).** (Max
RSS still rises ~2 MB on p20: the nested C dispatch frames of a 190-level
pull, unchanged.)

- **The record** (`vm.c` `velo_lang_gen_t`): `{owner; layout; fn}` --
  #567's three closure header words, `_Static_assert`ed against
  `struct velo_lang_closure` (`owner` the minting `vm_state`, whose free
  list it returns to; `layout` the generator FRAME's layout,
  `velo_chunk_t::gen_frame_layout`, interned once per (generator, rows) by
  `velo_lang_frame_layouts_intern` in `compile_one`, one field per local
  row, a cell row + its HI twin one 16-byte field, `size` = nlocals slots,
  asserted at every mint; `fn` the function index) -- then the resume pc,
  the spill count, `kids` (the instance's own live delegation instances),
  the trace record, and the frame block itself: exactly what
  `frame_locals_alloc` carves (`frame_block_size` / `frame_block_init`,
  factored out: written bitmap, locals, scope marks, Debug lane), so the
  generator frame's `locals` points INTO the record. The spill (`stack[]`
  + its stamps) is a separately grown buffer kept across reuse.
- **Execution on the consumer's `vm_state`** (`gen_run`): push the frame
  (chunk, pc, locals = the record's block, stack_base = the consumer's sp),
  restore the spill above it, re-enter `vm_run_until_suspend` on the SAME
  `vm_state` with `gen_floor` raised to the consumer's depth. A return to
  the floor is completion (`frame_return`); `GEN_YIELD` spills the span
  (values AND stamps) into `gen_running` and pops the frame -- its "one
  frame" assert now reads `nframes == gen_floor + 1`, and is release-safe
  (a fault) since the soundness review: a generator chunk CALLed as a plain
  frame (a generator read as a function value -- since gitea #717 a checker
  error, so this fault is a fallback) must
  not spill a callee's span into the running record. Each live delegation
  level is still one nested C dispatch per pull, so the shared depth cap is
  untouched. For the run `no_park` is set (the per-frame mark), the
  record's `kids` are the current gens pool (`gen_pool_enter` / `_leave`),
  `gen_trace_inst` is the record's ordinal, and the consumer's status /
  result are saved around the nested `done:`. Above a floor the TASK checks
  are skipped (the #383 cut at entry and at a fault, the escaping-result
  rule, the lambda-row position walk stops at the floor) and the frame acts
  for NO task, exactly as the owner-less sub-VM did: `vm_task_owner`
  (`set_priority` from a helper faults "has no task here" -- a divergence
  the first sweep found -- and DOMAIN_OPEN refuses), `vm_scope_deadline`
  (no block bounds it) and CHAN_REPLY (no call owed: a helper's `reply()`
  faults instead of answering the consumer's call -- soundness review S1;
  since gitea #718 the checker refuses such a helper, so this check is a
  fallback with no test: UNPINNABLE from a checked program).
  Every dispatch site that runs bytecode on its own `vm_state` (GEN_NEXT,
  GEN_FREE, GEN_COLLECT, CALL_METHOD's runtime collect) syncs its cursors
  first and re-reads its cached stack / stamps / frame pointers after
  (`VM_SYNC_FOR_GEN` / `VM_RELOAD_BUFFERS`); the loop top's growth is now
  `vm_stack_reserve`, one copy.
- **The close (S4) over the record**: children first through the swapped
  pool, then a `gen_run` from the landing the record's pc keys
  (`vm_cchain_head_of`) to its `CANCEL_END` -- one frame and no Domain
  scope, so the #154 S4 multi-frame cursor has nothing to walk. Order,
  fault and never-pulled semantics as §4.5; every S4 pin unchanged.
- **Reclaim**: `gen_release` unlinks and returns the record (and any
  children) to its owner's per-chunk free list (`VELO_GEN_FREE_MAX` 8;
  the rest freed); the fini reaper releases stragglers, then frees the
  lists. A free-listed record's block is POISONED under ASan, and a resume
  of one faults in every build (`free_listed`). `pool_owner` /
  `vm_pool_root` are gone: no `vm_state` aliases another's pools.
- **Deviations from §4.2**: the record persists the WHOLE frame, not the
  plan's live set (the VM's bytecode addresses every slot; the live set
  stays native's), so `layout` is the frame's rows -- a GEN-handle row keeps
  the VM-only `VELO_VM_KIND_GEN` code in `kinds` (struct.h says no
  type-directed reader sees a frame layout). A generator body's calls now
  share the consumer's frame budget (`VELO_VM_MAX_FRAMES`) and operand
  stack instead of a fresh sub-VM's -- deeper, never shallower, than any
  shipping program reaches.

### 4.7 As landed (gitea #636, 2026-10-29): one numbering, and the parking consumer (F9)

DEC-568-8 (b) filed both halves as one issue; both landed.

- **The coroutine walker's RESUME STATES row.** A task body's resume states
  are a gen-plan row now (`velo_lang_gen_state_t`, `--dump-gen-plan`'s
  `state:` lines), numbered 1..N by `velo_lang_plan_walk_resume`
  (`plan_walk.h`) -- the cancel plan's own walk and park census (waits.h's
  NATIVE mode), so what parks is classified once. Two places where the
  native walker's order is not the cancel plan's park order, both measured
  by a probe over the corpus before the change (4,329 tasks already
  matched; 47 differed only by the first, 79 only by the second): a `coop`
  loop's state is its loop TOP, taken before its body's states (the cancel
  plan lists its per-pass yield after the body), so the row reports it at
  the loop's entry; a direct `accept_tls` / `connect_tls` takes a resume
  LABEL that is no park (no `user_state`, no cancel record), so the row
  lists it as kind `label`. Every resume-label site of the walker (eleven:
  the select / sleep / send / await / accept / timed accept / socket read /
  timed write / tls / recv parks, the coop loop, the Domain join) calls
  `cg_resume_state`, which takes the number FROM the row and fails the
  emission on a park the row lacks or one taken out of order; the walk's
  count is checked against the row before the post-walk states (the
  implicit owner's end drain, the cancel-join landings, the terminate
  join), which are no AST position and number on from N. Proof: `--emit-c`
  byte-identical (and every exit status) over 6,766 programs. Plants: the
  coop state numbered at its park position fails `gp_resume_states` and
  every coop emission; a dropped TLS label fails `tls_echo`.
- **F9: the parking consumer.** `native_park_loop_ok` admits a plain `for`
  over a lazy pull whose body parks (the pull half is the sync site's own
  gate, `native_gen_pull_ok`; one loop variable), and `emit_async_loop`
  routes it (`for_lowers_lazy_resumable`, the named predicate the struct
  emitter and the temp collector read) to `emit_async_lazy_for`: the
  instance is a CELL OF THE TASK'S ARENA (`velo_cgalloc`, the delegation
  site's representation) whose handle is a task-frame field
  (`velo__for<N>_gen`, a `struct` pointer because the task structs precede
  the generator typedefs), allocated, zeroed and bound once at loop entry;
  each pass pulls one element at the structural `_loop<k>_top` label with
  the sync site's step call, depth bracket and trace hooks, and a non-VALUE
  outcome leaves for `_loop<k>_done`. The loop takes no resume state of its
  own; its body's parks do. A fallible pull's error cell is a frame field
  too (`velo__for<N>_gerr`); a failed step propagates through the async
  exit edge, emitted ABOVE the loop top (`_loop<k>_fail`): the plan numbers
  that edge's resume states (a drain-join per Domain the `!` leaves) at the
  iterable, before the body's, so the walk takes them there (gitea #1646).
  A pull whose body does not park takes the same arm when it holds a
  `d.cancel()` or an escape that leaves a Domain (`loop_lowers_resumable`,
  gitea #1670).
  The instance scope (gitea #228 S4) marks
  into a persisted `velo__scope<N>_amark`, taken before the loop's entry
  latch skip (whose landing rewinds to it).
  Exits: the level is a `loop_ctx_t` with `lazy` set and `gen_inst` the
  frame handle, so a walker or sync `break` / named jump closes the
  abandoned instance (DEC-568-1) through `lower_async_edge_rewinds`, and a
  frame-ending `return` / `fail` / `!` -- the sync lowerer's or the walker's
  own Domain-leaving arms, which now end lazy levels too -- through
  `cg_gen_frame_levels_end` reading `cg->rec_lctx`. A cancel or a fault
  while parked runs no close (DEC-568-1 (iii)); the VM's reaper writes a
  `free why=task-end` trace line native cannot (the `trace_close_fault_
  consumer` precedent), so that pin is on the program's stream. Pins:
  `39_gen_parking_consumer.velo` (`lazy_park_`: recv, await, select, a sync
  call, break, return, a named break, a Domain-leaving return and `!`, a
  fault mid-pull, a fallible `fail` mid-stream, nested pulls, cancel,
  delegation, a method generator, a coop loop in the body, `continue`,
  struct / sum / tuple elements) -- absolute, most under `--trace-gen` (the
  laziness oracle) with plain-mode twins for the edge shapes; p28 moved
  from the VM-only trace pins. `parity.sh` (`VELO_PARITY_GEN_CHECK=1`) and
  `parity-asan.sh` clean on every shape. Decline census over the 2,186
  declining corpus programs: exactly two fewer (p28 and `gp_parking_
  consumer`), every other emission byte-identical. Plants: no close on the
  frame level fails 8 pins (break, return, named break, the two
  Domain-leaving edges, plain twins); the walker RETURN arm's level end
  dropped fails `lazy_park_domain_return`; the fallible propagate path
  dropped fails `lazy_park_fail` and its twin.

## 5. Slices (one lane each)

| Slice | Content | Model | Corpus | Proof / teeth |
|---|---|---|---|---|
| S0 | **LANDED 2026-10-16** (§3.5 lists the deviations; proof: `--emit-c` byte-identical and VM stdout + rc identical without the flag vs `c2208033` over the corpus; trace-mode `parity.sh` agrees on every probe native lowers and every generator-bearing `examples/` program (45/54, the 9 others the declining probes); the planted both-eager revert -- `velo_lang_iter_lazy_pull_lowered` forced NULL -- fails the two-backend trace pins). Was: `gen_trace.{h,c}` + the VM and native hooks + `--trace-gen` / `VELO_GEN_TRACE` + `parity.sh`'s knob + the `trace_` pin family + `nframes == 1` assert at `GEN_YIELD` | Opus | identical (off by default); `--emit-c` identical without the flag | absolute trace pins over the agreeing shapes of §2 (p01-p03, p05-p11, p13-p18, p20, p23, p24, p27); VM-only trace pins for the declining / checker-error shapes (p04, p12, p19, p22, p25, p26, p28); a planted both-eager revert FAILS the pins (the teeth F7 lacked); `tools/parity_selftest.sh` row for the knob |
| S1 | **LANDED 2026-10-16** (§4.3 lists the deviations; proof: `--emit-c` and `--dump-bytecode` byte-identical vs `6e00750f` over the corpus; the recorder cross-check (`tests/unit/gen_plan_xcheck.c`, linked into `test_lang_exit_plan`) over every lang case, example, apps-velo program and the 32 gen-probes: 0 disagreements; ASan clean; plants: a dropped defer-body read, misordered resume points, mislabelled native / VM storage, a one-round loop fixpoint, `x += e` as a kill, a dropped GEN_SLOT and dropped head re-reads each FAIL the cross-check, a dropped armed-defer rule fails the shape row (the bytecode has no close edge)). Was: `gen_plan.c` over `plan_walk.h` (name, resume points, live set incl. defer-body reads and hidden slots, storage) + `--dump-gen-plan` + the S0-style recorder cross-check in `test_lang_exit_plan.c`'s corpus harness | Opus (moved from Fable, with mitigations) | identical | the recorder cross-check over the corpus; a planted under-approximation (drop one read) FAILS the harness |
| S2 | **LANDED 2026-10-16** (§4.4 lists the deviations; proof: `--emit-c` byte-identical for the numbering alone over 5,762 programs; the live-set cut changes it in 191 generator programs only (553 -> 466 struct locals, 968 -> 881 fields, 69 of 239 structs smaller), the poison in 153; `parity.sh` and `parity-asan.sh` over the 334 generator-bearing programs under the poison: 280 agree ASan clean, 53 decline, as before; the cross-check now requires native's per-point set to EQUAL the plan's; plants: a misnumbered state (a bijection, so only the cross-check sees it), a dropped live entry or range cursor (the cross-check) and a dropped poison (the `gen_live_set_cut` text pin) each fail a pin; the poison's teeth: a dropped first live entry diverges in 168 corpus programs with it, 149 without -- 19 silent passes made loud -- and a dropped range cursor loops forever printing). Was: native numbers its states from the plan and persists only the live set; the emitted poison of DEC-568-5 | Opus | output identical; `--emit-c` differs (smaller structs) | the corpus under the poison; the trace pins unchanged; `emit_deterministic` unchanged (the poison is emitted text, not the emitter's build type) |
| S3 | **LANDED 2026-10-16** (see Current state). Was: `CG_DECLINE` on every arm of `native_gen_body_ok_r`, `native_gen_if_ok_r`, `native_gen_match_ok`, `gen_lazy_args_ok`; a generators row in the decline census; the F6 comment | Sonnet | identical | `--why-not-native` rows for p04/p12/p19/p25/p28 name their arm |
| S8 | **LANDED 2026-10-16** (see Current state). Was: DEC-568-10: `yield` inside a `defer`/`errdefer` body is a PARSE error (the `p->in_defer` check beside "'defer' inside a defer body", `parser.c:3602`) | Sonnet | DESIGNED BEHAVIOUR: p25/p26 become parse errors (VM-only programs today) | parser rows; the README rule |
| S4 | **LANDED 2026-10-16** (§4.5 lists the deviations; proof: VM output over the 352 generator-bearing programs changes in exactly the 16 that abandon an instance with an armed defer, each diff the defer lines before the `free`; `--emit-c` / `--dump-bytecode` differ only in the 33 programs whose generators arm a defer or a file `with`; trace-mode `parity.sh` 287 agree / 63 decline as before (two pre-existing, §4.5); `parity-asan.sh` and the VM under ASan+LSan clean on every close pin and probe; the plants, each run against `test_lang_codegen_sums_generators` + `test_lang_exit_plan`: "defers skipped" on both backends fails 12 pins; skipping only `break` 7, only `return` 3, only `!` 2 (the native and the VM-only pin); no close for a level a named jump leaves for good fails `trace_nested_named`, `trace_close_named_continue` and the exit-plan cross-check; the chain before the inner instances (both backends) fails `trace_delegate_break` / `trace_close_fault_in_defer`; a close-time fault not raised fails `trace_close_fault_in_defer`; a close at the fini reaper (on a consumer fault) fails `trace_close_fault_consumer`; the armed-defer read rule dropped fails `trace_close_reads` (the native poison) and the VM-liveness cross-check). Was: DEC-568-1 (b): `GEN_CLOSE` rows; VM `gen_release` runs the instance's armed defers and errdefers at its resume point; native `velo_gen_<g>_close`; the trace shows the defers between the consumer's last line and `free`; README rule | Fable (moved to Opus, with mitigations) | DESIGNED BEHAVIOUR: programs with a defer in an abandoned generator change output | absolute close-order pins (trace + prints) for `break`, `return <expr>`, `!`, named break through two levels, delegation innermost-first, fault; a planted "defers skipped" FAILS them |
| S5 | **LANDED 2026-10-16** (see Current state; native's trace mint is skipped when the binding faulted, the VM's GEN_MAKE order). Was: #559: the receiver None check at `GEN_MAKE` for the method form and at the native instance fill, reusing the EAGER path's fault text and kind (`VELO_LANG_FAULT_METHOD_ON_NONE`, one copy) | Sonnet | DESIGNED BEHAVIOUR (a fault where there was a value) | absolute fault pin both backends (p08 = p27's line) |
| S6 | **LANDED 2026-10-23** (§4.6 lists the deviations; proof: VM stdout + rc, `--trace-gen`, `--emit-c` and `--emit-c --trace-gen` identical vs `f7efbbe0` over 5,813 programs (every example, apps-velo, module, bench, extracted lang case and gen-probe; stderr normalized for source paths / timestamps; only `pwd` differs, it prints its cwd); trace-mode `parity.sh` (`VELO_PARITY_GEN_CHECK=1`) over the 349 generator-bearing programs: 300 agree, 49 decline, 0 diverge; `parity-asan.sh` and `parity-ubsan.sh` 300/300 clean; the VM under ASan+LSan over the 349: clean; `tools/fuzz.sh --gens all` over 2,000 seeds: 0 findings (1,998 native, 1 decline; seed 1158 re-run alone after a mid-sweep rebuild); p20 12.9 MB -> 46 KB, p21 194 KB -> 133 KB (= baseline); 14 plants, each caught: args not copied at the mint, a wrong frame layout (mint assert), the frame push one slot short, a cell element pushed bare (`gen_record_cells`, the lane), a spill slot dropped, spill stamps dropped (the lane), a release twice (assert), a release that skips the free list (`test_vm_gen_record_reuse_allocs` 55 -> 1062, and LSan), the close's landing skipped (14 trace pins), its children not closed, #72's L4 and D2 over the record (the lane), the post-pull buffer reload dropped (the lane; ASan use-after-free), `vm_task_owner` dropped (`test_vm_gen_helper_set_priority_no_task`); the CHAN_REPLY floor check had teeth until gitea #718 made its program a checker error: `test_vm_gen_helper_reply_no_call_owed` now pins the refusal)). Was: the VM record on #567's closure layout; `gen_mint` mints it (free list), `GEN_NEXT` pushes the frame, `GEN_YIELD` spills `stack[]`, `gen_release` frees; S4's close driver re-done over the record | Opus (moved from Fable, with mitigations) | output identical; trace identical | p20 re-measured (target < 100 KB for 190 held), p21 flat; the S4 pins unchanged |
| S7 | **LANDED 2026-10-22** (§7 "As landed"; proof: the planted both-eager revert fails 11 of `fuzz_smoke`'s 15 seeds on the trace invariants, 25/40 of seeds 1-40, while plain parity over the same seeds reports only 2 memory-cap kills; five per-shape plants each found, §7). Was: #372's shapes (§7), the fuzzer runs with the trace on | Opus | fuzzer only | the §7 invariants; a planted both-eager revert found by the smoke seeds |

Ordering: S0, S3, S8 are independent of S1; S2 after S1; S4 after S0, S1
and S8 (its pins are trace pins; its rows are plan rows; a close-time
yield is then impossible) and after the user rules DEC-568-1; S2 after S4
or with S1's defer-body reads in the set (S1 does that, so S2 may run
beside S4); S6 after S1, S4 and #567 S3 (the record exists then); S7 after
S0. Three lanes at once: {S0, S1, S3} then {S8, S5, S2} then {S4, S7} then
{S6}. Fable only on S1, S4, S6.

## 6. Decisions for the user (DEC-568-*)

**RULED 2026-10-16: the user took every recommendation below** (1 (b) with
sub-rules (i)-(iv); 2 (b); 3 (a); 4 (b); 5 (a); 6 (a); 7 (a); 8 (b); 9 (a);
10 (a)).

- **DEC-568-1 -- an abandoned instance's armed `defer`s.** (a) never run
  (today, both backends; write the rule down); (b) RUN at the abandonment
  edge; (c) a compile error to arm a defer (or open a file `with`) in a
  generator. RECOMMENDATION: (b), with these sub-rules:
  - (i) `errdefer`s RUN too: abandonment is a did-not-complete exit, the
    ruled precedent for cancellation (DEC-DC-3 (b), `execution-order.md`
    G2, `docs/defer-on-cancel-design.md` §5 rule 8), and the cancel-chain
    landings S4 reuses include errdefers by construction
    (`compiler.c:6985-7000`). (A defer-only variant would be a second
    chain driver for one rule.)
  - (ii) ORDER: the close runs at the `GEN_FREE` position of the
    consumer's exit edge -- innermost instance first, each instance's
    chain LIFO, BEFORE the consumer's own defers, and on a `return <expr>`
    BEFORE the return value is evaluated (the VM already emits the frees
    there, `compiler.c:6211`); native matches that order. Delegation: the
    close recurses through live delegation handles innermost-first under
    the shared depth cap.
  - (iii) NOT on a fault, a TERMINATE or the fini reaper: a consumer-body
    fault or a parked consumer torn down reaches `vm_state_fini`, where
    no user code can run, and native has no reaper -- defers do not run
    on those paths, and the README says so. A fault INSIDE a close-time
    defer is the DEC-DC-4 analogue: the fault wins (first-wins latch), the
    remaining chain is skipped.
  - (iv) a close-time defer that YIELDS is impossible once DEC-568-10
    rules (a); until then it is a runtime fault, never a value.
  The case for (b): a `defer` promises cleanup when the body is LEFT, and
  an abandoned body is left; today a file opened inside a generator and
  abandoned reaches its close no earlier than task end (p19), and a
  generator is exactly where a scan over a file is written. (c) forbids
  the natural shape; (a) keeps a leak class. Cost: S4 (one Fable lane).
- **DEC-568-2 -- how the native trace is enabled.** (a) hooks always
  emitted, a global flag read from `VELO_GEN_TRACE` by the driver; (b) hooks
  emitted only under `--emit-c --trace-gen`. RECOMMENDATION: (b): shipped C
  pays nothing; parity and the fuzzer own the emit anyway. One spelling
  (`--trace-gen`) on both run modes (§3.3).
- **DEC-568-3 -- where the trace goes.** (a) the print stream (one
  interleaved sequence, exact compare, one locked line per event); (b)
  stderr. RECOMMENDATION: (a); (b) cannot order against the program's
  lines.
- **DEC-568-4 -- the VM instance.** (a) keep the sub-VM (~14 KB each,
  simplest); (b) the layout record of §4.2, run on the consumer's
  `vm_state` as a pushed frame, freed at `gen_release` through a free
  list (never pool-arena retained). RECOMMENDATION: (b), as S6 after #567
  S3; it is the VM de-box's generator row and the only road to a
  first-class `Gen[T]`.
- **DEC-568-5 -- the live set.** (a) native persists only the plan's set,
  and the emitter writes a poison of the dead set at every restore under
  an EMITTED `#if !defined(NDEBUG)` guard (so `--emit-c` output does not
  depend on how `velo` itself was built -- `emit_deterministic` and the
  freshness gates stay valid): integers to a sentinel, pointers to a
  non-NULL trap address, `_Bool` left `0` (a poisoned `_Bool` is UB),
  floats to a signalling NaN; an under-approximation then becomes a
  deterministic wrong value or trap, caught by the corpus; (b) the row is
  a cross-check only, both keep persist-all. RECOMMENDATION: (a).
- **DEC-568-6 -- decline names.** (a) `CG_DECLINE` on every generator-gate
  arm now (S3); (b) leave. RECOMMENDATION: (a).
- **DEC-568-7 -- F4 (`t += f(x)!`).** (a) its own small issue; (b) fold into
  S3. RECOMMENDATION: (a): it is a sync/async walker gap, not a generator
  one.
- **DEC-568-8 -- the coroutine walker.** (a) also number its resume states
  from a plan row, and admit the parking consumer of a lazy pull (F9: the
  instance persisted in the task's async frame, STORAGE `async-frame`) as
  a stretch slice; (b) out of this round, filed as one issue carrying
  both. RECOMMENDATION: (b): the two walkers already share the loop
  context, the predicates and the plan; their numbering difference is
  representation, and the trace does not need it; F9 is a decline, never a
  divergence. (Filed as gitea #636 and LANDED: §4.7.)
- **DEC-568-9 -- trace instance ids across tasks.** Within a task the
  trace is class G1 at any N (§3.1); only the per-process `<inst>` counter
  across TASKS is U at N > 1. (a) keep the per-process counter: exact at
  `--cores 1`, per-task subsequences plus the G-check above; (b) per-task
  ids keyed by a task name. RECOMMENDATION: (a): `execution-order.md`
  already rules every cross-task order U, and (b) has no task name to
  print.
- **DEC-568-10 -- `yield` inside a `defer`/`errdefer` body (F8).** (a) a
  PARSE error (the `in_defer` check, S8); (b) keep: a VM-only construct
  that yields after the body ended or from a `!` edge mid-expression,
  which native declines and which makes one AST yield N resume points.
  RECOMMENDATION: (a). It also settles DEC-568-1 (iv).

## 7. Fuzzer shapes for #372 (S7)

The generator family (`docs/fuzzer.md` §"The generator family") runs with
the trace ON; the compare at N = 1 is the merged stream. New shapes, each
exercising a row of §1.5:

- a generator arming a `defer` (and, once S4 lands, opening a scratch file
  with `with open(...) ! as f`) abandoned by `break`, `return`, `!`, and a
  NAMED break through two lazy levels -- DEC-568-1 either way;
- the same decl bound eagerly then pulled lazily in one task; a generic
  generator pulled twice with different type arguments;
- a generator METHOD on a receiver that is sometimes `None`, at a lazy
  AND an eager site (after S5 an absolute fault at the call line);
- a delegation chain `cd(k)` with `k` from {1, 150, 199, 201} (the shared
  cap as the puller's `fault kind=GEN_DEPTH`);
- a yielded struct / str kept in a list past exhaustion (lifetime);
- a shared list argument mutated between pulls, read by the consumer;
- two instances of one decl nested (`for a in g(2): for b in g(2)`), an
  eager collect as a generator ARGUMENT;
- consumers with `continue`-heavy bodies and body defers;
- a lazy pull whose consumer body parks (`time.sleep(0ms)`) -- a decline today
  (F9), a trace row the day DEC-568-8's slice admits it.

Invariants the fuzzer asserts from the trace alone, with no expectation
file: (i) per instance `seq` increases and nothing follows `free`; (ii)
live count <= nesting depth at every line and 0 at task end (`task-end`
frees count as leaks); (iii) for a `mode=lazy` instance whose consumer
body prints unconditionally, at least one consumer line lies between
`yield k` and `yield k+1`; (iv) for `mode=eager`, no consumer line lies
between two yields; (v) a `fault` or `fail` is the instance's LAST event
before its `free`.

### 7.1 As landed (S7, 2026-10-22)

- **The knob.** `tools/fuzz.sh --gens S` (`all`, or shape numbers 1-8 in
  the order of the bullets above, minus the parking consumer) passes `--gens
  S` to `tools/fuzz/gen.velo`, which appends the family from its own random
  stream (the knob-less program of the seed is unchanged), and runs parity
  with `VELO_PARITY_GEN_CHECK=1`.
- **Not generated, by name:** the `with open(...)` around a `yield` (native
  declines a yield inside a `with` block -- every such program would be a
  whole-program decline), and the parking consumer (F9, DEC-568-8). The
  depth chain uses k from {1, 150, 199, 201}; 200 already faults (the cap
  counts the consumer's pull), so 199 is the deepest agreeing chain.
- **The invariants (`tools/gen_trace_invariants.awk`, read by `parity.sh`
  under `VELO_PARITY_GEN_CHECK=1` on EACH side's raw stream).** (i) seq
  increases per instance and nothing follows its `free`; (ii) in a run that
  did not fault, every minted instance is freed and no free is `why=task-
  end`; the live count is not bounded (the nesting depth is not in the
  trace); (iii)/(iv) per SITE MARKER: each generated pull site prints
  `lazy-site <decl> <prefix>` / `eager-site <decl> <prefix>` before it, the
  next parent-0 mint of `<decl>` must have that mode, a lazy instance needs
  a `<prefix>:` line (the consumer body prints one first, unconditionally)
  between two yields, an eager one none while it is live; (v) a `fault` /
  `fail` is followed only by the `free`. The markers are the program
  telling the oracle which mode the LANGUAGE promises at that site -- the
  piece a both-backends-wrong revert cannot fake.
- **Teeth** (`tools/teeth_run.sh -d` over a `tools/scratch_copy.sh` copy,
  one plant at a time, each family run ALONE; smoke = `fuzz_smoke`'s seeds
  35-49 `--conc mix`,
  1-40 = `--gens all` at sizes 1-6):

| Plant | smoke | 1-40 | class |
|---|---|---|---|
| both-eager revert (`for_iter_gen_fn` -> -1 on the VM, `velo_lang_iter_lazy_pull_lowered` -> NULL natively) | 11/15 (plain parity, no `--gens`: 0 + 2 memory-cap kills of an eager wrap probe) | 25/40 | 5, `(iii/iv) lazy-site ... minted mode=eager` on BOTH sides |
| native skips an abandoned instance's close (`cg_gen_close_call` emits `;`) | 5/15 | 23/40 (no `--gens`: 12/40) | 5 |
| native drops the None-receiver check at a lazy method pull | 1/15 | 2/40 | 5 (a NULL deref vs the VM's fault) |
| native drops the delegation depth cap (`yield from`) | 3/15 | 9/40 | 5 |
| a `continue` edge skips the body's defers (`lower_exit_defers_range`) | 8/15 | 18/40 (no `--gens`: 11/40) | 5 |

  Shapes 5 (a yielded struct / str kept past exhaustion) and 6 (a shared
  list mutated between pulls) have no single-point plant in the emitter;
  they agree on every seed run so far and stand as regression shapes.
- **Campaign:** 2000 seeds (10000-11999, `--conc mix --gens all`, sizes 1-6,
  every child caged): 1997 agree under the trace invariants, 0 findings,
  0 declines, 3 checker rejections -- all three the numeric family's
  `int()`/`round()` of a call-free float the checker folds and refuses
  (pre-existing generator rot, fixed in this slice: such an argument is
  laundered through `fid`). Every `gen7_*` shape reached.

## 8. Method

Read the Current-state headers of `docs/convergence-root-cause-design.md`,
`docs/function-values-design.md`, `docs/vm-native-structs-design.md`,
`docs/lang/execution-order.md`, `docs/fuzzer.md` §slice 3 and
`docs/iterators.md`; the lazy-generators and full-coroutines memory; then
the code of §1 by `file:line`. Probes written fresh under
`/var/tmp/velo-scratch/gen-probes` (the brief's directory; p25-p28 are
the review round's shapes), run through `tools/parity.sh`, `--emit-c
--why-not-native`, `tools/parity-asan.sh` against a `build-asan/` built
for the purpose, `/usr/bin/time -f %M` for F5 (baselines: VM 10.4 MB,
native 7.3 MB), `gdb -batch -ex 'print sizeof'` for the record sizes
(`vm_state_t` 872 as the sub-VM's header inside the 888-byte
`velo_lang_gen_t`, `vm_frame_t` 48, `velo_lang_value_t` 16; `velo_gen_cd_t`
40, `velo_gen_g_t` 32). No code was edited. One velo-reviewer pass; its
13 Should-fix items are folded in above (F8, F9, DEC-568-10, the
errdefer alignment, the hook placement, the out-of-line formatter, the
proof column, the record's execution and reclaim, the emitted poison).
