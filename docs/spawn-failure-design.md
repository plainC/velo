<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# A spawned task's failure nobody reads — design round (gitea #1456)

## Current state

- **STATUS: SHIPPED (2026-11-22), option (b).** User rulings: DEC-1456-1 b,
  -2 i, -3 i, -4 i, -5 i (all as recommended). The rule lives in the checker
  only: `check_stmt`'s EXPR_STMT arm (bare form, predicate
  `type_holds_fallible_future`) and `check_spawn_handle_read`
  (`typecheck_stmt_assign.c`, the never-read binding). The corpus took the
  99 conversions (section 3): 94 `_ =`, the 3 pins as rejection pins in
  `tests/lang_cases/typecheck/discard.velo` plus `_ =` twins, the 2 real
  drops now read their handle. Census after: 0 bare, 0 never-read.
  Pins: `typecheck/discard.velo` (every block context),
  `codegen/99_discard.velo#discard_spawn` (both backends). **Open:** the
  dynamic residue (section 5) is documented in `error-model.md`; the
  follow-up issue (taken-bit drain check plus a handle-escape fence) is
  filed by the orchestrator (DEC-1456-4). The shipped read test is
  name-textual over the task body, read after the `@` folds (section 4 (b)'s
  "exact on name resolution" was not built): a shadowing name, a destructuring
  binding, a handle bound inside a list, dict or comprehension, a spawn in a
  conditional expression (`u = spawn a() if c else spawn b()`) and an alias
  never read (`k = h`) are residue, not caught: the record step fires only
  when the right side is a bare spawn. A generator or a lambda cannot hold a
  spawn at all (a generator body cannot open a Domain; a lambda cannot spawn
  or capture a Future), so those contexts need no pin.
- **Below: the design round as it stood before the rulings.**
- **The gap.** A `-> T ! E` task spawned into a Domain whose handle is
  never read (a bare `spawn f() inside d`, or `h = spawn …` with `h` never
  read) drops its `fail` at the Domain's join, on both backends: the
  program goes on and exits 0. A FAULT in the same child is not dropped
  (fault propagation, `docs/fault-propagation-design.md`). The typed
  `fail` is a value on the child's future, and nothing reads the future.
  DEC-FP-6 left this open on purpose and banked "a checker diagnostic for a
  fallible spawn handle that is never awaited". #1453 then made a
  bare fallible CALL a compile error and named `_ = e` the discard.
- **Census (master 5d0a489c5, 10,325 programs, 7,186 accepted):** 390
  fallible spawn sites. 291 are bound and read, 63 are bare statements and
  36 are bound and never read. Of the 99 drops, 93 are test fixtures, 3
  are pins that rely on the drop, one is deliberate in an example, and **2 are real**:
  `tests/system/scripts/cores_https.velo:147` and
  `examples/http_stats.velo:147` (section 3).
- **Recommendation: option (b), a compile error, checker only.** A fallible
  spawn whose handle is never read is an error, whether it is a bare
  statement or a name that is never read. `_ = spawn …` discards it,
  consistent with DEC-1453-b. There is no backend change, no new name and no
  shared-plan arm. 99 sites change: 94 take `_ =`, the 3 pins become
  rejection pins with a `_ =` twin, and the 2 real ones read the handle.
  Residue: a handle read on only SOME paths, or a `select` loser, still
  drops its `fail` (section 5; follow-up, DEC-1456-4). One BREAKING slice.

## 1. Today's behaviour, both backends

Measured on master 5d0a489c5 with `tools/parity.sh` (each run caged). The
probes live in the lane notes (`spawnfail/probes/`). Each child is
`task f(n) -> int ! Bad` and runs `fail Bad("boom")` when n is 1.

| shape | VM | native | verdict |
|---|---|---|---|
| bare `spawn f(1) inside d`; `spawn f(2)` | `child ok 2` / `after`, rc 0 | same | **fail dropped** |
| `h = spawn f(1) inside d`, `h` never read | `after`, rc 0 | same | **fail dropped** |
| `match await h:` with a `case Bad(m):` arm | `caught boom`, rc 0 | same | works |
| `select:` `case r = await h:` with `timeout 1000:` | `caught boom`, rc 0 | same | works |
| `select` over `h` (fails, slow) and `q` (wins) | `quick 7` / `after`, rc 0 | same | **`h`'s fail dropped** |
| `Domain(isolate=True)` / `isolate=False`, bare | as row 1 | same | **dropped in both** |
| a bare child whose `!` sends `Bad` out of its body | `after`, rc 0 | same | **dropped** (a `!` out of the child returns the error value) |
| control: a bare child that FAULTS (`10 // 0`) | rc 1, the join's fault | same | propagates |
| `exit(3)` in the Domain while the child runs | rc 3 | same | moot: exit ends the run |
| `h` rebound before it is read | `v 2`, rc 0 | same since #492 | **first fail dropped** (both) |
| handles in a list, the failing one unread | `v 0`, rc 0 | declines | **dropped** (VM) |
| `await h` after `h`'s Domain has closed | `caught boom` | declines | works (VM only) |
| `parallel for` over a fallible body | type error | type error | out of scope |

