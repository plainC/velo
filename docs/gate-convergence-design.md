<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Gate convergence -- design round (gitea #546)

## Current state (2026-10-23, master `181198c6` + #729/#720; counts in §2 are at `f7efbbe0`): DEC-546-1..7 RULED (a) (all recommendations, user 2026-10-23); ALL SEVEN SLICES LANDED: G1-G3, G5-G7 (#711, #712, #710, #715) and G4 (#713, #714)

**What this is.** Which native-gate rules restate a CHECKER decision
(crossing, placement, the Domain allow-list, what a park may name), and how
the gate comes to read a shared predicate or checker fact instead. Builds on
`docs/gate-predicate-census.md` (`69517900`), re-counted at `f7efbbe0`.

**Counts then -> now (§2).** `CG_DECLINE(` sites 191 -> 248 (+75, -18);
gate `*_ok` predicates 54 -> 57. Corpus: 5,895 programs, 4,198 native, 163
declined, 641 records over 60 sites, **0 phantoms** (`codegen_gate_park.c:1509`'s died in S6).

**Class A: 31 -> 41 rows (§2.2), 0 corpus hits** except the 3 designed
generic-clone pins of `codegen_gate_stmt.c:741` (#604). The 10 extra rows:
3 generator belts #568 S3 named, the lazy-pull re-bind (`codegen_gate_stmt.c:1294`),
and the 6 plan-keyed "a jump leaves a defer body" rows. The census filed
those 6 as B (S6 KEPT), but the checker refuses that jump
(`typecheck_stmt.c:2644`). Verdicts: 0 delete (every unreachable row
guards a read in the gate itself), 10 keep only the native half, 30
assert-then-decline, 1 stays. One verdict CHANGES: the Domain
deadline row (`codegen_gate_spawn.c:2289`) was "delete"; it must instead
GAIN the `native_expr_ok` half it never had (F4).

**Class D: 19 rows (§2.3).** 15 read the shared cell (`crossing.c`), 4 are
native shape proofs. **G4 landed (#713, #714):** the checker owns every E5 /
E6 / E7 REFUSE cell at any depth (one reach walk over a new MEMBER column,
`tc_type_cross_refused`); the six bold rows' REFUSE half is a
`CG_CHECKER_BELT`, the VM's run-time refusals are belts; OTHER is split
(FUTURE / RANGE / NONE / TYPEVAR), so a range / None result SHARES (§7 G4).

**Placement and the Domain allow-list are converged (§1.2, §1.3):** one
checker-stamped predicate; native's Domain allow-list is capability only.

**Divergence hunt (§3): 65 boundary probes, 7 findings** (repros in
`/var/tmp/velo-scratch/546-probes/findings/`, for filing). **F3** is the
worst: a `select` case awaiting an inline `spawn` is accepted by the
checker, and the VM re-spawns the child on every wake and never finishes
(8,704 children in 10 s). **F4:** native admits a Domain deadline that calls a
parking task, and the C does not compile. **F5:** a faulting Domain deadline
or `select` timeout operand is blamed on a different line by each backend
(parity 5). **F2:** six crossing REFUSE shapes are accepted by the checker
and fault on every VM run (a File / future result, a File nested in a
result or a channel element, a Chan nested in a channel element). **F1:** for a `range` / `None` await result,
the cell says REFUSE but the VM shares it. **F6:** a placement pin reason
predates #567 S4. **F7:** an unannotated await bind declined although the
checker typed it (fixed by G6, #715). No probe found a gate that admits a program and then
mislowers it silently.

**Target (§4).** The gate never re-decides a checker rule. A checker decision
becomes either a checker DIAGNOSTIC or an assert-then-decline belt
(`CG_CHECKER_BELT`, the park-count pattern). The checker owns every crossing
REFUSE cell, at any depth. A park operand's shape is a checker rule wherever
the VM's re-poll makes it a semantic one.

**Slices (§7, each row says what landed):** G1 native-half sweep (F4); G2
the checker belt, 37 rows; G3 park-operand fault lines (F5); G4 the checker
owns the crossing REFUSE cells (F2, F1); G5 select-case operand rule (F3); G6
annotated-await widening (F7); G7 VM compiler belts (F6). **DECs (§8).**

---

## 1. Who decides what, per rule family

### 1.1 Crossing (what a value does at a task boundary)

| actor | where | what it decides |
|---|---|---|
| the table | `crossing.c:325` `velo_lang_crossing`, rows `crossing.c:57` (`velo_lang_cross_row_of`), cells `:117`-`:298` | mode + req per edge x row, E1..E8 |
| checker | `typecheck_expr.c:1268` (`mark_moved_spawn_args`, E1 MOVE req) | Socket/File spawn-argument move proof |
| checker | `typecheck_types.c:2794` (`chan_elem_boundary_ok`, E7) | top-level REFUSE rows + a FUNC reach walk at any depth; nested File/Socket/Chan/future deliberately NOT checked (its comment, `typecheck_types.c:2759`, which still says the C backend "boxes": G4 rewrites it). **Since G4:** the member walk (`tc_type_cross_refused`) refuses a nested File / Socket / Chan / future / function value |
| checker | `typecheck_expr.c:1194` (`spawn_result_ok`) | a spawned result reaching a Chan or TlsConn; does NOT read the table (E5's FILE / future REFUSE has no checker twin). **Since G4:** a future result here; the AWAIT and select CASE arms read E5 / E6 through `tc_type_cross_refused` |
| checker | `typecheck_expr.c:2705` (`lambda_capture_crosses_ok`) | a capture that is a handle or conduit (#567 S4, DEC-567-10) |
| VM | `vm_ops_async.inc:376` (spawn snapshot, E1), `vm_ops_chan.inc` (envelope, E7) | reads the table |
| VM | `vm.c:2382`, `:2396` (`lang_value_deepcopy`: File/Socket refused, `reject_conduit`) | RUN-TIME refusal of what the checker let through (F2) |
| native | `codegen_cross.c:1022` (`cg_crossing_edge`) | reads the cell FIRST (a REFUSE cell declines with the edge funnel text), then the mechanism + capability column |

Since S7 the semantic half lives in the table. What is left: the E5/E6
REFUSE cells for FILE and the OTHER row (future, range, None), and E7's
nested REFUSE, are not enforced by the checker. The VM refuses FILE / future /
a nested conduit when the program runs, and SHARES range / None. Native
declines all of them. §2.3 lists the rows; F1/F2 are the probes.

### 1.2 Placement (may this child run on another core)

One predicate, `placement.c:19` `velo_lang_spawn_placement`, reads the
markers that the checker's back pass stamps (`typecheck_place.c:905`
`tc_mark_spawn_placement`). Readers: VM `compiler.c:5533` (the SPAWN
operand bit), native `codegen_async_spawn.c:1065` (the spawn target),
`codegen_feature.c:2709` (the include latch). The native gate has NO
placement rule. Its one native-only check is an emitter `cg_fail` for a
placed spawn that borrows its caller's handles (`codegen_async_spawn.c:1067`),
a shape the predicate never admits. Probe pl01 (`VELO_CORES=4`, one
remote-safe and one pinned site) has parity 0, and `--why-pinned` agrees
with it. **Converged.** One finding, not a divergence: `place_type`
(`typecheck_place.c:462`) still pins a function-value argument "shared by
pointer". Since #567 S4 the E1 FUNC cell COPIES by capture layout. The pin
is conservative, so it is safe, but it is a second per-type walk beside
the table (F6, DEC-546-6).

### 1.3 The Domain allow-list

| actor | where | what it decides |
|---|---|---|
| checker | `typecheck_stmt.c:3096` (deadline is a duration), `:3135` (depth cap), `typecheck_expr.c:2378` / `:2385` (spawn only inside, innermost name), `typecheck_stmt.c:2603` (cancel name) | every SEMANTIC rule of a Domain body |
| VM | `compiler.c:5729` `compile_domain_body` | compiles ANY statement; no allow-list. It restates the checker's Domain rules as loud `co_fail`s: spawn outside a Domain / unknown name (`compiler.c:5421`, `:5429`), cancel name (`:7718`, `:7726`), depth cap (`:7824`; `VELO_LANG_MAX_DOMAIN_DEPTH` = the checker's `VELO_LANG_MAX_INDENT`, so dead). These are VM-side class-A rows, now `CO_CHECKER_BELT`s (G7: `compiler.c:5443`, `:5454`, `:7741`, `:7752`, `:7850`) |
| native gate | `native_domain_ok` `codegen_gate_spawn.c:2264`, `domain_branch_ok` `:1693`, `domain_branch_plain_stmt_ok` `:1656`, `domain_await_ok` `:941`, `native_select_ok` `:819` | what the Domain WALKER can lower: capability (C), plan-keyed joins (B kept), the rebound-future lifetime rule (`:2300`, C), the depth cap 8 (`codegen_internal.h:158`, C) |
| native emitter | `emit_async_branch` `codegen_async_branch.c:490`, `codegen_async_domain.c` | the walker the gate mirrors |

The native Domain allow-list restates no checker rule except two class-A
rows (`:1302` the `if` condition is a bool, `:2289` the deadline is an
int). The 17 Domain-body probes (d01-d17) lower, decline for a capability
reason, or hit a kept B row. None diverges. `:2289` is also F4: it
checks the deadline's ctype but never `native_expr_ok`.

### 1.4 What a park may name

| park operand | checker | VM | native gate |
|---|---|---|---|
| `await <e>` | any future with a known element (`typecheck_expr.c:2621`) | evaluates once | a bare name or an inline spawn (`codegen_gate_spawn.c:965`, C) |
| `select` `case v = await <e>` | any future (`typecheck_stmt.c:3180`), **no name rule** | **re-evaluates `<e>` on every poll pass** (`compiler.c:7929`, inside the loop opened at `:7910`) | a bare name (`codegen_gate_spawn.c:837`) |
| `select` `readable(<h>)` | a NAME (`typecheck_stmt.c:3214`, DEC-461-3: "a name is what both backends can re-read with no re-evaluation") | re-loads the name | asserts the name (`:893`, A) |
| `select` `timeout <e>` | a duration (`typecheck_stmt.c:3226`) | evaluated once, before the loop (`compiler.c:7899`) | `native_expr_ok` (`:876`) |
| `with Domain(<e>)` | a duration (`typecheck_stmt.c:3096`) | evaluated once | ctype only, **no `native_expr_ok`** (`:2289`, F4) |
| `recv(<ch>)` | a channel | any expression | a name or field lowers (n03); an index / call declines (n04, n07; C) |

Only the select case is a SEMANTIC naming rule held by the gate alone. The
VM re-polls the case operand, so an operand with a side effect (an inline
spawn) means something different on each backend. The checker made the
same call for `readable` arms; it has not made it for case arms (F3,
DEC-546-1).

---

## 2. Census at `f7efbbe0`

Method: the census's own (`CG_DECLINE(` call sites outside comments, the
line of the token; a row is matched to `69517900` by enclosing function +
message text). Corpus: `tools/decline_census.py extract-cases` over
`tests/lang_cases` plus `examples/`, `apps-velo/`, `modules/*/` (5,895
programs), each `--quiet --emit-c --decline-report` in a 2 GiB cgroup cage,
4 wide.

### 2.1 Counts

| | `69517900` | `f7efbbe0` |
|---|---|---|
| `CG_DECLINE(` sites | 191 | 248 |
| per file | spawn 51, stmt 30, park 29, gate 28, classify 26, native 16, codegen 9, escape 1, async_domain 1 | stmt 53, spawn 51, gate 50, classify 26, park 24, native 21, render 13, codegen 8, escape 1, async_domain 1 |
| gate `*_ok` predicates | 54 | 57 |
| corpus programs / native / declined | 5,540 / 3,834 / 155 | 5,895 / 4,198 / 163 |
| decline records / distinct sites | 571 / 50 | 641 / 60 |
| phantom records (from native programs) | 6 | 0 |

Gone or re-texted (18, a multiset diff on function + message): S6's
coop / park-loop rows (8) and generator named / match-buried rows (5), the
two Domain rows S6 re-texted (`69517900`'s `codegen_gate_spawn.c:1679`,
`:2272`), #605's
`spawn main` and the classify fence's old "main or an @extern coroutine"
text, and the uniform-out `@extern` row that left `codegen.c`. New (75):
function and task values #567 S2-S4 (25, all C except the E belt
`codegen_gate.c:1611`), generator gates #568 S3 + S6 (23, including the
three generator defer rows), the print walker #547 S3 (`codegen_render.c`,
13, C), S6's other plan-keyed rows (6: the park defer rows
`codegen_gate_park.c:1073`, `:1351`, `:1448` and the Domain joins
`codegen_gate_spawn.c:1675`, `:1684`, `:2304`), `set(xs)` #446 (3), two
moved or re-texted rows (`codegen_classify.c:1617`, `codegen_gate.c:2359`),
and three singles: `codegen_gate.c:1180` (a recv mid-expression),
`codegen_gate_stmt.c:171` (a declaration without a value) and
`codegen_native.c:489` (a lazy-pull consumer that parks).

