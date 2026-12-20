<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Gate-predicate census (gitea #546)

## Current state (2026-10-16, master `69517900`; re-counted at `f7efbbe0` by `docs/gate-convergence-design.md` §2)

**What this is.** The prerequisite census for #563 S6 (the gate reads the
exit plan) and S7 (#344, the crossing table's semantic half), owed by
`docs/convergence-root-cause-design.md` §5/§6. Every native-gate decline
site, classified by WHOSE decision it restates. No code changes.

**Counts.** 191 `CG_DECLINE(` call sites across `src/velo/lang/codegen*.c`
(34 functions). 54 `*_ok` predicates are defined in `codegen_gate*.c` (the
round doc's 53 was at `bcfd7a11`); 23 of them name their own refusal and 31
are SILENT (`return false`, their caller names it, §6).

**Totals (§3).** A restates a checker rule: 31 sites, 0 corpus hits. B an
exit-edge rule the plan now answers: 16 sites, 5 hit (7 real records). C a
native capability or native lifetime limit: 92 sites, 23 hit. D crossing
(S7): 19 sites, 11 hit. E dead internal belt: 13 sites, 0 hits. R relay (a
cascade line that re-reports a deeper decline): 20 sites, 11 hit (443 of
the 571 records; 6 more are phantoms from native programs, §8).

**S6 scope (§4): the 15 class-B gate rows** (the 16th, the cancel-plan
consistency guard, stays): return / buried / named break-continue in
`coop` loops (6), the labelled break out of a park-free `for` and buried
break-continue in park loops (2), named and match-buried break-continue in
generator bodies (5), the buried escape and the nested `!` in a Domain body
(2). The plan already lists every one of these edges with its obligations
(probes h03, b10); what is missing is the EMITTER arm, so S6 is
"read the plan + teach the walker", not a gate-only change. Corpus: at most
7 programs flip native (`codegen_gate_park.c:1509` is 3 of them).
**S6 LANDED (gitea #563 S6):** 11 rows WIDENED, 4 KEPT reading the plan
(the defer-body jump x3, checker-unreachable; the nested `!` in a Domain);
the per-row verdicts are in the §9 tables ("S6 WIDENED" / "S6 KEPT").

**#568 S3 (gitea #568, DEC-568-6 (a)):** the generator gates name every
refusal -- 21 new `CG_DECLINE` sites (§9 "Generator gates"); `--emit-c` and
every exit status identical over 5,644 programs, no phantom line.

**Class A (§5)** has 0 hits; 30 are unreachable by construction (the
checker refuses first): 11 can be deleted, 9 should read the checker's
stamp, 10 become asserts; the 31st (`codegen_gate_stmt.c:677`) now has
its checker rule for concrete code (gitea #604, §8); the row stays, reachable
only from a generic clone, where the arm is live for another instantiation. **Class D (§7)** is
S7's input list: 19 sites over the `cg_crossing` table; only spawn
arguments and channel elements have a checker twin today.
**S7 LANDED (gitea #563 S7, #344):** the cells' mode + req live in
`crossing.c`, read by the checker, the VM and `cg_crossing`; 15 rows now
read a shared cell (marked "S7 cell (E<n>)" in §9), 4 are native shape
limits that never were cells ("S7: native shape (C)"); no row moved or
changed its text (decline census unchanged).

**Suspicious (§8):** no admitted-and-mislowered row found (25 boundary
probes: 8 parity 0, 17 declined/rejected, 0 DIVERGE). Two rows decline a
checker-ACCEPTED program for a reason the checker should own (the first
now a checker rule outside generic code, #604), and one
rule prints a PHANTOM decline on 4 programs that lower natively:
`codegen_gate_stmt.c:677` (a struct pattern naming a different struct than
the subject: a never-matching arm) and `codegen_gate_spawn.c:567` /
`codegen_classify.c:1629` (`spawn main()` / a call to `main`; RESOLVED by
#605: the checker rejects both, the gate rows are deleted); the phantom
is `codegen_gate_park.c:1509` tried as one shape of an `||` chain
(`codegen_native.c:350`).

---

## 1. Method

- **Sites.** `grep -o 'CG_DECLINE(' src/velo/lang/codegen*.c` = 191:
  `codegen_gate_spawn.c` 51, `codegen_gate_stmt.c` 30, `codegen_gate_park.c`
  29, `codegen_gate.c` 28, `codegen_classify.c` 26, `codegen_native.c` 16,
  `codegen.c` 9, `codegen_gate_escape.c` 1, `codegen_async_domain.c` 1.
  Every row of §9 is one call site; the line is the line of the
  `CG_DECLINE(` token, i.e. the `gate_line` `--why-not-native` prints.
- **Predicates.** `grep -E '^[a-z_][a-z0-9_]*_ok\('` over
  `codegen_gate*.c` = 54 (80 over all `codegen*.c`).
- **Corpus.** `VELO_DECLINE_CENSUS_LANG_CASES=1 tools/decline_census.sh`
  on a Debug build: 5,540 programs, 3,834 native, 155 declined, 1,551
  other (1,410 checker-rejected); 571 decline records over 50 distinct
  sites (6 of them phantoms, §8). The raw JSONL was regrouped by `gate_file:gate_line` (the
  report's own rule ID merges sites that share a function and message).
  "rec/progs" in §9 is records / distinct programs.
- **Checker twins.** Each class-A row cites the checker line that refuses
  the same program, and was confirmed by a probe where the citation is
  not the gate's own comment (§8).
- **Probes.** 25 programs under `/var/tmp/velo-scratch/gate-census-probes/p`
  (not checked in), each through `tools/parity.sh` and `--why-not-native`.

## 2. Classes

| class | meaning | default action |
|---|---|---|
| **A** | restates a CHECKER rule: a checked program never reaches it (one exception, `codegen_gate_stmt.c:677`, whose checker rule does not exist yet, §8) | delete, read the checker's stamp, or (checker-less belt) turn into an assert |
| **B** | an exit-edge / escape decision the exit plan (`exit_plan.c`) or fault plan now answers | S6: "does the plan have this escape" + the emitter arm |
| **C** | a genuine native capability limit or native lifetime proof | keep (the safe decline) |
| **D** | crossing / placement semantic (`cg_crossing` cells) | S7 (#344) |
| **E** | dead internal belt (not a checker rule; an invariant of the gate's own callers) | assert |
| **R** | relay: re-reports a deeper refusal one scope up (`not lower (see above)`) | keep; not a rule |

R is not in the issue's A-E list; it is split out so the cascade lines
(443 of 571 records) do not swamp a class.

## 3. Totals

| class | sites | sites with a corpus hit | records | programs (sum over sites) |
|---|---|---|---|---|
| A | 31 | 0 | 0 | 0 |
| B | 16 | 5 | 7 (+6 phantom) | 7 (+4 native, phantom) |
| C | 92 | 23 | 64 | 61 |
| D | 19 | 11 | 51 | 46 |
| E | 13 | 0 | 0 | 0 |
| R | 20 | 11 | 443 | 418 |
| **total** | **191** | **50** | **571** | -- |

141 of 191 sites have no corpus hit. For A and E that is the claim (they
are unreachable); for C/D it means the rule is pinned only by name in a
unit test, or not at all -- not that it is dead.

## 4. S6 scope (class B)

Each row below is an edge the exit plan already lists with its ordered
obligations; the gate declines because the WALKER has no arm for it, not
because the obligations are unknown. Probe h03 (`return` in a `coop
while`): `--dump-exit-plan` prints `exit: f@8:13 return: none`, the gate
says #108. Probe b10 (a nested `!` in a Domain body): the plan prints
`propagate error: join d@15`, the gate says only a root `!` emits the join.

| group | sites | corpus | what S6 does |
|---|---|---|---|
| coop loop escapes | `codegen_gate_park.c:1129`, `:1421` (`return`, #108); `:1133`, `:1425` (buried break/continue); `:1140`, `:1432` (named break/continue crossing the tick-budget check) | 2 programs | coop walker reads the plan's escape row (defers, rewinds) and emits the budget check on the jump |
| park / labelled loops | `codegen_gate_park.c:1509` (labelled break out of a park-free `for` whose iterable is not resumable), `:1533` (buried break/continue in a park loop) | 3 programs (`:1509`) | more than reading the loop table (S4): the walker lowers a non-resumable inner loop (a dict, a lazy generator) only so a labelled jump can leave it, so S6 needs a jump from a sync-lowered loop into the resumable state |
| generator loops | `codegen_gate_stmt.c:1379`, `:1533` (named break/continue), `:1412`, `:1469`, `:1487` (break/continue buried in a match arm: `emit_gen_match` walks arms context-free) | 1 program | `emit_gen_branch`/`emit_gen_match` take the plan's target instead of the lexical `lctx` |
| Domain body | `codegen_gate_spawn.c:1679` (#319, an escape buried in a statement), `:2272` (a `!` nested in an expression) | 1 program | the Domain walker reads the escape's join list from the plan |
| guard (stays) | `codegen_async_domain.c:580` (a resume state the cancel plan lists no park for) | 0 | already the S6 shape: a decline keyed on the plan |

**As landed (S6).** coop: `return` and a crossing named jump lower (the
jump charges each crossed coop loop, `lower_coop_crossing_charge`); park /
labelled: a park-free loop whose head is not resumable lowers SYNC and a
labelled jump out of it is the sync lowerer's goto into the walker's loop
(`cg->sync_outer_lctx`, `lower_walker_outer_jump`), declined only when the
plan says it leaves a Domain (`sync_region_jump_owes_join`: the join is a
park); generator: match arms carry the loop context and a named jump
resolves to the plan's target; Domain: a park-free `if` / `match` holding an
escape the plan says leaves the Domain is walked (`stmt_has_joining_escape`).
The defer-body rows read `plan_jump_leaves_defer`, the one edge no walker
threads (`block_has_unthreadable_loop_ctrl` and `subtree_has_coop_escaping_
ctrl` are deleted). Kept: a park-free LOOP with a buried escape in a Domain,
and the nested `!` in a Domain (:2272) -- both need a join from a
sync-lowered statement.

The `domain_branch_ok` / `async_branch_ok` "park loop does not lower"
lines (`codegen_gate_spawn.c:2010`, `codegen_gate_park.c:1645`) are R
relays of the loop rows above, not separate rules. The `--why-not-native`
format is unchanged by S6: a plan-keyed decline carries its own
`CG_DECLINE` reason.

## 5. Class A -- the checker twins

None of the 31 fires in the corpus. "delete" = the checker refuses the
program and nothing downstream leans on the arm, so it goes; "read stamp" =
the gate needs the fact but should read the checker's recorded answer rather
than recompute it (each such row keeps its `native_expr_ok` half, which is
C); "assert" = only a checker-less compile could reach it
(`velo_lang_codegen_c` always runs the checker), but the arm is ALSO the
gate/emitter agreement belt its comment records, so it becomes an assert
that still declines in Release (the park-count pattern: assert first on a
saved predicate, then decline), never a bare deletion that would re-expose
the gate-accepts / emitter-lacks segfault class.

| gate site | rule | checker twin | action |
|---|---|---|---|
| `codegen_classify.c:1708` | sync-call-to-async call does not bind | `typecheck_sig.c:2020` (`velo_ast_bind_call`) | delete |
| `codegen_gate_spawn.c:634` | spawn call does not bind | `typecheck_sig.c:2020` (`check_task_sig_call`; `typecheck_expr.c:1219` is only `mark_moved_spawn_args`' silent re-bind) | delete |
| `codegen_gate_spawn.c:647` | Out[T] param on a spawn target | `typecheck_annot.c:1221` (probe b01) | delete |
| `codegen_gate.c:1165` | tensor operator's other operand not a number | `typecheck_expr.c:621` `check_tensor_scalar` | assert |
| `codegen_gate.c:1565` | matmul operand not a tensor | `typecheck_call.c:522` | delete |
| `codegen_gate.c:1593` | axis reduction without `axis=` | `typecheck_call.c:437` | delete |
| `codegen_gate.c:1505` | Array run-time extent not a native int | `typecheck_call.c:634` | read stamp |
| `codegen_gate.c:1600` | axis= not a native int | `typecheck_call.c:476` | read stamp |
| `codegen_gate.c:1658` | reshape extent not a native int | `typecheck_call.c:158` | read stamp |
| `codegen_gate.c:1668`, `:1679` | tensor slice bound / step not a native int | `typecheck_call.c:224` / `:251`, `typecheck_expr.c:2210` / `:2232` | read stamp |
| `codegen_gate.c:2175` | @extern param neither boundary scalar nor struct | `typecheck_decl.c:1715` `extern_boundary_ok` | assert |
| `codegen_gate_park.c:398`, `:401`, `:406` | `tls` op arity / operand types / str hostname | the stdlib declarations, bound by `typecheck_sig.c:2020`; the timed form by `check_tls_timed_call` (`typecheck_call.c:1957`) | delete |
| `codegen_gate_park.c:412` | timed `tls` op: timeout operand shape | `typecheck_call.c:1999` (duration) | read stamp (keep the `native_expr_ok` half) |
| `codegen_gate_spawn.c:868` | select case does not await a future | `typecheck_stmt.c:2889` | delete |
| `codegen_gate_spawn.c:890` | select timeout not a native int | `typecheck_stmt.c:2934` (probe a12) | read stamp (keep the `native_expr_ok` half) |
| `codegen_gate_spawn.c:907` | readable arm not a Socket/TlsConn local | `typecheck_stmt.c:2915-2928` + the arm's `flag` stamp | assert (half of it guards the `flag` stamp against the ctype) |
| `codegen_gate_spawn.c:1315` | Domain-body `if` condition not bool | `typecheck_expr.c:309` `require_bool_cond` (probe a10) | read stamp (the expression half relays) |
| `codegen_gate_spawn.c:2257` | Domain deadline not a native int | `typecheck_stmt.c:2801` (probe a09; a refined int is CT_INT, probe c01) | delete |
| `codegen_gate_stmt.c:690` | match guard not bool | `typecheck_expr.c:309` (probe a11) | read stamp |
| `codegen_gate_stmt.c:792` | `set_priority` arity | `typecheck_call.c:2268` | delete |
| `codegen_gate_stmt.c:677` | struct pattern names a different struct | **gitea #604:** `typecheck_stmt.c` `check_pattern` (PAT_STRUCT) rejects it outside a generic clone | row STAYS for generic clones (an arm dead for one instantiation is live for another) |
| `codegen_gate_stmt.c:871` | `raise` | `parser.c:3763`, `typecheck_stmt.c:2971` | assert |
| `codegen_gate_stmt.c:880`, `:887`, `:893`; `codegen_gate.c:835` | `@if` / `@for` / `@quote` reached a backend | meta folding in the check (`typecheck.c`, the macro expander) | assert |
| `codegen_native.c:179` | generator body that parks | `typecheck_decl.c:3104` `gen_body_reject_parks`, `typecheck_defer.c:823` (probe a06) | assert |
| `codegen_native.c:408` | a spawned child spawns at its own top level | `typecheck_expr.c:2313` (spawn only inside a Domain; probe b02) | assert |

That is 31 sites: 11 delete, 9 read stamp, 10 assert, 1 needs a checker rule first.

## 6. Silent predicates (no `CG_DECLINE` of their own)

31 of the 54 gate `*_ok` predicates return a bare `false`; the decline
line comes from a caller (usually an R relay). Their class follows the
same rule as a site:

| predicate | class |
|---|---|
| `range_args_ok`, `range_call_ok`, `native_range_ok`, `native_list_pattern_ok`, `native_dict_pattern_ok`, `native_any_pattern_ok`, `native_int_pattern_ok`, `native_str_pattern_ok`, `native_enum_pattern_ok`, `cond_arm_ctype_ok`, `chan_park_operand_ok` (`codegen_gate.c`) | C |
| `native_tryprop_root_ok` (`codegen_gate.c:574`, named by `codegen_gate_spawn.c:1886`) | C |
| `nested_tryprop_leaf_ok` (`codegen_gate.c:681`) | B (the nested-`!` edge; S6 with `codegen_gate_spawn.c:2272`) |
| `chan_payload_crosses_boundary_ok`, `chan_elem_crosses_boundary_ok`, `chan_req_value_ok`, `chan_byref_send_ok` (`codegen_gate_park.c:26`-`:97`) | D -- the checker twin is `chan_elem_boundary_ok` (`typecheck_types.c:2674`) |
| `recv_bind_ok`, `recv_discard_ok`, `socket_park_bind_ok`, `match_subject_park_hoist_ok`, `for_range_resumable_ok`, `coop_for_iter_ctype_ok`, `native_async_if_ok`, `native_async_match_ok` (`codegen_gate_park.c`) | C |
| `native_coroutine_spawn_ok`, `chan_use_after_join_ok` (`codegen_gate_spawn.c`) | C (lifetime) |
| `native_arm_body_ok` (`codegen_gate_spawn.c:801`) | R |
| `native_eu_pattern_ok` (`codegen_gate_stmt.c`) | C |

(`gen_lazy_args_ok` and `native_gen_for_ok` name every refusal since gitea
#568 S3; their rows are in §9's "Generator gates" table.)

## 7. Class D -- S7's input

19 sites, all reading `cg_crossing` (`codegen_cross.c`) or a predicate
built on it: the sync-call-to-async edge (`codegen_classify.c:1422`,
`:1496`, `:1516`, `:1576`, `:1579`, `:1736`, `:1782`, `:1817`, `:2213`), spawn
arguments and results (`codegen_gate_spawn.c:597`, `:673`, `:719`;
`codegen_native.c:80`), await results (`codegen_gate_spawn.c:1039`, `:1061`,
`:1115`), the select capture (`:881`) and request channels
(`codegen_gate_park.c:88`, `:188`). Only two edges have a checker twin
today: spawn arguments (`mark_moved_spawn_args`, `typecheck_expr.c:1200`)
and channel elements (`chan_elem_boundary_ok`, `typecheck_types.c:2674`);
every other edge is native-only by DEC-314-1. S7 lifts the semantic half
(COPY / SHARE / MOVE per edge x type class) below codegen so the checker
and the VM read the same cell; the DECLINE column (what native cannot copy)
stays C. The most-hit D site, `codegen_classify.c:1496` (30 records, 25
programs, the largest leaf rule in the corpus), is the struct-argument
alias proof.

**S7 as built.** The cells moved to `src/velo/lang/crossing.c`
(`velo_lang_crossing`); `mark_moved_spawn_args` reads E1's CHECKER_MOVE
req, `chan_elem_boundary_ok` E7's REFUSE rows, the VM's spawn snapshot E1/E8
and its channel envelope E7, `velo_lang_cross_class_of` E1/E7, and
`cg_crossing_edge` every edge (a REFUSE cell declines with the edge's old
funnel text before any native shape test). The 15 rows marked "S7 cell"
read it through `cg_crossing`; `codegen_classify.c:1817`/`:2213`,
`codegen_gate_spawn.c:597` and `codegen_native.c:80` are native SHAPE
proofs (is this struct / protocol / union boundary-copyable in C) — class C
in substance, kept.

## 8. Suspicious rows and probes

No probe found a gate that ADMITS a program the emitter mislowers (0 of 25
probes DIVERGE). Two rows decline a checker-accepted program for a reason
that is a language rule, not a native capability, and one prints a wrong
decline on programs that lower:

1. **`codegen_gate_stmt.c:677`** -- `match a: case B(v):` with `a: A` (two
   unrelated structs) is accepted by the checker and runs on the VM (the
   arm never matches); native declines, because a tagless CT_STRUCT arm
   would match any non-NULL subject (the comment records a measured
   divergence before the decline). The decline is safe, but the rule is a
   TYPE rule kept in the gate: the checker should reject the arm (it can
   never match), then the gate row is dead. Probe a04 (parity exit 3).
   **gitea #604:** `check_pattern` rejects a struct pattern naming a
   struct other than a concrete subject's (nested too), except inside a
   monomorphized clone (`match v:` over a `T`: the arm is live for another
   instantiation), so the gate row stays for that case only. A sum /
   protocol subject keeps the open rule.
2. **`codegen_gate_spawn.c:567`, `codegen_classify.c:1629`** -- `spawn main()
   inside d` and a helper calling `main()` both type-check. The VM runs the
   call (a15: exit 7) and recurses on the spawn until the task registry is
   full (a01: `cannot spawn: the scheduler refused the child`); native
   declines both. Whether `main` is callable is a language decision; if it
   is not, it belongs in the checker (`typecheck.c:1301` already singles out
   the entry `main` for its signature).
   **RESOLVED (#605, user ruling 2026-10-16: forbid both):** the checker
   rejects a call, a spawn and a task value of the entry `main`
   (`tc_reject_entry_main_use`); both gate rows are deleted.
3. **`codegen_gate_park.c:1509` -- a PHANTOM decline.** `codegen_native.c:350`
   tries `native_park_loop_ok` as one shape of an `||` chain (the
   `--why-not-native` disjunction trap), so a top-level `for` in an async
   task with NO labelled jump prints "a labelled break/continue leaving this
   park-free `for` ..." and the program then lowers natively. 6 of the
   site's 9 corpus records come from 4 native programs
   (`dict_value_slots`, `for_kv_value_async_frame`,
   `native_bytes_iter_coop_and_lazy`, `gen_fallible_spawned_child_pull`);
   it is the only site in the corpus with records from native programs. Fix:
   fire the message only when `stmt_has_nested_loop_escape(n)`; otherwise
   return a bare `false` and let the next shape answer.

| probe | parity | first decline / checker error |
|---|---|---|
| a01 `spawn main()` | 3 | `codegen_gate_spawn.c:567` |
| a03 select over futures outside a Domain | 3 | `codegen_gate_stmt.c:721` |
| a04 struct pattern, other struct | 3 | `codegen_gate_stmt.c:677` (now a checker error outside generic code, #604) |
| a06 generator body parks | 3 | checker: a generator body cannot suspend |
| a08 `coop for k, v in d` | 3 | `codegen_gate_park.c:1363` |
| a09 `Domain(1.5)` | 3 | checker: Domain requires a duration |
| a10 Domain-body `if n:` (int) | 3 | checker: an 'if' condition must be a bool |
| a11 match guard int | 3 | checker: a match guard must be a bool |
| a12 select `timeout 1.5` | 3 | checker: timeout requires a duration |
| a13 select case `await (spawn ...)` | 3 | `codegen_gate_spawn.c:851` |
| a15 helper calls `main()` | 3 | `codegen_classify.c:1629` |
| b01 Out[T] on a spawn target | 3 | checker: Out[T] only on @extern |
| b02 `spawn` outside a Domain | 3 | parser/checker |
| b10 nested `!` in a Domain body | 3 | `codegen_gate_spawn.c:2272` |
| b11 named break across a `coop for` | 3 | `codegen_gate_park.c:1432` |
| b12 break in a park loop | 0 | -- |
| b13 break in a match arm in a park loop with a defer | 0 | -- |
| c01 / c02 refined-int deadline / select timeout | 0 / 0 | -- |
| h01 / h02 `coop for` / `for` appending to its own list | 0 / 0 | -- |
| h03 `return` in a `coop while` | 3 | `codegen_gate_park.c:1129` |
| h04 two awaits in one expression | 0 | -- |
| h05 spawn-future name rebound in a Domain | 3 | `codegen_gate_spawn.c:2268` |
| h06 `coop for` over a dict it grows | 0 | -- |

## 9. Every site

Columns: line; enclosing function; the decline message (truncated at
110 characters; a `cg_crossing` row names the edge instead); class (§2);
corpus records / distinct programs; recommended action, with the checker
twin for class A.

### `codegen.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 3568 | `program_is_native` | an '@extern' out-parameter result whose C return is a by-value struct does not lower natively | C | 0/0 | keep |
| 3581 | `program_is_native` | an '@extern' out-parameter result whose values share one type does not lower natively (the shape is a list,... | C | 0/0 | keep |
| 3600 | `program_is_native` | enum method does not lower natively | R | 0/0 | relay |
| 3638 | `program_is_native` | struct does not lower natively | R | 5/5 | relay |
| 3643 | `program_is_native` | declaration kind not lowered natively | C | 0/0 | keep |
| 3649 | `program_is_native` | task does not lower (see the lines above) | R | 138/138 | relay |
| 3693 | `program_is_native` | main's fallible ok half does not lower natively (int/float/bool only) | C | 0/0 | keep |
| 3699 | `program_is_native` | main's fallible error half is neither an error struct nor a union of them | C | 0/0 | keep |
| 3711 | `program_is_native` | main's fallible error struct has a `__str__` that parks; the driver's error render cannot call it | C | 0/0 | keep |

### `codegen_async_domain.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 580 | `emit_cancel_chain` | a resume state the cancel plan lists no park for (a plan/emitter disagreement) | B | 0/0 | keep (plan/emitter consistency guard) |

### `codegen_classify.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 1422 | `async_call_inputs_alias_free` | sync-call-to-async: method uses self beyond field reads or a direct field write, or passes it to a callee t... | D | 2/2 | S7 cell (E3) |
| 1496 | `async_call_inputs_alias_free` | sync-call-to-async: the callee uses this struct argument beyond field reads, or passes it to a callee that... | D | 30/25 | S7 cell (E2 req) |
| 1503 | `async_call_inputs_alias_free` | sync-call-to-async: an argument does not lower | R | 0/0 | relay |
| 1516 | `async_call_inputs_alias_free` | sync-call-to-async: a sum/protocol or List/Set/Dict argument would be copied beside a struct the callee wri... | D | 1/1 | S7 cell (E2) + native aliasing rule |
| 1576 | `async_call_inputs_alias_free` | sync-call-to-async: a crossing REQUIREMENT the edge cannot meet (Socket/File forwarded into a further spawn... | D | 3/3 | S7 cell (E2 req) |
| 1579 | `async_call_inputs_alias_free` | sync-call-to-async argument: the `cg_crossing` cell's own reason (VELO_LANG_CROSS_SYNC_ASYNC_ARG) | D | 2/2 | S7 cell (E2) |
| 1582 | `async_call_inputs_alias_free` | sync-call-to-async: an argument does not lower | R | 0/0 | relay |
| 1629 | `async_callee_fences_ok` | sync-call-to-async: callee is main or an @extern coroutine | C | 0/0 | keep -- the `main` half DELETED (#605: the checker rejects a call to the entry `main`); the @extern coroutine half stays |
| 1641 | `async_callee_fences_ok` | sync-call-to-async: callee replies to, or takes, a request-channel call (an owed reply belongs to the calle... | C | 6/3 | DELETED (#1638: a called callee borrows its caller's owed table) |
| 1683 | `async_callee_fences_ok` | sync-call-to-async: callee does not lower | R | 1/1 | relay |
| 1708 | `async_callee_fences_ok` | sync-call-to-async: the call does not bind to the callee's parameters | A | 0/0 | delete (checker binds: typecheck_sig.c:2020) |
| 1712 | `async_callee_fences_ok` | sync-call-to-async: the callee takes *args/**kwargs | C | 1/1 | keep |
| 1736 | `async_callee_fences_ok` | sync-call-to-async: the result type does not cross the await | D | 0/0 | S7 cell (E4) |
| 1782 | `async_callee_fences_ok` | sync-call-to-async result: the `cg_crossing` cell's reason (VELO_LANG_CROSS_SYNC_ASYNC_RESULT) | D | 1/1 | S7 cell (E4) |
| 1817 | `proto_async_dispatch_ok` | sync-call-to-async: the protocol receiver does not cross the spawn boundary | D | 0/0 | S7: native shape (C) |
| 1825 | `proto_async_dispatch_ok` | sync-call-to-async: no struct provides this protocol slot natively | C | 0/0 | keep |
| 1829 | `proto_async_dispatch_ok` | sync-call-to-async: more protocol implementations than the dispatch switch holds (VELO_CG_MAX_PROTO_IMPLS) | C | 0/0 | keep |
| 2108 | `call_to_async_ok_ex` | a None-returning runtime="complex" @extern bound to a name (there is no value) | C | 0/0 | keep |
| 2117 | `call_to_async_ok_ex` | a runtime="complex" call: not every param supplied positionally | C | 0/0 | keep |
| 2123 | `call_to_async_ok_ex` | a runtime="complex" call: positional native args only (S7b v1) | C | 0/0 | keep |
| 2134 | `call_to_async_ok_ex` | a runtime="complex" '@extern' with Out[T] does not lower yet (the VM runs it) | C | 0/0 | keep |
| 2140 | `call_to_async_ok_ex` | a str-returning runtime="complex" '@extern' does not lower yet (the VM runs it) | C | 0/0 | keep |
| 2156 | `call_to_async_ok_ex` | a runtime="complex" '@extern' returning a native struct larger than VELO_CONFIG_PAYLOAD_MAX (128) bytes doe... | C | 0/0 | keep |
| 2163 | `call_to_async_ok_ex` | a runtime="complex" '@extern' return of this type does not lower yet (the VM runs it) | C | 0/0 | keep |
| 2173 | `call_to_async_ok_ex` | this runtime="complex" '@extern' signature does not lower yet (the VM runs it) | C | 0/0 | keep |
| 2213 | `call_to_async_ok_ex` | sync-call-to-async: method receiver does not cross the spawn boundary | D | 2/2 | S7: native shape (C) |

### `codegen_gate.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 412 | `native_comprehension_ok` | a comprehension over a File is not supported yet (gitea #72 ITER-FILE) — write a plain `for line in f:` loo... | C | 0/0 | keep |
| 438 | `native_comprehension_ok` | a comprehension element lowers only inside a LIST comprehension (a set would identity-dedup the pointer) | C | 0/0 | keep |
| 448 | `native_comprehension_ok` | a dict comprehension does not lower as a list element | C | 0/0 | keep |
| 835 | `native_expr_ok` | `@quote` is compile-time and never reaches a backend (checker-less compile path) | A | 0/0 | assert (meta folded in the check) |
| 1155 | `native_expr_ok` | a tensor operator has no recorded shape | E | 0/0 | assert (OOM-degraded shape) |
| 1165 | `native_expr_ok` | a tensor operator's other operand is not a number | A | 0/0 | assert, then decline (typecheck_expr.c:621 check_tensor_scalar) |
| 1231 | `native_expr_ok` | '==' on a tuple whose shape has no position, or a position that is not natively comparable | C | 0/0 | keep |
| 1266 | `native_expr_ok` | '==' on a container whose element is not natively comparable (a struct/protocol/sum, or a nested shape with... | C | 0/0 | keep |
| 1482 | `native_expr_ok` | an Array construction has no type | E | 0/0 | assert |
| 1485 | `native_expr_ok` | an Array construction has no shape | E | 0/0 | assert |
| 1499 | `native_expr_ok` | a dynamic extent has no constructor argument | E | 0/0 | assert |
| 1505 | `native_expr_ok` | a run-time extent is not a native int | A | 0/0 | read stamp (typecheck_call.c:634 extent must be an integer; keep the native_expr_ok half) |
| 1565 | `native_expr_ok` | matmul's operand is not a tensor | A | 0/0 | delete (typecheck_call.c:522 "takes a tensor") |
| 1593 | `native_expr_ok` | an axis reduction has no axis argument | A | 0/0 | delete (typecheck_call.c:437 axis= required) |
| 1600 | `native_expr_ok` | an axis reduction's axis is not a native int | A | 0/0 | read stamp (typecheck_call.c:476 axis= must be an int; keep the native_expr_ok half) |
| 1643 | `native_expr_ok` | a reshape has no recorded shape | E | 0/0 | assert |
| 1658 | `native_expr_ok` | a reshape extent is not a native int | A | 0/0 | read stamp (typecheck_call.c:158 reshape extents; keep the native_expr_ok half) |
| 1668 | `native_expr_ok` | a slice bound is not native int | A | 0/0 | read stamp (typecheck_call.c:224, typecheck_expr.c:2210 slice bound; keep the native_expr_ok half) |
| 1679 | `native_expr_ok` | a slice step is not native int | A | 0/0 | read stamp (typecheck_call.c:251, typecheck_expr.c:2232 slice step; keep the native_expr_ok half) |
| 1800 | `native_expr_ok` | s.chars() in its UNION form (`List[char] ! ValueError`) — the native builtin lowers the failure as a fault... | C | 1/1 | keep |
| 2055 | `native_expr_ok` | the method has no plain symbol (it lowers only as a state-machine run_fn) | C | 3/3 | keep |
| 2074 | `native_expr_ok` | a call of a protocol method that parks sits where only a plain call can reach it (a position the async-call root gates refuse, e.g. `return c.run()`), and a parking implementation has no plain symbol (gitea #133, #1999) | C | 0/0 | keep |
| 2138 | `native_expr_ok` | a runtime="complex" '@extern' call lowers only as a binding (`v = call(...)`) or a bare `-> None` statement... | C | 0/0 | keep |
| 2159 | `native_expr_ok` | a List[str] argument to a runtime="noreturn" '@extern' does not lower yet (the VM runs it) | C | 0/0 | keep |
| 2175 | `native_expr_ok` | an '@extern' parameter type resolves to neither a boundary scalar nor a declared struct | A | 0/0 | assert, then decline (typecheck_decl.c:1715 extern_boundary_ok) |
| 2216 | `native_expr_ok` | a parking `tls` operation has no plain C symbol — it lowers only as a park: bind it (`x = <op>(...)`) or `m... | C | 2/2 | keep |
| 2244 | `native_expr_ok` | the callee has no plain symbol (it lowers only as a state-machine run_fn) | C | 8/8 | keep |
| 2304 | `native_expr_ok` | an Emit argument lowers only as a written (chan, value) pair literal | C | 0/0 | keep |

### `codegen_gate_escape.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 181 | `callee_param_safe` | region-slot escape recursion exceeds VELO_CG_ESCAPE_GATE_MAX_DEPTH | C | 0/0 | keep |

### `codegen_gate_park.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 84 | `chan_reply_ok` | a reply whose channel is not a native request channel expression | C | 0/0 | keep |
| 88 | `chan_reply_ok` | a reply whose value does not cross the task boundary natively | D | 0/0 | S7 cell (E7) |
| 188 | `recv_call_ok` | an ask whose request does not cross the task boundary natively | D | 0/0 | S7 cell (E7) |
| 357 | `tls_park_bind_ok` | a `tls` result does not lower natively | C | 0/0 | keep |
| 394 | `tls_park_bind_ok` | not a `tls` bespoke operation | E | 0/0 | assert |
| 398 | `tls_park_bind_ok` | a `tls` operation's arity does not match | A | 0/0 | delete (stdlib signature bound by the checker) |
| 401 | `tls_park_bind_ok` | a `tls` operation's second operand has the wrong native type | A | 0/0 | delete (stdlib signature bound by the checker) |
| 406 | `tls_park_bind_ok` | `connect_tls` wants a str hostname | A | 0/0 | delete (stdlib signature bound by the checker) |
| 412 | `tls_park_bind_ok` | a timed `tls` operation's timeout operand has the wrong shape | A | 0/0 | read stamp (typecheck_call.c:1999 duration rule; keep the native_expr_ok half) |
| 1129 | `native_coop_while_ok` | `return` inside a `coop` loop is not yet supported natively (gitea #108) | B | 1/1 | **S6 WIDENED**: rule deleted; the walker's RETURN arm (#108's edge) reads the plan |
| 1133 | `native_coop_while_ok` | a break/continue buried in this `coop` loop's body cannot be threaded to a resumable goto (inside a defer,... | B | 0/0 | **S6 KEPT, reads plan**: `plan_jump_leaves_defer` (a jump leaving a defer body; checker-unreachable) |
| 1140 | `native_coop_while_ok` | a named break/continue crossing this `coop` loop's boundary is not yet supported natively (its tick-budget... | B | 0/0 | **S6 WIDENED**: the jump charges (not yields) each crossed coop loop (`lower_coop_crossing_charge`) |
| 1314 | `for_indexed_resumable_ok` | the iterable of a resumable `for` cannot itself park (an async call): it is evaluated once before the loop,... | C | 0/0 | keep |
| 1363 | `native_coop_for_ok` | a `coop for` cannot bind two targets (`for k, v in d`) — the resumable walker carries one loop variable, an... | C | 0/0 | keep |
| 1369 | `native_coop_for_ok` | a `coop for` over a File is not supported yet (gitea #72 ITER-FILE) — a File has no index/length to persist... | C | 0/0 | keep |
| 1376 | `native_coop_for_ok` | a `coop for` over a channel is not supported natively (gitea #79 ITER-CHAN, DEC-ITER-5) — a channel has no... | C | 1/1 | keep |
| 1386 | `native_coop_for_ok` | a `coop for` over a lazy generator does not lower natively — evaluating it once into a persisted temp would... | C | 0/0 | keep |
| 1397 | `native_coop_for_ok` | a `coop for` iterable must be a range(...) call written in the header, or a native List/Set/Dict/str/Array... | C | 0/0 | keep |
| 1405 | `native_coop_for_ok` | a `coop for` body cannot reassign the name it iterates — the loop RE-READS that name each iteration, so reb... | C | 0/0 | keep |
| 1411 | `native_coop_for_ok` | this `coop for` iterable does not lower natively (range(...) in the header, or a bare name of a List/Set/Di... | C | 0/0 | keep |
| 1421 | `native_coop_for_ok` | `return` inside a `coop` loop is not yet supported natively (gitea #108) | B | 0/0 | **S6 WIDENED**: as :1129 |
| 1425 | `native_coop_for_ok` | a break/continue buried in this `coop` loop's body cannot be threaded to a resumable goto (inside a defer,... | B | 0/0 | **S6 KEPT, reads plan**: as :1133 |
| 1432 | `native_coop_for_ok` | a named break/continue crossing this `coop` loop's boundary is not yet supported natively (its tick-budget... | B | 1/1 | **S6 WIDENED**: as :1140 |
| 1509 | `native_park_loop_ok` | a labelled break/continue leaving this park-free `for` needs it lowered resumably, and its iterable is not... | B | 3/3 (+6/4 phantom, §8) | **S6 WIDENED** (+ #603 fixed): the rule is gone; a non-resumable park-free loop lowers sync and the jump is `lower_walker_outer_jump`; residue (the jump leaves a Domain: its join) is `sync_region_jump_owes_join`'s plan-keyed decline |
| 1533 | `native_park_loop_ok` | a break/continue buried in this park loop's body cannot be threaded to a resumable goto (inside a defer, or... | B | 0/0 | **S6 KEPT, reads plan**: as :1133 |
| 1556 | `async_branch_ok` | not a block | E | 0/0 | assert |
| 1645 | `async_branch_ok` | this park loop does not lower inside a branch -- a break/continue the emitter cannot thread, or an unsuppor... | R | 2/2 | relay |
| 1756 | `async_branch_ok` | a `select` over futures lowers only inside a `with Domain()` body | C | 0/0 | keep |
| 1811 | `async_branch_ok` | a TRYPROP-wrapped sync-call-to-async root over a module-dotted callee or a runtime="complex" @extern does... | C | 0/0 | keep |

### `codegen_gate_spawn.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 567 | `native_spawn_ok` | spawn target is main | C | 0/0 | DELETED (#605: the checker rejects `spawn main()`) |
| 570 | `native_spawn_ok` | spawn target does not lower | R | 2/1 | relay |
| 597 | `native_spawn_ok` | a spawned fallible child's union ok half does not cross the task boundary | D | 3/3 | S7: native shape (C) |
| 608 | `native_spawn_ok` | a spawn's priority expression does not lower | R | 0/0 | relay |
| 634 | `native_spawn_ok` | the spawn call does not bind to the target's parameters (`velo_ast_bind_call` error text) | A | 0/0 | delete (typecheck_sig.c:2020 binds the call) |
| 637 | `native_spawn_ok` | a spawn target with *args/**kwargs | C | 0/0 | keep |
| 647 | `native_spawn_ok` | a spawn parameter bound to no argument (an Out[T] param on a non-extern callee) | A | 0/0 | delete (typecheck_annot.c:1221 Out[T] extern-only) |
| 673 | `native_spawn_ok` | a sum/protocol spawn argument: the crossing cell (VELO_LANG_CROSS_SPAWN_ARG) declines | D | 0/0 | S7 cell (E1) |
| 719 | `native_spawn_ok` | a spawn argument that does not cross the task boundary (crossing cell) | D | 4/4 | S7 cell (E1) |
| 851 | `native_select_ok` | a `select` case must name a future | C | 0/0 | keep |
| 868 | `native_select_ok` | a `select` case must await a future | A | 0/0 | delete (typecheck_stmt.c:2889) |
| 881 | `native_select_ok` | a select-case capture: the crossing cell (VELO_LANG_CROSS_SELECT_CAPTURE) declines | D | 0/0 | S7 cell (E6) |
| 890 | `native_select_ok` | a `select` timeout needs a native int duration | A | 0/0 | read stamp (typecheck_stmt.c:2934; keep native_expr_ok half) |
| 907 | `native_select_ok` | a `select` readable arm needs a Socket or TlsConn local | A | 0/0 | assert, then decline (typecheck_stmt.c:2915-2928 + the arm flag stamp) |
| 912 | `native_select_ok` | only `case`, `readable` and `timeout` arms lower in a `select` | E | 0/0 | assert (parser makes only three arm kinds) |
| 959 | `domain_await_ok` | this `await` binding has no native shape | C | 0/0 | keep |
| 974 | `domain_await_ok` | an inline `await (spawn ...)` needs a natively lowerable spawn that mints a future | R | 0/0 | relay |
| 979 | `domain_await_ok` | only a bare-name future or an inline spawn can be awaited natively | C | 0/0 | keep |
| 995 | `domain_await_ok` | an `await` result must bind a plain name or an annotated local | C | 0/0 | keep |
| 1039 | `domain_await_ok` | an error-union await result: the crossing cell (VELO_LANG_CROSS_AWAIT_RESULT, ERRUNION) | D | 0/0 | S7 cell (E5) |
| 1054 | `domain_await_ok` | this tuple `await` result does not cross the task boundary | C | 0/0 | keep |
| 1061 | `domain_await_ok` | a tuple await result: the crossing cell (VELO_LANG_CROSS_AWAIT_RESULT, TUPLE) | D | 1/1 | S7 cell (E5) |
| 1077 | `domain_await_ok` | this `await` binding is unannotated, so its native type is unknown — annotate the bind (`r: <type> = await... | C | 3/3 | keep (REMOVED later by #715, #546 G6) |
| 1115 | `domain_await_ok` | an await result type that does not cross (crossing cell funnel) | D | 2/2 | S7 cell (E5) |
| 1149 | `domain_compound_await_ok` | this compound `await` has no native shape | C | 0/0 | keep |
| 1156 | `domain_compound_await_ok` | an inline `await (spawn ...)` needs a natively lowerable spawn that mints a future | R | 0/0 | relay |
| 1161 | `domain_compound_await_ok` | only a bare-name future or an inline spawn can be awaited natively | C | 0/0 | keep |
| 1209 | `domain_await_expr_ok` | this await expression has no native shape | C | 0/0 | keep |
| 1215 | `domain_await_expr_ok` | await-in-expression: more awaits in one expression than the persisted-slot ceiling (VELO_CG_MAX_EXPR_AWAITS) | C | 0/0 | keep |
| 1222 | `domain_await_expr_ok` | await-in-expression: only a bare-name future can be awaited mid-expression | C | 0/0 | keep |
| 1233 | `domain_await_expr_ok` | await-in-expression: an enum await result cannot yet be typed in expression position (the transient needs t... | C | 0/0 | keep |
| 1238 | `domain_await_expr_ok` | await-in-expression: the awaited result must be scalar (a by-ref result needs region adoption) | C | 0/0 | keep |
| 1252 | `domain_await_expr_ok` | await-in-expression: one future may be awaited once per expression (the one-await-per-mint rule; conservati... | C | 0/0 | keep |
| 1260 | `domain_await_expr_ok` | await-in-expression: the surrounding expression is not park-order-insensitive (idents, literals and scalar... | C | 1/1 | keep (S9 #423 order may retire) |
| 1270 | `domain_await_expr_ok` | await-in-expression: a match on an await needs park-free arms | C | 0/0 | keep |
| 1289 | `domain_await_expr_ok` | await-in-expression: only a plain `=` to a bare name | C | 0/0 | keep |
| 1315 | `native_domain_if_ok` | an `if` in a Domain body needs a native bool condition | A | 0/0 | read stamp (bool half: typecheck_expr.c:309); expression half relays |
| 1671 | `domain_branch_plain_stmt_ok` | this Domain-body statement does not lower natively | R | 1/1 | relay |
| 1675 | `domain_branch_plain_stmt_ok` | a park buried inside this statement has no walker arm in a Domain body | C | 0/0 | keep |
| 1679 | `domain_branch_plain_stmt_ok` | an escape buried inside this statement has no walker arm in a Domain body | B | 1/1 | **S6 WIDENED** for a park-free `if` / `match` (walked: `stmt_has_joining_escape` routes it); **KEPT, reads plan** for a park-free loop / other sync-lowered statement |
| 1689 | `domain_branch_ok` | not a block | E | 0/0 | assert |
| 1759 | `domain_branch_ok` | a nested Domain does not lower | R | 0/0 | relay |
| 1846 | `domain_branch_ok` | a TRYPROP-wrapped sync-call-to-async root over a module-dotted callee or a runtime="complex" @extern does... | C | 0/0 | keep |
| 1886 | `domain_branch_ok` | `!` root does not lower natively | R | 0/0 | relay |
| 2010 | `domain_branch_ok` | this park loop does not lower in a Domain body -- a break/continue the emitter cannot thread, or an unsuppo... | R | 3/3 | relay |
| 2236 | `native_domain_ok` | no Domain body block | E | 0/0 | assert |
| 2245 | `native_domain_ok` | Domain nesting deeper than VELO_CG_MAX_DOMAIN_DEPTH | C | 0/0 | keep |
| 2257 | `native_domain_ok` | `with Domain(<deadline>)`: the deadline is not a native int | A | 0/0 | delete (typecheck_stmt.c:2801 TY_INT) |
| 2268 | `native_domain_ok` | a spawn-future name rebound in the Domain body (orphans the first result region) | C | 1/1 | keep (native region lifetime) |
| 2272 | `native_domain_ok` | a `!` nested in an expression in a Domain body (its error edge owes the Domain's joins) | B | 0/0 | **S6 KEPT, reads plan**: the nested `!`'s exit owes a JOIN (the sync hoist cannot host it; a walker arm for the nested hoist is follow-up work) |
| 2277 | `native_domain_ok` | a statement in the Domain body does not lower (relay) | R | 22/21 | relay |

### `codegen_gate_stmt.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 80 | `native_stmt_ok` | 'parallel for' is not yet lowered natively | C | 7/7 | keep |
| 442 | `native_stmt_ok` | a multi-target `for` lowers only over a dict with one native-typed value target | C | 0/0 | keep |
| 542 | `native_stmt_ok` | iterating a HELD range value does not lower — only a range(...) call written in the for header inlines | C | 1/1 | keep |
| 567 | `native_stmt_ok` | a `for` over a channel does not lower natively yet — its closed-and-drained loop end would need a clean-exi... | C | 1/1 | keep |
| 579 | `native_stmt_ok` | this for-loop's iterable does not lower natively (range(...) in the header, a List/Set/Dict/str expression... | C | 0/0 | keep |
| 603 | `native_stmt_ok` | a `match` on a scrutinee of this type does not lower natively | C | 1/1 | keep |
| 642 | `native_stmt_ok` | this `match` scrutinee EXPRESSION does not lower natively | R | 2/2 | relay |
| 677 | `native_stmt_ok` | this `match` arm's struct pattern names a different struct than the subject's type — it can never match | A | 0/0 | checker rule added for concrete code (gitea #604); row stays for generic clones |
| 685 | `native_stmt_ok` | a `match` pattern in this arm does not lower natively | C | 6/6 | keep |
| 690 | `native_stmt_ok` | a `match` arm guard must be a native bool expression | A | 0/0 | read stamp (bool half: typecheck_expr.c:309) |
| 721 | `native_stmt_ok` | a `select` over futures lowers only inside a `with Domain()` body | C | 0/0 | keep |
| 740 | `native_stmt_ok` | a complex-call argument does not lower natively | R | 0/0 | relay |
| 792 | `native_stmt_ok` | set_priority takes one band | A | 0/0 | delete (typecheck_call.c:2268) |
| 871 | `native_stmt_ok` | `raise` was removed; errors are values | A | 0/0 | assert (parser.c:3763; typecheck_stmt.c:2971) |
| 880 | `native_stmt_ok` | `@if` is compile-time and never reaches a backend (checker-less compile path) | A | 0/0 | assert (typecheck.c meta fold) |
| 887 | `native_stmt_ok` | `@for` is compile-time and never reaches a backend (checker-less compile path) | A | 0/0 | assert (typecheck.c meta fold) |
| 893 | `native_stmt_ok` | `@quote` is compile-time and never reaches a backend (checker-less compile path) | A | 0/0 | assert (macro expander) |
| 901 | `native_stmt_ok` | this statement kind has no native lowering | C | 0/0 | keep (new-kind catch-all) |
| 909 | `native_block_ok` | not a block | E | 0/0 | assert |
| 921 | `native_block_ok` | this statement does not lower natively | R | 142/122 | relay |
| 1320 | `native_gen_match_ok` | this match subject type does not lower in a generator body | C | 0/0 | keep |
| 1337 | `native_gen_match_ok` | this match pattern does not lower in a generator body | C | 0/0 | keep |
| 1342 | `native_gen_match_ok` | this match guard does not lower in a generator body | C | 0/0 | keep |
| 1357 | `native_gen_body_ok_r` | not a block | E | 0/0 | assert |
| 1379 | `native_gen_body_ok_r` | a named break/continue is not yet lowered for a generator body | B | 1/1 | **S6 WIDENED**: the yield-free statement lowers sync, the jump is `lower_walker_outer_jump` into the step loop |
| 1412 | `native_gen_body_ok_r` | a break/continue buried in a match arm boxes this generator loop (the arm walk is context-free) | B | 0/0 | **S6 WIDENED**: `emit_gen_match` threads the loop context; residue `plan_jump_leaves_defer` |
| 1469 | `native_gen_body_ok_r` | a break/continue buried in a match arm boxes this generator loop (the arm walk is context-free) | B | 0/0 | **S6 WIDENED**: as :1412 |
| 1487 | `native_gen_body_ok_r` | a break/continue buried in a match arm boxes this generator loop (the arm walk is context-free) | B | 0/0 | **S6 WIDENED**: as :1412 |
| 1533 | `native_gen_body_ok_r` | a named break/continue is not yet lowered for a generator body | B | 0/0 | **S6 WIDENED**: the step walker resolves the plan's target (`loop_ctx_resolve`) |

### Generator gates (gitea #568 S3, DEC-568-6 (a))

Every arm of `native_gen_body_ok_r`, `native_gen_if_ok_r`,
`native_gen_match_ok`, `gen_lazy_args_ok` and `native_gen_for_ok`
(`codegen_gate_stmt.c`) now names its refusal, plus F9's arm in
`task_inst_is_native_impl` (`codegen_native.c`, asked only on the declining
path). An arm whose callee already named the refusal (the recursive body
walk, `native_gen_if_ok_r`, `native_gen_match_ok`, `gen_lazy_args_ok`)
returns its bare `false`. Lines at the S3 commit; corpus = examples,
apps-velo, modules, every runnable lang case and the 32 gen-probes (5,644
programs): `--emit-c` byte-identical and every exit status identical vs
`057a40d4`, no line added to a program that lowers; 13 declined programs
gained a named line.

| line | predicate | declines | class | corpus rec/progs | action |
|---|---|---|---|---|---|
| 1252 | `gen_lazy_args_ok` | the receiver of this lazy generator pull does not lower natively | C | 0/0 | keep |
| 1257 | `gen_lazy_args_ok` | this lazy generator pull's arguments do not bind to the generator's parameters | E | 0/0 | assert (the classifier bound them) |
| 1274 | `gen_lazy_args_ok` | an argument of this lazy generator pull does not lower natively | C | 0/0 | keep |
| 1294 | `native_gen_if_ok_r` | not an `if` (an `elif`/`else` chain link of another kind; belt) | E | 0/0 | assert |
| 1298 | `native_gen_if_ok_r` | this `if` condition does not lower in a generator body | C | 0/0 | keep |
| 1348 | `native_gen_match_ok` | not a `match` (belt) | E | 0/0 | assert |
| 1351 | `native_gen_match_ok` | this match subject expression does not lower in a generator body | C | 0/0 | keep |
| 1358 | `native_gen_match_ok` | this match subject type does not lower in a generator body (was :1320) | C | 2/2 | keep |
| 1388 | `native_gen_match_ok` | two arms of this match capture one name at different types (one C variable per name) | C | 0/0 | keep (belt; the sync MATCH gate refuses first) |
| 1405 | `native_gen_body_ok_r` | this yielded expression does not lower natively | C | 0/0 | keep |
| 1413 | `native_gen_body_ok_r` | a valued `return` in a generator body (a parse error; belt) | A | 0/0 | assert (parser) |
| 1464 | `native_gen_body_ok_r` | a `coop while` in a generator body (a checker error; belt) | A | 0/0 | assert |
| 1468 | `native_gen_body_ok_r` | this `while` condition does not lower in a generator body | C | 0/0 | keep |
| 1478 | `native_gen_body_ok_r` | a `coop for` in a generator body (a checker error; belt) | A | 0/0 | assert |
| 1503 | `native_gen_body_ok_r` | this `yield from` chain nests more distinct generators than the gate walks (VELO_GEN_GATE_MAX_DEPTH) | C | 0/0 | keep |
| 1524 | `native_gen_body_ok_r` | the generator this `yield from` delegates to does not lower (see the lines above) | R | 0/0 | relay |
| 1555 | `native_gen_body_ok_r` | this yield-bearing `for` in a generator body is neither a resumable range nor a resumable indexed list/str/set | C | 0/0 | keep |
| 1587 | `native_gen_body_ok_r` | a yield inside this statement has no generator step arm (a `with` block, a `select` arm, ...) | C | 4/4 at S3 | keep (p19 `with`; p25 `defer` until S8 made it a parse error) |
| 1590 | `native_gen_body_ok_r` | this statement does not lower in a generator body | R | 0/0 | relay |
| 1622 | `native_gen_for_ok` | the generator this lazy pull drives does not lower (see the lines above) | R | 6/6 | relay |
| 1626 | `native_gen_for_ok` | the consumer body of this lazy generator pull does not lower natively | R | 5/4 | relay (p04's F4 statement) |
| 483 (`codegen_native.c`) | `task_inst_is_native_impl` | a lazy generator pull whose consumer body parks (or awaits a parking call) does not lower natively | C | 3/3 | keep (F9, DEC-568-8's residue) |

### `codegen_native.c`

| line | predicate | declines | class | corpus rec/progs | action (checker twin) |
|---|---|---|---|---|---|
| 57 | `task_inst_is_native_impl` | set_priority needs the run_fn's task header, and this task or method has its body emitted into a plain C fu... | C | 1/1 | keep |
| 76 | `task_inst_is_native_impl` | the return type is not a native ctype | C | 1/1 | keep |
| 80 | `task_inst_is_native_impl` | a child task's (spawned or sync-called async) sum/protocol return is not boundary-copyable | D | 0/0 | S7: native shape (C) |
| 83 | `task_inst_is_native_impl` | a channel is used after its Domain join | C | 2/2 | keep (native region lifetime) |
| 122 | `task_inst_is_native_impl` | a local name is rebound at another ctype, or (in a sync body) through a comprehension, or (in an async body... | C | 0/0 | keep |
| 141 | `task_inst_is_native_impl` | *args/**kwargs has no slot-storable element type | C | 0/0 | keep |
| 151 | `task_inst_is_native_impl` | param type not native (or a non-native default, or a bare `*` keyword-only marker) | C | 9/9 | keep |
| 170 | `task_inst_is_native_impl` | a body statement does not lower | R | 125/122 | relay |
| 179 | `task_inst_is_native_impl` | a generator body that parks (checker-rejected) | A | 0/0 | assert (typecheck_decl.c:3104 + typecheck_defer.c:823) |
| 242 | `task_inst_is_native_impl` | an async-callee call outside the admitted root position | C | 4/4 | keep |
| 282 | `task_inst_is_native_impl` | an async call nested inside a Domain-body branch | C | 2/2 | keep |
| 363 | `task_inst_is_native_impl` | an async construct not at a top-level park position | C | 1/1 | keep |
| 374 | `task_inst_is_native_impl` | more resume states than the C11 case-label limit | C | 0/0 | keep |
| 408 | `task_inst_is_native_impl` | a spawned child spawns at its own top level | A | 0/0 | assert (typecheck_expr.c:2313) |
| 776 | `task_is_native` | a GENERIC ORIGINAL reached codegen (impossible post-#24 monomorphization) | E | 0/0 | assert |
| 825 | `struct_fields_native` | a non-native field type | C | 1/1 | keep |