Why both backends drop it: a typed `fail` is a RETURN of the error value.
The child's status stays `VELO_SUCCESS` and its future is fulfilled with
the error half. The child then reports DONE, not FAIL (VM
`lang_vm_child_finish` in `vm_task.inc`; native, the spawned-child
epilogue in `codegen_async_run.c`, guard
`velo__status != VELO_SUCCESS && !velo__cancelled`). So the nursery latch
(`velo_nursery_credit`) never trips, and the drain-join raise (VM
`DOMAIN_JOIN` in `vm_ops_async.inc`; native `velo__failed_s<N>` in
`codegen_async_domain.c`) has nothing to raise. Only an `await` or a
`select` arm reads the error half.

**`isolate`** changes nothing for a typed `fail`: it governs the FAULT
latch only (`docs/contained-fault-design.md`).

**A supervisor.** The `supervise` stdlib (`docs/supervision.md`) runs a
child through `Child.run(self) -> None`, so a typed failure inside it is
the child's own to handle or to turn into a fault. A hand-written
supervisor loop (`docs/http-resources-design.md` §4.5: a loop that spawns,
then awaits or selects) reads every handle and is not affected.

**The program ends while the child runs.** Every spawn is `inside` a Domain
and every Domain exit edge joins, so a child cannot outlive its scope.
`exit(n)` ends the run first (rc 3 above), and a `return` from inside the
Domain reaches the same join as the fall-through.

## 2. Two mechanisms considered and set aside

- **A runtime "taken" bit read at the drain.** The VM lets a handle be
  awaited after its Domain has closed (row 12) and lets it ride a list
  (row 11). The drain cannot know that nobody will read the future later.
  Native declines both shapes today. A sound drain check would first need
  a fence that keeps a handle inside its Domain (section 5).
- **"The parent dropped its last reference" at the child's finish.** The
  parent's pool holds the future cell until the scope rewinds (the
  comment above `velo_future_release` in `lang_vm_child_finish`), so the
  count says "still held" exactly when it matters.

What remains decidable is STATIC: whether a spawn's handle is ever read.

## 3. Census

Probe: a checker note at every spawn whose future's element is a `T ! E`
(`check_expr`; the patch is `spawnfail/census_probe.patch`), run over the
whole corpus by the #1453 census driver (`spawnfail/census.sh`,
`checker_verdict_census.sh` shape, caged, -j4). Then a classifier
(`spawnfail/classify.py`) sorts each site by its source line. A bound
name counts as read if it appears in the rest of its top-level declaration
(any use other than a rebinding). The old #1453 list had 65 bare sites; the
two in `examples/http_stats.velo:158,160` were fixed there, which leaves 63.

