<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# One fault message and one fault position for both backends (gitea #544)

## Current state (2026-10-15): EPIC COMPLETE — F1-F6 (#549-#554) + S1 (#367) + S2-S5 IMPLEMENTED; DECs RULED

**What this is.** Area 1 of the VM/native duplication census outside #412:
a fault's CODE, MESSAGE and POSITION, and the renderer that prints them.
Before: native read `faultmsg.h`, the VM spelled ~210 wordings of its own;
positions came from the VM's chunk statement table vs native's
`velo__sites[]` + a first-wins slot. Now: ONE table, ONE rule, ONE renderer.

**The hunt (§3):** 660 probes, 33 DIVERGE from six root causes, all FIXED
(§3.3): F1 #549 statement-head blame, F2 #550 lambda-body position, F3 #551
fused recv loop, F4 #552 method on None, F5 #553 `sleep` range, F6 #554
textless `range()` step latch. 25 native-only declines stay UNPROBED.

**DECs (§8): RULED 2026-10-14 — every recommendation.** DEC-544-1 (a) +
lambda (a); DEC-544-2 (a); DEC-544-3 yes; DEC-544-4 (a); DEC-544-5 (b);
DEC-544-6 (a).

**Done, by slice.** F1/F6: head stamps (`velo_cghead`), `RANGE_STEP_ZERO`.
S1 #367: the VM reads every row it spelled (`vm_fault_text` /
`nat_fault_text`). S2+S4: ONE renderer, `velo_lang_fault_print` (native
driver, `velo_cgalloc_die`, deadlock report); the rule is normative in
`docs/lang/README.md` + `faultmsg.h`; `tools/faultmsg_census.sh` (ctest
`faultmsg_census`) FAILS on a row one side does not read or a wording spelled
twice (`-v` lists VM-only wordings); ONE
`vm_sub_fault_propagate`; **S2's position half RELOCATED into a plan table
2026-10-16 (gitea #563 S5, `src/velo/lang/fault_plan.c`,
`--dump-fault-plan`): the rule is computed once per statement / head /
lambda and both backends read it; F1-F3 are its rows.** S3: value-baking rows are `_FMT` literal macros
(-Wformat checks every site). Each slice proven byte-identical on the corpus.
**S5 DONE (DEC-544-5 (b)):** a faulted child's future carries its position
and message (native: the existing `velo_cg_fault_detail_t`; VM:
`vm_child_fault_t`, vm.c); an EXPLICIT await or select arm prints that line
first through `velo_lang_fault_print` (`velo_cgfault_child_print` /
`vm_child_fault_print`), then raises its own. A sync-call await still adopts
(no extra line); a broken (cancelled) future and a scope join print none. The
carried text is cut by ONE rule at ONE capacity (`velo_lang_fault_text_cut`,
`VELO_LANG_FAULT_CARRY_TEXT_MAX`, faultmsg.h). `tools/parity.sh` now compares
EVERY `runtime error` line, not the first. Pins:
`test_codegen_child_fault_line_before_await` (absolute, both backends).
README corollary 5 changed with it. **DEC-544-6 (a) needs no code**: exit 1
stays for 0.1.2; exit-by-code is filed as gitea #576 (0.2.0).
**#575 DONE (post-epic):** census rule 4 FAILS on a TEXTLESS native latch
not on its `TEXTLESS_OK` allow-list (exact count per file+function, reason
each; teeth: ctest `faultmsg_census_tooling`). Triage of the 61 candidates:
14 given the VM's wording (socket + `@extern` no-scheduler rows), 23
allow-listed, 24 not textless. Pins `test_codegen_textless_latch_texts`.
Probes: `/var/tmp/velo-scratch/fault-probes/` (`gen_probes.py` + `hand/`, §3.1).

---

## 1. How each backend raises a runtime fault today

### 1.1 The VM

- **Code + message.** Every dispatch-loop arm that faults sets `rc` and
  writes `msg` (a `char msg[VELO_LANG_EVAL_ERROR_MAX]`, 160 bytes,
  `value.h:314`) and does `goto done` (`done:` label `vm.c:3470`; the
  failure report `vm.c:3521-3595`). Natives (`native.c`) write
  `ctx->error`/`ctx->msg` and the CALL_NATIVE arm copies the text
  (`vm_ops_call.inc:130`; `:135` is a faulting `__str__` render's). `vm->status = rc`
  (`vm.c:3538`); the message lands in `vm->diag.msg` (`vm.c:3588-3593`,
  with a "no detail recorded (error %d)" fallback for the ~30 allocation
  sites that set `rc` alone).
- **Position.** `compile_stmt` (`compiler.c:5295-5306`) sets
  `co->cur_line/cur_col` from each STATEMENT node; `emit` calls
  `record_position` (`compiler.c:519-550`), which appends a row only when
  the position changes, so the table is one row per statement, never per
  expression. At `done:` the fault's position is the row covering `pc - 1`
  (`velo_chunk_position`, `compiler.c:8020`; lookup at `vm.c:3572`). A
  chunk with no table (today: a lambda chunk, F2) reports position-less.
- **Sub-VM boundaries.** A fault in a nested `vm_state_t` is copied OUT by
  hand at each boundary: generators (`gen_pull_fault_propagate`,
  `vm.c:2865`), keyed dunders `__eq__`/`__hash__` (`vm_call_dunder`
  `vm.c:3618`, `vm_dunder_fault_where` `:618`, `vm_keyed_drain` `:632`),
  `__str__` renders (`vm_render_run` `vm.c:3739`, `:3778`, `:3936`,
  `vm_render_fault_latch` `:653`). Each sets `gen_diag_latched` so `done:`
  keeps the inner position (`vm.c:3561`). This is #416's work; #366 predates
  it.
- **Spawned children.** A child runs its own VM (`lang_vm_child_run`,
  `vm.c:5397`); its fault is logged by the scheduler through
  `VELO_RAISE_EXCEPTION` (`vm.c:5270`; `velo_print_exception`,
  `src/velo/core/scheduler.c:170`, the `[CRIT] Exception caught in task …`
  line) and the PARENT faults at its await with the generic
  `awaited task failed` (`vm_ops_async.inc:621/628/666/673`; the sync-call
  cut `vm.c:3517`). The child's own position is not reported on stderr's
  `velo:` line.
- **Defer/finally bodies.** A defer body is inlined at its exit edges
  (`vm.c:3471-3475` comment); its statements carry their own rows, so a
  fault inside one names the defer-body statement (probes agree).
- **Macro-expanded code.** Every expanded node is stamped with the
  invocation statement's position (`test_codegen_macro_fault_position_names_the_call_site`,
  `tests/unit/test_lang_codegen_macros_refine.c:4225-4300`), so both backends
  blame the `@mac()` statement.
