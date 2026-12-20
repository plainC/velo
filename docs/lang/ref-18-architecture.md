<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Architecture

New static library **`velo_lang`** (`src/velo/lang/`, public headers
`include/velo/lang/`), depending on `velo_lib` (regex) → `velo_core`. The
pipeline:

```
source bytes
   │  lexer.c   (regex scanner + indentation driver)
   ▼
token stream  (velo_token_t[])
   │  parser.c  (recursive descent)
   ▼
AST           (velo_ast_node_t tree)
   │  ast.c     (dump; later: lower onto tasks)
   ▼
[Phase 2+] task lowering
```

The design note wants the parser to eventually run as a **cooperative task**
(run-a-bit-and-yield). Phase 1 keeps it as plain functions; wrapping it in a
task is a later refinement once the shape is stable.

## Phased roadmap

- **P1:** lexer → parser → AST → dump, fixed subset. ✅ **done** — the lexer
  (regex scanner + indentation), a recursive-descent parser building a compact
  `velo_ast_node_t` tree (task/struct decls, typed params/returns, typed let,
  assignment, return, `for … in`, precedence-correct expressions, calls/attr/
  index), and an AST dump. Type annotations parsed, not yet checked. The
  `compute_average` program parses end-to-end.
- **P2:** lower a trivial `task` (no concurrency) onto a real Velo task and run
  it. ✅ **done** — a recursive-descent evaluator over int/float/bool/None (typed
  `let`, `=`/`+=`/`-=`, `return`, arithmetic/comparison with int→float coercion
  and Python-style `/`) wrapped in a Velo task and driven on a single scheduler
  (`velo_lang_run` / `velo_lang_run_source`; `velo_lang_eval_task` is the
  runtime-free path). Known P2 limits: signed-int arithmetic wraps (no bignum
  promotion); each run creates a fresh scheduler on a bare thread (≤ 64 runs per
  process) — to be reused before the shell integration.
- **P2.x:** round out the sequential language. ✅ **done** — list literals
  (`[…]`) + a `List` value, indexing, `for … in <list>`, the `len` builtin, and
  user-task calls with positional parameter binding (each call gets its own
  frame for isolation; list objects live in a per-run pool). The
  `compute_average` example now **runs** end-to-end. Strings/f-strings, `print`,
  list mutation and attribute access remain deferred.
- **P3:** concurrency surface — ✅ **done** (within the top-level limit).
  - **`sleep`** — the entry task is lowered onto a *resumable* Velo coroutine
    driven on an engine: the evaluator steps the body's top-level statements with
    a saved program counter, and `sleep <dur>` parks on a real timer
    (`velo_task_sleep_ms`) and resumes at the next statement, env/list state
    persisting across the park. Duration literals evaluate to whole ms.
  - **`with Domain() as d:` / `spawn f(args) inside d`** — the entry task is a
    messaging-tier **nursery owner**: a `with` spawns each child (a synchronous
    Velo task running `f`'s body with args bound) into the nursery, then parks on
    its mailbox to **join** (`VELO_NURSERY_JOIN`), resuming when every child has
    reported. Real structured concurrency on the runtime — a failed spawn cancels
    siblings and the scope still joins before reporting the error.
  - **Limits (single-core cooperative; documented):** `sleep`/`with`/`spawn` only
    at the entry task's top level; a Domain block holds only `spawn`s; spawned
    bodies run to completion and can't `sleep`, and their runtime errors aren't
    propagated to the parent. Nested suspension + multi-core parallelism need the
    fuller stackless evaluator / scheduler-reuse rework (future).
- **P3.x — control flow.** ✅ **done** — `if`/`elif`/`else`, `while`, and
  short-circuit boolean `and`/`or`/`not` (Python precedence: `or < and < not <
  comparison`). Conditions and the logical operands are **bool-only** (the
  truthiness removal); `and`/`or`/`not` all yield `bool`. Pinned at parity in
  `test_lang_parity.c`. The VM's call
  stacks are **growable** (per-task arena for locals, realloc-doubling for the
  operand/frame stacks), so deep recursion runs: **`domain.velo` runs Ackermann**
  (`ack(3,5)=253` on the VM, well past the old 128-frame cap). `bench/bench_lang_eval.c` benchmark 5
  timed it on the VM. **`break` and `continue`** exit or restart
  the innermost `for`/`while` (a type error outside a loop), and both run the
  exited blocks' `defer`s on the way out (a `with`'s close is one) — the VM
  emits them down to the loop-entry mark and pops the `for` iterator pair
  before jumping.
- **P4:** static type checking + compile-time CoW.
- **P5:** `select`/`Chan`, dataflow `await` → futures.
- **P6+:** the meta-language (on-the-fly grammar), reduced packages.

## Backend: the bytecode VM