### 2.2 Class A -- every row, with its checker twin

"native half": keep the `native_expr_ok` half (C); the restated TYPE
test becomes a `CG_CHECKER_BELT` (it is the gate/emitter agreement belt
too). "belt": unreachable unless a compile runs without the checker, and
the row guards a read in the gate itself (an unbound bind result, an
`items[i]` past the arity, `ft->elem`), so it becomes `CG_CHECKER_BELT`
(assert, then decline in Release; DEC-546-5), never a bare deletion. The
census's 11 "delete" rows (rows 1-11 below) are belts for that reason:
each one guards the statement after it (row 11's own comment records that
tidy rejected removing it).

| # | gate site | rule | checker twin | verdict |
|---|---|---|---|---|
| 1 | `codegen_classify.c:1696` | sync-call-to-async call does not bind | `typecheck_sig.c:2380` | belt (guards the gate's own next read) |
| 2 | `codegen_gate_spawn.c:632` | spawn call does not bind | `typecheck_sig.c:2380`, `typecheck_expr.c:1246` (probe a01: a keyword spawn lowers) | belt (guards the gate's own next read) |
| 3 | `codegen_gate_stmt.c:1294` | lazy-pull arguments do not bind (new, #568 S3) | `typecheck_sig.c:2380` (probe a02 lowers) | belt (guards the gate's own next read) |
| 4 | `codegen_gate_spawn.c:645` | Out[T] on a spawn target | `typecheck_annot.c:1231` | belt (guards the gate's own next read) |
| 5 | `codegen_gate.c:1752` | matmul operand not a tensor | `typecheck_call.c:522` | belt (guards the gate's own next read) |
| 6 | `codegen_gate.c:1780` | axis reduction without `axis=` | `typecheck_call.c:438` | belt (guards the gate's own next read) |
| 7-9 | `codegen_gate_park.c:399`, `:402`, `:407` | `tls` arity / operand / hostname | stdlib signatures bound at `typecheck_sig.c:2380` | row 7 belt. **Rows 8-9 are NOT checker-unreachable (G2 probe):** a keyword operand (`connect_tls(ctx, s, hostname="h")`, `read_tls(c, max=n)`) binds in the checker, but the slot holds the KWARG node, so the row declines. They stay ordinary declines (C) |
| 10 | `codegen_gate_spawn.c:854` | select case does not await a future | `typecheck_stmt.c:3180` | belt (guards the gate's own next read) |
| 11 | `codegen_gate_stmt.c:856` | `set_priority` arity | `typecheck_call.c:2359` | **NOT checker-unreachable (G2 review):** a struct constructor named or aliased `set_priority` (`from m import Pair as set_priority`) passes `call_is_set_priority`, and the checker resolves the constructor before its arity rule. It stays an ordinary decline |
| 12 | `codegen_gate.c:1692` | Array run-time extent not an int | `typecheck_call.c:634` | native half |
| 13 | `codegen_gate.c:1787` | `axis=` not an int | `typecheck_call.c:476` | native half |
| 14 | `codegen_gate.c:1845` | reshape extent not an int | `typecheck_call.c:158` | native half |
| 15-16 | `codegen_gate.c:1855`, `:1866` | tensor slice bound / step | `typecheck_call.c:224`/`:251`, `typecheck_expr.c:2275`/`:2297` | native half |
| 17 | `codegen_gate_park.c:413` | timed `tls` timeout shape | `typecheck_call.c:2090` (`check_tls_timed_call` `:2048`) | native half |
| 18 | `codegen_gate_spawn.c:876` | select timeout not an int | `typecheck_stmt.c:3226` | native half |
| 19 | `codegen_gate_spawn.c:1302` | Domain-body `if` not bool | `typecheck_expr.c:311` `require_bool_cond` | native half |
| 20 | `codegen_gate_stmt.c:754` | match guard not bool | `typecheck_expr.c:311` | native half |
| 21 | `codegen_gate_spawn.c:2289` | Domain deadline not an int | `typecheck_stmt.c:3096` | **native half, ADDED: the row has no `native_expr_ok` today (F4).** Was "delete" in the census |
| 22 | `codegen_gate.c:1293` | tensor operator's other operand | `typecheck_expr.c:623` `check_tensor_scalar` | belt |
| 23 | `codegen_gate.c:2434` | @extern param neither scalar nor struct | `typecheck_decl.c:1800` `extern_boundary_ok` | belt |
| 24 | `codegen_gate_spawn.c:893` | readable arm not a Socket/TlsConn name | `typecheck_stmt.c:3209`/`:3214` + the arm's `flag` | belt (it also guards the flag against the ctype) |
| 25 | `codegen_gate_stmt.c:933` | `raise` | `parser.c:4044`, `typecheck_stmt.c:3261` | belt |
| 26-29 | `codegen_gate_stmt.c:942`, `:949`, `:955`; `codegen_gate.c:944` | `@if` / `@for` / `@quote` reached a backend | the meta fold in the check, the macro expander | belt |
| 30 | `codegen_native.c:366` | a generator body that parks | `typecheck_decl.c:3262` `gen_body_reject_parks`, `typecheck_defer.c:823` | belt |
| 31 | `codegen_native.c:541` | a spawned child spawns at its own top level | `typecheck_expr.c:2378` | belt |
| 32 | `codegen_gate_stmt.c:1450` | a valued `return` in a generator | the parser | belt |
| 33-34 | `codegen_gate_stmt.c:1501`, `:1515` | `coop while` / `coop for` in a generator | `typecheck_decl.c:3262` | belt |
| 35-40 | `codegen_gate_park.c:1073`, `:1351`, `:1448`; `codegen_gate_stmt.c:1495`, `:1567`, `:1585` | the exit plan has a break/continue leaving a defer body | `typecheck_stmt.c:2644`, `:2693` labelled (probe b02: checker error; b01, a loop opened INSIDE the defer, lowers) | belt (was B "S6 KEPT"; the plan read stays the predicate) |
| 41 | `codegen_gate_stmt.c:741` | struct pattern names another struct | `typecheck_stmt.c:1633` (#604) outside a generic clone | stays (3 corpus hits, all designed generic-clone pins) |

0 delete, 10 native half, 30 belt, 1 stays = 41.

**A half-row, not counted:** `codegen_gate.c:1889`, "not position-equal
(a keyword argument, or a conversion ...)". The keyword half is dead,
because `typecheck_expr.c:2657` refuses a keyword argument outside a
task call (probe a03). The conversion half was a live capability limit
(a06: an int into a `(float) -> float` declined); since #1861 an int into
a float parameter and None into a sum / protocol one lower, and the decline
is left for the conversions the typed call does not make. G1 drops the
keyword words from the message.

### 2.3 Class D after #567 S4

All 19 rows still exist, at new lines. All of them now pass through
`cg_crossing_edge` (`codegen_cross.c:1022`), which reads the shared cell
before any native test, so none of them holds a semantic answer of its own.

| rows (today) | edge | status |
|---|---|---|
| `codegen_classify.c:1408`, `:1482`, `:1502`, `:1563`, `:1566`, `:1724`, `:1770` | E2/E3/E4 (no VM boundary) | cell + native req proof; native-only by construction (C in substance) |
| `codegen_classify.c:1805`, `:2197`; `codegen_gate_spawn.c:595`; `codegen_native.c:260` | E1/E3/E4 | native shape proofs (C) |
| `codegen_gate_spawn.c:671`, `:718` | E1 | cell; E1 has no REFUSE cell; the decline is the mechanism column (C) |
| **`codegen_gate_spawn.c:1025`, `:1047`, `:1102`** | **E5** | **the REFUSE half (FILE, future, range, None) has no checker twin**; CHAN is checker-owned by `spawn_result_ok` |
| **`codegen_gate_spawn.c:867`** | **E6** | the same rows as E5, plus a capture column deliberately narrower than E5 (struct / container / FUNC decline: C, probes x06, x09) |
| **`codegen_gate_park.c:89`, `:189`** (+ the silent `chan_*_ok` at `:26`-`:97`) | **E7** | top-level REFUSE is checker-owned; a NESTED File / Socket / Chan / future is not (FUNC is, at any depth, since #567 S4) |

Six D rows (bold) therefore still enforce a checker-shaped decision on the
native side. The VM enforces the same rows at run time (F2) or not at all
(F1). G4 moves them into the checker, and then the six rows read a cell
that the checker has already enforced. **Done (G4):** the REFUSE half of the
E5 general row (`domain_await_ok`), E6 (`native_select_ok`) and E7
(`chan_payload_crosses_boundary_ok`) is a belt on `cg_crossing_t.refused`;
the E5 fallible and tuple rows read a COPY cell that never refuses; range /
None decline in the E5 / E6 OTHER arm by capability.

---

## 3. Divergence hunt

65 probes under `/var/tmp/velo-scratch/546-probes/p/` (not checked in):
crossing x01-x16, Domain body d01-d17, park operands n01-n08, class-A
boundaries a01-a12, expression operands e01-e09, defer jumps b01-b02,
placement pl01. Each probe ran through `tools/parity.sh` and
`--emit-c --why-not-native`, and was run alone on the VM, each in a cgroup
cage (2-4 GiB, `MemorySwapMax=0`). There was no cage kill.

| outcome | probes |
|---|---|
| parity 0 (native, agrees) | d01-d07, d11, d13, d14, d15, d16, n03, a01, a02, a05, a12, e05, e06, e08, b01, pl01 (22) |
| parity 3, capability decline (C) | x04, x06, x09, x10, x16, d08, d10, d12, n02, n04-n08, a06, a09-a11, e01, e02 (20) |
| parity 3, kept B row | d17 |
| checker-rejected (fixture or rule probe) | x02, x05, x08, a03, a04, e03, b02 (7) |
| parity 3/4/5 or a VM fault: **finding** | x01, x07 (F1); x03, x11-x15 (F2); n01 (F3); a07, a08 (F4); e04, e07, e09 (F5); d09 (F7) (15; F6 is pl01's `--why-pinned` text) |

Repros in `/var/tmp/velo-scratch/546-probes/findings/`, one file per shape:

- **F1, range / None await result: the cell and the VM disagree**
  (`f1a_await_range_result.velo`, `f1b_await_none_result.velo`). The VM
  runs both (exit 6, 7). Native declines at `codegen_gate_spawn.c:1102`
  "does not cross the task boundary", because E5's OTHER row is REFUSE,
  and `crossing.h` says REFUSE means "does not cross this edge on EITHER
  backend". The decline is safe, but the cell is wrong for range and None.
  `crossing.c:215` already admits it ("a refusal only native enforces
  today"). DEC-546-3.
- **F2, crossing refusals found only at run time**
  (`f2a_spawn_result_file`, `f2b_spawn_result_struct_file`,
  `f2c_chan_elem_struct_chan`, `f2d_chan_elem_struct_file`,
  `f2e_spawn_result_inferred_future`; x03 is the fallible-ok variant). Each
  one passes the checker, then fails on every VM run: "awaited task failed"
  for a result, "cannot send this value on a channel: a member cannot
  cross a task boundary" (`vm_ops_chan.inc:387`), and "returning a future
  is not supported" (error 1304). Native declines each one at a D row.
  The checker owns the same cells for CHAN (`spawn_result_ok`) and for a
  nested FUNC (`chan_elem_boundary_ok`'s reach walk), but not for these.
  Every one of them could be refused at compile time. DEC-546-2.
- **F3, a `select` case awaiting an inline spawn hangs the VM**
  (`f3_select_inline_spawn.velo`). The checker accepts
  `case v = await (spawn w(4) inside d):`. The VM compiles the case operand
  inside the poll loop (`compiler.c:7929`), so every wake spawns a NEW
  child and the case never fires: 8,704 "child 4" lines in 10 s, then the
  clock. Native declines ("a `select` case must name a future",
  `codegen_gate_spawn.c:837`). The worst finding: an accepted program does
  unbounded work on the reference backend. DEC-546-1.
- **F4, the Domain deadline skips `native_expr_ok`**
  (`f4_domain_deadline_parking_call.velo`). `with Domain(w(50)) as d:`,
  where `w` parks: the checker accepts, the VM runs it (exit 4). The gate
  tests only `ctype_of(with->a) != CT_INT` (`codegen_gate_spawn.c:2289`), so
  it admits the expression, and the emitter writes a plain call to
  `velo_user_w`, a symbol that does not exist. Parity 4: the generated C
  does not compile, while `--emit-c` exits 0. The same call in a `select`
  timeout, a `sleep` duration, a match guard, or a range bound declines
  correctly at `codegen_gate.c:2514` (a09, a10, a11, e01).
- **F5, a faulting park operand is blamed on different lines** (parity 5,
  `f5_domain_deadline_fault_line.velo`, `f5b_select_timeout_fault_line.velo`,
  `f5c_nested_deadline_fault_line.velo`). For `with Domain(100 // z)`, the VM
  blames the `with` line and native blames the first body statement. In a
  nested Domain the lines are 14 and 15. For `timeout 100 // z:`, the VM
  blames the `select` line (13) and native blames the timeout arm's body
  (17). Neither names the operand's own line (16). stdout and the exit
  status agree. This is the #701/#702 class (a fault checked one statement
  late); the fault plan should list these positions. DEC-546-4.
- **F6, a stale placement pin reason** (`f6_pin_reason_func_stale.velo`).
  `--why-pinned` says "arg-func: ... shared by pointer with whatever it
  captures", but since #567 S4 a function-value spawn argument is COPIED by
  its capture layout (`crossing.c` E1). Pinning is conservative, so this
  is not a divergence; the reason text and DEC-546-6 are the issue.
- **F7, an unannotated await bind declines** (`f7_unannotated_await_bind.velo`,
  3 corpus hits: `vm__domain_defer_before_join_vm`,
  `typecheck__array_fence_spawn_result`, `parity__defaults_5`). `v = await f`
  of a `str` future declines at `codegen_gate_spawn.c:1063`: "unannotated,
  so its native type is unknown". The checker typed `v`, and the gate
  already reads the same fact for a select capture (`arm->a->rtype`,
  `:852`). The decline is safe, but the reason given is wrong: the type
  is known. A widening (G6), not a rule move.

---

## 4. Target

1. **The gate re-decides no checker rule.** Every class-A row is reduced to
   its native half or made a `CG_CHECKER_BELT`; none is deleted. The belt is one macro
   beside `CG_DECLINE` (`codegen_internal.h:137`). It asserts on a saved
   predicate first and then declines, so the Debug build aborts and the
   Release build declines: the park-count ordering from CLAUDE.md. Its
   message names the checker rule it shadows, so `--why-not-native` still
   prints a line in a checker-less compile.
2. **The checker owns every crossing REFUSE cell, at any depth.**
   `spawn_result_ok` reads E5 through `velo_lang_crossing` together with a
   reach walk: the one `tc_type_reaches_*` family already used for Chan,
   TlsConn and FUNC, generalised to "reaches a row whose cell REFUSES".
   `chan_elem_boundary_ok` reads E7 the same way. The VM's run-time
   refusals (`vm.c:2382`, `:2396`, `vm_ops_chan.inc:387`, error 1304) become
   unreachable belts, and the six bold D rows read a cell the checker has
   already enforced. The OTHER row is split so that range / None carry the
   mode the VM implements (DEC-546-3).
3. **A park operand's shape is a checker rule when re-evaluation makes it
   semantic.** This applies to the select case (DEC-546-1). An operand
   that is evaluated once (await, timeout, deadline, sleep) is a native
   capability question and goes through `native_expr_ok` like any other
   expression (F4).
4. **Fault positions of park operands come from the fault plan**
   (`fault_plan.c`), so that both backends blame the same line (F5).
5. **Kept by design:** the native Domain allow-list (capability only),
   placement (already one predicate), E2-E4 (no VM boundary exists, so a
   REFUSE there is native by definition), and the E6 capture column
   narrower than E5 (C).

## 5. Risks

- **Nothing is deleted; every unreachable row becomes a belt.** A row may
  be the only thing keeping a checker-less path off a gate read (an unbound
  bind result, an out-of-arity `items[i]`) or an emitter arm that does not
  exist: the `pass`-in-Domain segfault class. `velo_lang_codegen_c` always
  runs the checker, but the macro/expander paths re-enter the front end.
- **G4 rejects programs the checker accepts today.** Every program that
  G4 newly rejects faults on every VM run today, so no correct program
  is lost. The proof is the corpus diff: the newly rejected set must equal
  the set of programs whose VM run faults with one of the four run-time
  messages. The generic case needs care: the reach walk must keep #683's
  "a generic parameter may hold one" posture, not refuse every `T`.
- **G5 is a language change.** The surface rule "a select case names a
  future" rejects programs that the VM hangs on. Under DEC-546-1 (b)
  (evaluate once), the change is in the VM instead, and native gains a
  hoist: a wider slice.
- **G3 F5 touches native's deadline and both backends' timeout fault positions.** That is the #701
  hazard, so it gets parity on a fault-line pin per operand kind.
- **Counts drift under concurrent lanes** (#657, #568 S6). Re-count at slice
  start, matching by function + message, as §2 does.

## 6. Proof plan

- **Corpus identity:** `--emit-c` of all 5,895 programs is byte-identical
  before and after G1, G2 and G7 (G1's F4 shape has 0 corpus programs; its
  pin is new). G3, G4, G5 and G6 may differ only on their designed sets:
  G3 exactly at the fault-check position of deadline / timeout operands, G4 by newly
  checker-rejected programs (the set equal to the VM-faulting set), G6 by
  newly native programs (each one through `tools/parity.sh` and
  `tools/parity-asan.sh`).
- **Exit status:** the decline census counts are unchanged except for the
  designed rows (the belt rows have 0 hits, so they print nothing).
- **Plants:** for each belt family, a `tools/teeth_run.sh` copy with the
  checker twin neutered: Debug aborts (134) and Release declines (1). That
  is the census's park-count plant, one per family: bind, arity, tensor,
  select, meta, generator, defer-jump. For G4, a plant that removes the new
  checker rule brings back the VM run-time fault. For F3 (G5), a plant that
  removes the rule brings back the hang, with the probe caged at 10 s.
- **Pins:** each finding becomes an `assert_codegen` / lang case: F4 (the
  deadline declines, not exit 4), F5 (fault-line parity for the deadline,
  the nested deadline and the select timeout), F2 (the checker error for
  each of the 6 shapes), F3 (the checker error), F7 (lowers, parity 0).

## 7. Slice plan (one lane each)

| slice | scope | model | depends |
|---|---|---|---|
| **G1** | the 10 "native half" rows (row 21 gains `native_expr_ok`, which fixes F4) + the keyword half of `codegen_gate.c:1889`; pin F4. **LANDED** (#711): rows 12-20 were audited and already carry their `native_expr_ok` half, so row 21 was the only gain (`codegen_gate_spawn.c`, the Domain deadline now DECLINES a parking call: `domain_deadline_parking_call_declines`); the restated TYPE tests of all ten rows stay for G2's `CG_CHECKER_BELT`; the keyword words are gone from the `:1889` message | Sonnet | -- |
| **G2** | `CG_CHECKER_BELT` + the 30 belt rows (incl. rows 1-11) plus the type tests of the 10 native-half rows; one plant per family, a bind family included. **LANDED:** 37 belts. Each names its checker rule in the reason and the twin's file:line in a comment. By family: bind 4 (rows 1-4), arity 1 (7), tensor 8 (5, 6, 12-16, 22), select / park operand 4 (10, 17, 18, 24), Domain 2 (19, 21), condition 1 (20), extern 1 (23), meta 5 (25-29), generator 4 (30, 32-34), spawn 1 (31), defer-jump 6 (35-40). Each native-half row keeps its `native_expr_ok` decline with its old message. Rows 8, 9 and 11 were found reachable and stay declines (§2.2). The defer-jump rows split `plan_jump_leaves_defer`: a jump with NO plan entry (an earlier `cg_fail`, an OOM plan build) asks the new `plan_jump_unplanned` first and declines plainly; only the leaves-a-defer half is a belt. Proof: the Debug suite, and a caged corpus sweep (5,923 programs: examples, apps-velo, modules, every extracted `@case`; bench has no `.velo`). Debug and Release both give identical exit codes, decline record counts, rule+message hashes and `--emit-c` hashes to the pre-G2 Release binary, with 0 aborts. Nine plants (bind, arity, tensor, select, Domain, condition, meta, generator, defer-jump) each neuter the checker twin in a scratch copy: Debug aborts at the belt (134), and Release `tools/parity.sh` exits 3 with the named reason. The generator plant (coop loop) needs both twins neutered (`typecheck_decl.c` and `typecheck_defer.c`), and it trips the parks belt (row 30) first | Opus (the macro shape + plants) | G1 (same files) |
| **G3** | F5: the deadline / nested-deadline / select-timeout fault positions read from the fault plan, VM and native. **LANDED** (#712): the plan's HEAD row of a select TIMEOUT duration blames its `timeout` arm (`fp_timeout_arm_of`; owner still the `select`, so `--dump-fault-plan` prints `head of <select>: <arm>`); the deadline row already blamed the `with`. The VM compiles the timeout through `compile_head` (was `compile_expr` under the `select`'s cursor); native stamps the HEAD row's site and bails right after either operand (`lower_native_head_bail`, `codegen_stmt.c`), so a latched deadline is never range-checked and a latched timeout never parks; a `50ms` literal is a head that cannot fault. Before -> after (VM / native): deadline `with`/first body stmt -> `with`/`with`; nested same; timeout `select`/arm body -> arm/arm. Pins: `test_codegen_fault_position_park_operand` (5 `assert_fault_position` cases, both backends: literal + call deadline, nested deadline, literal + call timeout), shape row `fp_park_operand_heads`; teeth: reverting `fault_plan.c`, `compiler.c`, `codegen_async_domain.c` or `codegen_async_park.c` each fails a pin. Parity on the three repros 5 -> 0. Corpus (5,926 files): `--emit-c` differs in 6 (the 5 new cases + `native_domain_deadline_not_read_when_latched`, `Domain(len(row))`); `--dump-bytecode` in 26 programs with a select timeout, position table only (no opcode changes) | Opus | DEC-546-4 |
| **G4** | F2 + F1: `spawn_result_ok` and `chan_elem_boundary_ok` read the REFUSE cells with a reach walk; the OTHER row split; the VM refusals become belts. **LANDED** (#713, #714). The table gained a MEMBER column (`velo_lang_crossing_member`: how a value crosses as a field / element / position / variant field of a value the edge COPIES -- a File / Socket / Chan / future REFUSES on E5-E7, a function value on E7; an enum / char / range member is carried, so E7's "not carried yet" refusals stay top-level only), read by ONE reach walk, tls_reach's (`tc_type_cross_refused`, `typecheck_annot.c`; a fallible value crosses as its ok half, and its ERROR half's fields are walked too). The soundness review found two holes in the shared walk itself, fixed here for every leaf: a generic decl met again as a different INSTANCE (`inst_type_same`) now walks its type arguments instead of stopping, so `Box[Box[File]]` no longer stops at the inner Box and divergent polymorphic recursion terminates without a false refusal (`g4_chan_elem_polyrec_divergent_ok`), and the error half of a fallible type is walked (an `error struct` may hold a `List[File]` or a Chan) -- which also tightens #487's Chan rule there. Where each edge is enforced: E5 at the AWAIT, E6 at the select CASE, E7 in `chan_elem_boundary_ok`; a FUTURE result at the SPAWN (`spawn_result_ok`: the VM faults the child at its finish, error 1304, awaited or not). A File-holding result is NOT refused at the spawn: a bare or never-awaited spawn runs on both backends (measured), so the rule sits where the value crosses. Two scope rulings found by the suite: a PROTOCOL's implementors are not walked (an open set: the stdlib `Chan[Request, Response]`, whose `Response.source` a program may implement over a channel, would be refused), so a File / Chan behind a protocol stays a VM run-time fault, never a belt (`test_vm_protocol_member_refusal_stays_runtime`); a SUM's variants are; the #567 S4 FUNC walk (which does enumerate implementors) is kept beside the member walk, so DEC-567-4 still refuses a function value behind a protocol (`g4_chan_elem_protocol_impl_func_rejected`). OTHER split: FUTURE (E1/E2 SHARE, E3-E8 REFUSE), RANGE and NONE (E1/E2/E5/E6 SHARE, E3/E4/E7/E8 REFUSE; native declines a range / None result in the E5/E6 OTHER arm, by capability), TYPEVAR (as RANGE: no backend sees one; E5/E6 permissive, each clone re-asked; E7 the checker's `Chan[T]` refusal). Native: `CG_CROSS_OTHER` projects onto the row of its static type (`cg_cross_row`), so no decline text moved; `cg_crossing_t.refused` marks a REFUSE-cell decline and the E5 (`domain_await_ok`), E6 (`native_select_ok`) and E7 (`chan_payload_crosses_boundary_ok`, an assert: it names no reason) gates take `CG_CHECKER_BELT` on it. VM: `lang_value_deepcopy` records a REFUSED member on a path the checker walks (`cow_map_t.refused`; not behind a protocol value, `dyn`); a channel copy asserts on it (`chan_byref_copy`, the reply copy), a child result keeps a `refused` holder that is harmless unread and asserts at the await / select adopt (`result_holder_adopt`); error 1304 asserts. Pins: `test_tc_crossing_refuse_cells_checker_owned` (22 refused shapes incl. `Box[Box[File]]`, polymorphic recursion, an error half holding a File / Chan, List[S]-of-File, tuple position, sum variant, fallible ok half, Box[File], nested Socket, select capture, a protocol implementor's function value; 10 controls incl. divergent polymorphic recursion, unread File results, a moved File argument, Socket results, range / None, a protocol with a Chan implementor, a generic body), `test_vm_protocol_member_refusal_stays_runtime` (teeth: dropping `dyn == 0` aborts it), `test_vm_await_range_none_result_shares` (6, 7), system row `why_not_native_await_range_capability` (exit 1, not the belt); 4 earlier pins retargeted (2 VM run-time pins became the checker error, `error_select_case_await_expr` is now refused at its spawn, `place_chan_handle_elements`' nested Socket row became a 2-level handle). Plants (scratch copy, Debug): neutering `tc_type_cross_refused` aborts at the VM File, conduit and 1304 belts and at the native E5 / E6 belts; neutering `chan_elem_boundary_ok` aborts at the native E7 belt; a Release build declines / faults as before. Corpus (caged, Debug, before = `05c06182` vs after; 6,282 programs: examples, apps-velo, modules, tests/system/scripts, every extracted `@case`; `--emit-c --why-not-native` AND a VM run of each): 0 belt trips (no "checker rule drifted" on any run), `--emit-c` output and decline sets identical except the designed set -- the new g4 cases, and 4 pre-existing cases now refused by the checker: `vm` `chan_byref_nested_conduit_refused` and `fallible_spawn_file_rejected`, `codegen` `native_chan_field_elem_declines` (each faulted on every VM run), and `placement` `place_chan_handle_elements`, whose `Chan[SockBox]` (a Socket field) was never sent, so the VM ran it: a `Chan` type whose element can never be sent is now refused like a `Chan[Socket]` (the fixture's row became a 2-level handle). Decline census: native 4,374 -> 4,368 (the placement fixture + 5 new g4 channel cases that emitted before), every other program's decline set identical; F1's range / None result: VM 6 / 7 (pinned), native declines in the E5 arm by capability (unchanged text, not a belt). Residue (to file): E1's File / Socket MEMBER (a struct holding a File as a spawn argument) has no checker rule -- the VM faults "the task failed", native declines; a refused member behind a PROTOCOL value stays a VM run-time refusal | Opus | DEC-546-2, -3 |
| **G5** | F3: a select case operand is a name (checker), `:837` becomes a belt. **LANDED** (#710): `select_operand_is_name` (`typecheck_stmt.c`, shared with the readable arm), the first `CG_CHECKER_BELT` (`codegen_internal.h`: assert, then `CG_DECLINE`) at `native_select_ok`; row 10 (`:854`) stays a G2 belt | Sonnet | DEC-546-1 (a); (b) is Opus |
| **G6** | F7: an ASSIGN-bound `await` reads the checker's result type (`domain_await_ok`); a gate widening, parity-asan on each new shape. **LANDED** (#715): an unannotated bind (`v = await f`, and the annotation-less LET `mut v = await f`, which declined as "no native shape") takes `ctype_of` and `rtype` of the await node, and every boundary arm vets that type as it vets an annotation; the emitter needed no arm (`native_local_type` already types the local from this statement). The "binding is unannotated" decline is gone: a non-crossing result gets the boundary message either way (`why_not_native_await_unannotated` retargeted). Pinned by `test_codegen_await_unannotated_bind` (16 shapes, ABSOLUTE stdout: str, int, float, struct, sum, protocol, List, tuple, function value; loop, async task, LET, LET-then-reassign of a str, a `str ! E` and a tuple, inline spawn); decline census (caged, all corpora, run before the last 2 cases): only the F7 rows move, the 3 corpus hits lower, native 4215 -> 4232 (3 + 14 new cases), declined 165 -> 162; every shape through parity, parity-asan and parity-ubsan | Opus | -- |
| **G7** | **LANDED.** The five VM compiler Domain restatements (`compiler.c:5443`, `:5454` spawn; `:7741`, `:7752` cancel; `:7850` depth) are `CO_CHECKER_BELT` (`compiler.c:605`: assert, then `co_fail`), each naming its checker twin, with `check_lambda` zeroing the checker's open-Domain stack as the lambda compiler does (a reviewer found the lambda arm; pinned by `lambda_spawn_inside_enclosing_domain_refused`) (`typecheck_expr.c` SPAWN arm, `typecheck_stmt.c` CANCEL and DOMAIN arms); the F6 pin reason now says the captures are unclassified and the value is copied. Widening to file: `place_type` reads the E1 cell + a capture walk so a COPY of safe captures is remote-safe (DEC-546-6 (b)) | Sonnet | DEC-546-6, -7 |

G1 and G2 serialize on `codegen_gate*.c`. G3, G4 and G5 are independent of
each other: G3 touches the fault plan and emitters, G4 the checker and VM
copy, G5 the checker select arm. G6 is independent. Fable is not needed:
nothing here is a new representation or a cross-backend lowering. G4 is
the riskiest, because it changes what the checker accepts, so it gets the
full independent review.

## 8. DECs for the user

**RULED by the user 2026-10-23: every DEC below takes its recommendation, (a).** Filed: #710 (F3, DEC-546-1), #711 (F4, G1), #712 (F5, DEC-546-4), #713 (F2, DEC-546-2), #714 (F1, DEC-546-3), #715 (F7, G6).

| id | question | options | recommendation |
|---|---|---|---|
| DEC-546-1 | a `select` case operand that is not a name (F3) | (a) checker error "a select case awaits a future NAME (bind it first)", the DEC-461-3 rule for case arms; (b) both backends evaluate every case operand ONCE at select entry (VM hoist; native gains a hoist + widening); (c) leave it | **(a)**: one rule, cheapest, matches readable arms; (b) can widen later |
| DEC-546-2 | crossing REFUSE shapes that the checker accepts and the VM faults on (F2) | (a) the checker refuses every REFUSE row at any depth in a spawn result and a channel element; the VM refusals become belts; (b) keep the documented "VM rejects at run time" division of labour | **(a)**: compile-time decidable, and #567 S4 already did it for FUNC |
| DEC-546-3 | range / None on E5/E6 (F1) | (a) split OTHER: range / None SHARE (what the VM does), native keeps a capability decline; (b) the checker refuses a range / None spawn result; (c) leave it | **(a)**: the cell then states the truth, and the decline is honestly C |
| DEC-546-4 | the line a faulting park operand blames (F5) | (a) the operand's own statement: the `with` for a deadline, the `timeout` arm for a timeout (the fault plan lists it); (b) the enclosing `with` / `select` for both | **(a)**: native moves for the deadline (to the VM's `with` line); both move for the timeout (VM `select` line, native the arm body) |
| DEC-546-5 | the form of a checker-unreachable gate row | (a) `CG_CHECKER_BELT`: assert, then decline; (b) a bare deletion; (c) keep the declines | **(a)**: the census's own recommendation; keeps the agreement belt |
| DEC-546-6 | placement for a function-value argument since #567 S4 (F6) | (a) keep the pin, correct the reason text; (b) `place_type` reads the E1 cell + a capture walk, so a COPY of safe captures is remote-safe | **(a) for 0.1.2**, (b) filed as a widening |
| DEC-546-7 | the VM compiler's Domain-rule restatements | (a) asserts, as on the native side, with a VM-wide census later; (b) leave them | **(a)** |
