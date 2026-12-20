<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Function effects: `parks` and `mutates` on function types (design round, gitea #920, DEC-567-9)

## Current state (2026-11-06): DEC-FX-1..8 ruled 2026-11-06 (every recommendation, §9). FX2's spelling and FX1's inference landed; FX3 is its own issue

FX3 built (2026-12-04, gitea #984 / ND-S5): a `parks` value lowers natively as a dispatch on the record's spawn entry (§8.2); a parking lambda that does more than forward to one task still declines by name.

**What this is.** A function value's type says what it takes and returns,
but not two things a caller must know: whether calling it may **park**
(suspend the calling task), and whether it may **mutate** state it captured.
Two open items need exactly those two facts:

- **#920** (a silent backend divergence, ruled 2026-11-01 "a mutation effect
  on function types, done with #567"): an implicit dunder (`__str__` behind
  `print`) calls a stored closure that grows a captured list. Natively the
  write lands; the VM runs `__str__` in a no-write-back sub-VM and loses it.
  The read-only-dunder rule (ruled 2026-10-10, docs/lang/README.md "dunders
  are read-only") already refuses a direct mutation; it cannot see through a
  function value, so the program is accepted and diverges.
- **DEC-567-9** (ruled (a), 2026-10-16): a lambda whose body reaches a
  parking callee is VM-only (p30); natively it declines at the plain-symbol
  arm. Lowering it needs the caller to know, at the call through the value,
  that the call parks.

**Proposal in one paragraph.** Every function type carries an EFFECT SET, a
subset of `{parks, mutates}`. It is inferred for every lambda and every task
used as a value, written (optionally) in a function-type annotation as
words before the arrow, `(int) parks -> int`, and ordered by inclusion:
pure <= {parks} <= {parks, mutates}, so a pure function fits an effectful
slot and never the reverse. An unannotated effect position means PURE (§3).
The read-only-dunder rule then refuses a call to a `mutates` value from an
implicit dunder (#920 refused on both backends, §5); the no-suspend rule
(`__str__`/`__eq__`/`__hash__` cannot suspend) refuses a `parks` one. A
`parks` value lowers natively as a sync-call-to-async edge with a DYNAMIC
target: the closure record gains a spawn entry (§6).

**Census (§7.1, measured by FX1's checker in warning mode, 7,846
programs, plus the 182 docstring-less vm/parser cases it cannot read, swept
separately).** 21 programs change verdict, every one a correct refusal of
an effectful value in a slot annotated without the effect: 17 lambdas that
mutate a capture (one is `43_list_growth.velo`'s
`native_list_growth_during_render`, the #920 shape) and 4 that park. Each
now writes the effect in its slots; the #920 case grows its list before the
render instead. (The design round's textual scan predicted 1.)

**Slices (§8).** FX2 the written spelling, with the type plumbing
(`sig_t.effects`, rendering, assignability, joins, `@typeof`): LANDED FIRST,
so each program FX1 refuses could be rewritten in FX1's own commit. FX1 the
effect set inferred + the #920 refusal: LANDED (§8.1 records how). FX3 native lowering of a
`parks` value (DEC-567-9): its own issue (DEC-FX-8). FX4 the VM half and
the crossing/protocol rows, if FX3's measurement needs it.

**Not in scope.** An effect for "may fail" (that is `T ! E`, already a
type), for "may block" (file I/O; the no-suspend rule permits blocking),
effect polymorphism (`[E]` effect variables), and the `@cached` memo
mechanism (#420).

---

## 1. The two programs

#920 (`tests/lang_cases/codegen/43_list_growth.velo`, reduced):

```
struct S:
    v: int
    f: (int) -> int
    def __str__(self) -> str:
        self.f(self.v)          # calls a closure that appends to `xs`
        return "s"

task main() -> int:
    mut xs: List[S] = []
    f: (int) -> int = lambda a: more(xs, a)   # more(mut xs: List[S], n)
    xs.append(S(1, f))
    print(xs)                   # native: xs grows; VM: the sub-VM drops it
```

DEC-567-9 (p30, `tests/system/scripts/fnval_lambda_parks.velo`): a lambda
whose body calls a task that sleeps, called through the value.

## 2. The effect set

| effect | meaning | inferred when the body (or a task's body) ... |
|---|---|---|
| `parks` | a call may suspend the calling task | contains a park (sleep, recv, send on a bounded channel, await, a socket/TLS park, spawn/`with Domain`), or calls a task or a value whose effect set has `parks` |
| `mutates` | a call may write state that outlives it and that it did not receive through a `mut` parameter | writes through a capture (D7 already refuses a direct store through a capture; this covers passing a capture to a `mut` parameter, a mutating method on a capture, and calling a `mutates` value), or, for a task value, mutates through `self` of a captured receiver (bound methods, DEC-567-7, when they land) |

A `mut` PARAMETER is already in the type (`(mut List[int]) -> None`,
`sig_t.mut_params`): writing through it is visible at every call site, so it
is NOT `mutates`. `mutates` is exactly the write the call site cannot see.

## 3. Spelling (DEC-FX-1, DEC-FX-2)

Naming per docs/lang/naming.md: R10 keywords are lowercase words; `yields`
is the precedent for a declaration MARKER spelled as a word in the
signature (`-> yields int`); R2 CapWords types.

| option | annotation | task signature | notes |
|---|---|---|---|
| **A (recommended)** words before the arrow | `(int) parks -> int`, `(Rec) mutates -> None`, `(int) parks mutates -> int` | inferred only (a task's effects come from its body; nothing to write) | reads left to right as "a function of int that parks, returning int"; no new type name; the words are contextual (only between `)` and `->`), so `parks` / `mutates` stay usable as identifiers |
| B words after the arrow, like `yields` | `(int) -> parks int` | inferred only | collides visually with `-> yields T` and with a return TYPE named `parks` |
| C a type constructor | `Fn[(int) -> int, parks]` | inferred only | a second spelling of every function type; `Func` is a tombstone (naming.md) and `Fn` would sit beside it |
| D inferred only, never written | `(int) -> int` means "any effect" | inferred | no annotation can say "pure", so #920's dunder call could only be refused for EVERY stored function (refuses benign renderers) |

**An unwritten effect position means PURE** under A, B and C (DEC-FX-2). The
alternative (unwritten = "any effect") keeps every annotated program
compiling but makes the dunder rule refuse every call through an annotated
field, and makes every call through an annotated value a potential park
(the native lowering would have to treat every function-typed call as a
dynamic async edge: a cost on every closure call, §6.3).

Diagnostics render the set the same way: `(int) parks -> int`.

## 4. Inference and subtyping (DEC-FX-3)

- **Order.** pure <= {parks}, pure <= {mutates}, both <= {parks, mutates}.
  `assignable(from, to)` for TY_FUNC gains `effects(from) ⊆ effects(to)`
  beside the existing invariant positions. Positions stay INVARIANT (the
  measured reason in `assignable()`'s TY_FUNC arm); only the effect set
  widens.
- **Inference.** A lambda's set is computed from its body after its
  captures are known (capture_plan.c has them); a task value's set from the
  task's body. Recursion and mutual recursion: the existing return-inference
  fixpoint carries the set (it only ascends a 4-element lattice).
- **Join** (a ternary, a list literal of function values): the union of the
  sets, positions as today (`fn_sig_positions_eq`).
- **Generics.** A type variable bound to a function type carries its set
  through substitution; a generic body that CALLS a `T`-typed function value
  must assume the worst (it cannot: a `T` is opaque and not callable today,
  so nothing changes).
- **Struct fields.** A field `f: (int) -> int` is pure; storing an
  effectful lambda there is refused with the slot's spelling named
  ("cannot assign `(int) mutates -> int` to field 'f' of type `(int) ->
  int`; write the effect in the field's type"). That is what makes #920's
  dunder check decidable from the field type alone.
- **Crossing.** The FUNC row (docs/crossing-table-design.md, #567 S4) is
  unchanged for pure values. A `mutates` value crossing a task boundary
  COPIES its captures (E1/E5 already do), so its writes land in the copy, on
  both backends alike: no divergence, nothing new to refuse. A `parks` value
  crossing is legal; calling it in the child parks the child. A channel
  element (E7) carries a bare PURE function value only (gitea #1832): a
  `parks` or `mutates` one is refused there.
- **Protocols.** A protocol slot typed with a function parameter or return
  carries the set; satisfaction compares it like any other position
  (invariantly: a slot's `parks` must match the method's).
- **Methods.** A method used as a value (DEC-567-7, bound methods, not yet
  landed) takes its set from its body, `self` writes counting as `mutates`
  unless the method is `mut self` (then the receiver is a visible `mut`
  position).

## 5. #920 refused, with the exact diagnostic (DEC-FX-4)

typecheck_dunder.c's walk (the read-only-dunder rule) gains one arm: a CALL
through a function value whose effect set has `mutates`, reached from a
root, is a mutation. The message follows the existing family:

```
dunder '__str__' is read-only: it calls 'self.f', a function value that may mutate what it captured (its type is `(int) mutates -> int`)
```

and, through a non-root local (a value the dunder built itself), nothing is
refused (it is the dunder's own state). The no-suspend rule gains the twin
arm for `parks`:

```
'__str__' cannot suspend (calls 'self.f', a function value that parks) — it runs where nothing can resume it
```

Under DEC-FX-2 = PURE, #920's program is refused one line earlier, at the
store: `S(1, f)` binds an `(int) mutates -> int` lambda into the pure field
`f`. The dunder arm still matters for a field spelled `(int) mutates -> int`.

## 6. Lowering a `parks` value (DEC-FX-5, DEC-567-9)

### 6.1 Native

Today a closure record is `{owner, layout, fn, slots[]}` and a call through
a value is `velo_cgcall_<m>(rec, args)`, a plain C call (S3). A `parks`
value needs the same edge a sync call to a parking task takes (E4: spawn a
hidden child, park on its future, read the result), with a target chosen at
run time:

- each lambda (or task value) whose set has `parks` gets a STATE MACHINE:
  its body lowered as an async run_fn exactly as a parking task's is, with
  its captures and parameters as the child struct's fields;
- the record gains a SPAWN entry, `velo_cgspawn_<m>(rec, args, nursery) ->
  future`, filled per lambda; the plain `fn` entry stays for pure values;
- a call through a `parks`-typed value is a park point in the caller: the
  walker emits the E4 sequence with `velo_cgspawn_<m>` in place of the
  direct child mint. The caller must itself be async (the gate's existing
  park-position rules apply: a call through a value is a park wherever a
  sync call to a parking task is);
- crossing: the E4 result cell (#948 widened it) applies unchanged.

### 6.2 VM

The VM already runs p30 (a closure is a frame the interpreter can suspend in
place). FX1 adds only the checker's facts; the VM's behaviour is unchanged.

### 6.3 Cost

Only `parks` values pay (an extra record word and a spawn per call). Under
DEC-FX-2 = "any effect" EVERY annotated value would be a potential park and
every call through one a dynamic async edge: that option is not viable for
native code.

## 7. What changes for existing programs (census)

Method: a textual scan of every `# @case` program in tests/lang_cases plus
examples/, apps-velo/, the stdlib, modules/ and tests/system/scripts
(regexes over lambda bodies and dunder bodies; conservative, so an
over-count; the method is in the commit message).

| question | count | programs |
|---|---|---|
| programs scanned | 7,730 | |
| hold a function value | 384 | 612 lambda literals |
| a lambda that may PARK | 7 | vm.velo `closure_parks_across_call`, `defer_on_cancel_lambda_frame`; defer_bodies `defer_wait_lambda`; crossings_spawn `lambda_capture_chan_refused`, `lambda_spawn_inside_enclosing_domain_refused`; codegen 42 `park_hoist_generic_ctor_lambda_declines`; system `fnval_lambda_parks.velo` |
| a lambda that may MUTATE | 25 | 12 are mutability_frozen `hole15_*` / `interior_*` rejection tests; the rest are listed by the script |
| an implicit dunder calls a stored function value | 1 | codegen 43 `native_list_growth_during_render` (#920) |

### 7.1 Newly refused (measured)

The textual scan above is superseded by FX1's own measurement:
`tools/checker_verdict_census.sh` over the whole corpus (7,846 programs)
with the effect comparison off and on, plus the 182 vm.velo / parser.velo
cases the census cannot read (they carry no module docstring), swept with a
docstring prepended against the base binary. 21 rows changed, all from
accepted to refused, all correct under DEC-FX-2 / DEC-FX-6:

- **17 lambdas that mutate a capture**, stored in a slot typed without
  `mutates`: codegen 11 `fv_capture_list_two_names`,
  `fv_capture_list_two_closures`, `fv_capture_tuple_three_positions_one_struct`,
  `fv_capture_tuple_func_position_shared`, `fv_capture_nested_tuple_one_struct`,
  `fv_struct_capture_shared`, `fv_capture_tuple_aliasing_struct`,
  `fv_capture_two_tuples_one_struct`; codegen 27
  `alias_capture_list_of_struct_two_closures`; codegen 39
  `copygen_capture_crossings`, `copygen_tuple_slot_chan_capture`,
  `copygen_tuple_field_function`; codegen 01
  `tuple_nested_container_position_chan_deep_native`,
  `tuple_list_position_capture_one_copy_native`,
  `capture_nested_container_crossing_native`; mutability_frozen `hole15_ok`;
  codegen 43 `native_list_growth_during_render` (#920).
- **4 lambdas that park**: system `fnval_lambda_parks.velo`,
  `fnval_parking_value.velo`, codegen 11 `fv_decline_parking_value`, vm
  `closure_parks_across_call`.

Each now writes the effect in its slots (`(int) mutates -> int`,
`(str) parks -> str`) and keeps pinning what it was written for.
`native_list_growth_during_render` cannot keep its shape (a closure that
grows the list is exactly what an implicit `__str__` may no longer reach):
it grows the list through a stored closure first and then renders it.

### 7.2 Newly native

The 7 parking-lambda programs that are not rejection tests (p30 and
`closure_parks_across_call`, `defer_on_cancel_lambda_frame`) lower natively
after FX3.

## 8. Slice plan

| slice | content | pins |
|---|---|---|
| FX1 | effect set on TY_FUNC (inferred, joined, compared in assignable(), rendered); the read-only-dunder and no-suspend arms; corpus run in warning mode, then the rule on; 43_list_growth's case rewritten | rejection cases both backends (test_lang_parity), the #920 program refused, absolute message |
| FX2 | the written spelling (DEC-FX-1), parser + renderer + naming.md row | parse/render round trip, assignability both directions |
| FX3 | native lowering of a `parks` value (state machine per lambda, spawn entry, E4 edge with a dynamic target) | codegen-parity p30 + a parking lambda in a field, in a list, crossing; parity-asan |
| FX4 | protocol slots with function-typed positions; bound methods when DEC-567-7 lands | per-row pins |

### 8.1 FX1 as landed

- **Inference by settling copies.** A value is typed from an AST stamp
  (`fx_stamp` on the LAMBDA / TASK_DECL). After every body is checked,
  `tc_fx_settle` (typecheck_effects.c) computes the exact set from the
  recorded bodies (`parks`: the defer rule's walk, a call through a value
  answered by the value's TYPE; `mutates`: the read-only-dunder walk rooted
  at the lambda's captures) and grows each stamp. Because the check also
  rewrites the tree it checks (generic clones, `@typeof` / `@if` folds), a
  stale stamp must never reach the real check: `typecheck_impl` first checks
  throwaway COPIES of the program (items, metas and actions deep-copied,
  pools their own). No effect refuses a copy (`tc_fx_probing` empties every
  effect comparison), so each copy reaches its settle; its stamps go into
  SEEDS keyed by source position (plus a task's name, and a lambda's
  structural fingerprint, taken once as the check first reaches it: a macro
  template stamps one position on every node it authors), until a copy's
  settle grows nothing. The real check then runs once on the untouched tree,
  each value typed from its node's stamp OR its seed. Keying by position
  folds a generic clone's copy of a node into one seed and finds a task an
  expansion generates anew. The flag is saved and restored around each
  check, because a procedural macro's own code is checked by a nested check
  on the same thread. One settle step moves an effect
  one hop along a chain of function values and each seed ascends a
  four-element lattice, so 2 * targets + 1 copies always suffice; a stamp
  that still grows in the real check is refused, naming the value, never
  accepted on a stale type. This replaces §4's "the return-inference
  fixpoint carries the set": that fixpoint checks only unannotated tasks,
  while a lambda can reach any body.
- **Cost.** Only the USER's modules are scanned for a function value (a
  lambda, a task name in a value position the module can reach: its own
  tasks, a `from X import` name or alias, every task of X for `*`, an
  `X.task` of an `import X [as Y]` -- each per importing module; a PARAMETER
  of that name shadows it in the body, not in a default). A
  user module that declares a `@macro` always takes the copies (its
  expansions may produce a function value anywhere). The standard library
  holds no function value, which `fx_stdlib_needs_no_copy` pins (every stdlib
  module, imported into a program with no function value, checks and
  settles with no copy), so its stamps are exact at zero: that is the cache.
  A user declaration that invokes an item macro takes a SYNTHESIS-ONLY copy
  (checked up to the generated tasks) only when one of its value positions
  names nothing a declaration, a binding or a builtin type does (it may be a
  generated task; a module's known names are its own declarations and
  bindings and what its imports bind, and a dotted `X.name` of an imported
  user module X counts when no task is called `name`). Otherwise a program takes no copy. One that holds a
  function value pays one copy's check per check (two when an effect has to
  settle); a backend's re-check pays it again. Measured `--emit-c`, min of 7,
  load 3-6: grad_descent.velo 0.133 s before FX1, 0.204 s with FX1, 0.129 s
  now; modules/shell/vsh.velo 3.12 s, 3.51 s, 3.06 s.
- **Residue of the scan.** The scan is syntactic, so it can miss a function
  value: one a STDLIB macro expands to (none does today; the stdlib modules
  are never scanned), or a generated task named where the unknown-name test
  finds a coincidental known name. Every miss is refused by the real check's
  settle ("read before they settled"), never accepted on a stale type.
- **`mutates` scope (DEC-FX-6) as built.** A lambda mutates when its body
  mutates a capture (a container mutator, a field or element write), passes
  a capture to a `mut` parameter, calls a method that mutates `self` on a
  captured receiver, or calls a `mutates` value, or hands one to a call, that
  is not one of its own parameters (a parameter's effect is in the type its
  caller handed in). Captures are matched by name (an alias is not
  followed). A task captures nothing and has no receiver: a task value never
  `mutates`.
- **The two dunder arms.** The no-suspend rule answers a call through a value
  whose type parks precisely ("calls 'g', a function value that parks"); the
  program-wide candidate scan stays the fallback for an untyped answer. The
  read-only rule refuses a root-reached `mutates` value called or handed to
  a call ("it calls 'self.f', a function value that may mutate what it
  captured").
- **The recorded descriptor** carries `effects` and `mut_params` for these
  back passes (a capture handed to a `mut` position of another function
  value is a `mutates` write too); no backend reads either.
- **Residue.** `@has_method` compares neither `mut` positions nor effects.
  The instantiations of one generic share one seed per lambda, so each
  carries the union of their effects (conservative). The seed lookup is
  linear, quadratic in the number of function values (fine at today's
  sizes; an index on (mod_id, line) if that changes).

### 8.2 FX3 as built (gitea #984, DEC-ND-5 (a))

- **The record.** Every native closure record gains a fourth word,
  `int velo__spawn` (`fnval_spawn_id`): 0 for a value whose call cannot
  wait, which runs `fn` in place; else a program-unique arm id. The id is set
  by the static record of a capture-less value, by `_make` and by the
  crossing copy (which keeps it). The ABI per signature is unchanged: the
  mangle names positions, not effects, so a pure and a parking value of one
  signature share `velo_cgclosure_<m>`, and a pure value fits a `parks` slot
  with no adapter (DEC-ND-5's NULL spawn entry).
- **The arms.** A parking task read as a value, and a FORWARDING lambda
  (`lambda_forward_call`): a body that is one call of a task, every
  argument a bare name, each of the lambda's parameters exactly once and the
  rest its captures (`lambda v: slow(k, v)`). Such a lambda's state machine
  is its task's, spawned with the captures read from the record and the
  call's own arguments (`fnval_arm_bind`); its plain `fn` and a parking
  task's thunk are stubs that latch a fault, never called (every call that
  can reach them dispatches). A lambda whose body does more than forward
  declines by name (no lambda lifting yet), and the VM runs it.
- **Which calls park.** A call through a value parks natively iff some
  registered value of its signature whose effects fit the callee type's
  waits (`fnval_call_arms` / `node_is_fnval_async_call`, read by
  `node_is_async_user_call`, so the whole sync-call-to-async pipeline sees
  it). The waits plan's backend modes ask the same target set: `dw_fv_fits`
  narrows a call's targets to the values of its signature whose effects fit,
  so `velo_lang_waits_body(NATIVE)` and `task_is_async_eff` still agree.
  Making a lambda runs nothing: the async closures, the spawn graph and the
  borrow walks skip a lambda's body, as the waits plan does.
- **Where.** Only at a `v = f(x)` binding in a parking task
  (`emit_async_fnval_call_bind`, the task top and the branch / Domain twin):
  the park hoist binds every other position (`ph_is_fnval_park`). The
  binding is needed by arm 0, which writes it in place and jumps past the
  await park: its result is the VM's object, never a crossing copy.
- **Fences.** Each arm clears the callee fences a direct sync call of its
  task would, on the arguments it spawns with (`fnval_async_dispatch_ok`
  over `async_callee_fences_bound`); one inadmissible arm declines the call.
  A result that may share an argument or a capture declines by name (H1,
  DEC-ND-7 not yet built: `fx3_parking_value_result_shares_declines`).
  More than `VELO_CG_MAX_FNVAL_ARMS` parking values of one signature
  decline. A binding of another type than the call's declines too, and so
  does a forwarding lambda whose return converts its task's: both arms hand
  the result back unconverted.
- **Units.** Spawn ids are numbered per unit, so a library or module unit
  makes no parking value (declined by name). It could still call a `parks`
  value another unit made, which would find no arm and run the other
  unit's stub; no exported signature hands a function value across units
  today, so none reaches one.
- **Pins.** `fv_parking_task_value`, `fx3_parking_lambda` (p30),
  `fx3_parking_lambda_captures`, `fx3_parking_value_slots` (a field, a list,
  a pure lambda in a parks slot), `fx3_parking_value_crossing`,
  `fx3_parking_value_fault`, `fx3_parking_value_cancel`, and the two named
  declines; `tools/parity-asan.sh` on each shape.

## 9. Questions for the user (ruled 2026-11-06: every recommendation)

- **DEC-FX-1** Spelling: A (words before the arrow, `(int) parks -> int`,
  recommended), B, C or D (§3).
- **DEC-FX-2** An unwritten effect position means PURE (recommended) or
  "any effect" (§3, §6.3).
- **DEC-FX-3** Subtyping pure <= effectful with invariant positions
  (recommended), or exact effect equality (simpler, refuses passing a pure
  function where a `parks` one is expected).
- **DEC-FX-4** #920's outcome: refuse at the store into a pure slot AND at
  the dunder call (recommended), or only at the dunder call.
- **DEC-FX-5** DEC-567-9's lowering: a per-lambda state machine + a spawn
  entry in the record (recommended), or decline parking values natively and
  keep them VM-only with a named decline.
- **DEC-FX-6** `mutates` scope: writes the call site cannot see (through a
  capture or a captured receiver; recommended), or also writes through `mut`
  parameters (redundant with the existing `mut` positions).
- **DEC-FX-7** Task signatures: effects stay inferred only (recommended), or
  a task may declare them (`task f(n: int) parks -> int`) as documentation
  the checker verifies.
- **DEC-FX-8** #567 closes once FX1 lands (#920 refused); FX3 (DEC-567-9) is
  filed as its own issue (recommended), or #567 waits for FX3.