`domain.velo` has **two backends today**: this **stackless bytecode VM**
(`compiler.c` + `vm.c`) and the **C code generator** (`codegen.c`, below). The
original evaluator (`eval.c`) — the first backend — has been
**retired**: the VM replaced it, and `native.c` remains only as the VM's shared
boxed-runtime helper table (not a separate backend). The phase log below records
how the VM was built up to, and then past, feature and performance parity with
that original evaluator.

The VM is the portable, suspension-friendly, serializable backend, and the
clean target for a future native JIT and a self-hosted compiler front-end. A
native (x86/ARM) backend was rejected for now: it is far more work *per arch*
and structurally at odds with cooperative suspension (generated code runs on the
C stack, so suspending mid-function needs stackful coroutines or a CPS
transform), and it loses the serialization property. Bytecode suspends trivially
(save pc + operand stack + frames) and runs everywhere; a JIT can compile hot
bytecode → native later without redoing the front end.

The compiler (`compiler.c`) lowers a task body to a `velo_chunk_t` (instructions
+ constant pool); the VM (`vm.c`) executes it on an explicit operand stack +
locals. It was built **in phases alongside the language's original evaluator**
(which was the production path at the time) and became `velo_lang_run`'s
backend once it reached parity — after which that original evaluator was
retired:

- **VM-1:** ✅ operand-stack core — compile + execute straight-line scalars
  (typed let, assignment, return, arithmetic/comparison/unary over
  int/float/bool/None; locals as slots). Isolated test (`test_lang_vm.c`).
- **VM-2:** ✅ lists (literals, indexing, the `len` builtin) + `for … in`. The
  loop is driven by a fused `FOR_ITER` over a stack-resident `(list, idx)`
  iterator — one dispatch per iteration (bounds-check + advance + push-element,
  else pop + jump past the loop) — with `JUMP` for the back-edge. List objects
  live in a per-exec pool (shared with the earlier evaluator via `list.h`/`list.c`),
  and a list *result* is rejected — parity with that evaluator at the time. The
  fused iterator + bump-allocated frame locals made the VM a strict win on
  loop-heavy code — see `bench/bench_lang_eval.c` and backlog §10.
  (`if`/`while` + booleans land later as control flow — see P3.x above and
  `VELO_OP_JUMP_IF_FALSE`.)
- **VM-3:** ✅ user-task calls. `velo_lang_compile_program` compiles a whole
  program of tasks into a function table (built in a first pass so calls resolve
  to a fn index — forward references + recursion OK); parameters become the
  callee's first locals. `velo_lang_vm_run` executes a named entry on an
  explicit call-frame stack (`VELO_OP_CALL` allocates the callee's locals, moves
  the args in, pushes a frame; `RETURN`/fall-off-end pops it). The operand stack
  is shared across frames; runaway recursion hits a call-depth limit instead of
  the C stack. The single-chunk `velo_lang_compile_task`/`velo_lang_vm_exec`
  path stays for leaf-function unit tests (no table ⇒ a user call is an
  unknown-name error).
- **VM-4:** ✅ `sleep` — suspend + resume. The whole execution state (operand
  stack, call-frame stack, list pool) lives in a heap `vm_state_t`;
  `vm_run_until_suspend` runs until the chunk completes or hits `VELO_OP_SLEEP`,
  saving the pc into the top frame. `velo_lang_vm_run` drives it on a real Velo
  task on a single-core engine, so a `sleep` parks on a timer and the next
  dispatch resumes where it left off — **from anywhere in the call stack** (in a
  loop, in a called task). The synchronous
  `velo_lang_vm_exec` leaf path has no engine, so there a `sleep` is an error.