- **Rendering.** `main.c:1414-1422` prints main's error half as
  `velo: error: <msg>` (rendered by `lang_vm_render_main_error`,
  `vm.c:3968`, degrading to `#<Name>` when `__str__` faults); every other
  nonzero `rc` goes to `velo_lang_fault_print` (`main.c:1444`;
  `diag.c:168` → `diag_print_labeled` `:146`, the ONE `velo: <path>:<l>:<c>:
  <label>: <msg>` spelling). Exit status is 1 for any fault (`main.c:1446`),
  whatever the code.

### 1.2 Native

- **Code.** A `velo_error_code_t *velo__err` latch threaded through every
  fallible emitted function, first-wins (`velo_cgrt_fault` `cgrt.h:54`,
  `velo_cgfault` `:66`, `velo_cgfault_code` `:523`); header helpers with no
  latch parameter use the thread-local `tl_velo_cg_err` bound at task entry
  (`velo_cgerr_bind` `:480`, `velo_cgerr_latch[_kind]` `:491/:507`).
- **Message.** A thread-local pointer slot, first-wins, reset at every
  task entry (`cgrt.h:127-230`): `velo_cgfault_kind`/`_kind_code`
  (`:411/:425`) latch a `faultmsg.h` row's text; `velo_cgfault_code_msg`
  (`:441`) and `velo_cgmsg` (`:183`) latch a literal the EMITTER formatted
  at compile time (a method name, codegen_struct.c:1643); `velo_cgmsgf`
  (`:204`) formats a runtime value into a 160-byte thread buffer
  (`VELO_CG_FAULT_MSG_MAX`, sized like the VM's) that `velo_cgmsg_take`
  (`:226`) copies into the task at terminate (gitea #384).
- **Position.** The emitter interns one `velo_cg_site_t {path, line, col}`
  per STATEMENT node (`cg_fault_site_index`, `codegen_stmt_lower.c:1933`)
  into an emitted `velo__sites[]` table (`emit_fault_site_table`,
  `codegen_struct.c:2322`). `cg->cur_fault_site` is the per-statement
  cursor, set by the three walkers (`lower_native_stmt`
  `codegen_stmt_lower.c:2041`; `emit_async_branch`
  `codegen_async_branch.c:342`; the task top level `codegen_async.c:3209`;
  generators `codegen_async_gen.c:647`). The site is LATCHED WHERE THE
  LATCH IS OBSERVED, not where it is set: a statement's jump edge
  (`codegen_stmt_lower.c:2161`), a defer-body statement's stamp (`:2110`),
  a generator yield's edge (`codegen_async_gen.c:693`), an async bail
  (`emit_fault_bail_goto`, `codegen_async.c:729`), a return value's stamp
  (`lower_return_fault_site`, `codegen_stmt.c:2752`, only when the value
  can fault). `velo_cgsite` (`cgrt.h:107`) is first-wins in a thread-local
  slot reset at every task entry (`codegen_task.c:1067/1113`) and copied
  into the task struct at terminate (`codegen_task.c:1342/1355`; async twin
  fields `codegen_async.c:2274/2277`).
- **Nested frames.** A sync helper shares the caller's latch and slot: the
  INNERMOST function's edge observes first, so the callee's statement is
  named (probes `call`, `method`, `return_expr` agree with the VM). Dunders
  are plain C functions here, so `__eq__`/`__hash__`/`__str__` faults name
  the dunder's statement for free.
- **Spawned children.** A child's terminate hands code + site + message to
  its future (`velo_cgfuture_fail`, `cgrt.h:352`; emitted at
  `codegen_async.c:4264`). A SYNC call of an async callee adopts them
  (`velo_cgfault_adopt`, `cgrt.h:375`; `codegen_async_park.c:956`,
  `codegen_async_domain.c:467`), so `r: int = c()` names the callee's
  statement, as the VM does (which runs the callee in the same VM). An
  explicit `await h` / `select` never adopts: `awaited task failed` at the
  await, as the VM (`codegen_async_park.c:961/967`). Nothing logs the
  child's own fault natively (the VM's `[CRIT]` line has no twin).
- **Rendering.** The emitted program has no renderer: the DRIVER reads
  `velo__fault_site`/`velo__fault_msg` and prints one of FOUR `fprintf`
  spellings (`tests/system/codegen_driver.c:203-224`), plus
  `velo: error: <msg>` for main's error half (`:159`, rendered by
  `emit_main_error_render` `codegen_task.c:768`, same degrade rule). Two
  position-less faults print in the runtime itself: OOM with no latch
  (`velo_cgalloc_die`, `cgobj.h:88`) and the deadlock (`cg_engine.c:103`,
  the only native site that reads `velo_lang_fault_text` outside the
  headers; the VM reads it once too, `vm.c:6312`). The export path has a
  third consumer (`codegen_export.c:3639`, `velo_export_err_set`). Exit
  status 1 for any fault (`codegen_driver.c:227`).

### 1.3 What the tests compare

