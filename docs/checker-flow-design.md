<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# One checker flow analysis (gitea #743) — design round

## Current state (2026-10-24): S0-S5 and the cancel edge (#799) landed; the design round is complete

**S1 (landed).** `TC_FLOW_FACTS` (`src/velo/lang/typecheck_flow.h`) is the
X-macro of 2.2 plus a `one_sided` column; `sym_flow_t` is generated from it.
`typecheck_flow.c` holds every edge operation (snapshots, `sym_merge`,
`flow_defer_exit`, `flow_leave_scope`, `flow_rebind`, `flow_loop_*`).
Rules identical (`annotated`/`mutable` were still "current wins"; S5 changed them).

**S2 (landed, F1 / gitea #757).** `flow_loop_fixpoint` (typecheck_flow.c)
is the one driver for WHILE and FOR (`while_recheck` / `for_recheck` in
typecheck_stmt.c re-check the head, then the body). The exit is the last
pass's back edge met with the entry and the breaks. Cap 8, then widening
(refinements dropped; `poisoned`/`moved` left to the fixpoint);
budget 64 re-check passes per loop NEST (refusal). As-built deviations from
2.4 are listed there. The `while` condition is still checked BEFORE the
entry snapshot (S3 moved it, below). Census: zero verdict changes over 6656
programs; no corpus loop needs a third pass. `VELO_CHECK_STATS` prints a
pass histogram (`VELO_CHECK_LOOPS passes=<k> n=<loops>`).
**S3 (landed, F3/F4/F6 / gitea #759, #760, #762).** A `while` condition is
part of the loop head: the entry snapshot is taken BEFORE it, every
fixpoint pass re-checks it (`while_check_head`), and the post-loop state also
meets the state AFTER the condition on the last pass (pin w2 stays rejected,
w1 accepted). A comprehension's filter and element are a loop body
(`comp_check_body`, head = after the binder, exit = last back edge met with
the entry). A match arm i starts from the entry joined with the post-guard
state of every earlier GUARDED arm (`gate`), and so does the no-match path; a
select timeout duration is checked once BEFORE the entry snapshot. The
`spawn_move_ctx` hotfix refusals (DEC-743-4) are all RETIRED: the flow rule
refuses the same programs with the moved-handle message ("'g' was moved into
a spawned task at line N"); the one newly ACCEPTED shape is a single guard's
move with no later use (correct, the guard runs once). Census (6689
programs): only the 10 slice rows change (7 keep their verdict with the new
message, 3 flip to accepted by design); checker time unchanged. A fixpoint
re-check no longer resets the per-nest pass budget (`tc_t.fix_depth`).
**S4 (landed, F2 / gitea #758).** A per-defer EXIT ACCUMULATOR
(`tc_defer_acc_t`): `flow_exit` folds every `return`/`fail`/`!`/jump past
it, the block end the fall-through, then the moved re-check (deviations:
2.3). Census: only the 9 new F2 rows change; checker time unchanged.
**S5 (landed, F5 / gitea #761).** The `annotated` row joins by OR (a name
declared with a type on ANY path stays fixed) and the `mutable` row by AND (a
name immutable on any path is immutable past the join), one token each in
`TC_FLOW_FACTS`. The other columns already agree: `one_sided` `define` carries
the OTHER path's flag (sym_define is handed it), so a one-armed binding keeps
its own `annotated`/`mutable`; `rebind` (`define_sets` / `keep`) and
`defer_exit` / `scope_exit` (`keep`) are untouched by a join. Census (6462
programs, base vs head, VERDICTS only): the only changed rows are the two F5 repros
(`F5_annotated_flag_join_order`, `F5b_mutable_flag_join_order`, accepted ->
rejected); the swapped controls were already rejected. Pins:
`test_tc_join_merges_binding_flags` (both arm orders, a loop body, match arms,
the both-`mut` and no-annotation controls); each row planted back to `current`
alone turns it red. One accepted program changes its static type (not a verdict): a name declared `float` on one arm only now stays float, so a later `x = 3` widens instead of re-typing it int (both arm orders now agree); pinned. `annotated` WEAKENS at a loop head (gitea #803): a back edge that declares a type after the body retyped the name now drives a re-check, so the retype is refused as straight-line unrolling refuses it (census: no corpus row changed). Also #803: `while True:` leaves only through its `break` edges, so a name bound on every break arm is definitely assigned past it (checker, and the VM compiler emits no condition test for a literal `True`); a write to a name whose join left no single type says so ("has no single type here") instead of naming the stale arm's type. **Cancel edge (landed, gitea #799).** Every park is an exit for the
moved re-check: `flow_exit(TC_EXIT_CANCEL)` (via `flow_park`, at every
call, `await`, `sleep`, `select`, Domain join, loop head / pass end, escape)
records a PENDING exit; `tc_check_cancel_moves` resolves it after the check
against the shared cancel plan (park? chain runs the defer?). Defers AND
errdefers (README). As built: 2.3. Census (6759 programs): only the 13
new pin rows change (accepted -> refused).
Nothing remains of the round: the cells with no teeth were pinned or retired (gitea #792): `declared_unset`'s join and `defer_exit`, `has_conc`'s join and `annotated`'s rebind are pinned (planted red); `defer_line`'s join (`current`; its two-pin joins are cleared at once or never read), `has_conc`'s `weakens` (`no`) and `rebind` (`keep`; the `conc_dead` belt shadows both) are retired, census-neutral.
Sections 1-3 are the design round's census at `ad794836`; their line numbers
predate S1. Scratch evidence: `/var/tmp/velo-scratch/notes/743-probes/`,
`743-corpus/`, `743-findings/` (FINDINGS.txt plus a repro each).

**Census (section 1).** 12 per-symbol facts (plus 7 context items) against
17 edge kinds; a loop body was re-checked at most ONCE. **8 gaps** (1.3), six
NEW findings with repros:
- **F1** a refinement lost two hops round a loop back edge (`want(p: Pos)`
  gets -5 on both backends): no fixpoint. FIXED by S2.
- **F2** a defer reading a handle is re-checked for MOVES against the
  fall-through state only; a `return`/`fail`/`break` after the move runs it
  on a moved handle. FIXED by S4.
- **F3 / F4 / F6** a handle-moving `spawn` in a comprehension element, a
  `while` condition, or two match GUARDS is accepted; the VM double-frees
  (refused by the #759/#760/#762 hotfixes, then by the flow rule: S3).
- **F5** `annotated`/`mutable` are not merged at a join, so the verdict
  depends on arm ORDER (for `mutable`, an immutability hole).
G6 (the quiet pass skips macro statements) and G7 (the `conc_dead` belt) are
deliberate and stay.

**Target (section 2).** The facts listed ONCE with a rule per edge (S1);
loops and the repeated-expression heads iterate to a FIXPOINT with a pass
cap of 8 plus widening (S2, S3); each defer is re-checked against the join
of every exit edge after its declaration (S4).

**Measured (2.6)** over 6458 files: the checker spends 12.4 s (bodies
6.6 s); of 41,554 loop checks 40 diverge and none needs a third pass. A
fixpoint prototype changed zero verdicts and rejects F1.

**Slices (4.1):** S0-S5 LANDED (S5 the binding-flag rows, F5).
**DECs (4.2):** DEC-743-1..5 RULED as recommended (gitea #743 thread).

**Next slice reads:** this header, 2.2 (and the table in typecheck_flow.h),
3, then the slice's row in 4.

---

## 1. Census

### 1.1 The facts

The symbol table is `tc->syms` (`sym_t`, typecheck_internal.h:445-522).
Binding identity (`name`/`len`) and FLOW facts share one record.
`sym_snap`/`sym_restore` (typecheck_annot.c:3348/3364) copy the whole array.
Every join calls `sym_merge(tc, other, entry_count)`
(typecheck_annot.c:3468). It merges the CURRENT table with a snapshot:
entries below `entry_count` are index-aligned, entries above it are matched
by name, and an unmatched name is carried with `maybe_unassigned` set.

| # | Fact (field) | Lattice today (merge at a join) | Set | Cleared / read |
|---|---|---|---|---|
| 1 | `ty` (inferred local's type) | flat; disagreeing types give `poisoned` | `sym_define_impl` annot.c:3171, `check_assign_target` stmt.c:237 (retype `cur->ty = rhs` ~:816) | every read; `fail_defer_retype` annot.c:3219 |
| 2 | `poisoned` | OR (sticky), annot.c:3513-3518 | `sym_merge` | `sym_read_blocked` annot.c:3295; cleared ONLY by a fresh unannotated binding (`sym_define`, or a plain rebind of an inferred local, #776) |
| 3 | `ty.refine` (top level) | meet: differ gives the base, annot.c:3529-3531 (#733) | binding from a refined value, a `case Pos as q` capture | `unrefine_arm_bindings` stmt.c:941 strips an arm-fresh capture; refused retype annot.c:3236 (#734) |
| 4 | nested refinements (element / key / tuple slot / signature) | any difference poisons, annot.c:3546 (#735) | as 3 | as 2 |
| 5 | `moved` + `moved_line` | OR (sticky), annot.c:3550 | `mark_moved_spawn_args` expr.c:1244 | read: `sym_read_blocked` annot.c:3295 (any read), expr.c:1310 (a second move), `check_defer_reads_for_moved` stmt.c:3599; cleared by any rebinding (annot.c:3182, stmt.c:803/814) |
| 6 | `owns_handle` | AND, annot.c:3557 | `sym_set_owns_handle` annot.c:3095 from `handle_expr_owns` annot.c:3066 | read: expr.c:1318 (a spawn may move only an owner) |
| 7 | `maybe_unassigned` | OR; one-sided name gives true, annot.c:3510/3577/3606 | `sym_merge`, a value-less declaration stmt.c:301 | `sym_read_blocked`; cleared by every binding |
| 8 | `declared_unset` | OR, annot.c:3578 | stmt.c:302 | the wording of 7's error only |
| 9 | `has_conc` + `conc` | agree-or-drop, annot.c:3568 (#707) | `sym_set_concrete` annot.c:3137 at a declaration | `tc_conc_usable` annot.c:3121; cleared by every write |
| 10 | `defer_line` + `defer_depth` (the #690 pin) | OR (first non-zero), annot.c:3573 | the DEFER arm stmt.c:2354-2361 | `fail_defer_retype`; cleared at block end (stmt.c:3817) and on a jump that leaves the block (stmt.c:1914) |
| 11 | `annotated` | **not merged** (the current side wins) | binding site | `check_assign_target` (fixed type or retype) |
| 12 | `mutable` | **not merged** (the current side wins) | binding site | the mutation check |

Not a fact but a merge behaviour: a name only the OTHER side bound is
re-defined by `sym_merge` (annot.c:3586-3610). It carries
`poisoned`/`moved`/pin/`declared_unset`, gets `maybe_unassigned` = true, and
gets `owns_handle`/`has_conc` = false (both conservative).

Task-level and context state is not merged per path. Each item is listed so
that a reader knows it is deliberate:
- `conc_dead[]` / `conc_dead_all`: a monotone write-set (the #707 belt;
  internal.h:941).
- `conc_off`: the while-condition counter.
- `in_defer` / `defer_nsyms` / `defer_decl_line` / `defer_loop_depth`: the
  defer-body window.
- `in_lambda` / `lambda_nsyms`: the capture floor.
- `block_depth`, the loop stack, and `loops[].edges`.
- `in_generator` / `gen_elem`.
- `ret_acc` / `ret_seen`: return inference, an ascending join with TY_ANY
  sticky.

### 1.2 The edges

| # | Edge | Where | What it does today |
|---|---|---|---|
| E1 | `if`/`elif`/`else` join | stmt.c:2445 | snapshot at entry; `sym_merge` of the two LIVE arm exits (:2486); no `else` merges with the entry (:2495); an arm that diverts (`stmt_diverts`, ast.c) is dropped |
| E2 | `match` join | stmt.c:2593 | every arm (pattern, GUARD, body) from the entry (:2697), so a failed guard's effects never reach a later arm or the no-match path (F6); fold the live arms (:2762); merge the entry unless `match_is_total` (:2783); `unrefine_arm_bindings` per arm (:2759) |
| E3 | `select` join | stmt.c:3376 | as E2, but the "no arm fired" path is never folded (a select blocks) |
| E4 | `while` head and back edge | stmt.c:2500 | condition (:2534), THEN the entry snapshot; pass 1; back edge = fall-through end meet continue fold (`loop_fold_back_edge` :1930); merge with the entry (:2556); if that weakened something, ONE re-check of condition plus body; merge with the entry (:2588); plus the break fold (`loop_edges_finish` :1950) |
| E5 | `for` head and back edge | stmt.c:2919 / :3185 | as E4; the loop variable is re-bound after each merge (:3245) |
| E6 | `break` / `continue` (named too) | stmt.c:2820 / :2862 / :2915 | `loop_edge_record` (:1896) folds the table into the TARGET loop's break/continue accumulator and clears pins armed inside the body (#725) |
| E7 | `return` / `fail` / `!` / runtime fault | RETURN :2387, FAIL :2243, TRYPROP expr.c:1970 | dropped from every join (`stmt_diverts`): correct for the code that follows. **But the block's defers run on this edge** and are never checked against its state (F2) |
| E8 | `defer` / `errdefer` body | stmt.c:2278 | checked in place at the declaration; `fail_defer_retype` refuses an outer retype inside (#695); after the body: restore 7/8, moved sticky, owns AND (:2326-2345, #700/#724); pin the outer names the body reads (#690); pop body-first names (:2369, #697) |
| E9 | block exit | `check_block` stmt.c:3817 | clears the pins of this depth; `check_block_stmts` re-checks this block's own defers for moved names against the END state (:3807, #110) |
| E10 | lambda body | expr.c:2710 / :2855 | parameters via `sym_define_shadow` (:2924, #696), popped by `nsyms`; Domain stack zeroed (:2724: no `spawn` in a lambda); a capture is an IDENT below `lambda_nsyms`. An expression: it cannot rebind outer names |
| E11 | comprehension | expr.c:2250 | binder fresh and popped (#626); filter and element checked ONCE although they run per item (F3) |
| E12 | `while` condition | stmt.c:2534 | checked BEFORE the entry snapshot, so its effects sit in the entry and never diverge (F4) |
| E13 | generator body | task-level (`in_generator`) | a `yield` is a suspension, not a flow edge; no gap found |
| E14 | `with Domain` / `with <file>` | stmt.c:3308 | body = nested block (E9); the file form is a desugared BLOCK with a close-defer (E8) |
| E15 | macro splice / `@if` / `@for` | `check_block_stmts` stmt.c:3623 | expanded IN PLACE before the statement is checked, so the flow walk sees the expansion; under `quiet` (return inference only) a macro statement is SKIPPED |
| E16 | match guard and capture | stmt.c:2700-2750 | the guard's effects: see E2 (F6). A guarded capture of an outer name whose guard fails leaves the outer value observably unchanged on both backends (probes p02/p03), which the per-arm restore from the entry models |
| E17 | Domain join / `cancel` / deadline | E14 | the work is bounded, not the scope (the body runs on); a child fault is an E7 exit at the join |

### 1.3 Facts x edges

Key: `ok` handled; `n/a` the edge cannot change the fact; `GAP` not handled
(probe and finding named).

| Fact | E1-E3 joins (E16 guards) | E4/E5 back edge | E6 jumps | E7 exits | E8 defer body | E9 block exit | E10 lambda | E11 compr. | E12 while cond |
|---|---|---|---|---|---|---|---|---|---|
| ty / poisoned | ok | ok (poison stops a chain: the read errors) | ok | n/a | ok (#695 refuses) | n/a | ok (#696) | ok (#626) | ok |
| refine top | ok (#733) | **GAP F1** (a drop flows through `p = q`; one re-check) | ok | n/a | ok (#734) | n/a | n/a | n/a | n/a |
| refine nested | ok (#735) | ok (poison) | ok | n/a | ok | n/a | n/a | n/a | n/a |
| moved | ok, except guards: **GAP F6** | ok | ok (#725) | **GAP F2** (defer sees fall-through only) | ok (#724) | **GAP F2** | n/a (no spawn) | **GAP F3** | **GAP F4** |
| owns_handle | ok | ok | ok | n/a | ok (#724) | n/a | n/a | n/a | n/a |
| maybe_unassigned | ok (#272) | ok | ok (#725) | n/a | ok (#700) | n/a | n/a | n/a | n/a |
| declared_unset | ok | ok | ok | n/a | ok (#700) | n/a | n/a | n/a | n/a |
| has_conc | ok (#707) | ok + belt | ok | n/a | belt | n/a | belt | n/a | ok (`conc_off`) |
| defer pin | ok | ok | ok (cleared) | n/a | ok (#730/#740: no defer in a defer) | ok | n/a | n/a | n/a |
| annotated | **GAP F5** | **GAP F5** | **GAP F5** | n/a | n/a | n/a | n/a | n/a | n/a |
| mutable | **GAP F5** | **GAP F5** | **GAP F5** | n/a | n/a | n/a | n/a | n/a | n/a |

Two more cells are deliberate and stay:
- **G6.** The quiet return-inference pass skips macro statements (E15). It
  produces no verdict, and the real pass expands them.
- **G7.** `has_conc` is guarded by the `conc_dead` write-set rather than
  being right by merge alone. The belt is cheap, and the target keeps it.

### 1.4 Probes

Each probe ran caged (VM `--quiet`, then `tools/parity.sh`). Sources are in
`743-probes/`; the findings' repros are in `743-findings/`.

| Probe | Shape | Result |
|---|---|---|
| p16 / p01 (F1) | `p = q; q = -5` (2-hop) / `p = q; q = r; r = -5` (3-hop) in a while/for | ACCEPTED; `want(p: Pos)` gets -5, parity ok (both wrong) |
| p05 / p07 / p08 / p18 (F2) | `defer: close(g)`, then a move, then `return` / `break` / `fail` (errdefer) / return-then-revive | ACCEPTED (p08 also lowers natively); control p06 (same move, fall-through) REJECTED |
| p09 (F3) | `[spawn reader(g) inside d for i in range(3)]` | ACCEPTED; VM rc 134 "double free"; control p14 (same in a for body) REJECTED |
| p10 (F4) | `while n < 3 and (await (spawn reader(g) inside d)) > 0:` | ACCEPTED; VM rc 134 "double free" |
| p19 / p20, p11 / p21 (F5) | `x: int` on one arm, `x = 2` on the other, then `x = "s"`; `mut` on one arm only | verdict follows arm order: accepted one way, rejected swapped; p11 mutates the immutable `ys` through the alias (both backends print `[1, 2, 3]`) |
| reviewer mg2 / mg (F6) | two guards each `spawn reader(g)`; a failed guard moves g, then `case _: close(g)` | ACCEPTED; mg2: VM rc 134 "double free" |
| p02 / p03 | guarded capture of an outer name, guard false | not a finding: both backends keep the outer value |
| p04 | comprehension binder shadows an outer local | not a finding (#626) |
| p17 | defer body GAINS a refinement on an outer local | not a finding: refused (#695 in-defer rule) |

## 2. Target

### 2.1 Shape

Split `sym_t` into BINDING (name, len, the scope index) and FLOW
(`sym_flow_t`, every row of the table in 2.2). `tc->syms` keeps both side by
side. A snapshot copies the flow part, and the binding part only where it is
needed to match names. Every edge operation goes through ONE file,
`typecheck_flow.c`:

| Operation | Today | Target |
|---|---|---|
| `flow_join(dst, src, entry_count)` | `sym_merge` | each field's `join` from the X-macro; returns WEAKENED when a field with `weakens` = yes went down (2.2) |
| `flow_defer_exit(entry, post)` | the hand loop at stmt.c:2326 | each field's `defer_exit` rule (restore / sticky / AND) |
| `flow_leave_scope(depth)` | the pin clears at stmt.c:1914 and :3822 | each field's `scope_exit` rule |
| `flow_rebind(sym, how)` | `sym_define_impl` plus three hand copies in `check_assign_target` | each field's `rebind` rule: ONE function for every binding site |
| `flow_exit(kind)` | nothing (exits are dropped) | joins the current state into the EXIT ACCUMULATOR of every armed defer the exit runs (F2; LANDED in S4, as built in 2.3); the CANCEL kind at a park (gitea #799, as built in 2.3) |
| `flow_loop(head_fn, body_fn)` | the WHILE and FOR arms, each with its own copy | the fixpoint driver (2.4), shared by WHILE, FOR, the comprehension (F3) and the `while` condition (F4) |

### 2.2 The fact table (one rule per fact)

An X-macro in `typecheck_flow.h`, one row per field:
`X(c_type, field, join, weakens, one_sided, rebind, defer_exit,
scope_exit)`. The `sym_flow_t` struct's members are GENERATED from the
same X-macro, so a field cannot exist without its row. (A `_Static_assert` comparing sizes cannot do
this: padding defeats it.) That is the "every new fact is threaded by hand
through every edge" defect, closed by construction.

`ty`, the top-level refinement and the nested refinements live in ONE
`type_t`, so they are one row with one combined join (poison, then drop the
top refinement, then poison on a nested difference), as `sym_merge` does
today. `weakens` says whether a drop at a loop head asks for another pass.
It is today's set exactly: poison, the top refinement, a new move, a
concrete-type drop, and `owns_handle` only for a Socket/File. Keeping it
identical is what makes S1 verdict- and pass-identical. Widening `weakens`
to every field is an S2 decision, measured by the census.

| Field | Lattice (top to bottom) | join | weakens | rebind (a fresh write) | defer_exit (outer name) | scope_exit |
|---|---|---|---|---|---|---|
| `ty` (incl. refinements) | T, then base (top refinement dropped), then poisoned | equal; else top refinement differs gives the base; else (or a nested refinement differs) poison | yes | the new type | refuse a retype or a refinement change (#695, #734) | n/a |
| `poisoned` | false, then true | OR | yes | false (unannotated only: a let, or a plain rebind of an inferred local, #776) | n/a | n/a |
| `moved` (+line) | false, then true | OR (line: the current side's, as today) | yes | false | sticky (entry OR post) | n/a |
| `owns_handle` | true, then false | AND | Socket/File only | proved by the site | AND | n/a |
| `maybe_unassigned` | false, then true | OR; one-sided gives true | no | false | restore the entry | n/a |
| `declared_unset` | false, then true | OR | no | as above | restore the entry | n/a |
| `has_conc` / `conc` | C, then none | equal, else none | no (#792: unusable in a loop) | keep (#792: every write is in the `conc_dead` belt) | n/a (a write in the body already drops it) | n/a |
| `defer_pin` | none, then a line | current (#792: the merged value is never read) | no | unchanged | n/a | clear the pins with depth >= the scope |
| `annotated` | false, then true | **OR** (DEC-743-3) | yes (#803) | the site's | n/a | n/a |
| `mutable` | true, then false | **AND** (DEC-743-3) | no | birth only | n/a | n/a |

Every lattice has height at most 2, except `ty`, which has height 3 (refined,
then base, then poisoned). So one name's flow record can WEAKEN at most about
12 times, and a loop head over N names weakens at most 12N times. This is the
termination argument of 2.4.

### 2.3 Edges, uniformly

- **Joins (E1-E3).** `flow_join` of the live exits. The divert rule
  (`stmt_diverts`) is unchanged: a diverting path contributes to its TARGET
  instead (E6 to the loop accumulator, E7 to the exit accumulator).
- **Exit accumulator (F2).** ONE accumulator per DEFER, empty at the
  defer's declaration. An exit taken BEFORE the defer is declared never runs
  it and must not count against it (reviewer probe `ea.velo`, a pin). Each
  exit joins the current state into the accumulator of every defer it runs:
  - a `return`: every armed defer and errdefer it leaves;
  - a `break` / `continue`: the armed defers of the blocks between it and
    its target loop;
  - a `fail` / `!` / fault: the same, plus the armed errdefers.

  An `errdefer` collects ONLY error exits (`fail`, `!`, a fault), never
  `return` / `break` / `continue` / the fall-through. At block end, a
  defer's accumulator meet the fall-through state (a plain defer only) is
  what `check_defer_reads_for_moved` reads for that defer.

  Explicit exits (`return` / `fail` / `!` / jumps) are known during the
  check. Runtime FAULT positions are not: `fault_plan.c` is built from the
  checked tree, after the check. S4 must therefore pick one of two answers:
  - a checker-local conservative rule: every statement whose subtree may
    fault joins its PRE-state;
  - or reading fault positions from the `plan_walk.h` walk once that walk
    can run mid-check.

  Probe both before choosing, and do not restate a third copy of "what can
  fault". A move followed by a fault before the block ends is the same F2
  shape as p18 with the `return` replaced by a fault.
- **As built (S4, gitea #758).** `tc_defer_acc_t` / `tc_defer_scope_t`
  (typecheck_seam_expr.h): each `check_block` frame owns, on its C stack,
  the accumulators of the defers armed in it (`flow_defer_arm`, after the
  defer body is checked). `flow_exit(kind, target)` folds the current table
  into every armed defer the exit runs, through the same fold as the loop
  jump accumulators (`flow_acc_fold`, `sym_merge` aligned on the table size
  at arming): RETURN (also a generator's bare `return`) runs the plain
  defers; ERROR (`fail`, after its value; a propagating `!`, after its
  operand) runs defers and errdefers; JUMP runs the plain defers armed
  inside the target loop (`arm_loops > target`). At block end
  `flow_defer_check` folds the fall-through and runs
  `check_defer_reads_for_moved` under the result. Deviations from the text
  above:
  - **A return runs no errdefer.** The first bullet list says a `return`
    runs "every armed defer and errdefer"; the language says a bare `return`
    is the ok exit even when it carries a union (README, "Handing a
    callee's union on"), so only `!` reaches an errdefer.
  - **The fall-through joins an errdefer's accumulator too.** No
    fall-through runs an errdefer, but the pre-S4 re-check read it for
    errdefers as well, and it stood in for the CANCELLATION edge (a cancel
    runs every armed defer and errdefer at a park, README "A cancelled task
    runs its cleanup") until #799 modelled it (below). So no verdict is
    relaxed.
  - **Faults: neither answer was needed** while a built-in fault ran no
    defer. Since gitea #99 S1 a fault runs the armed defers and errdefers
    (README "A faulting task runs its cleanup"), so a fault position IS an
    exit; DEC-99-3 (#99 S2) adds the fault plan's positions to the
    accumulator's exits: every statement records a pending FAULT exit
    (`flow_fault_at`), resolved against the fault plan's chain head by
    `tc_check_cancel_moves`, as the cancel edge is against its parks.
    A record counts only where the statement MAY fault (#861: the shared
    rule `velo_lang_fault_stmt_may_fault`, fault_plan.h, plus
    `velo_lang_exit_plan_runs_code` for an exit whose edge runs a defer
    body or a generator's close), so a window of `break` / `pass` /
    scalar bindings / name-or-comparison heads / a handle-name revive
    refuses nothing; a call, an allocation (`g = stdin()`) or a faulting
    operator does (defer-on-cancel-design.md §10, "S2 as built").
  - **A generator's `yield` is not an exit here.** An abandoned instance
    runs the defers armed at its `yield`, but a generator body cannot
    suspend, so no `spawn` in it moves a handle: the edge carries nothing
    the re-check reads.
  - ~~**Not modelled: the cancel edge at a park.**~~ Modelled by gitea
    #799 (next bullet).
- **As built (the cancel edge, gitea #799).** A task cancelled at a park
  after a move and before a revive (`with Domain() as d: spawn r(g) inside
  d` then `g = stdin()` after the block, cancelled at the Domain's join) ran
  the defer on the moved handle. Every park position is now an exit of kind
  `TC_EXIT_CANCEL`, which runs every armed defer AND errdefer (README, "A
  cancelled task runs its cleanup": "`errdefer` runs on cancellation too";
  a cancel is not a fault, DEC-FP-9). Unlike the other kinds it cannot fold
  into the accumulator during the check: whether a CALL parks is
  `waits.h`'s transitive answer over callee bodies checked LATER (the
  reason the defer-cannot-wait rule runs after the check), and which armed
  defers a park's chain still owes (a Domain join's chain omits the block's
  already-run defers; a defer armed after the park is not on it) is the
  cancel plan's. So `flow_exit(TC_EXIT_CANCEL)` (spelled `flow_park`, and
  `flow_park_snap` for a loop head the fixpoint holds as a snapshot) records,
  for each armed defer whose body reads a name moved in the current state
  (looked up among the names visible at its arming), a PENDING exit
  `(body, position, defer, read)`; `tc_check_cancel_moves`, after the
  recording check, builds each such body's cancel plan
  (`velo_lang_cancel_plan_create`, the ONE list both backends park by) and
  refuses the first pending exit whose position is a park on either backend
  whose chain (`velo_lang_cancel_plan_run_head` and `prev`) runs that defer.
  The message names the park kind and line. Positions recorded: every CALL
  (`check_call`), `await`, `sleep`, `select` (its entry), a Domain's
  fall-through join, a loop's head (every pass's head state) and pass end
  (every back edge), and every escape (`flow_exit`'s other kinds: the
  Domain joins it makes on its way out). A `_Static_assert` on
  `VELO_LANG_CANCEL_PARK_KIND_COUNT` stops a new park kind from landing
  without a site and a pin row. Nothing is recorded inside a defer body (its
  file I/O park runs at an exit the accumulator already holds), a lambda (its
  own frame, nothing armed) or a generator (it never parks). Deviations and
  consequences:
  - **File I/O counts.** It is a park on the VM only (IO_WAIT); one checker
    for both backends, so a VM park refuses for both (pin
    `defer_move_cancel_file_io_rejected`).
  - **Every spawn is followed by a join**, so a defer (or errdefer) armed
    BEFORE a `with Domain()` whose child takes the handle it reads is now
    refused unless the name is rebound INSIDE the block before any park.
    Three S4 rows held exactly that shape: `defer_move_revived_before_exit_ok`
    is now `defer_move_cancel_scope_join_rejected` (its fixed twin,
    `defer_move_revived_in_domain_ok`, rebinds inside the block);
    `errdefer_move_return_edge_ok` keeps its S4 meaning with the errdefer
    armed inside the Domain (the return's escape-join chain never runs it),
    its old shape now `errdefer_move_cancel_scope_join_rejected`; and
    `defer_tryprop_before_move_ok` rebinds inside the block.
  - **The name walk is S4's.** `flow_moved_read` is as syntactic as
    `check_defer_reads_for_moved`: a lambda parameter, or a rebinding inside
    the defer body, that shadows the moved name is refused -- the same false
    refusal S4's exit check already makes; no new one (follow-up to file).
  - **The plan, not the walker, decides.** The recorded positions are a
    superset; a position the plan lists no park at (a call that cannot wait,
    a `for` over a list) refuses nothing (pin
    `defer_move_cancel_plain_call_ok`).
- **Defer body (E8).** `flow_defer_exit` per field, which is exactly today's
  hand loop, made total. Pins and the pop of body-first names stay as they
  are.
- **Match guards (F6).** A guard is evaluated before its arm is chosen. So
  arm i's entry is the match entry joined with the post-guard state of every
  earlier arm, and the no-match path gets the same join. The arm bodies keep
  today's fold.
- **Rebinding.** `flow_rebind` is the one place a write resets facts. Today
  there are four copies (`sym_define_impl` and three arms of
  `check_assign_target`), and the annotated arm deliberately does not clear
  `poisoned`. The rebind rule records that difference as a row argument,
  not as a fourth copy.

### 2.4 Loops: a fixpoint, with a cap

`head(0)` = the entry state. Pass k checks `head(k)`, then the condition
(WHILE), then the body. Then back(k) = the fall-through end meet the continue
fold. Then `head(k+1) = head(k) meet back(k)`. Stop when the meet weakens
nothing (`flow_join` returns false); that pass's exit is the loop's exit.

The post-loop state is the state AFTER THE CONDITION at the fixed head (a
loop only leaves through a false condition), joined with the break fold. For
a FOR, which has no condition, it is the fixed head joined with the break
fold. Today's "exit meet entry" equals this only while the condition is
checked before the entry snapshot. Once S3 moves the condition into the head,
"meet the pre-condition entry" would drop the condition's effects. The
reviewer's `w2.velo` is the counterexample: the condition moves g, the body
revives it, and `close(g)` follows the loop. It is rejected today and must
stay rejected.

- **Termination.** The sequence `head(k)` descends (each step is a meet with
  the previous head). The lattice has finite height (2.2), so the loop stops
  within 12N+1 passes. In practice a k-hop chain needs k+1 passes. The
  prototype measured F1's 2-hop and 3-hop repros at 3 and 4 passes.
- **Cap and widening.** Nested loops multiply passes. So after `CAP` = 8
  passes (DEC-743-1), the walker WIDENS every flow field of every name the
  loop WRITES or MOVES to its bottom (poison / base / moved / not-owned /
  unassigned). That covers every name assigned, rebound, aliased, or passed
  as a spawn argument in the body or the condition.

  Only those names can weaken on a back edge: a name the loop never writes
  keeps its head state. Widening only "the fields that changed in the last
  pass" would be wrong. In a 10-hop chain at cap 8, hop 9 has not dropped
  yet. After widening, one more pass is final.

  A widened name gets a note naming the loop, so a false rejection there is
  diagnosable. The note must bypass `suppress_notes`, which is on for every
  pass after the first. The cap bounds TIME; finite height (2.2) is what
  guarantees termination.
- **Why not "a proven bound of 2"?** F1 is the counterexample: a top-level
  refinement drop flows through a plain read (`p = q`), so the head can
  weaken on every pass of a chain. Every other weakening found in the census
  stops a chain:
  - `poisoned`, `moved` and `maybe_unassigned` stop it because READING the
    weakened name is an error.
  - `owns_handle` and `has_conc` stop it because the rebinding (`a = b`)
    resets them itself.

  The bound of 2 is therefore an accident of today's fact set. The next
  fact that flows through a read (a refinement-like property, an effect)
  breaks it silently. The fixpoint does not depend on that accident.
- **Heads that are not statements (F3, F4).** The `while` condition is part
  of pass k: the entry snapshot is taken BEFORE it, and the post-loop state
  is as stated above. A comprehension's filter
  plus element (plus a dict value) is a body whose head binds the fresh
  binder. Both use the same driver.
- **Side effects of a re-check.** A pass is already re-run once today. The
  splices are guarded against a second run: the invariant splice checks
  `stmt_is_invariant_check`, the parallel-for desugar consumes its marker,
  and a macro splice is in place. `mark_widen` is sticky. Notes are
  suppressed after pass 1 (`suppress_notes`). The fixpoint keeps exactly
  these rules for passes 3 and later. The corrected prototype run (2.6)
  shows no verdict change from them.

**As built (S2).** The places where the code differs from the text above:
- **Widening rows.** Only the rows whose `weakens` column is not `no`
  are widened, since they are the only ones that ask for a pass. They are
  widened in two ways:
  - The facts a plain read carries along a chain are widened to what their
    join would reach: the top refinement is dropped and the base type kept
    (F1's `p = q`). So are the facts whose drop only costs precision,
    `owns_handle` and `has_conc`.
  - `poisoned` and `moved` are left alone (`stop`). Each has height 1 per
    name, and reading a weakened name is an error, so neither forms a chain.

  A first cut widened every row to its absolute bottom. Review showed that
  it refused valid programs with a false message: an annotated counter "has
  no single type". `refine_loop_widened_unrefined_use_ok` pins the accepted
  case. After a widening, the passes that remain are bounded by the lattice
  height (2.2) and capped by the budget. A `_Static_assert` makes every
  weakening row name a widening rule (possibly `stop`). The note at the
  loop (`tc_note_once`, raised even inside a re-check pass and only once per
  position) names the widened names. It is capped to fit the 160-byte
  diagnostic and counts the rest.
- **The write set.** `velo_ast_subtree_writes_name` over the loop node (its
  condition, the FOR variables and the body), plus every Socket/File that
  a `spawn` in the loop names. If the set misses a write form, the result is
  still sound: the driver stops only when nothing weakens, so a missed name
  costs passes, never a wrong verdict.
- **The budget is per loop NEST, not per task.** It counts re-check passes
  (pass 2 and later) and resets after each outermost loop, and around every
  task and method body. A per-task count would refuse a long task with many
  sequential two-pass loops. The point of the budget is to stop nesting
  from multiplying passes, and a per-nest count does exactly that. Past
  the budget the program is REFUSED with a clean error (as DEC-743-1 was
  ruled for S2), rather than every open loop being widened. In the quiet
  pre-pass the error is a no-op, so the driver breaks out of the loop
  either way. This is a NEW refusal for a shape the old single re-check
  accepted: seven nested loops that each diverge once take 2^7 passes. The
  census found no such program, and DEC-743-1 rules a refusal.
- **The post-loop state.** It is the last pass's back edge, met by the
  caller with the entry and the breaks (the prototype's rule). The passes
  run under a descending head, so every earlier back edge is above the
  last one. A version that also met the head was tried. It changed nothing
  (plant `nohead`: no pin, no census row), so it was dropped. That rule is
  S3's, once the condition moves into the head.

**Measured (S2, 6656 programs, paired sweeps on the same corpus).**
- Verdicts are identical to the base. The only new rows are the slice's
  own pins.
- Loop checks: 42,027 take one pass, 46 take two, none takes three or more.
- Check phases: 5.67 s before and 5.68 s after (bodies 3.29 s both).
- The pins add loops of 3, 4, 5 and 6 passes, plus the widened loops.

### 2.5 How the existing fixes map

| Fix | Today | In the target |
|---|---|---|
| #272 definite assignment | `maybe_unassigned` in `sym_merge` + `stmt_diverts` | row `maybe_unassigned`; joins unchanged |
| #110 / #473 move, ownership | `moved` OR, `owns_handle` AND | rows; F2 moves the defer check onto the exit accumulator |
| #690 defer reads pinned | `defer_line` set in DEFER, cleared at block end and on jumps | row `defer_pin`, `scope_exit` rule |
| #695 defer body retype | `fail_defer_retype`'s in-defer arm | `defer_exit` rule of `ty` / `refine` (refuse) |
| #696 lambda param | `sym_define_shadow` | unchanged: a binding (scope) concern, not flow |
| #697 defer-body locals | pop at stmt.c:2369 | unchanged: a binding concern |
| #700 / #724 defer-body flags | hand loop stmt.c:2326 | `flow_defer_exit` (one rule per row) |
| #725 jump edges | `tc_loop_edges` | `flow_loop`'s accumulators (the same struct, moved) |
| #733 / #735 refinements at a merge | two hand clauses in `sym_merge` | the combined `ty` row's join |
| #734 refinement under a pin | `inst_type_same_refined` in `fail_defer_retype` | the `ty` row's defer rule |
| #707 held concrete type | `has_conc` agree-or-drop + `conc_dead` | row + the belt (kept) |

### 2.6 Cost (measured)

**Corpus.** The corpus has 6458 files:
- all 6000 `@case` blocks of `tests/lang_cases/*.velo` and
  `tests/lang_cases/codegen/*.velo`, split one file per case;
- every other `.velo` under `examples/`, `apps-velo/`, `modules/` and
  `tests/`.

Each file was run through `velo --why-pinned` (front end only; it runs the
recording check twice) with `VELO_CHECK_STATS=1` (#525), caged at 2 GiB,
4-wide. Scripts: `743-corpus/one2.sh`; rows: `743-corpus/s_*.tsv`.

**Baseline (`ad794836`).**
- 4734 accepted, 1724 rejected.
- Check phases (everything but lex / parse / load) total **12.38 s**, of
  which `bodies` is **6.60 s**. That is about 1 ms per recording check.
- The whole sweep was 2 min 54 s wall: process start, the stdlib load and
  the cage dominate.

**Prototype.** A scratch copy (`velo_743proto_*`, not in the tree) replaced
the WHILE/FOR single re-check with the 2.4 loop. `VELO743_MAXPASS` sets the
cap, and every loop check reports its pass count.

| Run | Verdicts vs baseline | Loop checks | Diverged (pass 2 ran) | Needed pass 3+ | Max passes | check / bodies s |
|---|---|---|---|---|---|---|
| baseline | -- | (not instrumented) | -- | -- | 2 | 12.38 / 6.60 |
| prototype, cap 2 (= today) | identical | 41,554 | 40 (in 32 files) | 0 | 2 | 8.41 / 4.82 |
| prototype, cap 16 | **identical** | 41,554 | 40 | **0** | 2 | 8.46 / 4.66 |

These are the CORRECTED prototype's numbers. The first prototype left a
stray `sym_restore(exit1)` after its loop, which built the post-loop state
from pass 1. The design round's reviewer caught it with
`F1_pin_post_loop_state.velo`, which HEAD rejects and the buggy prototype
accepted. The sweeps were re-run after the fix, and the counts did not
change. The fixed prototype rejects that pin at both caps. Patch:
`743-findings/prototype-fixpoint.patch`.

The three runs went sequentially under a load average of 20-58 from other
lanes. The wall-clock columns are noise (the baseline was the slowest run).
The deterministic numbers are the ones that matter:
- 0.1% of loops diverge at all, and they are exactly the #725 / #733 / #735
  pins plus a handful of codegen cases.
- No loop in the corpus needs a third pass.
- So the fixpoint's cost on today's code is one extra snapshot, plus one
  merge per diverged loop.

F1's repros take 3 passes (2-hop) and 4 passes (3-hop) under the prototype,
and both are then rejected with the straight-line verdict ("argument 'p' of
'want' expects Pos, got int").

**Worst case.** A loop nest of depth d with the cap hit at every level costs
`CAP^d` body checks. A per-TASK pass budget (64) bounds that at about 64
times the body cost, independent of depth. When the budget runs out, every
open loop widens its written/moved names at once (the same rule as the cap).
The S2 lane pins the nested case under the cage.

## 3. Risks and the proof plan

1. **Verdicts identical except for the designed fixes.** S0 ships the
   corpus verdict census as a tool (`tools/checker_verdict_census.sh`: every
   `@case` split out, plus every examples / apps-velo / modules / tests
   program, run through `velo --why-pinned` CAGED at 2 GiB, writing one
   `path rc first-error` row each). Each slice diffs the census before and
   after. An unexpected row change is a blocker. The expected changes are
   exactly that slice's repros, listed in its commit. S1 (the refactor) must
   be byte-identical in the census.
2. **A fixpoint that does not stop**, or one that is slow on nested loops.
   The cap and widening (2.4); the census rows record pass counts; a plant
   that removes the widening must make a nested-loop pin time out under the
   cage.
3. **Re-check side effects** (splices, sticky stamps, notes) on passes 3 and
   later. These are covered by the existing double-run guards; the census
   shows none (2.6). Pin it with one `assert_codegen` case whose loop needs 3
   passes and contains an invariant splice plus a macro statement.
4. **The exit accumulator over-approximates.** A fault position joins its
   PRE-state, so a defer can be refused for a move after a statement that can
   fault. That includes a revive whose right-hand side can fault
   (`g = open(...)` after the move). It is the conservative direction, and
   the census measures it (S4).
5. **No flag day.** S1 moves the fields behind the X-macro and routes
   `sym_merge` / the defer loop / the jump clears through it with IDENTICAL
   rules (`annotated`/`mutable` kept "current wins" until S5, now OR / AND). Every later
   slice changes exactly one row or one edge.
6. **Plants, one per row** (each must fail a named pin):
   - `ty`: join returns "equal" always, failing `if_join_poison_*`.
   - `refine` top: drop the base rule, failing #733's
     `refine_loop_*_rebind_rejected`.
   - `refine` nested: failing #735's `refine_nested_*`.
   - `moved`: AND instead of OR, failing `loop_continue_moved_handle_*`.
   - `owns_handle`: OR, failing the #473 rows.
   - `maybe_unassigned`: one-sided false, failing #272's rows.
   - `has_conc`: keep on disagreement, failing #707's rows. The belt must be
     planted too: remove `tc_conc_usable`'s list check.
   - `defer_pin`: no `scope_exit` clear, failing #690's `..._after_block_ok`.
   - The fixpoint: a cap of 2, failing F1's pins. Also keep the post-loop
     pin `F1_pin_post_loop_state.velo` (`want(p)` after the loop): it is
     rejected today, and a prototype bug that threw away the last pass's
     exit was caught only by it. No corpus case pinned the post-loop state
     after a 2-pass loop.
   - The exit accumulator: dropped, failing F2's pins. Plant "start the
     accumulator at the block, not at the defer", failing the `ea` pin.
   - The heads: the condition after the snapshot, failing F4; the
     comprehension single pass, failing F3; post-loop meet the pre-condition
     entry, failing `w2`; guards restored from the entry, failing F6.
   - `annotated`/`mutable`: current-wins, failing F5's pins.
7. **Evidence outlives the scratch volume.** The prototype copy is
   garbage-collected and `/var/tmp` notes age out. So the prototype is saved
   as `743-findings/prototype-fixpoint.patch`, and the repros plus the patch
   go onto the gitea issues when they are filed. Fix slices cite issue
   numbers, not scratch paths.
8. **Two backends.** Every change is in the shared checker, and both
   backends read its verdict. Each fix slice adds the repro as a typecheck
   row, plus an `assert_codegen` row where the shape lowers.

## 4. Slices and decisions

### 4.1 Slice plan (one lane each)

| Slice | What | Fixes | Model | Depends |
|---|---|---|---|---|
| S0 | **LANDED** (usage: docs/dev/test-gates.md `checker_verdict_census_tooling`; baseline 6458 programs, 4734 accepted / 1724 rejected). `tools/checker_verdict_census.sh` + selftest (caged, bounded reads per the harness checklist); baseline is NOT in the tree: regenerate it by building the pre-slice commit (a split `@case` that needs a sibling module, e.g. `extern_plan_dotted`, is a loader verdict, not checker coverage) | -- | Sonnet | -- |
| S1 | **LANDED.** `sym_flow_t` + `typecheck_flow.{h,c}` + the X-macro (columns join / weakens / one_sided / rebind / defer_exit / scope_exit) + a per-row `_Static_assert`; `sym_merge`, the defer loop, the pin clears, `flow_rebind` and the jump accumulators through it; rules IDENTICAL. Proof: census diff EMPTY (6531 programs); the round's F1/S3/S4 pins keep their verdicts; checker time within noise (paired sweep). Plants (one token each): the `_Static_assert` fires for a weakening row given a `current` join; 21 single-token plants go red in `test_lang_typecheck` (new pins for owns_handle `defer_exit`, poisoned/moved `one_sided`). NO teeth anywhere, census included: the joins of `defer_line` (an arm's pin is cleared at the arm's own block end before the join), `declared_unset` and its `defer_exit` (wording only), `has_conc` join/weakens/rebind (the `conc_dead` belt, G7), and `annotated`'s rebind | none (refactor) | **Opus** | S0 |
| S2 | **LANDED.** `flow_loop_fixpoint` + cap 8 + widening + a per-nest budget of 64, WHILE and FOR on one driver; as-built notes in 2.4. Proof: census diff over the base corpus EMPTY (6656 programs, no loop needs a third pass); the round's F1/F1b repros are now rejected, and every other round repro keeps its verdict; checker time unchanged. Pins: `test_tc_loop_fixpoint_reaches_the_head` (two- and three-hop chains in while and for, a `continue outer` chain, the post-loop state, a settled chain accepted, the widening note, the budget refusal), and `loop_fixpoint_three_passes_splice_once` (risk 3, an assert_codegen case). Plants that go red: a cap of 2, a cap of 13, a budget of 1000, no widening, the exit taken from pass 1 | F1 | **Opus** | S1 |
| S3 | **LANDED.** loop heads: `while` condition inside the head (post-loop rule of 2.4, pins w1/w2); comprehension as a body; guard-state join for match arms; select timeout before the entry snapshot; the `spawn_move_ctx` hotfix retired. As built: Current state. Proof: census diff = the slice's 10 rows only. Plants (each red): no `while_check_head` in the re-check, no `post_cond` meet, no comprehension fixpoint, arms from `entry` not `gate`, the timeout checked in its arm, the no-match folds from `entry`. `fix_depth` is unpinned (the cap still stops the checker). A select's moving timeout is reported before earlier-line arm uses (it runs first) | F3, F4, F6 | Sonnet | S2 |
| S4 | **LANDED.** exit accumulator per defer (`flow_defer_arm` / `flow_exit` / `flow_defer_check`, one fold `flow_acc_fold` shared with the loop jumps); faults need no answer (a fault runs no defer); as-built deviations in 2.3. Proof: census diff over 6685 programs = exactly the 9 new F2 rows (accepted -> refused), no other row; checker time 5.91 s -> 5.95 s (check phases, paired sweep of 6465 programs). Pins: `test_tc_defer_exit_accumulator` (10 refused: return, break, errdefer+fail, F2d revive-after-return, fall-through control, labelled break, continue, `!` for defer and errdefer, nested-block return; 6 accepted: `ea` exit-before-arming, errdefer+return, errdefer+break, move-revive-exit, `!` before the move, break inside the block). Teeth: teeth_run.sh reverting the four sources goes red; 8 one-token plants (each flow_exit site dropped, return runs errdefer, jump runs errdefer, jump `>=`) each go red | F2 | **Opus** | S1 |
| #799 | **LANDED.** the cancel edge (2.3, "As built (the cancel edge)"): `TC_EXIT_CANCEL` pending exits resolved against the cancel plan. Proof: verdict census over 6759 programs (base vs head binary, same corpus) = exactly the 13 new refused rows, no other row; on the pre-slice corpus the 3 reshaped S4 rows (2.3) are the only accepted programs of the shape. Pins: `test_tc_defer_cancel_edge` (14 refused, one per park kind of the plan plus a chan-for head on a later pass and errdefer at a sleep, at a scope join and at an escape join; 5 accepted: rebound inside the Domain, the defer's handle never moved, a call that cannot wait, the defer armed after the park, the child closing its own handle). Teeth: teeth_run.sh reverting the seven sources turns exactly `test_tc_defer_cancel_edge` red; 11 one-token plants (each flow_park site dropped, the head(k) loop-head park included (row `defer_move_cancel_chan_for_back_edge_rejected`), the escape-join park dropped, a cancel running no errdefer, the plan's chain test skipped) each go red | #799 | **Opus** | S4 |
| S5 | **LANDED.** `annotated` OR / `mutable` AND rows (two tokens in `TC_FLOW_FACTS`). Proof: verdict census diff over 6462 programs = exactly the 2 F5 repros (accepted -> rejected). Pins: `test_tc_join_merges_binding_flags` (10 rejected/accepted `typecheck.velo` cases: both arm orders, loop, match, controls). Teeth: each row planted back to `current` alone, and both together via teeth_run.sh, go red | F5 | Sonnet | S1, DEC-743-3 |

The fixes are independent of the refactor. If the user wants the holes
closed first (DEC-743-4), the minimal hotfixes are:
- F1: loop the existing re-check while `sym_merge` reports divergence, with
  a cap.
- F3: refuse a handle-moving spawn in a comprehension.
- F4: refuse a handle-moving spawn in a `while` condition. Moving the
  snapshot alone is NOT enough; see the post-loop rule in 2.4.
- F6: refuse a handle-moving spawn in a match guard.
- F2: re-run `check_defer_reads_for_moved` at each diverting exit, against
  that exit's state.
- F5: an OR/AND in `sym_merge`.

Each one is small, and the refactor then absorbs it.

### 4.2 Decisions for the user

- **DEC-743-1. Loop fixpoint shape.**
  - (a) Fixpoint, with cap 8 plus widening.
  - (b) A fixed k passes, with no widening. Unsound for a (k+1)-hop chain.
  - (c) A fixpoint with no cap.

  **Recommend (a)**, plus the per-task budget of 2.6. It is the only option
  that is both sound and bounded. The corpus never needs the cap (2.6).
- **DEC-743-2. F2 rule.**
  - (a) Exit accumulator: the defer is checked against the join of every
    exit edge.
  - (b) A MOVE PIN: a spawn may not move a name that an armed defer reads.
    This mirrors #690. It is simpler, but it refuses
    `defer: close(g); spawn r(g); g = stdin()`, which is correct today.

  **Recommend (a).** It is exact up to the may-fault rule (risk 4), and it
  is the same edge machinery the walker needs anyway. Choose (b) if S4's census shows (a) refusing working
  programs at fault positions.
- **DEC-743-3. F5 rules.**
  - (a) `annotated` = OR, `mutable` = AND: a name declared with a type on
    any path stays fixed, and a name mutable on only one path is immutable.
    This makes p19 and F5b rejected (a verdict change).
  - (b) Refuse a name declared differently on two paths.
  - (c) Keep "current wins". This is unsound for `mutable` (F5b mutates an
    immutable list).

  **Recommend (a).** It is conservative in both directions, and it is the
  reading the language reference already implies.
- **DEC-743-4. Order.**
  - (a) Refactor first: S0, S1, then the fixes.
  - (b) Hotfixes first, then the refactor.

  **Recommend a split.** F3, F4 and F6 are VM double frees. Close them NOW
  with three small refusals: a handle-moving spawn in a comprehension, a
  `while` condition, or a match guard. Then go refactor first (S0, S1) for
  F1, F2 and F5, whose fixes want the walker. S3 later replaces the
  refusals with the general rule, if the user wants the shapes admitted.
- **DEC-743-5. The census as a gate.** Should `checker_verdict_census.sh`
  become a ctest gate that compares against a checked-in expected file, or
  stay a slice tool?

  **Recommend:** a slice tool only, run by every checker slice and named in
  its commit. A checked-in expected file over 6458 rows would churn with
  every new `@case`.
