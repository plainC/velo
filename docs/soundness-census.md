<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Checker soundness census (gitea #1873)

## Current state (2026-12-04): census 1 done, about 340 probes + 300 fuzz seeds; 8 issues filed (#1874, #1875, #1876, #1878, #1879, #1881, #1886, #1887); the pre-expansion class closed, #1881 by design; census 2 (section 5, about 90 probes of the rows census 1 did not reach) and census 3 (section 6, served resources and the limits table) found no new hole; F16 (#2084, a default reading the caller's locals) found and closed 2026-12-10; F17 (#2106, two carried roots in one call) found and closed 2026-12-11; F18 (#2108, a protocol slot compared by its annotations' top lexeme only) found by the nightly's UBSan run and closed 2026-12-11

The living map of where the shared checker could ACCEPT a program that then
runs wrong: a crash, a VM/native divergence, a memory error under ASan, a
mutation of a frozen value, a stale hash, a value escaping its region, a
handle used after its move. About 37% of NEWS's breaking changes were fixes
of this class; each one found later breaks more user code, so the census
hunts them first.

**Result of census 1.** Every row of the language's own soundness rules
(mutability and frozen facts, aliasing, handle moves, effects, optional
flow, Array views, generics, numeric faults) refused every violation probed
through every carrier listed below, and every accepted probe agreed between
the backends (ASan clean where checked). The holes found sit at one seam:
**a limit a BACKEND enforces that the checker does not**, so the checker
accepts a program that one backend refuses at its own compile step or
lowers wrongly (#1874, #1875). The refused probes are pinned, one case per
carrier, in `tests/lang_cases/typecheck/soundness_census.velo`
(`test_lang_typecheck_soundness_census`).

**Next census reads:** section 4 (open rows) and the end of section 5,
then section 2 for the carriers a new construct must be added to.

## 1. Method

- A probe is one small program that commits one violation through one
  carrier (a lambda, a comprehension, a generic, a protocol slot, a yield,
  a `parallel for`, ...), or a combination of carriers.
- Each probe runs, caged (`systemd-run --user --scope -p MemoryMax=3G -p
  MemorySwapMax=0`, the clock outside), on the VM (`velo --quiet`),
  through `tools/parity.sh` (emit, compile, run, diff), and on the VM of
  `build-asan/` (rows that stress memory also through
  `tools/parity-asan.sh`, the native side under ASan).
- A probe the checker refuses is a candidate PIN; a probe it accepts is
  classified: **CRASH** (a signal or ASan report), **DIVERGE** (parity exit
  5, or one side refuses at its own compile step while the other runs),
  **MEMORY** (ASan, either side), **SEMANTIC** (both agree on a wrong answer,
  or neither backend runs an accepted program), or clean (parity 0, or a
  native decline with the VM running it).
- `tools/fuzz.sh --flow all` (the checker-soundness family: handle moves,
  refined locals, defer bodies, labelled jumps, shadowing lambdas, a
  quarter of the programs deliberately illegal) ran 300 seeds from 900001:
  no wrong acceptance, no wrong diagnostic, no parity finding.

The probe programs and the runner of census 1 are kept outside the tree
(the orchestrator's `notes/sound1-probes/`); the pins are the durable part.

## 2. The invariant table

One row per soundness rule: where it is enforced, every carrier census 1
probed through it, and the verdict. The Probes column counts the 306
probes that map to a row; the rest exercised backend shapes (long
identifiers, generators, request channels, spawned function values). "Pinned" names the test function of
`test_lang_typecheck_soundness_census.c` holding the refused probes (the
rows' own feature files hold far more).

| Row | Enforced in | Carriers probed | Probes | Verdict | Pinned |
|---|---|---|---|---|---|
| Mutability / frozen facts | `typecheck_frozen*.c` (`_door`, `_borrow`, `_generic`), `typecheck_stmt_assign.c` | `sort`/`reverse`/`+=`/slice store/`del`/`clear`; `zip`, `enumerate`, `reversed`, `values()`, `items()`; `max(key=)`, `min`, `pop`, Dict `pop`, `setdefault`, index read; conditional join; tuple element; List and Dict comprehensions; `.copy()`, `sorted`, a slice; `extend`, `insert`, `update`; struct constructor, field store, index store, Dict store; a borrowing return; a const (copied at every use) | 52 | closed | `test_census_frozen`, `test_census_aliasing` |
| Aliasing of `mut` values | `typecheck_frozen_door.c` (D9), `typecheck_frozen_borrow.c` | struct alias, List of one struct twice, tuple / Dict value / channel / spawn argument holding a struct, lambda capture, generator, a callee storing into a holder (`put(g, r)`), `mut self` after a share, iteration while appending / removing / clearing (Dict and Set fault on both backends) | 36 | closed (agreed aliasing semantics) | `test_census_aliasing` |
| Array / Tensor views | `typecheck_frozen.c` (via `ast.c`'s `velo_ast_tensor_slice_is_rows`, `velo_ast_call_names_tensor_view`) | row index `a[0]`, row range, `reshape`, `transpose`, `slice`, a chain of views, a mut argument, a mut binding, a store through it, a parameter's view, a returned view, a view in a List / Dict, `self`'s member, a lambda, a conditional join | 22 | closed (the `parallel for` arm is #1874) | `test_census_array_views` |
| Effects (`parks`, `mutates`) | `typecheck_effects.c` | List / Dict / tuple / sum-variant / protocol-slot / field-default / returned closure; a method value; `__eq__` / `__hash__` / `__str__` calling one | 15 | closed | `test_census_effects` |
| Parking function values (FX3) | `typecheck_effects.c`; native `codegen_*` spawn entry | plain, capture, List of values, a parameter, a field, a Domain child, a conditional, a `while` condition, a method parameter, a returned closure, a forwarding lambda, a generator (refused) | 18 | closed: parity 0 or a named decline | `test_census_parks` |
| Handle moves and crossings | `typecheck_handlemove.c`, `typecheck_place.c`, `typecheck_tlsctx.c` | an alias, a List / tuple / generic box / struct field argument, a loop, a call returning one twice, a channel element; double `close`, write after close (agreed runtime fault) | 15 | closed | `test_census_handles` |
| Region / arena escape | `escape*.c`, `placement.c` (and the native region model) | loop strings into an outer List, structs into a Dict, a `mut` parameter filled in a loop, a generator's built strings, closures over loop locals, a recursive list, spawn results, channel receives, field overwrites, slices, a Domain body, `break` with a kept value, Dict / Set / tuple stores, optional str fields | 20 | closed: parity-asan clean | none (no refusal to pin) |
| Optional / None flow | `typecheck_optional.c`, `typecheck_flow.c` | a `P \| None` struct read (a field access on None is an agreed runtime fault: `P \| None` IS `P`), List elements, `d.get`, defaults, returns, narrowing undone in a loop / by a store / a lambda / a match capture / `and` / `or` / a walrus, a generic, `str` / `==`; scalar optionals unproven (refused); optional struct Set elements / Dict keys (#1862, faults agree) | 36 | closed | `test_census_optional` |
| Sums and match | `typecheck_stmt_pattern.c` (`capture_names_type`, `tc_refuse_early_irrefutable_arm`), `typecheck_flow.c` | a partial match then a read (definite assignment refuses), a guard, rebinding the subject in an arm, `==` of variants, a non-exhaustive enum match, `~` on `@flags`, a 300-variant sum, a 300-arm match | 10 | closed | `test_census_generics_sums` |
| Generics | `typecheck_sig_inst.c`, `typecheck_frozen_generic.c` | an instantiation needing `__eq__`+`__hash__`, ordering, `str`, a Dict key; `sorted` of a sum; a frozen value through a generic `mut` parameter; polymorphic recursion (`f(x)` calling `f([x])`) | 8 | closed | `test_census_generics_sums`, `test_census_limits` |
| Numeric | `typecheck_call_builtin.c`, `typecheck_format.c`, the runtime helpers (`velo_lang_imul`, ...) | `+`, `*`, `-`, `abs` wrap (two's complement, defined, agreed); `//` and `%` by zero, INT_MIN // -1, float->int of NaN / inf / big, shifts out of [0, 63], negative exponent, `range` step 0, huge indices / slices, format width / precision, literal `int("...")` / `round(1e300)` (refused at compile time) | 26 | closed | `test_census_numeric` |
| Language limits | each backend's own constants (see #1875) | select arms, defer blocks, lambda captures, method parameters, loop nesting, tuple width, function-type arity, task parameters, enum / sum / struct size, generic nesting, Domain nesting, identifier length | 34 | **open: #1875** | `test_census_limits` (the limits the checker does enforce) |
| Served / shared collections | `typecheck_served.c`, `typecheck_shared.c` | a served Dict from four tasks (`+=` and a read-modify-write), a shared Dict `+=` and read-modify-write (warned), a served container or struct value (refused) | 6 | **open: #1878** | none yet |
| `parallel for` captures | `typecheck_derive_pfor.c` | an outer enum, `int \| None`, `bytes`, `char`, Tensor (rank > 1), a view call on an outer Tensor | 7 | **open: #1874** | none yet |
| Pre-expansion ordering (#1886, #1887) | `typecheck_stmt_loop.c` (`for_body_writes_loop_var`, the post-body `check_parallel_body_sync`), `ast.c` (the write set), `typecheck_macro.c` (a template's binders) | a statement macro, before and after a destructuring rewrite, a Dict key, a nested target (one and two lists deep), a coop for, a nested block; a macro in a `parallel for` body (sleep, coop loop); a result name; the other rules a macro could hide from (break / continue / return in a defer, a parallel for or a transaction; yield, await, spawn out of place; parks and mutates effects; `mut self` below; read-only dunders; generator suspension; spawn moves) already see the expanded body | 40 | closed | `test_census_pre_expansion` (and `test_tc_macro_rebinds_loop_var`) |
| Recursion depth (#1726) | `recursion_plan.c` (shared guard points) | a 200,000-deep recursive sum walk | 1 | known residue: both backends fault at the same guard point, but at different depths (the VM's frame budget against native's stack floor), so a program the VM finishes can fault natively | none |
| Default scope (#2084, F16) | `typecheck_sym.c` (`tc_default_scope_enter`), `compiler_locals.c` (`co_default_scope_enter`) | a task, method and struct field default calling a task, reading a constant, a task value, a constructor, an import alias; under a caller local, a comprehension or lambda variable, a method parameter; called, spawned, parking, generic, across modules | 6 | closed | none (no refusal to pin; `test_lang_codegen_default_scope` runs them on both backends) |
| Protocol slot signatures (#2108, F18) | `typecheck_types_proto.c` (`annotation_eq`, read by `struct_satisfies_protocol`) | a slot's return and parameter annotations: an optional's inner type, a named type's arguments (nested), a function type's parameters, `mut` positions and effects; `shared`; an Array extent (by its folded value); a generic struct's `T \| None` method; a dotted module qualifier (accepted: not compared) | 14 | closed | `test_census_protocol_slots` |

## 3. Findings of census 1

| # | Class | Shape | Issue |
|---|---|---|---|
| F1 | SEMANTIC (no backend runs it) | a `parallel for` capturing an outer enum, `int \| None`, `bytes`, `char` or a Tensor of rank > 1: `pfor_capture_kind_ok` declines silently, the VM stops with "'parallel for' is not yet supported by this backend", native declines | #1874 |
| F2 | DIVERGE | a `select` with 33 or more arms: the VM refuses at its compile step ("too many cases in a select"), native runs it | #1875 |
| F3 | SEMANTIC | 33 or more `defer` blocks in one task: the VM refuses, native declines | #1875 |
| F4 | native C does not compile | a struct METHOD with 33 or more parameters (a task's count is capped, a method's is not): the VM runs it, the emitted call drops an argument (`too few arguments`) | #1875 |
| F5 | SEMANTIC | a lambda capturing 33 or more variables: both backends refuse it at their own step ("the limit is 32"), the checker accepts it | #1875 |
| F6 | low | `[1, 2] * 2**61` grows until the memory cage kills either backend, instead of an up-front "out of memory" fault | #1876 |
| F7 | low (harness only) | two nested `for` loops whose variables share a 160-character prefix: the native loop temporaries are truncated to one name, the inner shadows the outer (correct, but `-Wshadow`, fatal under `tools/codegen_parity.cflags`) | #1879 |
| F8 | SEMANTIC (agreed lost update) | a `served Dict` read-modify-write `d[k] = d.get(k, 0) + 1` from several tasks loses updates on both backends, even on one core; the same shape on a `shared Dict` gets the "two operations on a shared collection" warning (`typecheck_shared.c`), `typecheck_served.c` now warns too (the one-statement shape, and the cross-statement shape through a local for both, typecheck_rmw.c) | #1878 |
| F9 | by design | a `mutates` function value passed as a spawn argument writes into the child's copy of its captures, so the parent never sees the writes (both backends agree; one copy per shared capture): the spawn snapshot, as for a `mut List` argument (user ruling DEC-1873-2 (b); docs/lang/ref-16, function values) | #1881 (closed: documented) |
| F10 | DIVERGE between check passes | a statement macro assigning the `for` loop variable it is given: the loop-variable rule ran before the body check, on the macro unexpanded, so the loader's check accepted what the backend's re-check refused ("runtime error") | #1886 (closed: the rule runs again on the checked body) |
| F11 | SEMANTIC | the same through a NESTED loop target (`for (a, b), c`), guarded only in the parser: accepted and run | #1887 (closed: the checked-body scan covers the nested targets' destructuring blocks) |
| F12 | rule bypass | a statement macro expanding to `sleep`, a `coop` loop or another parking construct in a `parallel for` body (the synchronous-body fence ran before the check) | #1887 (closed: the fence runs again on the checked body) |
| F13 | SEMANTIC (no backend runs it) | a `parallel for` whose result name is the enclosing loop's variable: `velo_ast_subtree_writes_name` did not count a result name | #1887 (closed: the write set counts it, and macro hygiene renames a template's result name) |
| F14 | SEMANTIC (no backend runs it) | a File or Socket (bare or in a container) passed through a spawned task's `*args` / `**kwargs`: the E1 member-column check asked only the fixed parameters; the VM faulted "out of memory" at the spawn, native declined | #1944 (closed: the `*args` List and `**kwargs` Dict are asked) |
| F15 | SEMANTIC (agreed wrong arm) | `case A:` over a sum: a type name is a CAPTURE that matches everything, so `B()` takes the `A` arm and later arms are dead; an unguarded capture or `_` before the last arm likewise (over a fallible subject, before an ok-half arm) | #1938 (closed: a struct, enum, sum, protocol or refinement name as a capture is refused with its hint; an early irrefutable arm is refused). #1959 closed the rest: a bare enum MEMBER name (`case RED:`, at any pattern depth) and an irrefutable tuple arm first are refused; #1980 an or-pattern with an irrefutable alternative (a struct pattern is never irrefutable: a struct-typed value may be None) |
| F16 | SEMANTIC (agreed wrong value) and DIVERGE | an omitted parameter's or field's default read the CALLER's locals: a caller's `helper = lambda: 99` answered for a default's `helper()` (task, method, field default; called, spawned or parking) on both backends; a task-value default `f: () -> int = helper` took the local on the VM only; a local named like an import alias (`lim = 40`) made a default's `lim.helper()` a compile error | #2084 (closed: a default is checked and compiled in its declaration scope, the checker's `sym_floor` and the VM's `local_floor` hiding every caller local; `test_lang_codegen_default_scope`) |
| F17 | MEMORY (native use-after-poison) | one call binding two roots whose `str` field a rewinding loop replaces (`f(o, p)`, both `o.last` and `p.last` carried): only the first was bound as the callee's carried receiver, so the second's field read as OUTER, and a callee handing it to a retaining `@extern` kept a pointer the next rewind poisoned (found by the #2070 adversarial review) | #2106 (closed by #2070's rule: a callee bound to two carried roots carries neither, `escape_callee.c` `uncarried_params_mixed`; escape rows `esc_rcarry_two_roots*`, parity case `extern_abi_two_carried_roots*` with a retaining `@extern`) |
| F18 | SEMANTIC (VM operand-kind abort) and UB | a struct satisfied a protocol slot whose annotations differed below the top lexeme: `-> str \| None` for `-> int \| None`, `List[str]` for `List[int]`, `(str) -> int` for `(int) -> int`, `(List[int]) -> None` for `(mut List[int]) -> None`, `Dict` for `shared Dict`, `Array[F32, 2 * 3]` for `Array[F32, 2 + 3]`, a generic `W[str]`'s `-> T \| None` for `-> int \| None`; the checker accepted and the debug VM aborted (`vm kinds lane`), and two textless OPTIONAL_TYPE annotations reached `memcmp(NULL, NULL, 0)` (UBSan, found by the nightly's `codegen_parity_ubsan` on `tui_top` through stdlib `periodic`'s `Schedule.next_after -> int \| None`) | #2108 (closed: `annotation_eq` compares the whole annotation; a dotted type's module qualifier stays uncompared, its own residue filed by main; `test_census_protocol_slots`) |

## 4. Open rows and what the next census should probe

- **Backend limits (#1875).** The class F2-F5 share: a constant in
  `compiler_internal.h` (`VELO_LANG_MAX_SELECT_CASES`, reused for defers
  and loops), `VELO_LANG_MAX_ARGS` (`value.h`), `VELO_LANG_MAX_CAPTURES`
  (`capture_plan.h`), and the native side's buffers, each checked by its backend but not by the checker. The
  fix is one table of language limits the checker enforces, with each
  backend constant static-asserted equal to its row. A new limit in either
  backend is a row of that table, never a bare `co_fail`.
- **`parallel for` capture kinds (#1874):** refuse by name, or widen the
  scalar kinds (enum, optional scalar, char, bytes).
- **Served read-modify-write (#1878):** the shared Dict's
  two-operation warning, for a served Dict.
- **Not reached by census 1:** census 2 (section 5) probed procedural
  macro output, `coop for`, `shared` transactions, `with` over a File in a
  generator, `deepcopy` of a generic sum, `reply` crossings and `@extern`
  borrows; census 3 (section 6) served resources (`serve_resource` +
  `mount`) and the limits table. Still to probe: a read-only lend at spawn
  (gitea #1820), once it is built.
- **A new construct** adds its carrier to every row of section 2 it can
  reach, with one refused probe per row in `soundness_census.velo`.

## 5. Census 2 (2026-12-04): the rows census 1 did not reach

About 90 probes, same method (section 1); the probe programs live in the
orchestrator's `notes/` tree (`sound2/probes/`). **No new hole.** Every
probe below was refused by the checker, or both backends agreed (or native
declined and the VM ran it).

| Carrier | Probes | Verdict |
|---|---|---|
| Procedural (`Stmt`/`Expr`-returning) macro output: a frozen List or struct mutated, a `for` variable assigned, `sleep`/`return`/`break` in a `parallel for`, `break` in a `defer`, `continue` outside a loop, `return` out of a transaction, a File closed then written, a spawn moving a File | 14 | refused, or an agreed runtime fault (write after close) |
| `coop for` over a generator, a List, a Dict and a channel: a frozen element mutated (refused), the List appended while iterated (agreed), the Dict grown while iterated (agreed fault), the iterated File closed in the body (both read the buffered line, then fault) | 13 | refused or agreed |
| `deepcopy` of a sum, a generic box and a List holding a File | 3 | refused |
| A `select` arm closing a handle used after the select; a File as a channel element; a `reply` of a protocol value whose holder mutates later (a snapshot on both backends) | 3 | refused or agreed |
| `shared` transactions: four tasks' read-modify-write (no lost update), a call writing inside a body, nesting, `await` in a body | 5 | correct, or refused |
| Frozen values through a generic identity, a method or protocol return, a function-value parameter, a lambda, a conditional, `max(key=)`, `Dict.get` with a default, a match capture | 12 | refused |
| Refined values through a generic box, a List / Dict element, a field `-=`, a generic identity, a tuple swap, a `for` target, a walrus | 9 | refused |
| Mutable keys: a `mut` key inserted, a Set element or Dict key mutated through `for`, `items()`, a comprehension, `sorted` | 5 | refused |
| `@extern` borrows (a C pointer into a str kept past its callee, across a loop, across the field's reassignment) | 3 | parity-asan clean |
| `with` over a File in a generator, a generator yielding a File | 4 | refused, or an agreed fault |
| Float and Unicode rendering (signed zero, NaN in `min`/`max`/`sorted`, `%`, `round`, `e`/`g` formats, case mapping) | 3 | agreed |

Two findings that are not holes: a match over a tuple of sums whose arms
cover every combination was not seen as total, so a value-returning task
ending in it was refused ("can reach the end of its body"), a false
rejection that #1995 closed (tuple-match totality). The or-pattern over a
sum's variants (`case A(n) | B(n):`) beside the other variants is refused
by design: a sum slot takes None, so it still needs `case None:`. And
#1949 replaced a toothless pin of the arm reset
(`unrefine_arm_bindings`) with one that fails when the reset is neutered.
Census 3 (section 6) probed served state beyond a Dict and the
language-limits table.

## 6. Census 3 (2026-12-04): served resources and the limits table

About 60 probes, same method; the programs live in the orchestrator's
`notes/` tree (`sound3/probes/`: `srv/`, `lim/`, `lim3/`). **No new hole.**

| Carrier | Probes | Verdict |
|---|---|---|
| A `Resource` on `serve_resource`, asked directly: storing the `Request`, its `headers` List or one `Header` into `self` | 4 | refused (an immutable parameter; a `mut req` no longer satisfies `Resource`) |
| A `Response` carrying the resource's own List back to the asker, which mutates it; the `template` mutated by the spawner after the spawn; one template behind two resources | 4 | agreed: a copy on each crossing, parity-asan clean |
| A resource holding a `served Dict`, a `Chan`, a nested resource it `ask`s; a `handle` that faults | 4 | agreed (the fault fails the call and ends the task on both) |
| `mount` over loopback (`listen(0)`, the port sent on a `Chan[int]`): four tasks posting five requests each through one resource | 1 | agreed, every update counted, ASan clean |
| The limits table (#1875) and the parser's own limits: select arms, defer blocks, task / method / lambda / function-type parameters, captures, tuple width, loop depth, expression / type / block nesting, indentation depth, operator chains, integer literals, `@flags` overflow, format widths, 300-member enums / variants / fields / arms | 34 | each a clean compile error at the source position, or run and agreed |
| Runtime depth and size: recursion a million deep (plain, mutual, method, spawned, parking), generator delegation, a deep `__str__`, `[0] * 10**11`, a `str` repeat past memory, a shift out of range | 12 | an agreed runtime fault; the native "out of memory" line lacks the VM's position (#1991) |

Still open: a read-only lend at spawn (gitea #1820), once built.