- `tools/parity.sh:741-747`: the first `^velo: .*runtime error` line of each
  side, only when stdout and rc already agree. It is BLIND to the
  `velo: error:` line (main's error half) — §3.3 compared those by hand.
- `assert_fault_position` (`tests/unit/lang_codegen_harness.c:1493`,
  body `:1515-1582`, message half `:1573-1582`): the VM's line/col/path and message are the ground
  truth; native must print the same through `POSITION_DRIVER` (`:555`).
  157 `fault_position_*`/`native_*fault*` cases exist, 22 of them dunder
  rows (#416).

---

## 2. Census: every runtime fault kind, one copy or two

Legend: **1** = one copy (one side reads the other's text, or one shared
function); **2** = two copies (byte-identical today, verified by the hunt
where a probe reaches it); **VM-only** = native cannot raise it; **N-only**.

### 2.1 Fixed wordings (the 44 `faultmsg.h` rows)

PRE-S1 census: since S1 (#367) every row below is **1** copy (the VM reads
the table; AWAITED_TASK_FAILED's native emitters bake the row). Line
numbers are as of the design round.

| Kind (faultmsg.h) | VM text | Native latch | Copies |
|---|---|---|---|
| DIV_ZERO, MOD_ZERO, SHIFT_RANGE, POW_NEG_EXP | `vm_ops_scalar.inc:84/95/108/137/148/238/249`, `vm.c:3021/3024` | `cgrt.h` (div/mod/shift/pow helpers), `cgarray.h` (elementwise div) | 2 |
| CHAR_SCALAR | `native.c:1503` | `cgrt.h:659` | 2 |
| NONE_FIELD_GET / _SET | `vm_ops_struct.inc:110/122` | `cgrt.h:681` (`velo_cgnullchk`), `codegen_stmt_lower.c` emitted `_SET` | 2 |
| INDEX_RANGE | `vm_ops_list.inc:267/283/305`, `vm.c:2991`, `vm_ops_tensor.inc:130/214` | `cgobj.h` (3), `cgarray.h` (2), `cgrt.h` (1) | 2 |
| LIST_SETINDEX_RANGE | `vm_ops_list.inc:453` | emitted (`codegen_stmt_lower.c`) | 2 |
| KEY_NOT_FOUND | `vm_ops_keyed.inc:257` | `cgobj.h` (4) | 2 |
| LIST_POP_EMPTY, SET_REMOVE_MISSING | `vm_ops_list.inc:66`, `native.c:1145` | `cgobj.h` | 2 |
| ORD_SINGLE_CHAR, CHR_BYTE_RANGE, CHARS_INVALID_UTF8, BYTES_FROM_LIST_RANGE, SPLIT_EMPTY_SEP | `native.c:1461/1478`, `vm_ops_str.inc:109/127/219` | `cgobj.h` | 2 |
| FILE_READ_ERROR, FILE_WRITE_ERROR, FILE_PRINT_WRITE_ERROR, FILE_PRINT_NOT_WRITABLE (gitea #652), FILE_WRITE_NOT_WRITABLE (VM `vm_ops_io.inc` IO_WRITE; native `velo_cg_write`, `velo_cg_write_park`), FILE_OPEN_BAD_MODE | `vm_ops_io.inc:39/96/166/215`, `vm_ops_list.inc:211`, `native.c:1566` | `cgfile.h` (`velo_cg_put`), emitted (`rd_emit_print_def`, the before-the-walk check) | 2 |
| SLICE_STEP_ZERO, SLICE_RANGE | `vm_ops_list.inc:356`, `vm_ops_tensor.inc:263` | `cgobj.h` (2), `cgarray.h` | 2 |
| TENSOR_SHAPE, RESHAPE_NOT_CONTIGUOUS | `vm.c:3035`, `vm_ops_tensor.inc:181` | `cgarray.h` | 2 |
| TENSOR_TRAP_NAN / _INF | `vm.c:2984/3014` (ONE `"%s stored into an Array element"` format with the trap name) | `cgarray.h` (two rows) | 2, different SHAPE (one format vs two rows) |
| CHAN_CLOSE_TWICE, CHAN_SEND_CLOSED, CHAN_RECV_CLOSED | `vm_ops_chan.inc:224/79/184/507` | `cgrt.h:550/572/609/645`, `codegen_async_park.c:4007` | 2 |
| ASK_CLOSED, ASK_UNANSWERED, REPLY_NONE, RECV_OWED | `vm_ops_chan.inc:320/420/453/499` | emitted (`codegen_async_park.c`) | 2 |
| DOMAIN_DEADLINE_RANGE | `vm_ops_async.inc:199` | emitted (`codegen_async_domain.c`) | 2 |
| GEN_DEPTH | `vm.c:2771` (`"… (max %d)"` format of the same constant) | emitted (`codegen_async_gen.c`, `codegen_task.c`, `codegen_stmt.c`) | 2, different shape |
| OOM | 31 VM sites (`vm_ops_str.inc` 7, `native.c` 11, `vm.c` 9, …) | `cgobj.h` (5), `cgfile.h`; position-less `velo_cgalloc_die` `cgobj.h:88`; an allocation OUTSIDE `velo_cgalloc` is a SIGSEGV with empty stderr while the VM prints `velo: error: out of memory` (measured, `tools/parity.sh:686-697`) | 2; native position-less or signal where the VM positions |
| PORT_RANGE_LISTEN / _CONNECT | `native.c:1777/1710` | `cgsock.h` | 2 |
| SPAWN_RESERVE_OOM, SPAWN_REFUSED | `vm_ops_async.inc:279/572` | emitted (`codegen_async_spawn.c`) | 2 |
| AWAITED_TASK_FAILED | 5 sites (`vm_ops_async.inc:621/628/666/673`, `vm.c:3517`) | `codegen_async_park.c:182/961/967`, `codegen_async_domain.c:473` as `velo_cgmsg("awaited task failed")` — NOT through the kind row | 2 (native has the row and does not use it) |
| EXTERN_VIEW_NONE_HANDLE | `vm_ops_call.inc:312` | emitted (`codegen_struct.c`) | 2 |
| DEADLOCK | `vm.c:6312` reads the table | `cg_engine.c:103` reads the table | **1** |

### 2.2 Value-baking wordings (a runtime value or a name in the text)

| Fault | VM | Native | Copies |
|---|---|---|---|
| reshape element count | `vm_ops_tensor.inc:169` `"… source %lld, requested %lld"` | `cgarray.h:484` `velo_cgmsgf(same)` | 2 |
| `cannot call method '%s' on a None value` | `vm_ops_call.inc:544` | `codegen_struct.c:1643` (protocol path), `codegen_async_spawn.c`; plain struct path: the method prologue guard (`cx_method_none_guard`, sync + async run_fn; #552) | 3 |
| `'%s' broke its invariant` (refinement) | `native.c:1533` (`VELO_ERROR_REFINE`) | `codegen_expr.c:2808` emitted | 2 |
| `format(): …` (12 spec/value errors) | `formatlang.c:88-444` | **the same file** since #534 | **1** |
| `format(): value must be int, float, or str` | `native.c:943` | checker-rejected natively (never raised) | VM-only |
| `the Domain's deadline expired while/before …` (6 forms) | `vm_ops_call.inc:231/266`, `vm_ops_chan.inc:69/208/295/342/406/524` | `codegen_async_park.c:645/698-713` | 2 |
| `a spawned task failed` | `vm_ops_async.inc:962` | `codegen_async_domain.c:1067` | 2 |
| `call depth exceeded` (faultmsg.h row) | `vm_ops_call.inc` (×3), `vm_gen.inc` | cgrt.h `velo_cg_call_depth` / fault_print.h `velo_lang_call_depth_end` (at the recursion plan's guard points) | 2 |
| `%s() timeout must be a positive duration …`, `%s() max must be positive`, `socket poll failed` | `vm_ops_io.inc:242/295/360/371/426/485/567/682/696` | `codegen_async_park.c:2021/2164/2272/2517/2588/2958/3369` | 2 |
| `cannot send/receive this value on/from a channel: …` (5 forms) | `vm_ops_chan.inc:116/168/257/369/433/543` | checker-rejected natively (the crossing table) | VM-only |
| `cannot open a Domain: …` (3 forms) | `vm_ops_async.inc:172/211/231` | emitted `codegen_async_domain.c` (the count form) | 2 |
| `sleep requires a duration of 0..2^32-1 ms` | `vm_ops_async.inc:109` | none — unchecked cast (F5) | VM-only (a hole) |
| `timeout requires a duration of 0..2^32-1 ms` (select) | `vm_ops_async.inc:641` | emitted check | 2 |
| `@extern: no binding %d`, `an '@extern'/'@native' call cannot be reached here …`, `call requires a compiled program` (×4), `function/method '%s' expects %d argument(s), got %d`, `%s has no method '%s'`, `returning a %s is not supported`, `scope mark/rewind: bad slot`, `internal: … non-Array …` (9) | `vm_ops_call.inc`, `vm_ops_tensor.inc`, `vm.c` | unreachable natively (the checker or the emitter rejects first; depth is the C stack) | VM-only, internal |
| `cannot parse int()/float() from string`, `cannot convert to …`, `… requires a list/set/File` (arg-kind checks in natives) | `native.c` (~25 sites) | unreachable (statically typed) | VM-only, checker-less path |
| `sock_*`/`tls`/`listen()`/`connect()` argument and failure wordings (~25) | `native.c`, `vm_ops_io.inc` | `cgsock.h`, `cgtls.h`, emitted | 2 (NOT probed: need a peer) |
| `the task failed with no detail recorded (error %d)` | `vm.c:3589` | the plain `velo_cgfault`/bare `*velo__err =` latch prints `runtime error` with no colon-half (`codegen_driver.c:210/218/224`) | 2 shapes of "no message" |
| **TEXTLESS native latches** (the F6 class): `range()` step 0 (`codegen_stmt.c:1020-1027` sets the code by hand; VM `vm_ops_list.inc:90`), a dynamic Array shape outside 1..`VELO_ARRAY_MAX_LEN` (`cgarray.h:112` bare `velo_cgfault`; VM value-baking `vm_ops_tensor.inc:61/70` — #367's "invalid dynamic-shape mint message"), every other bare `velo_cgfault`/`velo_cgrt_fault` site | VM text, no native text | **CLOSED** (F6 + #575): census rule 4 fails on a textless latch not allow-listed |
| `sock_read`'s bad-max message in its `str ! IoError` form always says `sock_read` (#367's second residue; `vm_ops_io.inc:371/682` `%s() max must be positive`) | VM | `codegen_async_park.c:2517/3369` | 2, AGREE (S1: probed with `listen(0)`, no peer needed; pinned `fault_position_sock_read[_bytes]_bad_max`) |

**Already on one path:** DEADLOCK (both read the table), every `format()`
wording (#534 moved the spec grammar into `formatlang.c` for both), the
`int_ops.h` checked arithmetic (shared, no wording — INT64_MIN // -1 and
`a * 2` overflow probes agree with no fault), the refinement predicate
(the checker folds it on both). Everything else is two copies.

### 2.3 Position: who stamps what today

| Position class | VM | Native | Agree? |
|---|---|---|---|
| plain statement, any nesting depth (if/elif/while/for/defer/Domain/coop body) | the statement's row | the statement's jump edge | yes (probes) |
| multi-line statement, continuation-line fault | the statement's FIRST line | same (one site per node) | yes |
| expression inside a container literal, ctor arg, f-string, tuple | the statement | same | yes |
| nested sync call / struct method / return expression | callee's statement | same (innermost edge first) | yes |
| dunder `__eq__`/`__hash__`/`__str__` (literal, insert, `in`, dict read, print, str(), f-string, nested) | the dunder's statement (#416) | same | yes — **#366 and #463 are fixed** |
| generator body, `yield` expression, `yield from`, eager collect | the generator's statement (#360) | same (`emit_gen_head_fault_site` + yield edge) | yes |
| spawned child awaited (`await h`, `select`), cancelled by deadline | `awaited task failed` at the await, after the child's position-less `the Domain's deadline expired` line (#13 S4) | same | yes |
| sync call of an async callee | callee's statement | adopted from the future | yes |
| defer body (normal exit), errdefer body (fail edge) | the defer-body statement | same (#421 stamp) | yes |
| a faulting statement whose armed defer then faults | the first fault's statement | same (first-wins) | yes |
| macro expansion | the `@mac()` statement | same | yes |
| `match` scrutinee / `if` / `while` HEAD | the head's statement | arm statement / caller / nothing | **no — F1** |
| lambda body | none | the calling statement | **no — F2** |
| fused recv loop | the recv statement | the `while` | **no — F3** |
| method call on None | the call | body line, or no fault | yes (#552) |
| deadlock | position-less | position-less | yes (by design) |
| OOM | positioned | position-less when no latch is bound; a SIGSEGV outside `velo_cgalloc` | not probed (parity.sh:686-697 measured it) |

---

## 3. The divergence hunt

### 3.1 Method

`gen_probes.py` crosses 16 expression operations with 36 contexts and 4
statement ops with 10 contexts (616 programs; the script emits 688, the 72
`parse_int`/`parse_float` probes are `T ! ValueError` unions, not faults,
and are excluded); `hand/` holds 45 shapes the
generator cannot express (the #509 recv loop, #463's set literal, error
unions reaching `main`, a faulting `__str__` during the main-error render,
deadlock, a Domain deadline cancel, a child faulting in its `return`,
defer-on-fault-exit, errdefer, dunders through `!=`/`in`/dict read/nested
render, `match` with assigning/returning/failing arms, `if`/`while` whose
faulted condition takes a returning arm, `sleep` out of range, INT64_MIN
arithmetic, `open()` errors, generator depth). Every probe forces its
operand through a runtime call (`n: int = zero()`) so the checker folds
nothing. One program per probe, so a fault masks nothing else.

Operations: index (list, str), key, `//`, `%`, float `/`, `<<`, `**`, None
field get/set, `pop()`, `remove()`, `xs[i] = v`, `ord`, `chr`, `split("")`,
slice step 0, `format()` spec, `recv`/`send`/`close` on a closed channel.
Contexts: top, call, return expr, method, `__eq__`, `__hash__` (set literal,
dict insert), `__str__` (print, str()), generator (yield expr, body, yield
from), spawn+await, sync-async, select, defer (main, helper), Domain body,
macro, list/dict/set/tuple literal, ctor arg, multi-line, continuation
call arg, if/elif/while condition, for iterable, match scrutinee, f-string,
nested loop-if-while, coop for, lambda.

`tools/parity.sh` compares stdout, exit status and the first
`velo: … runtime error` stderr line. The `velo: error:` line (main's error
half) is outside its grep, so the six error-union probes were re-run through
a scratch copy whose grep is widened to `^velo: ` — all six agree (the
`__str__` text, the faulting-`__str__` degrade to `#Bad`, the opaque
`#RefineError`, `ValueError` from `int()`).

**Counts:** 661 programs; 588 agree; 33 DIVERGE; 40 decline. Of the 40,
15 decline on BOTH (10 `recv` shapes the checker rejects, 2 f-string probes
with a quoting mistake, 3 hand: `in`/`==` on `List[K]` unsupported, a
refined-value assignment) and 25 are NATIVE-only declines the VM runs and
faults: 10 CAPTURING lambdas (`codegen_gate_stmt.c:907`) and 15 `recv` in
expression position. Those two contexts are therefore UNPROBED natively;
F2's evidence is the 5 capture-free lambdas.

### 3.2 Results that agreed (the rule both already implement)

Every agreeing probe reports the same `line:col` on both backends, and that
position is always the START of the innermost STATEMENT whose evaluation
raised the fault, in the frame that raised it:
- a continuation-line sub-expression (`multiline`, `call_arg_cont`) names
  the statement's first line on both;
- `defer` bodies name the defer-body statement (12:9), not the `defer:`
  line, on both; an errdefer on the fail edge likewise;
- `coop for` / Domain bodies name the body statement (14:13 / 13:9);
- all 22 dunder shapes name the dunder's own statement, including `__hash__`
  through a set LITERAL (`hash_set_463`: 13:9 on both — the #463 report is
  stale since #416) and `__str__` nested two renders deep;
- generators name the `yield`/body statement, through `yield from` and an
  eager `xs: List[int] = g()` binding alike;
- a spawned child's fault is `awaited task failed` at the AWAIT on both
  (`spawn_await` 20:9, `select_await` 20:9, deadline cancel 13:9), and a
  sync call of an async callee names the CALLEE's statement on both,
  including a fault in its `return` expression (`child_return_expr` 11:5 —
  the "return-expression residue" comment at `codegen_async_park.c:953`
  is stale: `lower_return_fault_site` stamps it);
- two faults in one statement: first-wins on both (`index out of range`);
- macro expansions name `@mac()` (18:5 on both).
- messages: byte-identical on all 588 (the two-copies census of §2 holds
  for every row a probe reached).

### 3.3 The divergences found (six root causes)

**F1 #549 — native blames a head fault at the first observing edge.**
20 probes (`*__match_scrut` ×15, `match_scrut_assign`, `match_scrut_fail`,
`if_cond_eq_ret`, `if_cond_eq_ret_call`, `while_cond_eq_ret`;
`recv_closed__match_scrut` agrees because the park re-derives its site). The native
model records the site where the latch is OBSERVED
(`codegen_stmt_lower.c:2146-2161`); a statement's head is evaluated before
its nested statements, whose own edges fire first (an assigning arm →
the arm's line), and an exempt `return`/`fail` (`codegen_stmt_lower.c:2033`)
leaves with no stamp at all (→ `velo: runtime error: …` with no position in
`main`; the caller's call statement from a helper). The generator walker
already solved this for itself (`emit_gen_head_fault_site`,
`codegen_async_gen.c:486`, 8 callers). `if 10 // n > 0` agrees only
because the fault's zero result makes the condition false.

**F2 #550 — the VM has no position inside a lambda.** 5 probes (capture-free
lambdas; capturing ones decline natively). `lco` (`compiler.c:1225`)
inherits `cur_mod` but not `cur_line`, so `record_position`
(`compiler.c:519`) never fires for the lambda chunk. Native names the CALL
statement (`v: int = fn(1)`, 12:5): the body is a plain C function with no
sites of its own. Inheriting `cur_line` would NOT converge: the VM would
then name the DEFINITION statement (11:5; `compile_lambda` runs from
`compile_expr`, `compiler.c:2676`) — measured by the review. Which
statement wins is DEC-544-1's lambda sub-choice.

**F3 #551 — the fused recv loop names the `while`.** 3 probes
(`recv_loop_509`, `recv_loop_bare`, `recv_closed__nested_loop_if`).
`CG_STMT_LOOP_RECV` (`codegen_async.c:412`, `codegen_async_branch.c:504`)
emits the loop and its first statement as one park (`emit_async_recv_loop`
`codegen_async_park.c:4324` → `emit_async_recv_park_into` `:3882`); the
closed-drained fault at `:4007` bails through `emit_fault_bail_goto`
(`codegen_async.c:729`) with the cursor still at the `while`. A recv under
an `if` in the loop, in a `for`, or standalone agrees. This is #509 item 2.

**F4 #552 — a method call on a None struct receiver is unchecked natively.**
2 probes. Only the protocol dispatch path checks the receiver
(`codegen_struct.c:1633-1647`; `codegen_feature.c:955-972` documents it);
a plain struct call runs the method on NULL self: `method_on_none_stmt`
RETURNS 1 natively (stdout `1`, no fault) where the VM faults
`cannot call method 'go' on a None value` at the call (`vm_ops_call.inc:539-547`);
with a field read in the body native faults `field access on None` at the
BODY's line. Three axes: behaviour, message, position.

**F5 #553 — `time.sleep(d)` out of range hangs natively.** 2 probes. The VM
range-checks (`vm_ops_async.inc:106-109`); native casts `(uint32_t)`
(`codegen_async_park.c:412`), so `-1` sleeps 4294967295 ms. The Domain
deadline's twin check exists on both and agrees.

**F6 #554 — a textless native latch.** 1 probe (`range_step_zero`, found by
the review). `for i in range(0, 5, n)` with a runtime 0: native prints
`velo: …:11:5: runtime error` with NO message (`codegen_stmt.c:1020-1027`
sets `*velo__err` by hand), the VM `range() step must not be zero`
(`vm_ops_list.inc:90`); no `faultmsg.h` row exists. The same class, not
probed: `cgarray.h:112`'s bare `velo_cgfault` for a dynamic Array shape
(#367's named residue) and every other bare latch — §2.2's last rows.

### 3.4 The shared-wrong-answer class (parity cannot see it)

- **AWAITED_TASK_FAILED hides the child's fault** on both backends: the
  message and position of a child that faulted under `spawn … await h` are
  replaced by the generic wording at the await. The VM logs the child's
  text through the scheduler (`[CRIT] … Error 1304: division by zero`,
  without a position); native logs nothing. Both exit 1. Absolute
  expectation today: none pins the child's own line. → DEC-544-5.
- **Exit status is 1 for every code** on both (`main.c:1446`,
  `codegen_driver.c:227`), so parity cannot see a CODE divergence
  (`VELO_ERROR_CHAN_CLOSED` vs `LANG_RUNTIME`, `REFINE`, `FUTURE_BROKEN`);
  only the harness's code driver (gitea #50 D1) does. → DEC-544-6.
- **OOM**: native position-less when no latch is bound (`cgobj.h:88`), a
  SIGSEGV with EMPTY stderr for an allocation outside `velo_cgalloc`
  (`tools/parity.sh:686-697`, measured there), the VM positioned or
  `velo: error: out of memory`; not probed here (needs a cap). Out of this
  round's scope: it is #45's allocation-path work, not a wording.
- **`format(): value must be int, float, or str`** and the ~45 other VM-only
  wordings in §2.2 are unreachable natively because the checker rejects the
  program first; they are the checker-less path's text, not a divergence.

---

## 4. The target design

### 4.1 One message table (S1, S3)

`faultmsg.h` stays the one copy, in two halves:
- **Fixed rows** as today (`velo_lang_fault_text`). The VM's 185 + 63
  `snprintf(msg, …, "<literal>")` sites that spell a row become
  `snprintf(msg, cap, "%s", velo_lang_fault_text(VELO_LANG_FAULT_X))` (or a
  `vm_fault_kind(rc, kind)` helper that sets both `rc` and `msg` in one
  call — the twin of `velo_cgfault_kind`). `native.c` sites get the same
  through `ctx->msg`. Emitted text is unchanged, so the corpus proof of
  §6 holds. `AWAITED_TASK_FAILED`'s four native `velo_cgmsg("awaited task
  failed")` sites switch to the row (they bypass it today).
- **Value-baking rows** (DEC-544-2; LANDED in S3 as `_FMT` literal macros
  rather than a lookup function — see Current state): the table gains
  `velo_lang_fault_fmt(velo_lang_fault_kind_t)` — the SAME enum, new rows
  after the fixed ones — returning a `printf` format whose arity is fixed
  per row (`VELO_LANG_FAULT_RESHAPE_COUNT` = `"reshape must preserve the
  element count: the source holds %lld, the requested shape holds %lld"`,
  `…_METHOD_ON_NONE` = `"cannot call method '%.*s' on a None value"`,
  `…_DOMAIN_OPEN_LIMIT`, `…_RANGE_STEP_ZERO` and `…_ARRAY_LEN` (F6's class), the six deadline forms, the socket
  forms; the two TRAP rows and `GEN_DEPTH` are SETTLED as fixed rows by
  S1, which moved the VM onto them). Both sides format through it: the VM with `snprintf`, native
  with `velo_cgmsgf(velo_lang_fault_fmt(k), …)` or, for compile-time-known
  values, the EMITTER formats `velo_lang_fault_fmt(k)` into the literal it
  emits (so the emitted C still carries a plain literal: no runtime cost
  and no new dependency in the generated code).
- **VM-only rows** (`sleep` range → `SLEEP_RANGE`, a new native check =
  F5; `METHOD_ON_NONE` on the plain-struct path = F4) are the holes the
  table makes visible: a row with a VM site and no native site is a
  census finding, enumerated by a script (`tools/faultmsg_census.sh`,
  S2) that greps both sides per row and fails on a row only one side
  reads — the structural replacement for #367's "verified by hand".
- The ~45 VM-only internal/checker-less wordings (§2.2) are NOT moved: they
  are unreachable from a checked program on either side; the census script
  lists them as `VM-only (checker-less)` so they stop looking like drift.

### 4.2 One position rule (F1-F3, S2)

Stated once in `docs/lang/README.md` (the "faulting statement's own
position" sentence exists; it becomes normative) and in `faultmsg.h`'s
header: **a fault names the START of the innermost STATEMENT being executed
in the innermost velo frame that is running, in the file that statement is
written in.** Corollaries both implement:
1. a statement's HEAD (scrutinee, condition, iterable, `with` expression)
   belongs to that statement, never to an arm/body statement or to the
   caller (F1: native stamps right after head evaluation, exactly
   `emit_gen_head_fault_site`; the head stamp alone covers every probe —
   first-wins means an exempt `return`/`fail` reached afterwards finds the
   slot taken, so the exempt edges need NO stamp of their own, and
   `return_needs_fault_site` (`codegen_stmt.c:2714`) is unchanged);
2. a lambda body names the statement that CALLS the lambda (DEC-544-1's
   sub-choice (a); native today). F2's VM fix is then: at `done:`, a frame
   whose chunk has no position table falls back to the CALLER frame's row
   at its saved pc — not `lco.cur_line`, which would name the definition;
3. a fused shape (recv loop, `with open` desugar, a `for` over a
   generator) names the statement the SOURCE shows, not the shape's root
   (F3);
4. an implicitly-run dunder names its own statement (#416, done);
5. an awaited child names the await with the generic wording, and the
   child's own line is printed FIRST by both (DEC-544-5 (b), S5 done);
6. macro expansions name the invocation statement (done);
7. position-less is legal ONLY for the deadlock and the latch-less OOM
   (`velo_cgalloc_die`); the non-`velo_cgalloc` SIGSEGV is #45's, not a
   position rule.

Implementation shape: native keeps the statement-site table and adds the
head stamp; the VM keeps the statement row table. No shared site-id scheme
is needed — both already key on the statement NODE's `line:col`, and the
pin (`assert_fault_position`) already asserts the VM's and native's are the
same numbers. A shared site-id table would only buy a cross-check of the
emitter against the compiler, at the cost of a new emitted artefact; not
recommended (DEC-544-4).

### 4.3 One renderer (S4)

LANDED as below (§1.2's "Rendering" bullet is the pre-S4 census); main's
error half got its own `velo_lang_main_error_print` (same renderer, `error`
label).

`diag_print_labeled` (`diag.c:146`) is already the VM's one spelling. The
native driver (`tests/system/codegen_driver.c:203-224`) and `cgobj.h:88` and
`cg_engine.c:103` spell it four more times. S4 makes the emitted driver call
`velo_lang_fault_print(stderr, site->path, site->line, site->col, msg)`
(the function is in `velo_lang`'s diag.c, which the driver already links
through the runtime library) and gives the message-less case one spelling
(`velo_lang_fault_print` with `msg == NULL` → no colon half, replacing the
driver's two bare forms). `velo_cgalloc_die` and the deadlock report call it
too (`path = NULL, line = 0`). Then `parity.sh`'s comparison is of two
calls to one function, and a renderer change cannot diverge. Two in-tree
comments say the driver CANNOT reach `velo_lang_fault_print`
(`include/velo/lang/diag.h:162-167`, `tests/system/codegen_driver.c:197-202`);
both are stale since `velo_cg_run_task` moved into `velo_lang`
(`src/CMakeLists.txt:206/273`) — S4 retired them.

### 4.4 The sub-VM boundary (S2; DEC-544-3)

The VM copies position AND message out of every nested `vm_state_t` by hand
(four sites, §1.1). S2 folds them into ONE helper
`vm_sub_fault_propagate(vm, &sub.diag, msg, cap, &latched)` (today's
`gen_pull_fault_propagate` is it; `vm_dunder_fault_where` + `vm_keyed_drain`
+ `vm_render_fault_latch` are its three re-spellings). The rule the helper
encodes: the inner position wins when it has one (`line != 0`); the outer
frame's row is the fallback. That is also what native's first-wins slot does.

---

## 5. Risks

1. **Emitted-text drift under S1.** Routing the VM through the table must
   not change a byte of emitted C or of either backend's stderr. Proof: the
   corpus run (§6) and the 588 agreeing probes re-run.
2. **A format row with the wrong arity** is a `printf` UB on both sides at
   once (a shared wrong answer). `velo_lang_fault_fmt` rows carry a
   `_Static_assert`-checked arity macro and `__attribute__((format))` on the
   VM helper; the census script checks every call's argument count.
3. **The head stamp changes which statement an EXISTING pin names** where
   native was wrong and a pin was written against native. Every
   `assert_fault_position` row asserts the VM's numbers first, so a pin
   that passes today already agrees with the VM; the 157 rows are re-run.
4. **Exempt-edge stamping must not re-attribute a fault that already has a
   site**: first-wins protects it, as for every other stamp.
5. **The recv-loop cursor (F3)** is one of five fused park shapes; the fix
   must be the cursor, not a one-off site, or the next fused shape repeats
   #509.
6. **F4's None check adds a branch to every struct method call** whose
   receiver can be None; the checker's nullability (a `None`-typed binding)
   bounds it — a receiver proven non-None gets no check.
7. **DEC-544-5 (printing the child's line)** changes stderr for every
   faulting spawned child on both backends; parity sees it only after both
   implement it in the same commit.
8. **The VM's `msg` buffer and native's `VELO_CG_FAULT_MSG_MAX` are both
   160**; a value-baking row longer than that truncates identically on both
   (the sizes are already pinned equal by `cgrt.h:158-161`'s comment); the
   census script asserts the longest fixed row fits.

---

## 6. Proof plan

- **Corpus identical (S1, S4).** VM stdout+stderr and `--emit-c` over every
  `examples/`, `apps-velo/`, `modules/`, `bench/` and `tests/lang_cases/**`
  program, parent vs slice: byte-identical (the #412 S3c-1 / #533 S1
  procedure, 5497 programs).
- **Every hunt probe agrees after the fix.** The 660-probe corpus re-run
  with `parity.sh` + the widened-grep copy: 0 DIVERGE, the 40 declines
  unchanged. The generated corpus is regenerated by `gen_probes.py`, so it
  is a one-line re-run, not a checked-in artefact.
- **Pins with absolute expectations.** F1-F6 add
  `tests/lang_cases/codegen/20_fault_positions.velo` with one `@case` per
  context class of §2.3 (head-fault with assigning arm, with returning arm,
  in a helper; lambda body; fused recv loop bare and nested; method on None
  returning and field-reading; `sleep` out of range; `range()` step 0) pinned by
  `assert_fault_position` (VM line = native line = the needle's line) and
  by `@case` parity rows. #366/#463 close against the 22 existing dunder
  rows plus `hash_set_463` as a parity row.
- **Plants (teeth, `tools/teeth_run.sh`).**
  - S1: change one `faultmsg.h` row's text; EVERY pin of that kind must
    fail on BOTH backends (proves both read it). Revert one VM site to a
    literal and change the row: parity catches it.
  - F1: drop the match head stamp; `fault_position_match_head_assign`
    fails natively (names the arm).
  - F2: drop the caller-frame fallback at `done:` (a frame whose chunk has
    no position table is reported with no position); the lambda pin's VM
    half fails (VM position-less, native at the call statement).
  - S4: re-add a driver `fprintf`; the renderer plant (a changed label)
    diverges in parity.
  - Census script: add a VM-only literal; `tools/faultmsg_census.sh` fails.
- **parity-asan** on every new pin (none of these slices allocates, but
  F4's None path changes a call sequence).

---

## 7. Slice plan

| Slice | Content | Size | Gates on |
|---|---|---|---|
| **F1-F6** | #549 (native head stamps; deletes the stale `codegen_async_park.c:948-953` comment), #550 (VM caller-frame fallback for a table-less chunk), #551 (recv-loop cursor), #552 (plain-struct None receiver check), #553 (`sleep` range check, new row), #554 (`range()` step row + the textless-latch sweep). Each a standalone small commit with its pins and a NEWS bullet. F1 is the largest (three statement kinds, sync + async walkers). #366/#463 close now with one parity row each. | Small each (F1 medium-small) | F2: DEC-544-1's lambda sub-choice; the rest none |
| **S1** | The VM reads `faultmsg.h`: a `vm_fault_kind()` helper, ~95 fixed-wording sites in `vm.c`/`vm_ops_*.inc`/`native.c` rerouted (the 31 OOM sites through one helper), native's four `awaited task failed` literals onto the row. No text change. #367 closes. LANDED as `vm_fault_text`/`nat_fault_text` (text only; the code stays the caller's, since a row is not a code: OOM vs runtime). | Medium (one lane; mechanical, net negative) | none |
| **S2** | ONE position rule in `docs/lang/README.md` + `faultmsg.h` header; `tools/faultmsg_census.sh` (rows vs sites on both sides, VM-only list); the sub-VM propagate helper folded to one (`vm_sub_fault_propagate`); the census script also lists every TEXTLESS native latch (F6's class). **The rule as a PLAN TABLE both backends read: DONE as gitea #563 S5 (`fault_plan.c`, 2026-10-16; the F1-F3 fixes are its rows — the head row, the lambda row, the recv statement's own row).** | Small | DEC-544-1, DEC-544-3 |
| **S3** | DONE (as `_FMT` literal macros, §8 DEC-544-2). Value-baking rows (`velo_lang_fault_fmt`, arity-checked) and both sides' formatted sites on them (TRAP and GEN_DEPTH stay fixed rows: S1). | Small-medium | DEC-544-2 |
| **S4** | The shared renderer: the emitted driver, `velo_cgalloc_die`, the deadlock report and `main.c` all call `velo_lang_fault_print`; `parity.sh`'s grep unchanged. | Small | none |
| **S5** DONE | Rulings: DEC-544-5 (b) (print the child's own fault line on both, done); DEC-544-6 (a) keep exit 1 — no code, exit-by-code filed as #576 for 0.2.0. | Small | the rulings |

F1-F6 land BEFORE S1 as standalone commits (they change stderr or
behaviour, so they stay out of S1's no-change proof). S1 and S4 need no
ruling and can run in parallel lanes (disjoint files: S1 is `vm.c`/`.inc`/
`native.c`, S4 is the driver + two headers + `main.c`).

---

## 8. DEC list (for the user)

**RULED 2026-10-14: the user took every recommendation below** — DEC-544-1
(a) with lambda (a), DEC-544-2 (a), DEC-544-3 yes, DEC-544-4 (a), DEC-544-5
(b), DEC-544-6 (a) (exit-by-code filed for 0.2.0).

**DEC-544-1 — The position rule.**
- (a) "The innermost STATEMENT being executed in the innermost running velo
  frame" — today's de-facto rule for all 588 agreeing probes, with the head
  corollary (F1), the lambda corollary (F2) and the fused-shape corollary
  (F3) making native and the VM agree where they do not.
- (b) Sub-expression positions (the faulting OPERATOR's column). Both sides
  would change: the VM's table becomes per-instruction, native's helpers
  would need a site parameter (the comment at
  `codegen_stmt_lower.c:2146-2153` about the cgrt.h/cgobj.h helpers
  explains why that was rejected).
- Lambda sub-choice (F2): (a) a fault in a lambda body names the statement
  that CALLS the lambda — native today; the VM falls back to the caller
  frame's row for a table-less chunk. (b) the lambda's DEFINITION
  statement — native would have to stamp sites inside lambda bodies, which
  are plain C functions with no cursor of their own.

**Recommend (a) and lambda (a):** zero change for every agreeing program;
(b) costs a per-call site parameter on ~30 header helpers; lambda (b)
costs a site table for every lambda for a position that is less useful
than the call's.

**DEC-544-2 — Value-baking rows in the table.** *LANDED differently in S3:
`_FMT` string-literal macros in `faultmsg.h`, not a `velo_lang_fault_fmt(kind)`
lookup — a literal keeps -Wformat's arity and type check at every VM, runtime
(`velo_cgmsgf`) and emitter (`cx_textf`) site, which a returned pointer
would lose. Same substance as (a): one source per wording, fixed arity, both
backends format through it.*
- (a) `velo_lang_fault_fmt(kind)` printf formats with a fixed arity per row,
  both sides format through them (§4.1).
- (b) Keep per-site formats, verified by the census script only.

**Recommend (a):** (b) leaves ~25 two-copy formats to drift the way #534's did.

**DEC-544-3 — The sub-VM boundary keeps the inner position.** The VM's four
boundary copies already prefer the inner position when it has one and the
outer call site otherwise; native's first-wins slot does the same. Make
this the written rule (one helper) rather than four spellings.

**Recommend yes.** It is what every dunder and generator probe shows today.

**DEC-544-4 — A shared site-id scheme?** (a) No: both key on the statement
node's `line:col`, which the pins already compare. (b) Yes: the emitter and
the compiler number sites from one pass over the AST and the pin compares
ids. **Recommend (a):** (b) adds an emitted artefact for a cross-check the
existing pin already performs.

**DEC-544-5 — A spawned child's own fault line.** Today both print only
`awaited task failed` at the await (the VM also logs a `[CRIT]` line with no
position). (a) Keep. (b) Both print the child's own `velo: <pos>: runtime
error: <msg>` line FIRST, then the await's line; `parity.sh` compares the
first `velo:` line, so this changes what it sees for every faulting child.
**Recommend (b)**, in S5 with both backends in one commit: the user sees the
real fault, and native already carries the child's site+message in its
future (`velo_cgfuture_fail`).

**DEC-544-6 — Exit status by error code.** Both exit 1 for every fault, so
parity cannot see a code divergence. (a) Keep 1 and rely on the harness's
code driver. (b) Exit `1` for `LANG_RUNTIME`, `2` for a channel-closed /
refine / broken-future code, `3` for deadlock — on both, from one table
column. Note that exit 1 for a fault is indistinguishable from `return 1`
(#271): that is exactly what hid F4 (`method_on_none_stmt`, rc=1 on both
with no fault natively). **Recommend (a) for 0.1.2** (a user-visible
contract change; file it for 0.2.0), with the code-driver pins extended to
every kind in §2.1.