- **VM-5:** ✅ `with Domain()` / `spawn` — structured concurrency.
  `DOMAIN_OPEN` binds a nursery to the (messaging-tier) VM-task, each `SPAWN`
  queues a child VM-task under it with its args bound into the child's locals,
  and `DOMAIN_JOIN` drains completions and parks the task on its mailbox
  (`VM_OUTCOME_JOIN`) until every child reports, then continues past the scope.
  The domain body is validated at compile time (spawns only, matching domain
  name, known task, arity). Children are themselves resumable VM-tasks: they may
  `sleep`, park on a channel or an fd, and — since backlog #60 slice 2 — **open
  their own `with Domain()` and spawn GRANDCHILDREN**, to any depth. An
  owner-child carries every owner-side arm the top-level task has (the completion
  drain before resuming, the JOIN/AWAIT/bounded parks, a cleanup that cancels and
  joins what it owns), and participates fully in failure propagation and
  cancellation in both directions. Mechanically: a child is born LIGHT and
  promotes itself to messaging tier (`velo_task_promote_messaging`) at
  `DOMAIN_OPEN` — decided where the Domain *opens*, not from the spawned chunk,
  because a synchronous CALL shares the caller's `vm_state` and so a called
  helper's Domain opens on the *child's* task. **The C backend lowers this too**
  since #60 slice 3 (see the note below). One limit remains: a Domain *lexically
  nested inside another* in ONE task is still rejected, since a task carries
  exactly one embedded nursery (#60 slice 4, the nursery stack).
- **VM-6:** ✅ the VM is the **canonical backend**. `velo_lang_run_vm` /
  `velo_lang_run_source_vm` (compile a program + run a named-or-sole entry on the
  VM) are the counterparts of the earlier evaluator's old `velo_lang_run` /
  `velo_lang_run_source`, and the production path. That earlier evaluator was
  retained for a while as the differential-test oracle and the
  `bench/bench_lang_eval.c` baseline, then **retired** once the VM had
  superseded it. `test_lang_parity.c` captured the golds while that parity
  still held; it now pins the
  **VM ↔ C-codegen** agreement instead (the VM's call-arity error was aligned to
  `VELO_ERROR_LANG_RUNTIME` to match). VM-only behaviours (sleep/Domain from
  inside a loop or a called task) are a deliberate superset, covered in
  `test_lang_vm.c`, not parity items.
- **VM-7:** **de-boxing the VM runtime** — driving VM dispatch
  off the checker's recorded static types instead of the runtime tag, the way the
  C backend already does. The recording checker's per-node types (`node->rtype`)
  are now kept **alive through compilation** (both interpreters previously freed
  that arena before executing), and the compiler emits **tag-free typed opcodes**
  (`VELO_OP_ADD_INT`, `SUB_INT`, … the comparison/bitwise/unary int forms)
  whenever both operands are statically `int`; the VM handlers read raw `int64`
  slots and never inspect `.kind`. Operands of other statically-known kinds
  (float, string, reference) have since gained their own typed opcodes
  (`ADD_FLOAT`, `CONCAT_STR`, `EQ_STR`, `EQ_REF`, …); the generic tag-dispatched
  forms they replaced no longer have a VM handler. This is still a *logical*
  de-box — the value slot is still the tagged `velo_lang_value_t`, and parity
  holds by construction. The
  *physical* de-box (shrinking the slot to 8 bytes and isolating an out-of-line
  box for the residual `any`) is later work. Integer de-box is sound because
  widening only ever goes int→float, so an `int`-typed slot always holds an
  int-tagged value; typed **float** opcodes are deferred because a `float` value
  read from a boxed `List[float]`/`Dict` is still int-tagged (see below), so a
  typed `.as.f` read would be unsound.

  Two latent cross-backend divergences surfaced and were fixed while de-boxing:
  (1) the generic `vm_binop` used to compare integers by widening to
  `double`, losing precision above 2⁵³ and disagreeing with the C backend's exact
  `int64` compare — the VM and the C backend now compare int/int exactly; (2) int→float widening
  did **no runtime conversion**, so `x: float = 3; return x` returned an
  int-tagged `3` under the interpreters but `3.0` under codegen. The checker now
  flags each int value that flows into a **native scalar float slot** (a `float`
  local / parameter / struct field / return value) with `node->widen_float`, and
  the VM converts it to a float eagerly at that node (a new
  `VELO_OP_I2F`), so the slot always holds a float tag — matching the C
  backend, where the widening is a plain C `int`→`double` conversion. Boxed
  container elements (a `List[float]`/`Dict` element) are intentionally left
  int-tagged on every backend (the boxed path reads them through
  `velo_lang_as_double`, and codegen boxes those containers too, so widening one
  would *introduce* a divergence).

## Asking the C backend WHY it declined: `--why-not-native`

The C backend refuses a program it cannot lower, and the refusal is deliberately
safe — such a program runs correctly on the VM, so **a decline is not a rejection**.
But the message, `error: the C backend cannot natively compile this program`, names
neither the declaration nor the rule, and the gates that produced it are spread over
`codegen.c` (task-level) and the `codegen_gate*.c` family (statement / expression level).

`velo --emit-c --why-not-native prog.velo` makes each gate say why it refused:

```
$ velo --emit-c --why-not-native tests/system/scripts/why_not_native.velo
decline: d@22: `with Domain(<deadline>)` is bounded; this backend parks the join
               unbounded (#59)                        (codegen_gate.c:2604)
decline: d@22: this statement does not lower natively  (codegen_gate.c:3654)
decline: main@20: a body statement does not lower      (codegen.c:5420)
decline: main@20: task does not lower (see the lines above)  (codegen.c:8273)
velo: why_not_native.velo:1:1: error: the C backend cannot natively compile this program
```

Each line names **the declaration or binding** a reader must go and look at, **`@`
its source line**, the **rule** that fired, and the **gate** that owns the rule.

**Read it top-down.** The FIRST line is usually the specific rule that fired, with
the source location of the gate that owns it; each line after it is an enclosing
scope reporting the same refusal as it unwinds; the last is the program-level
refusal — which is why the line just before it says "see the lines above".

**Speculative declines are expected in the output.** A gate is asked about
constructs that then lower another way — a sync call probed for the async path, a
task probed for the owner shape — so a `decline:` line is not by itself a failure.
Only the final program-level refusal is.

Coverage is the task-, Domain- and block-level gates. Together they answer "which
declaration" and "which SOURCE LINE" always, and "which rule" whenever the rule
lives above the statement layer. The statement and expression gates are not
individually instrumented — there are hundreds — so a decline inside one reports the
failing statement's line (`this statement does not lower natively`), which is enough
to read the construct and find `native_stmt_ok`'s arm for its kind.

Any new `return False` in a gate should use `CG_DECLINE(node, "reason")`
(`codegen_internal.h`), which always evaluates to `False` so it drops into a
`return` unchanged. The reason is a short RULE, not a sentence — it is read in a
list — and it must name the rule the CONDITION actually tests: a review of the first
pass found three reasons shifted one place relative to their conditions, and a wrong
reason is worse than none, because it sends the reader to audit the wrong thing.

This exists because the alternative was measured: learning which task declined and
where meant adding `fprintf` probes to a throwaway copy of the tree and bisecting,
twice in one session. The gates are the part of this backend one interrogates most
and which answered least.

## Asking the compiler about a module

`velo --outline <module>` prints a module's declarations with no bodies,
`velo --slice <module>.<name>` one declaration and the signatures of what it
calls and constructs, and `velo --facts <module>.<name>` what the compiler
knows about a task or method. They run nothing from the program, take `--json`, and answer for a
broken module as far as it parses. See
[Compiler queries](../compiler-queries.md).

## Which children run on another core: `--why-pinned`

Under `--cores N` a child is **placed** on another scheduler only when the
checker classifies its `spawn` site as remote-safe — one predicate
(`velo_lang_spawn_placement`, `include/velo/lang/placement.h`) that both
backends read, so a program places its children identically whichever backend
runs it. `velo --why-pinned prog.velo` prints the verdict per site, in the
spirit of `--why-not-native` (a front-end report: nothing runs, exit 0):

```
$ velo --why-pinned tests/system/scripts/why_pinned.velo
spawn: Runner.go@19: remote-safe (parking child)
spawn: main@39: remote-safe (parking child)
spawn: main@42: remote-safe (parking child)
spawn: main@44: pinned: body-chan-recv: the child's reachable body receives from a channel (`recv(ch)` or a `for` over one): every receiver of a channel shares one home (DEC-447-5), so a receiving child stays on its spawner's core; sending, len and close cross cores since S3
spawn: main@46: remote-safe (parallel for child)
```

Each line names the declaration (a method as `Owner.method`), `@` the spawn's
source line (a `parallel for`'s synthesized spawn reports at the loop's line),
and for a pinned site the **rule id** and its one-line reason. A site is
remote-safe as a `parallel for child` (S1) or a `parking child` (S2, gitea
#447 DEC-447-4 (b), DEC-447-5 (a)): a resolved, non-generic user task whose
every parameter type crosses safely (words, `str`/`bytes`, moved
`Socket`/`File`, a `Chan` — since S3 a borrowed pointer to a spinlocked cell,
unless its values carry a handle — and copied compounds whose parts cross in
turn — a protocol fans out to every struct that satisfies it), whose result type does too, and whose
reachable body receives from no channel (`recv`, `for x in ch`) and reaches
no `Emit`-carrying or coroutine `@extern`. The rule table
(`include/velo/lang/placement.h`, one row per id): `arg-func`, `arg-future`,
`arg-extern-handle`, `arg-unknown` (a parameter, or a field/element of one,
shared by pointer or unclassified), `arg-chan-handle` (a `Chan` parameter
whose values carry an `@extern` handle or a `Socket`/`File` anywhere inside
them — a placed sender could keep using a handle it sent to a receiver on
another core, gitea #490), `arg-borrow` (an argument is a Socket field
the child borrows, `spawn f(p.stdout) inside d`: it stays in the spawner's
pool, so the child runs on the spawner's core, gitea #1573),
`result-shared`, `body-chan-recv`,
`body-emit`, `body-unresolved`, `body-depth` (what the callee's reachable
body does), `coroutine-extern`, `method-spawn`, `unresolved-callee` (the
site's shape), and `unchecked` (a check that recorded no types); `arg-chan`
and `body-chan` are retired rows (S3 made the channel cross-core) kept so no
id renumbers — they are never printed. A pinned child is never wrong, only
sequential — the same posture as a C-backend decline.

