<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Adding a language construct

## Adding a Language Construct: Check EVERY Block Context, in BOTH Backends

A new statement/expression kind is not done when it parses and the checker
accepts it. It has to be walked through **every place a statement can appear**,
in **both** backends — and in the C backend, the **gate and the emitter must
agree**.

The C backend is two halves that are easy to drift apart:

- a **gate** (`native_*_ok` in `codegen*.c`) that decides whether a program can be
  lowered natively at all, and
- an **emitter** (`emit_native_*`) that lowers it.

If the gate accepts a construct the emitter does not handle, the emitter walks
into it with uninitialised state — that is a **segfault**, not a clean
"unsupported" error. This has actually happened: adding `pass` and teaching only
`is_domain_stmt` (the VM's Domain-block filter at the time; it no longer exists)
and `native_domain_ok` (the C gate) about it left the C backend's Domain-block **emitter** calling
`async_stmt_binding()` on a `pass` node and dereferencing the uninitialised `rhs`.
It crashed. The checker was fine; the VM was fine; every existing test passed.

So when adding a construct, walk the checklist:

- **Every block context, not just a task body:** a nested block (`if`/`elif`/
  `else`, `while`, `for`), a struct **method** body, a `try` / `except` /
  `finally`, a `match` arm, a `select` arm, and the **restricted** contexts —
  `with Domain()` (native allow-list `native_domain_ok` in
  `codegen_gate_domain.c` + the Domain emitter in `codegen_async_domain.c`; the
  VM has no allow-list any more -- it compiles any statement in a Domain body
  and keeps defence-in-depth rejections of `spawn` / `cancel` outside a
  Domain plus its own Domain-nesting cap of 64,
  docs/convergence-root-cause-design.md §2.3 e) and a `with <file>`
  block.
- **A new statement/escape kind is an arm in the shared plan** (see "The shared
  lowering plan" below), not a rule restated per backend.
- **Both backends, plus the checker:** `typecheck*.c` (the checker family; its
  cross-file seam is `typecheck_internal.h` (with `typecheck_seam_{types,expr}.h`) plus its topic headers
  `typecheck_{decl,effects,derive,frozen}.h`), `compiler.c` (VM), and
  `codegen*.c` (gate **and** emitter). A construct the VM lowers to nothing still
  needs an explicit arm in the C backend's gate and emitter — "does nothing" is
  not the same as "needs no code".
- **WIDENING A GATE? LIFT THE FENCE IN A THROWAWAY COPY FIRST.** Before designing
  any emitter change, copy the tree to the scratch root, delete the fence, build, and emit C
  for the shape. This is not a shortcut — it is the step that converts design work
  into *diagnostic reading*. #60 slice 3 did it and got three compile errors back;
  only two were the ones predicted, and the third was the real finding (OWNER and
  CHILD were an XOR throughout the emitter, because the gate had guaranteed no task
  could be both). Reasoning about it beforehand would have found the two easy ones
  and shipped the third. The gate is almost never the work; the emitter is, and the
  compiler will tell you which parts if you let it. Then implement with the fence
  still up and remove it LAST **within the same commit as the emitter arm it
  admits** — not in a later one. A commit that adds emitter code the gate still
  declines is a commit whose new code is UNREACHABLE and therefore unpinnable: a
  codegen-parity case cannot exercise an arm the gate refuses, so the next bullet
  cannot be satisfied for it.
- **When the emitter walks into something, ask it — do not bisect.**
  `--why-not-native` prints every gate decline as
  `decline: <declaration>@<line>: <rule> (<gate-file>:<line>)`, which
  is the same information hand-instrumented `fprintf` probes give and costs one
  command instead of a throwaway build. Any new `return false` in a gate should
  carry `CG_DECLINE(task, "...")` for the same reason — a gate that cannot say why
  it refused is the thing you interrogate most and it answers least.
- **A condition read at two or more emitter sites becomes a NAMED PREDICATE**, and
  its doxygen lists every site that reads it. Two inline copies of a condition on
  two different axes is the shape of the whole #60 slice-3 defect class: a struct
  MEMBER keyed on one axis and its FREE keyed on another compiled fine and leaked,
  or freed a member that no longer existed. `velo_async_needs_regions` (one
  predicate for the member and the free) and `param_needs_arg_region` (whose doc
  now names all four sites AND the axis) are the pattern. Zero runtime cost, and it
  is the structural fix rather than a vigilance one — the compiler cannot catch a
  drifted duplicate, but there is nothing to drift if there is one copy.
- **Pin it with a codegen-parity case** (`tests/lang_cases/codegen/` +
  `assert_codegen`), which compiles and *runs* the generated C and diffs it
  against the VM. A unit test that only type-checks proves nothing here.

## The shared lowering plan

Added after gitea #563 S6 (ruled 2026-10-16; docs/convergence-root-cause-design.md
§8 asked for this edit). The rule: **a new statement or escape kind is an ARM IN
THE SHARED PLAN that both backends read, then one arm per emitter that reads it --
never a fresh rule restated in the VM compiler, the native gate and the
emitters.**

Why. The #563 census (docs/convergence-root-cause-design.md §1-§2) found that
the VM/native divergence families come from K3 LOWERINGS -- ordered obligation
lists (exit edges: defers, Domain joins, rewinds, generator frees; fault sites)
-- each written separately in three emitters plus five gate arms, every copy
keeping its own floors. Two copies of an order drift; a drifted copy is a silent
divergence parity may never see. The cure is one copy:

- `exit_plan.c` (`velo_lang_exit_plan_create`, `--dump-exit-plan`): every exit
  edge of a task and the ordered obligations it owes.
- `fault_plan.c` (`velo_lang_fault_plan_create`, `--dump-fault-plan`): the
  fault SITES -- the position rule, once per node.
- Both are built from the ONE lexical walk declared in `plan_walk.h` and defined
  in `cancel_plan.c` (`velo_lang_plan_walk`), which holds the obligation chain,
  the open Domain scopes and the enclosing loops at every point of the body.
- `capture_plan.c` (`velo_lang_capture_plan_create`, `--dump-capture-plan`,
  gitea #567 S0): every lambda's CAPTURED LOCALS, in closure order, read off the
  checker's stamps (an IDENT value read of a local carries `rtype` and no
  `resolved_decl`). Its own walk (an expression tree per lambda, the `bound`
  set threaded through nested lambda parameters and comprehension variables),
  not plan_walk's: a lambda body is an expression. The VM's `compile_lambda`
  and native's `cg_lambda_caps` (the gate's LAMBDA arm, `emit_closure_helpers`,
  the LAMBDA emit site) read it; neither keeps a collector (gitea #341 was the
  two drifting). ONE capture cap, refused at the plan on both backends.