| class | sites | where |
|---|---|---|
| bound, read | 291 | not affected (incl. `http.velo`'s `_serve_members`, the one stdlib site) |
| **bare** | **63** | 62 `tests/lang_cases`, 1 `tests/system/scripts` |
| **bound, never read** | **36** | 25 `tests/lang_cases`, 9 `tests/system/scripts`, 2 `examples/` |

The 99 drops, by intent:

- **Test fixture, fire-and-forget (93).** 52 are socket and TLS peers, mostly clients
  (`client(rdy)`, `-> … ! IoError`) whose outcome the test checks on the
  server side: `codegen/` `11_` ×9, `12_` ×5, `14_` ×6, `16_` ×6, `17_` ×9,
  `19_` ×12, `41_` ×5. 32 are handles bound only to be cancelled or to keep
  a server up, and channel waiters: `18_scoped_pools_defer_cancel` ×15,
  `44_subprocess` ×4, `45_connect_park` ×3, `45_task_stdio` ×2,
  `06_domain_spawn_select` ×2, `07_refine_faults_returns` ×1,
  `cancel_plan` ×2, `placement` ×2, `vm` ×1. The last 9 are system
  scripts: the `stop_*.velo` signal scripts ×8 (`t = spawn ready()` holds
  the run open) and `cores_stages.velo:47`.
- **Pins that rely on the drop (3).** These need a decision, not a
  rewrite. `02_structs_enums_match.velo#fault_unawaited_typed_fail_stays_value`
  pins DEC-FP-6 itself. `16_bare_eval_discard.velo#native_match_await_fail_arm`
  and `#native_match_await_tryprop_arm` have `owner()` fail by design while
  `main` spawns it bare and prints `main-done`.
- **Deliberate in an example (1).** `examples/array_cross_container.velo:127`,
  "A NEVER-AWAITED fallible Array child", a region-lifetime pin.
- **Real dropped failures (2).**
  - `tests/system/scripts/cores_https.velo:147`: `spawn silent(port,
    quiet)`. If `silent`'s `connect(...) !` fails, the `IoError` is dropped
    and `main` parks on `recv(quiet)`, which nothing will ever send. The
    server is still parked on accept in the same deadline-less Domain, so
    the run hangs until the harness row's timeout.
  - `examples/http_stats.velo:147` (`self_test`): `srv = spawn
    serve_ready(…)` is never awaited, so a failed `listen` is never
    reported. The self-test returns the client's rc.

## 4. Options

Each option is judged on both backends, the shared plans (`exit_plan`,
`fault_plan`, `cancel_plan`), cost, and how many corpus sites change.

**(a) Propagate at the drain like a fault.** The checker stamps a spawn
whose handle is never read as UNOBSERVED. The stamp rides to the child (a
VM SPAWN operand and a child field; a native spawn argument and a field in
the child struct). At its finish, an unobserved child that holds the error
half reports FAIL with a fail note ("task 'f' failed: Bad"), and the
shipped latch, sibling cancel and join raise do the rest. `isolate=True`
contains it. A fault and a failure then share one road.

- Both backends: the child finish in each, the spawn emission in each, and
  the error-half predicate in each (VM `lang_eu_classify`; native, the fail
  edge's result tag). Shared plans: no arm. The join is already a fault
  position, and the child's own exit edges do not change.
- Cost: medium, about 3 files per backend plus the checker stamp. Parity
  pins of rc and stdout.
- Corpus: 0 sites fail to compile. Behaviour changes in every test whose
  child really fails: at least the 3 pins, and
  `07_refine_faults_returns#eu_bare_return_async` (`viatop(-1)`). The timeout
  families need a run to tell.
- Against it: it turns an error VALUE into a task-kill of the parent
  without a word at the call site. This is the implicit propagation that
  #1453 offered as an alternative and the user did not take (the
  ruling was DEC-1453 a, a compile error). A non-fallible `main`
  then dies of a typed error it never named.

**(b) A compile error (RECOMMENDED).** A spawn of a fallible task must have
its handle read:

- as a bare statement, it is an error at the spawn (the EXPR_STMT arm in
  `typecheck_stmt.c`, beside the #1453 check: the statement's type is a
  `Future` of an error union, at any depth through `List`/`Set`/`Dict`/
  tuple. This is a NEW predicate, not a widening of
  `type_renders_errunion`, whose `print` and assignment readers must not
  start refusing futures. The census found no spawn nested in a larger
  expression, but a list of handles (probe p10) is covered);
- bound to a name that is never read, it is an error at the binding (the
  same read test the census used, made exact on the checker's own name
  resolution);
- `_ = spawn f() inside d` is the discard. It binds nothing and drops the
  value or the failure (DEC-1453-b). It already lowers on both backends:
  the probe `p9_discard` passes parity.

- Both backends: nothing. The checker both backends run makes the decision,
  so the backends cannot diverge. Shared plans: no arm, since this adds no
  escape and no new fault position.
- Cost: small. The rule, a read test, the diagnostic, a typecheck unit case
  per block context (task body, `if`/`elif`/`else`, `while`, `for`,
  method, `match` arm, `select` arm, nested Domain, `with` file,
  `isolate=True`), and a parity pin of `_ = spawn`.
- Corpus: 99 sites. 94 take `_ =` mechanically. The 3 pins become
  rejection pins with a `_ =` twin. The 2 real ones read the handle:
  `cores_https` replaces `recv(quiet)` with a `match await` on `silent`'s
  handle, which reports its `IoError` and otherwise yields `got`;
  `http_stats` awaits `srv` after `cli`.
- Proposed message (wording is the user's): "this spawn throws away its
  task's result (int ! Bad) and any failure in it; bind it and `await` or
  `select` it, or write `_ = spawn ...` to discard it". The never-read form
  says "the handle 'h' of a fallible task is never read; …" with the same
  advice.

**(c) Both: (b) for the bare statement, (a) for a bound handle never
read.** A handle that is never read is just as static as a bare
statement, so (a) adds nothing there that (b) does not catch at compile
time. Where (a) would really add something is the DYNAMIC residue
(section 5), and that needs the runtime "taken" bit, not the static stamp.
Not recommended as worded. Its useful form is (b) now plus the follow-up
in DEC-1456-4.

**(d) A stderr warning at the drain.** The child logs "task 'f' failed:
Bad (nobody read it)" when it finishes unobserved. Cheap (the stamp from
(a), with a log line in place of FAIL). Parity cannot see it (stdout), it
is noise in servers, and #1453's warning-only alternative was not taken. Not
recommended.

**(e) An explicit "fail my scope" spelling (not for now).** A
fire-and-forget fallible child whose failure SHOULD fail its Domain would
have a spelling that asks for (a) at that one site, the mirror image of
`await h ! TaskFault`. Two shapes: the Domain owner fails with the child's
typed error at the join (the owner must be fallible and its error set must
hold `E`), or it faults. No spelling is proposed. The corpus has no site
that wants it (section 3: none of the 99 expects its failure to stop the
scope). Banked as a question (DEC-1456-5).

## 5. Residue under (b): dynamic drops

(b) catches a handle that NO path reads. A handle that is read on some
paths still drops its `fail` on the others:

- a `select` that another arm wins (row 5 of the table);
- `if c: match await h: …` with no read on the other path;
- a rebind before the read (row 10; native admits it since #492 and drops
  the first fail the same way) and a handle kept in a
  container (row 11, VM only).

Closing these takes the runtime check from section 2. A "taken" bit on
the future, set by every await or select read on both backends. The
fulfil marks the error half. The owner keeps a per-scope list of child
futures that came back with the error half, and the drain raises for any
one that was not taken. All of that is SOUND only once a handle cannot be
read after its Domain closes. Native already declines that, so it means
the VM refusing rows 11 and 12 at the checker. That is a language
restriction of its own (DEC-1456-4).

## 6. Decisions for the user

- **DEC-1456-1, the rule.** (a) runtime propagation at the drain;
  **(b) a compile error, bare and never-read, with `_ =` to discard
  (RECOMMENDED)**; (c) (b) plus runtime propagation; (d) a stderr warning.
- **DEC-1456-2, what counts as "read" for a bound handle.** **(i) any read
  of the name after the binding, anywhere in its task (RECOMMENDED: it is
  exact for all 36 census sites and needs no new flow fact)**; (ii) path
  sensitive: every path must read the handle before a rebind or the task's
  exit (a new `TC_FLOW_FACTS` row with a rule for every edge). This catches
  the conditional read and the rebind, and it rejects
  `if c: await h` without an `else: _ = h`.
- **DEC-1456-3, what `_ = spawn f()` means.** **(i) it discards the value
  and the failure, exactly as `_ = f()` (DEC-1453-b) (RECOMMENDED)**; (ii) it
  discards the value only, and a failure still fails the scope. That is (a)'s
  machinery for exactly the discarded sites, so `_ =` would mean two things.
- **DEC-1456-4, the dynamic residue (section 5).** **(i) document it in
  `error-model.md` and file a follow-up issue for the taken-bit drain check
  and the handle-escape fence, not in 0.1.4 (RECOMMENDED)**; (ii) do it now
  with (b); (iii) accept it for good (a `select` loser is the author's
  choice).
- **DEC-1456-5, an explicit "fail the scope" spelling (option (e)).**
  **(i) no; awaiting in the owner is the spelling (RECOMMENDED: no corpus
  site wants it)**; (ii) bank an issue for a design round (typed failure
  at the join versus a fault).

No option introduces a new user-visible NAME ((b) reuses `_`; (a)/(d) reuse
"a spawned task failed"); only (e) would need a spelling, vetted against
`docs/lang/naming.md` in its own round.

## 7. Slice plan under (b)

One slice (the rule and the conversion land together, or the corpus
stops compiling); Sonnet: checker only, mechanical.

1. Checker: the bare arm beside the #1453 check, and the never-read
   binding check. Both are hard errors with the advice text.
2. Corpus: the 97 `_ =` conversions. `cores_https.velo` and
   `http_stats.velo` read the handle as in section 4 (b) (each fix is a real behaviour change
   and gets its own NEWS line). The 3 pins flip to rejection pins with a
   `_ =` twin. The census probe is re-run after the change and must show
   0 bare and 0 never-read sites.
3. Pins: `test_lang_typecheck_discard` (`tests/lang_cases/typecheck/discard.velo`)
   gains the spawn rows (every block
   context in section 4 (b)). A parity case (`codegen/99_discard.velo`) pins `_ = spawn` and an awaited
   twin on both backends; `cases_registered` must find every new case named.
4. Docs: `error-model.md` (replace "A bare `spawn` … still drops a `fail`
   (gitea #1456)" with the rule), `fault-propagation-design.md` DEC-FP-6
   (the banked diagnostic, now shipped), the `_` discard paragraph of
   `docs/lang/README.md`, and this
   note's Current state. NEWS: one BREAKING bullet.
5. The census CTests by hand (nightly-only pins, which no diff wakes; the
   corpus `.velo` files change):
   `rewind_census`, `ast_roundtrip_census`.