- `extern_plan.c` (`velo_lang_extern_plan_create`, `--dump-extern-plan`,
  gitea #569 S2): every `@extern` declaration's C SLOTS (a row or a shape,
  the declared parameter, the velo argument consumed, an `Out[T]` pointee,
  the checker-resolved struct and its layout) and return. The VM's
  descriptor is a copy of it; every native extern emitter, predicate and
  gate reads it through `cg_extplan`. A new boundary shape is a plan arm, never
  a fresh annotation test in a backend; the Debug recorder
  (`tests/unit/extern_plan_xcheck.c`) compares both backends' lowerings
  with it over the corpus.
- `gen_plan.c` (`velo_lang_gen_plan_create`, `--dump-gen-plan`, gitea #568
  S1): per generator, the backend-neutral NAME, the RESUME POINTS in walk order
  (plan_walk.h reports every `yield` with the chain armed there), the LIVE SET
  at each (a backward liveness over the checked body, every edge's defers and
  targets read off the exit plan, plus the armed defers' reads and the loops'
  cursors / handles / the VM's hidden slots) and, per lazy pull, the instance's
  STORAGE on each backend. No consumer yet (S2: native numbers its states and
  persists only the set); the Debug recorder cross-checks it against both
  backends over the corpus, the live set against the VM bytecode's own
  liveness at every GEN_YIELD (`tests/unit/gen_plan_xcheck.c`).
- `recursion_plan.c` (`velo_lang_recursion_plan_create`, gitea #1319): the
  GUARD POINTS of runaway recursion -- every call through a function value or
  a dynamic dispatch, and every call on a back edge of a source-order
  depth-first walk of the static call graph. The VM checks its frame budget
  only there (`VELO_INSTR_DEPTH_GUARD`) and native code its stack floor, so a
  runaway cycle faults at the same call on both. A new CALL form that can
  reach user code is a plan arm (an edge, or a guard point when its target is
  dynamic), never a backend's own guess.

The VM compiler (`compiler.c`) and the native sync and async emitters read
these tables; the GATE reads the exit plan. It asks through `cg_gate_plan_exit`
(`codegen_stmt_exit.c`), whose three readers -- `stmt_has_joining_escape` (`codegen_gate_spawn.c`),
`plan_jump_leaves_defer` and `sync_region_jump_owes_join_r`
(`codegen_gate_park.c`) -- answer a missing
entry conservatively (it counts as leaving / owing a join; for a loop that may
mean "try the park loop" rather than a decline). The emitter-side backstop is
`cg_plan_exit` (`codegen_stmt_exit.c`), which fails cleanly (`VELO_CG_UNSUPPORTED`)
on a missing entry. So a missed entry costs a decline, never a mislowering. A
NEW kind is asked about only once those gate walkers name it -- teach them.

So, for a new statement/escape kind: add its arm to the walk and the plan
table(s) first, check `--dump-exit-plan` / `--dump-fault-plan` for it, then add
one arm per consumer that reads the planned entry. If you find yourself writing
an `n_defers`-style floor or a "which cleanups does this jump owe" computation in
an emitter or a gate, it belongs in the plan instead.

## Further details

- The gate/emitter disagreement story: "a gate that accepts what the emitter does not handle is a **segfault** (this happened with `pass` in the Domain block: the VM's former Domain filter + `native_domain_ok` were taught, the Domain emitter was not)."
- On the named-predicate rule: "Two inline copies on different axes is the #60 slice-3 leak/free defect class."
