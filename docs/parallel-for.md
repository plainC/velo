<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Parallel `for` — design of record (gitea #79)

## Current state (2026-12-02): EPIC CLOSED (gitea #79, 2026-09-06); chunking landed (gitea #1733)

**Status:** complete for v1. All DEC-79-1..14 ruled as recommended (user
2026-09-05); L-DEC-1..5 (lowering, section 10.4) ruled as recommended.
Scope: no-copy tensor/array builder; body must be synchronous (DEC-79-14);
shared-state reductions rejected in v1.

**Landed slices (git log):**
- design of record `c9a2a69f`; lowering design `2c8dae1c`
- slice 1 `175efbe7` grammar + checker rules (mutation rule, sync fence)
- slice 2a `2d29cf2b` result-binding surface + checker
- minimal lowering `6f9bcbc8` the no-copy array builder, VM+native
- capture `d401392d` free-variable capture (scalar/str by value, rank-1
  Array shared)
- N-D `92a7f096` row-yielding tail body -> [n, m]
- docs `585cd95f` user guide + close-out; velofmt needed no code change
- epic close `67ed0703` velofmt round-trip pin
- Fault propagation: a faulting body now faults the loop (FP-S1, pinned by
  `fault_parallel_for_body_propagates`), per docs/fault-propagation-design.md.
- Chunking (gitea #1733, section 13): at most 256 children per loop unless a
  capture can make one iteration wait on another (a `Chan`, a `shared`
  collection, a TLS connection); `return` in a body refused and the count
  bound once (gitea #1741), and so are `fail` and a postfix `!` (gitea
  #1744); a chunk's iterations run inline in its driver, so a body that
  parks still lowers natively (gitea #1745); pinned by
  `test_lang_codegen_pfor_chunks`.

**Banked, not built (section 8b / section 11):**
- Atomic reductions (`total += x`): own design; a compile error until then.
- Result rank >= 3, a `range` count that disagrees with the result's row
  count, and more than 14 captures: compile errors.
- Grain control (a user-chosen chunk length): the bound is fixed (section 13).
- A captured rank>1 `Tensor`, sum, enum, optional, bytes, char or
  parking-or-mutating func is a compile error at the loop naming it; a
  `List` of int, float or bool is shared by pointer (read only, the
  spawner waits at the join: `velo_lang_cross_pfor_shares`, the E8 crossing
  cell); any other plain list, a dict, set or tuple and a pure function value are
  copied in as spawn arguments (once per chunk), an unannotated result takes
  its `Array[I64]`/`Array[F64]` from the tail; a `shared` Dict/Set handle
  and a `Chan` are admitted (shared by reference; DEC-79-14 amended 2026-11-12, section 4.1), and a struct or
  `self` (copied in as a spawn argument; its handle fields take sends and
  writes; two names bound to one struct compare unequal by identity).
  `pfor_capture_kind_ok` is the single place that grows.
- A nested `parallel` loop in a body is a deliberate compile error
  (`check_parallel_body_sync` in typecheck.c).

**Open DEC items:** none. DEC-1742-1 was ruled P2 (user, 2026-12-02) and is
built (section 14.2 "As built"): a loop that keeps one child per iteration
past the registry is refused up front; a growable registry (P3) is gitea
#1754. Section 14.1 (chunk fairness) landed (gitea #1742): the chunk
driver's loop is a `coop for` that yields on time.

**Next slice reads:** "11. AS LANDED" and "12. EPIC CLOSED" first; then
"10.3 The one genuinely new piece: a SHARED array arg", "10.5 Risks" and
"13. Chunking" for any lowering change; "4.1 The body is SYNCHRONOUS" and
"5. The mutation rule" for checker changes; "8b. Future extensions" for
atomic reductions. Section 8's slice plan is superseded by "10.4 L-DEC-5".


**ALL RULINGS MADE (user, 2026-09-05): the DEC-79-1 … DEC-79-14 recommendations
in §7 are accepted AS RULED.** The three refinements the maintainer added
during the round are folded in: (1) the primary and only v1 scope is the
**no-copy tensor/array builder** — "this tensor/array is the most important
scope"; (2) shared-state reductions (`total += x`) are **rejected in v1** and
banked as a future opt-in **atomic-reduction** relaxation (§8b) — "later we
might extend it to something else like total+=x with atomic increment"; and
(3) the body is restricted to **synchronous** constructs — "reject everything
complex in it that would like double the compiler code … you cannot spawn,
create domain, etc. unless they are cheap to implement" (DEC-79-14, §4.1).
Slice 1 of §8 is authorized. The census (§2–§3) and the argument (§2, §4–§6)
are the record of why.

## 1. The ask (verbatim intent)

> "do we have parallel for on the backlog? i prefer a simple approach. spawn
> i child for each round. if there is something mutable that would need a lock
> or something the compiler should just reject the code. a nice error message
> that in parallel for you can only mutate what you create inside the loop."

Then, sharpening it (2026-09-05):

> "can we do without copy. i think this is the parallel for idea. it is for
> **tensor creation**."

That second message is the load-bearing one. It reframes the whole feature:

- **The purpose is building a tensor/array in parallel** — each iteration
  computes one element (or one sub-slice) of a single output, e.g. `out[i] =
  f(i, inputs)` for every `i` at once.
- **No copying.** The children must write DIRECTLY into disjoint regions of
  one shared output buffer, and READ the input tensors by SHARED reference —
  not through the per-child region *copy* that ordinary `spawn` uses. Copying
  a large tensor per child would defeat the point.
- **Share-nothing-writable, enforced by rejection.** Because the buffers are
  now genuinely SHARED (not copied), a write to anything an iteration did not
  create is a *real* data race — so the compiler must refuse it, with the
  teaching message *"in a parallel for you can only mutate what you create
  inside the loop."* Under the no-copy model this rejection is
  **safety-critical**, not merely pedagogical.

So the feature is: **a data-race-free parallel tensor builder** — inputs shared
read-only, the output filled by disjoint per-index writes, and any other
mutation of shared state rejected at compile time.

## 2. Why no-copy is safe here (the core argument)

Ordinary `spawn` copies its arguments into a per-child region (§3.5) precisely
because it cannot know that the child won't race the parent over a shared
value. A parallel-for gives the compiler the one thing that makes sharing
provably safe, so the copy becomes unnecessary:

1. **The output is written by DISJOINT indices.** Child `i` writes only
   element/slice `i` of the result. Different `i` ⇒ different memory. Two
   threads writing non-overlapping addresses is not a data race, full stop
   (no synchronization needed for correctness; see §2.1 on the memory model).
2. **The inputs are never written.** The mutation rule (§5) rejects any write
   to state the body did not create, so every outer tensor the body reads is
   immutable for the whole parallel region. Many readers, zero writers ⇒ safe
   to share by const reference, no copy.
3. **The join is a barrier.** The implicit nursery drain at the region's end
   (§3.1) establishes happens-before between every child's writes and the
   parent's subsequent read of the finished tensor — so the parent never
   observes a half-written buffer.

Nothing else in the body may touch shared *writable* state — and that is
exactly what the rule enforces. The result: **zero copies, zero locks, zero
races**, checked at compile time. This is also why the feature is a natural
fit for the de-boxed `Array`/`Tensor` (#49): the one type `spawn` could not
copy (`array_fence`, §3.5) is the one type this construct shares instead of
copying — the fence's premise ("no cross-region copy") simply does not apply
when there is no copy.

**That premise has since been retired, and the sharing here has NOT.** gitea
#111 gave the region an over-aligned allocation and both backends a deep copy,
so an ordinary spawned `Array`/`Tensor` argument is now SNAPSHOTTED like any
other by-reference argument. A parallel-for child's buffer must still cross by
POINTER — that is the whole construct — so the exception is keyed on the
`pfor_spawn` marker rather than on "the argument is an Array", which stopped
being a sufficient test the moment an ordinary Array argument could cross at
all. The marker is now carried at BOTH ends of the edge (the SPAWN and the
synthesized child's PARAMS, ast.h) and into the bytecode
(`VELO_SPAWN_PFOR_BIT`), because the VM has to make the same distinction the
checker does. See docs/tensor-design.md's *The crossing slice*.

### 2.1 Memory-model note (correctness, not performance)

velo runs a work-stealing multi-core scheduler (children may land on different
OS threads). Disjoint writes from different threads are race-free by the C11
memory model; the nursery drain/join provides the release/acquire edge before
the parent reads. **False sharing** (two children writing different elements
that share a cache line) is a *performance* concern, never a correctness one —
noted as future tuning (slice granularity / padding), not a v1 blocker. This
must be stated in the design because "sharing one buffer across threads" reads
as dangerous until the disjointness + barrier argument is made explicit.

## 3. Census — what already exists (grounded, file:line)

The decisive finding for scoping the work: **the checker's symbol table is FLAT
per task — no block scopes — and there is no value-provenance analysis
anywhere.** Safety for the existing `spawn` comes entirely from **deep-copying**
arguments into per-child regions in the C backend, keyed on the callee's
parameter *types*. The no-copy parallel-for deliberately does NOT reuse that
copy path (§3.5); it reuses the nursery lifecycle and adds shared-buffer
plumbing.

### 3.1 `with Domain()` + `spawn` + the nursery (the join machinery we reuse)

- `VELO_AST_WITH` (`include/velo/lang/ast.h:180`): `a` = optional deadline ms,
  `text` = domain name, `b` = body. `VELO_AST_SPAWN` (`ast.h:183`): `a` = the
  `VELO_AST_CALL`, `text` = `inside d` name. `parse_with` (`parser.c:2631`),
  `parse_spawn_expr` (`parser.c:2692`; operand must be a call, 2706).
- Nursery lifecycle: `emit_async_domain_block` (`codegen_async.c:5853`) →
  `velo_nursery_init`; block nursery **slot = lexical nesting depth**
  (codegen_async.c:5866). `emit_domain_drain_join` (codegen_async.c:5643) is the
  exit join (`velo_nursery_drain(...) > 0`) — **this is the barrier of §2.3**.
  `emit_domain_exit_joins` (codegen_async.c:3870) for `return`/`break` escapes.
  Spawn: `velo_nursery_reserve` (codegen_async.c:1875) +
  `velo_module_spawn_v(&velo__t->velo__nursery[slot], ...)` (codegen_async.c:1343).
- **spawn/await/with are ASYNC-ONLY** — no sync-backend statement case. A task
  containing them is forced to state-machine lowering by `node_has_async_impl`
  (`codegen.c:1506`) → `task_is_async` (codegen.c:1588). A parallel-for
  therefore **always forces async**, like `coop`/`Domain` (no sync path).

### 3.2 The `for` loop

- `VELO_AST_FOR` (`ast.h:121`): `text`=loop var, `a`=type ann, `b`=iterable,
  `c`=body; named-loop label in `label`/`label_len` (`ast.h:722`). `parse_for`
  (`parser.c:1907`). **Loop var is already IMMUTABLE both backends** (c1a1b2b,
  pinned by `test_tc_loop_var_immutable`) — the posture a parallel-for wants.
- `coop` precedent: a **soft keyword** before `for`/`while` (`parser.c:2933`)
  that is just `node->flag = true` (parser.c:2946) and forces async
  (codegen.c:1520). **`node->flag` is taken by `coop`**, so `parallel` needs a
  distinct marker — recommend a loop-kind field (DEC-79-1).

### 3.3 Tensor / Array — the result and input types (#49)

- `Array[T]` / `Tensor[T, [dims]]` are dense, unboxed numeric storage
  (`docs/lang/README.md` §"Array"/"Tensor"; `src/velo/lang/` tensor arms). A
  tensor VIEW (reshape/transpose/slice) is zero-copy with strides-in-elements
  (T4) — relevant because "write element/slice `i`" is a strided store into the
  result's buffer.
- `array_fence` (`typecheck.c:3068`) currently refuses a `TY_ARRAY` param or
  result of a `spawn`, because its 64-aligned block "has no cross-region copy."
  **The parallel-for's whole point is to NOT copy** — so this fence must gain a
  parallel-for-aware exception (DEC-79-8): a shared read input and an in-place
  written result are both fine precisely because neither is copied.
  *(Written against #79's tree. The fence no longer refuses a spawned Array —
  gitea #111 gave it a deep copy — but the exception is unchanged and is now
  the ONLY uncopied Array crossing; see §2 and docs/tensor-design.md's* The
  crossing slice*.)*

### 3.4 The checker's write-control (where the rule hooks in)

- `sym_t {name, len, ty, annotated, mutable, poisoned}` (`typecheck.c:382`);
  table `tc->syms`/`tc->nsyms` (typecheck.c:535). **Flat per task**; `check_block`
  pushes no scope frame; a `let` in a loop body persists into the task table
  (typecheck.c:5384 note). `sym_find` (typecheck.c:5259), `sym_define`
  (typecheck.c:5344).
- `check_mutation_root` (typecheck.c:5274) walks an ASSIGN target's ATTR/INDEX
  chain to the root IDENT and rejects mutating an immutable binding — **the
  chokepoint for the parallel-for rule** (§5). `VELO_AST_ASSIGN` (`ast.h:115`)
  dispatches here (typecheck.c:13785).
- Domain-name stack `tc->domains`/`tc->n_domains` (typecheck.c:749), pushed by
  the WITH case (typecheck.c:14498).

### 3.5 The spawn copy model (what we deliberately DON'T reuse)

- `param_needs_arg_region` (codegen_async.c:1447) + `param_arg_copy_kind`
  (codegen_async.c:1428) snapshot each spawn arg into a per-child
  `velo_region_t`. "FOUR SITES, ONE SET" (codegen_async.c:1441). This is the
  copy the user wants to avoid. The parallel-for's children take **shared
  pointers** to the input tensors and to their own output slot instead — new
  plumbing, not the region path (DEC-79-4).

## 4. The shape of the feature

A parallel-for **builds a result by computing each element/slice concurrently**,
then joining. The body is a pure function of the loop index and shared
read-only inputs, and it **yields the value for its own slot** — it does not
write the output explicitly, which is what keeps disjointness structural (a
child cannot target the wrong slot because it addresses no slot at all):

```python
# per-element (recommended v1 surface, subject to DEC-79-1/3)
out: Tensor[f32, [n]] = parallel for i in range(n):
    input[i] * 2.0 + bias        # reads shared `input`/`bias`; yields out[i]

# desugars (conceptually) to:
out = Tensor.empty(f32, [n])     # allocated once, up front
with Domain() as _p:
    for i in range(n):
        spawn __fill(out, i, /* shared const */ input, bias) inside _p
    # implicit drain = the join barrier; `out` is complete after it
```

The children share `out` (writing only slot `i`) and share `input`/`bias`
(read-only). No arg is copied. The join makes `out` safe to read afterward.

**Granularity is the programmer's, via the iterable.** `parallel for i in
range(n)` is one child per element; `parallel for r in range(nrows)` with a
body yielding a row is one child per row (coarser, less overhead). The language
does not choose chunk size — the loop range does (DEC-79-7).

Because the construct forces async (§3.1), **both backends support it** (VM +
native, sugar over Domain+spawn+nursery both already lower); there is no
sync-backend path.

### 4.1 The body is SYNCHRONOUS — the "cheap to implement" fence (DEC-79-14)

The enclosing parallel-for (the spawn+drain) is async, but **each child's body
is restricted to synchronous constructs.** A body may NOT itself `spawn`, open
a `with Domain()`, `await`, `select`, `sleep`, or run a `coop` loop. The
maintainer's rule (2026-09-05): *reject anything that would roughly double the
compiler code — you cannot spawn, create a Domain, etc., inside the body unless
it is cheap to implement.*

**Amended (user ruling 2026-11-12): a body may send and receive on a
channel**, a captured `Chan` included. Each iteration already runs as its own
spawned child, so a channel park costs no new lowering on either backend.
Under `--cores N` a child that receives runs on the spawner's core (every
receiver of a channel shares one home, DEC-447-5 (a)); one that only sends is
placed like any other.

This is not just a scope limit; it is the property that keeps the feature
**cheap**. A synchronous body lowers as an ordinary **plain function**
(`task_emits_plain_fn` / the codegen_feature_spawn.c sync path) — no per-child state machine,
no nested nursery, no re-entrant async walker (a body that sends or receives
on a channel parks, and lowers as an ordinary spawned child: the amendment
above). Allowing async constructs inside would compound the state-machine
machinery per child (nested parking, nested Domain slots) — exactly the
doubling the rule forbids.

**What is cheap and allowed** (a plain sync computation, the tensor-creation
kernel): reading the loop var and shared inputs (indexing, scalar reads), local
`let` bindings (created-inside, mutable), arithmetic and math/native-function
calls, elementwise tensor expressions, `if`/`elif`/`else`, nested **plain**
`for`/`while` loops, calls to synchronous functions, and the tail yield.

**Enforcement is near-free and reuses existing machinery.** The async-forcing
detector `node_has_async_impl` (codegen.c:1506) already answers "does this
subtree contain an async construct" — so the gate is essentially "if the body
`node_has_async_impl`, reject with a clear diagnostic" (channel send/recv
excepted since the amendment). A finer allow-list, if
wanted, follows the `is_domain_stmt` (compiler.c) / `native_domain_ok`
(codegen.c) precedent the `with Domain()` block already uses for its own
restricted body — one row per allowed construct, not a grammar change.

## 5. The mutation rule — safety-critical under no-copy

*"You can only mutate what you create inside the loop."* Under the no-copy
model this is what makes sharing sound: outer tensors are shared, so any write
to them from a body would be a genuine race, and the compiler refuses it.

**The sanctioned exception: a `shared` Dict/Set handle.** A captured handle
takes writes (`d[k] += 1`, `with d.transaction():`) because the collection is
internally synchronized and a block gives multi-key consistency; rebinding the
handle is still refused. See docs/shared-collections-transactions.md §4.4.

**Mechanism (one boundary index, no scope-frame refactor).** On entering a
parallel-for body — after binding the immutable loop var — record `tc->nsyms`
as `boundary`. A symbol at table index `>= boundary` was created inside this
iteration; one at `< boundary` is captured from an enclosing scope. In
`check_mutation_root`, when the resolved root's index is `< boundary` and we
are inside a parallel-for, raise the teaching diagnostic. Nested parallel-fors
keep a small boundary stack and test the innermost.

**Caught for free** (assignment-shaped mutation of a captured root): `x = …`,
`x += …`, `x.f = …`, `x[i] = …`. `check_mutation_root` already walks to the
root; we add one index comparison. This catches the reduction mistake
(`total = total + v`) the user specifically wants rejected.

**The result write is NOT user mutation.** The body *yields* its slot's value;
the runtime performs the single disjoint store. So the user never writes `out`
and the rule never has to make an exception for it — disjointness is structural
(DEC-79-11).

**Needs a decision (DEC-79-9):** mutation through a *method call* on a captured
receiver (`outer_list.append(v)`, a `mut self` method on a captured struct) is
a CALL, not an ASSIGN, so `check_mutation_root` misses it. Under no-copy these
ARE real races, so v1 should reject them: recommend rejecting a call whose
receiver root is captured AND whose method is a known built-in mutator or takes
`mut self`.

**Calls that write for the body.** An outer binding passed to a `mut`
parameter is a write to it, and refused with the same message. A captured
value whose type can hold a `mutates` function value (the closure itself, a
container or struct holding one, a protocol) cannot be used in the body at
all: calling it, or handing it to a task that may call it, would run the
closure's writes from every iteration at once.

**Aliasing bindings.** `mut b = a` of an outer List, Dict or Set aliases it,
so a write through `b` would be a write to `a` that the rules above (keyed on
the name written) cannot see: the binding itself is refused
(`reject_parallel_outer_alias`). It is conservative: a `mut b = a` that only
reads is refused too, because a loop capturing a List, Dict or Set is not
lowered yet. A struct or Array capture needs no rule here (a struct is copied
into the child, an Array is shared read-only, and the frozen-parameter check
refuses a write through the alias). Every other route is refused by the frozen-binding rule: inside a parallel
for a captured List, Dict or Set (also through a tuple, an optional or an
error union) is frozen, so a write through any alias of it (an element,
`get`, a tuple or list literal, a conditional, a call's or a lambda's result,
a later `b = a`, a loop variable over it) is refused where it is written, with
the loop's own message. A `for` target named like an outer binding rebinds that
binding, so a write through it is refused too. An alias that is only read is
accepted; a shallow `.copy()` of a list of lists is still frozen at its
members.

## 6. Getting results out, and parity-testability

The result IS the tensor/array, filled in place by disjoint index — Model **β**
of the original draft, but **with no copy**: one buffer allocated up front,
each child storing its own slot. This has the property the codegen-parity suite
needs: the observable result is **iteration-ordered and therefore
deterministic**, so VM stdout and native stdout agree and the feature is
directly pinnable. (A body that `print`s directly instead of yielding a value
is order-nondeterministic and NOT parity-testable — the examples must yield
into the result, which the tensor-creation framing makes the natural thing to
do anyway.)

## 7. Decisions required (DEC-79-*)

Each carries the doc's recommendation; the maintainer rules.

- **DEC-79-1 — Surface spelling & node marker.** Recommend `parallel for i in
  xs:` — a `parallel` **soft keyword** before the loop, mirroring `coop`
  (parser.c:2933). Because `node->flag` is `coop`'s, add a **loop-kind** field
  (`plain`/`coop`/`parallel`) so the three are mutually exclusive by
  construction. New soft keyword ⇒ naming-freeze **R-entry**. The
  result-binding form `out: T = parallel for …:` is part of the surface.
- **DEC-79-2 — No-copy sharing model.** Recommend: input tensors/values read by
  the body are **shared read-only by const reference** (no per-child region
  copy); the result buffer is **allocated once and shared**, each child writing
  only its own slot. This is the user's explicit "without copy." (Supersedes
  the original draft's copy-capture recommendation.)
- **DEC-79-3 — Result = the tensor, body yields its slot's value.** Recommend
  `out: Tensor[T,[n]] = parallel for i in range(n): <body yielding T>` — the
  body's tail expression is the value stored at slot `i`; no new `yield`
  keyword, no explicit `out[i] =` in user code.
- **DEC-79-4 — What the children receive.** Recommend shared pointers to the
  input tensors and to the output slot, NOT the spawn region-copy path
  (codegen_async.c:1447). New plumbing; the safety proof is §2.
- **DEC-79-5 — The mutation rule mechanism.** Recommend the single
  boundary-index of §5 (no block-scope refactor).
- **DEC-79-6 — Backends.** Recommend **both** (VM + native), always
  async-forced, no sync path.
- **DEC-79-7 — Granularity / spawn cap.** Recommend **one child per iteration**,
  the granularity chosen by the programmer's loop range; lean on the nursery
  child cap that already **grows** (starts 64, doubles). Honest cost: `parallel
  for i in range(1_000_000)` spawns a million children — v1 accepts it;
  **automatic chunking is named future work**. (For tensors, writing a body
  that fills a *row* per child is the idiom that keeps the child count sane.)
- **DEC-79-8 — Array/Tensor fence INVERTS.** Recommend a parallel-for-aware
  exception to `array_fence` (typecheck.c:3068): a shared read input and an
  in-place-written result are permitted precisely because neither is copied.
  This is the crux of the no-copy design and the sharpest change from the
  original draft.
- **DEC-79-9 — Mutating-method detection.** Recommend rejecting a call whose
  receiver root is captured AND whose method is a known built-in mutator or a
  `mut self` user method (safety-critical under no-copy); document any residual
  boundary.
- **DEC-79-10 — Disjointness proof for the OUTPUT.** Recommend the structural
  guarantee of DEC-79-3 (the body yields, the runtime stores at the loop
  index) so the compiler need not *prove* an arbitrary `out[expr] = …` is
  disjoint. An explicit user-written `out[i] = …` with a proof that `i` is the
  loop var is a possible future extension, out of v1 scope.
- **DEC-79-11 — Interaction with existing constructs.** Recommend for v1:
  **forbid** `break`/`continue` out of a parallel-for body (ill-defined once
  children are spawned); **forbid** `coop`+`parallel` on one loop (structural
  via the loop-kind enum); **allow** nesting a parallel-for inside a Domain
  (nursery slot per depth). Nesting a parallel-for *inside another
  parallel-for's body* is **forbidden by DEC-79-14** (a parallel-for is an
  async construct, so it cannot appear in a synchronous body) — this also caps
  the multiplicative child-count blow-up for free. `return`/`fail` out of a
  body follows the existing Domain escape-join rules. *(`return`: superseded,
  refused like `break`/`continue`, section 13, gitea #1741.)*

- **DEC-79-14 — The body is synchronous (the "cheap to implement" fence).**
  Recommend restricting a parallel-for body to synchronous constructs (§4.1):
  no `spawn`, `with Domain()`, `await`, `select`, `sleep`, or `coop` inside it
  (channel send/recv was on the list until the 2026-11-12 amendment, §4.1)
  — each child then lowers as a plain sync
  function (the cheap emitter), and the gate reuses `node_has_async_impl`
  (codegen.c:1506) plus the `is_domain_stmt`/`native_domain_ok` allow-list
  precedent. This is the maintainer's ruling that the body must not roughly
  double the compiler; it is recommended AS RULED.
- **DEC-79-12 — Result shape v1.** Recommend v1: body yields a **scalar** `T`,
  result is `Array[T]`/`Tensor[T,[n]]` of length = iteration count. Body-yields-
  a-slice (result `[n,m]`, body yields `[m]`) is a clean extension — v1 or v2
  at the maintainer's call.
- **DEC-79-13 — Reading a `mut` outer tensor.** Recommend allowed (shared,
  read-only for the region's duration): the rule forbids writes, and inside the
  parallel region only the children run, so no concurrent writer exists.

## 8. Slice ladder (once the DECs are ruled)

1. **Grammar + AST + checker, no lowering.** `parallel` keyword, loop-kind
   marker, the mutation rule (§5) + teaching diagnostic, `parallel while`, the
   DEC-79-11 forbidden interactions, the DEC-79-8 fence exception (checker
   half). Backends **decline** loudly. Pin: checker-only tests for the
   rejection message and the accepted shapes; a decline test on both backends.

   **AS LANDED (2026-09-05).** Notes for the lowering slices:
   - **The marker is a dedicated orthogonal `is_parallel` bool on the FOR/WHILE
     AST node, not a `loop_kind` enum migrating `coop`.** `node->flag` means
     `coop` on a loop and ~11 sites read `flag`/`!flag` on a FOR/WHILE (several
     using `!flag` to mean "generator-pull candidate"); migrating them is its
     own regression surface and buys nothing while parallel loops DECLINE — the
     VM `co_fail` and the native gate `CG_DECLINE` short-circuit before any
     coop/generator `flag` reader, so a parallel loop never reaches that logic.
     `coop`/`parallel` exclusivity is guaranteed by the parser. Revisit a
     `loop_kind` unification if/when parallel loops actually lower.
   - **The mutation boundary is a `tc->syms` index on the loop-stack entry; the
     divergent back-edge re-check must REUSE pass-1's boundary.** A body that
     legally re-types an outer binding poisons it across the back-edge and
     re-checks; by then `sym_merge` has re-added pass-1's body locals, so a
     fresh `tc_loop_push` sets the boundary too high and misclassifies a
     loop-local mutation as an outer write (review Should-fix; safe direction,
     wrong diagnostic). Fixed by saving/reusing pass-1's boundary; pinned by
     `parallel_for_diverged_local_ok`.
   - Known v1 residue, backend-declined, to close with lowering: a mutating
     method beyond `append` on a captured receiver (DEC-79-9). A channel
     send/recv in the body is allowed since the 2026-11-12 amendment (§4.1).
2. **VM lowering (`compiler.c`).** Desugar to Domain+spawn+nursery + the
   shared-buffer/result-slot model; no arg copy. Pin: VM-only correctness with
   deterministic ordered tensor results.
3. **Native lowering (`codegen.c`/`codegen_async.c`), gate lifted LAST in the
   same commit.** Reuse the nursery emitters; shared const-pointer inputs; the
   in-place disjoint result store; NO region copy. Fence-lift in a scratch copy
   first to read the real emitter errors. Pin: codegen-parity diffing native vs
   VM on ordered tensor results, **plus `tools/parity-asan.sh`** on every shape
   (a shared-buffer bug is exactly the kind ASan catches and an unsanitized run
   does not).
4. **`velofmt`** — the `parallel` modifier and the result-binding form;
   round-trip/idempotence (the corpus gate picks up `examples/parallel_*.velo`).
5. **Docs** — a `## Parallel loops` section in `docs/lang/README.md`; the
   `parallel` R-entry in `docs/lang/naming.md`.

## 8b. Future extensions — explicitly NOT v1 (banked so they are not lost)

v1's scope is exactly the no-copy tensor/array builder above; the maintainer
confirmed that is "the most important scope." Two extensions are anticipated
and deliberately deferred — recording them here keeps v1's mutation rule clean
(it rejects both today, correctly) and marks the intended growth path:

- **Atomic reductions** (`total += x` inside the body). This is the one case
  where a body would mutate *shared* state — a reduction variable — and today
  the mutation rule REJECTS it (v1-correct: it would otherwise need a lock).
  The planned relaxation is an **opt-in atomic-reduction** form: a specifically
  declared reduction target whose `+=`/`*=`/`min`/`max` update lowers to an
  atomic op (or a per-child partial + a final combine), not a lock. Until that
  lands with its own design, `total += x` against a captured root stays a
  compile error with the teaching diagnostic — so shipping v1 does not paint
  the rule into a corner; the future form is additive.
- **Automatic chunking / grain control.** v1 spawns one child per iteration and
  leaves grain to the programmer's loop range (DEC-79-7). A future form may
  choose a chunk size (Chapel `forall`-style) so a very large element count
  does not become an equally large child count.
  *(Landed as a fixed bound of 256 children, section 13; a user-chosen grain
  is still future work.)*

## 9. Precedent scan (one line each)

- **Rust `rayon` `par_iter().map().collect()`** — a parallel map into an
  ordered collection, data-race freedom by the type system, not a runtime lock;
  the closest match to velo's no-boxing/static spirit and the no-copy result.
- **NumPy / JAX `vmap`, array comprehensions** — the tensor-creation framing:
  "compute every element in parallel and assemble the array"; exactly #79's
  purpose.
- **Chapel `forall` filling an array** — one iteration per index writing its own
  element of a shared array, no per-iteration copy; the direct analogue of the
  no-copy disjoint-write model here.
- **OpenMP `#pragma omp parallel for`** — shared-by-default with explicit
  `private`/`reduction` clauses; velo inverts it (share-nothing-writable by
  default, reject the write) and needs no clause vocabulary.
- **Go `for { go f() }`** — the manual shape with no static race check; #79
  makes the compiler the checker.

---

## 10. Lowering design (sub-round, 2026-09-05) — grounded by a second census

**L-DEC-1 … L-DEC-5 ACCEPTED AS RULED (user, 2026-09-05).** The tail-expression
slot value and the revised slice plan refine (and where noted supersede) the §7
rulings; slice 2 of §10.4 L-DEC-5 is authorized.

Slice 1 shipped the grammar/AST/checker for `parallel for` as a **statement**,
with both backends declining. This section designs *how it lowers*, and it
reaches a conclusion that shrinks the remaining work: **a parallel-for is a
FRONT-END DESUGAR into an implicit synchronous task + an implicit `with
Domain()` + a spawn-loop, after which BOTH backends lower it with the spawn +
nursery machinery they already have.** The only genuinely new backend work is
admitting an `Array`/`Tensor` as a SHARED (non-copied) spawn argument. Census
anchors are inline.

### 10.1 The surface, finalized (confirms DEC-79-3; drops the bare form)

The result is produced by a **binding whose body's tail expression is the slot
value**:

```python
out: Array[f32] = parallel for i in range(n):
    v: f32 = input[i] * bias      # ordinary body statements (intermediates)
    v * v                         # the TAIL EXPRESSION is out[i]'s value
```

- **Binding required.** `out [: T] = parallel for <var> in <iterable>:` is the
  form; a **bare** `parallel for` (no result) is rejected in v1 — with a fenced,
  no-outer-mutation body it could produce nothing deterministic anyway. (This
  tightens slice 1's grammar, which parsed the bare statement; slice 1's
  *checker rules* — mutation, fence, break-out — carry over unchanged, and its
  test corpus moves to the binding form.)
- **Slot value = the body block's TAIL EXPRESSION**, required on every control
  path (a definite-yield analysis, reusing the definite-return machinery —
  `test_typecheck_definite_return`). This is DEC-79-3's original recommendation
  ("tail-expression body, no new keyword"), now *confirmed by census against the
  alternative*: **`yield` is the wrong tool** — it is parse-gated on
  `in_generator` (parser.c:1826) and lowers to a full suspend/resume state
  machine on both backends (vm.c:5268; codegen_async.c:8007), so reusing its
  spelling would either mark each child a generator (inheriting all that cost)
  or fork the parser gate. A plain array store is the far lighter primitive.
- **Sized iterable only.** The result is pre-allocated, so the iteration count
  must be known: `range(n)` → n, a sized container → `len`. A lazy/generator
  source has no length and is rejected in v1 with a clear message.
  As built (gitea #2043): `parallel for x in xs` over a `List` or a rank-1
  `Array` (an iterable that is not a local is bound to one first) is
  rewritten before the loop is checked into `parallel for k in
  range(len(xs)): x = xs[k]; <body>` (`pfor_container_desugar`), the index
  form the desugar below lowers, `xs` a capture.
- **Result type/shape (v1, DEC-79-12).** Scalar element `T` → `Array[T]` of
  length = the iteration count. The annotation may name it (`out: Array[f32]`);
  an unannotated `out = parallel for …` infers `Array[T]` from the tail
  expression's type. N-D (a tail expression yielding a `[m]` row → `[n, m]`) is
  the slice-3 extension.

### 10.2 The desugar (front end, after type-checking)

`out: Array[T] = parallel for i in range(n): <block ending in E>` rewrites to:

```python
out = Array[T](n)                       # pre-allocate the result buffer
with Domain() as _p:                    # implicit nursery
    for i in range(n):
        spawn __pfor_k(out, i, <captured shared reads>) inside _p
    # implicit drain at block exit == the join barrier; `out` is complete after
```

with a synthesized **plain synchronous** task:

```python
task __pfor_k(out: Array[T], i: int, <shared>: <types>) -> None:
    <block statements>
    out[i] = E                          # tail expression E becomes the store
```

Every piece already exists:
- **Result pre-allocation** — `Array[T](n)` lowers through the existing
  `VELO_AST_CALL_BUILTIN_ARRAY_NEW` path: VM `VELO_OP_ARRAY_NEW` →
  `velo_lang_array_new` (vm.c:2607); native `velo_cgarray_new` (codegen.c:13550).
  The length comes from the range arg / `len` (codegen.c:14059 axis-0).
- **The child task synthesis** — the checker already builds whole
  `VELO_AST_TASK_DECL`s with `derive_named` + a cloned `VELO_AST_BLOCK` body +
  synthesized params, roots them with `velo_ast_own`, and signs them with
  `build_task_sig` (the `@derive` machinery, typecheck.c:23357-23407;
  `velo_ast_clone`, ast.c:270, lifts the body). The **captured shared reads**
  are the body's free variables that resolve to outer bindings — gathered the
  way the closure capture set is computed for lambdas (since #567 S0 the
  shared `capture_plan.c`; `collect_lambda_caps` was its native predecessor).
- **The tail-expression → store rewrite** — the cloned body's tail expression
  becomes an `out[i] = E` index-assign, which lowers through the existing
  `TY_ARRAY` store path: VM `VELO_OP_SET_INDEX`/`TENSOR_INDEX_SET` →
  `velo_lang_array_set` (vm.c:3793); native the fusion-loop store template
  (`velo_dtype_store_f64/i64` into a contiguous block, codegen.c:17344-17354).
- **The spawn-loop + Domain drain** — ordinary `with Domain()` + per-iteration
  `spawn … inside _p`, lowered by `emit_async_domain_block` /
  `emit_domain_drain_join` (codegen_async.c:5853/5643) and the VM's spawn/nursery
  ops. Because the desugar emits these standard constructs, **both backends
  light up together** — there is no separate hand-written parallel-for emitter.

### 10.3 The one genuinely new piece: a SHARED (non-copied) array arg

Ordinary `spawn` deep-copies each argument into a per-child `velo_region_t`
(codegen_async.c:1547). The parallel-for must pass `out` and the shared inputs
**by pointer, uncopied** — which is 90% already there:

- `byref_copy_kind` already returns `ARG_COPY_NONE` for `CT_ARRAY` (it falls
  through to the scalar/shared default, codegen_async.c:1425), and the
  `ARG_COPY_NONE` branch of `emit_native_spawn_arg` (codegen_async.c:1534) emits
  the plain `velo__ch->param = <arg>;` shared-pointer assignment — no region, no
  copy. The `@extern` handle (codegen_async.c:1404, "a bare C-owned pointer,
  SHARED by value … the VM shares the same pointer") is the exact precedent.
- The **only** blocker is the `native_spawn_ok` arg whitelist
  (codegen_gate.c:2481), which omits `CT_ARRAY`. The desugar's spawns admit it
  and route through the existing `ARG_COPY_NONE` share.
- The **`array_fence`** (typecheck.c:3068, which refuses an Array spawn arg
  because "its 64-aligned block has no cross-region copy") gets the
  parallel-for exception ruled in DEC-79-8: these args are SHARED, not copied,
  so the fence's premise does not apply. On the VM, arrays are pool objects
  already referenced by pointer, so sharing is passing the same reference (skip
  `lang_value_deepcopy`'s ARRAY arm for a parallel-child arg).
  *(Written against #79's tree. Post-#111 the VM's spawn snapshot COPIES an
  ordinary Array argument and `lang_value_deepcopy`'s ARRAY arm performs a
  copy rather than refusing one, so "skip it for a parallel-child arg" is now
  an explicit test on `VELO_SPAWN_PFOR_BIT` rather than the default.)*

Safety is unchanged from §2: children write disjoint `out[i]`, never read/write
each other's slot; inputs are read-only (the mutation rule); the drain is the
happens-before barrier. Disjoint writes into one contiguous buffer from
work-stealing threads are race-free by construction.

### 10.4 New lowering decisions (L-DEC-*, for the maintainer)

- **L-DEC-1 — Desugar in the front end, both backends reuse spawn.** Recommend
  the §10.2 rewrite (implicit sync task + Domain + spawn-loop), so there is no
  bespoke per-backend parallel-for emitter — the VM and native paths inherit the
  existing spawn/nursery lowering. This is the central structural decision and
  it is what shrinks slices 2–3.
- **L-DEC-2 — Slot value = tail expression, binding required, bare form
  rejected** (§10.1). Confirms DEC-79-3; supersedes slice 1's bare statement
  form.
- **L-DEC-3 — Sized iterable only in v1** (§10.1); lazy/generator source
  rejected with a clear message.
- **L-DEC-4 — Shared array arg via `ARG_COPY_NONE` + the DEC-79-8 fence
  exception** (§10.3). No new copy machinery.
- **L-DEC-5 — Revised slice plan** (supersedes §8's 2/3 split):
  - **Slice 2** — the front-end desugar (surface finalize: binding +
    tail-expression + sized-iterable check; the implicit-task synthesis with
    free-variable capture; the tail-expr→store rewrite; result pre-allocation)
    **+** the shared `CT_ARRAY` spawn arg on both backends (gate admit + fence
    exception + VM share). Both backends light up. Pin: codegen-parity (native
    vs VM) on 1-D tensor results **+ `tools/parity-asan.sh`** (a shared-buffer
    bug is exactly what ASan catches and an unsanitized run does not). This is
    the substantive slice.

    **Slice 2 landed in two steps.** The minimal shape (no capture) shipped
    first (6f9bcbc8): a capturing body still DECLINED (`parallel_for_captures`
    treated any outer read as unsupported), so both backends lowered only a
    body reading the loop var + intermediate locals.

    **AS LANDED (capture, 2026-09-05).** The follow-up closes the capture gap
    the minimal slice deliberately left open, WITHOUT touching the checker's
    own rules (§5's mutation boundary, the array_fence exception, the
    synchronous-body fence) — only the DESUGAR's decision to lower rather than
    decline changes:
    - `parallel_for_captures` (bool decline) became `collect_pfor_captures`,
      which still scans `tc->syms` the same way but now CLASSIFIES each
      captured name (`pfor_capture_kind_ok`) instead of declining on sight,
      copying `{name, len, ty}` out of the table by value (`tc->syms` reallocs
      on a later `sym_define`, so a raw `sym_t*` would not survive past the
      scan). Two kinds lower: a **scalar** (int/float/bool) or **str**, added
      as an ordinary BY-VALUE child param (the pre-existing scalar/str
      spawn-arg path needed no change on either backend); a **rank-1
      `Array[T]`**, added as a SHARED, uncopied param riding the *same*
      `pfor_spawn`/`ARG_COPY_NONE` machinery `out` already used — the
      checker's array_fence exception and the native gate's `CT_ARRAY`
      admission both key on the spawn's `pfor_spawn` marker rather than on
      *which* arg, so they cover every shared arg of a synthesized spawn for
      free. The VM's `lang_cow_value` Array-share arm (already added for
      `out`) needed no change either, for the same reason: it fires from
      `COW_LOCAL`/`COW_VALUE`, which only a *write* emits, and the mutation
      rule already guarantees a captured array is never written.
    - **Scope decision (not in the original design): Tensor (`ndim > 1`)
      capture stays DECLINED in this slice**, alongside every other
      unsupported kind (struct, list, dict, set, tuple, func, char, …).
      Sharing a rank-1 `Array[T]` needed only a dtype name
      (`velo_dtype_name`) to rebuild its `Array[fmt]` annotation; a Tensor's
      exact shape would need reproducing each axis extent as a literal (and
      guarding against a generic task's dimension-variable axes, which
      cannot be named this way at all) for a shape nothing here yet
      exercises — deferred rather than built speculatively, consistent with
      the "cheap to implement" spirit of DEC-79-14. `pfor_capture_kind_ok` is
      the one place this list lives, so widening it later is additive.
    - Params are capped at `TC_MAX_PARAMS - 2` captures (`out` + `i` take the
      other two); more captures than that, like any other unsupported
      capture, sets `collect_pfor_captures`' `unsupported` flag; an overflow
      (`overflow`) is a checker error — pinned at exactly the boundary by two
      CHECKED-IN cases: `parallel_for_capture_boundary_14` (14 captures,
      exactly fills the 16-slot signature, lowers and runs) and
      `parallel_for_capture_overflow_15_rejected` (15 captures, one past it,
      a compile error).
    - Pinned: `parallel_for_capture_scalar` / `_array` / `_both` / `_multi` /
      `_float_bool` / `_boundary_14` (codegen-parity, native vs VM,
      `tools/parity-asan.sh` clean — between them exercising every supported
      capture kind: int, float, bool, str genuinely read in the body, and a
      shared Array, plus the 14-capture boundary) and
      `parallel_for_capture_containers` / `_pure_func` (a list, list of
      lists, dict, set, tuple and a pure function value) and
      `parallel_for_inferred_result`.
      `examples/parallel_for_capture.velo` exercises a combined array +
      scalar capture and is part of both `examples_lower_natively` and the
      whole-`examples/` `tools/parity-asan.sh` sweep.
  - **Slice 3** — the N-D extension (tail expression yields a `[m]` row → result
    `[n, m]`): the store becomes a strided block copy rather than one element.
    Smaller than the old "native emitter" framing, because slice 2 already built
    the desugar.

    **AS LANDED (N-D, 2026-09-05, 92a7f096).** The store stayed an ORDINARY
    element-wise multi-index write, not a block copy: child `i` runs `out[i,
    j] = row[j]` for every `j` in the tail row — the same bounds-checked
    multi-index store both backends already lower for user code — so the
    runtime owns the strided offset and there is no hand-rolled
    rowlen/offset arithmetic to get wrong. The leading extent is the
    iteration count; the tail's own shape must equal the result's trailing
    dims, checked structurally (a mismatch is a clean type error, not a
    miscompile). Capture (§10.3) composes with N-D unchanged. v1 lowers
    exactly rank 2 (a rank-1 tail); a higher rank, or a `range(n)` count that
    disagrees with the result's declared leading extent, is a compile error. `examples/parallel_for_nd.velo`;
    pinned by parity + `parity-asan` on the N-D minimal and N-D+capture
    shapes (including a non-square probe) plus `_rejected` cases (typecheck
    group) for rank ≥ 3 and a count mismatch.
  - **Slice 4** — velofmt: already reprints `parallel` (verified); teach it the
    binding + tail-expression form; fixture pin.

    **AS LANDED (velofmt, 2026-09-05).** No code change was needed:
    `apps-velo/velofmt.velo` reprints purely from veloscan's TOKEN stream
    (lexemes + positions + comment trivia) with no syntax awareness of any
    particular statement shape, so the binding prefix, the tail expression,
    and the N-D annotation are just more tokens it already lays out
    correctly. Verified directly: `velofmt < examples/parallel_for_{min,
    capture,nd}.velo` reproduces each file byte-for-byte, the file-argument
    path matches the stdin path, and re-running velofmt on its own output is
    a no-op (idempotent) for all three. `tools/velofmt_roundtrip.sh`'s
    corpus already walks `examples/*.velo` and `tests/lang_cases/*.velo` —
    which already hold the binding form, multi-statement bodies with
    intermediate lets, `if`/`else` inside the body, multi-capture bodies,
    and the N-D form — so no new fixture was needed either; the gate is
    186/186 identity.
  - **Slice 5** — docs (README `## Parallel loops`; naming R16 already shipped).

    **AS LANDED (docs, 2026-09-05).** `docs/lang/README.md` gained a
    `## Parallel loops` section (after `Tensor[T, [dims]]`, before
    Refinement types) covering the binding+tail-expression surface, the
    shared-reads/disjoint-writes/one-join model, the mutation rule, the
    synchronous-body fence, free-variable capture, and the N-D form, each
    citing the matching `examples/parallel_for_*.velo`. `docs/lang/naming.md`
    R16 (`parallel`) was already in place — nothing further was needed there.

### 10.5 Risks the implementation must watch

- **Free-variable capture correctness.** The implicit task's params must be
  exactly the body's outer reads (plus `out`, `i`). Missing one → a compile
  error in the synthesized task (loud, not silent); an extra one → a needless
  shared arg. Pin both directions.
- **The tail-expression definite-yield analysis** must cover `if/else` (both
  arms yield), `match` (every arm), and reject a body that can fall off the end
  without a value — reuse the definite-return checker, do not reimplement.
- **The desugar runs after type-checking** (it needs the element type, the
  count, and the free-variable types) but its synthesized task must itself be
  checked (signature + body) — the `@derive` path already re-checks injected
  decls, so follow that ordering exactly.
- **VM array sharing** must skip the deepcopy for a parallel-child arg without
  weakening the `array_fence` for ordinary spawns — gate the skip on the
  parallel-child context, not on the arg being an array.

---

## 11. AS LANDED — feature complete (2026-09-05)

All five §8 slices have shipped: **surface + checker** (grammar, the mutation
rule and its teaching diagnostic, the synchronous-body fence, loud declines on
both backends for anything not yet lowered), **VM lowering**, **native
lowering** (gate lifted in the same commit as the emitter it admits, per this
project's standing rule), **the capture follow-up** (scalar/str by value,
rank-1 `Array[T]` shared and uncopied), **N-D** (a row-yielding tail body →
`[n, m]`), **velofmt** (no code change needed — the reprinter is purely
token-driven and already round-trips every form byte-for-byte, idempotently),
and **docs** (this file plus `docs/lang/README.md`'s `## Parallel loops` and
`docs/lang/naming.md`'s R16). Native and VM agree byte-for-byte on every
shipped shape, checked by the codegen-parity suite and `tools/parity-asan.sh`
(the latter specifically because a shared-buffer feature is exactly the class
an unsanitized run cannot see).

**A faulting body now faults the whole loop (2026-09-06).** Because a
parallel-for desugars to an implicit `with Domain()` + spawn-loop, it inherited
the general structured-concurrency **fault propagation** fix (FP-S1,
`docs/fault-propagation-design.md`) for free: a body iteration that faults (e.g.
`100 // (3 - i)` at `i == 3`) now aborts the loop and faults the enclosing task
on both backends, instead of the earlier silent behaviour where the faulted
slot was quietly left at its zero default and the result array looked complete
but was wrong. This was a real correctness bug the general mechanism closed;
it is pinned by `fault_parallel_for_body_propagates` in the codegen-parity
suite.

What v1 deliberately does NOT cover, and why each is future work rather than a
gap in what shipped:

- **Atomic reductions** (§8b) — `total += x` against captured state stays a
  compile error with the teaching diagnostic. The mutation rule treats it
  correctly today (it would need a lock under the no-copy model); an opt-in
  atomic/partial-combine relaxation is anticipated but needs its own design
  before it can land, and shipping v1 without it does not foreclose adding it
  later — the rule only gets more permissive, never less.
- **Higher-rank tail expressions** (rank ≥ 2, i.e. a result of rank ≥ 3) —
  the N-D slice's desugar generalizes cleanly (the multi-index store already
  takes an arbitrary axis count), but nothing yet exercises it; a compile
  error rather than being built speculatively.
- **Automatic chunking / grain control** (§8b) — v1 spawns exactly one child
  per iteration; the programmer controls granularity only through the shape
  of the iterable (a coarser body, e.g. one child per row instead of per
  element). A future chunked form (Chapel `forall`-style) is banked, not
  built. *(Superseded by section 13: chunked to at most 256 children.)*
- **Captured `Tensor` (rank > 1)** — still declines, alongside sum/char and
  a parking or mutating function value (a list, dict, set, tuple, pure
  function value and a struct or `self` is admitted, copied
  in, since 2026-11-13); the capture-kind list
  (`pfor_capture_kind_ok`) is the one place this grows, additively, when
  wanted.

## 12. EPIC CLOSED (2026-09-06)

§11's velofmt and docs slices (4 and 5) landed together in 585cd95f. This
closing pass (a dedicated LIGHT slice, run separately to size the risk of a
reprinter change before touching anything) independently RE-VERIFIED both
rather than taking the prior commit's word for it, and found no gap and no
regression:

- **velofmt round-trip, re-run**: `tools/velofmt_roundtrip.sh` is 186/186
  against the corpus, unchanged by this slice — `examples/parallel_for_min.velo`,
  `_capture.velo` and `_nd.velo` were already inside `examples/*.velo`'s
  glob, so the fixture pin this slice was scoped to deliver already existed
  and needed no addition. Re-probed directly (a combined binding+tail /
  free-var-capture / N-D program, byte-identical to source on reprint,
  idempotent on a second pass, and 516 on both the VM and a native
  `tools/parity.sh` run of the reprinted file) — confirming §10.4's slice-4
  finding still holds verbatim: the reprinter is purely token-driven and has
  no per-construct awareness to regress.
- **The literal reading of "nested parallel for"** — a tail expression that
  is itself a `parallel for`, as opposed to the N-D slice's ordinary-loop
  row tail — was checked directly and confirmed to be a clean, loud compile
  error on both backends (a shared-checker rule, `check_parallel_body_sync`
  in typecheck.c, not a codegen-gate decline): "a nested 'parallel' loop is
  not allowed in a parallel for body: the body must be synchronous",
  consistent with §4.1's synchronous-body fence (a `parallel for` desugars
  to `spawn` + `Domain`, which the fence already forbids inside a
  parallel-for body). This is the
  correct, intentional behavior, not a gap — v1's N-D story is the
  row-yielding ordinary loop tail documented above, never recursive
  `parallel for`.
- **`docs/lang/README.md`'s `## Parallel loops` section** was re-read
  against the as-shipped feature (binding surface, tail expression, the
  shared-reads/disjoint-writes/one-join model, the mutation rule, the
  synchronous-body fence, free-variable capture, N-D) and found complete and
  accurate; no edit was needed.
- **`docs/velofmt-gaps.md`** gained a short cross-reference section (its
  own dogfooding-gap log predates #79 and closed out in 2026-07-25; `parallel
  for` needed no reprinter change, so there is no gap entry to open there —
  only a cross-reference).

Nothing in this pass changed behavior. The epic (surface, checker, both
backends' lowering, capture, N-D, velofmt, docs) is CLOSED; only the
banked future work listed just above remains, each an intentional v2+
extension rather than unfinished v1 scope.

## 13. Chunking (gitea #1733, 2026-12-02)

**The problem.** One child per iteration made the iteration count a task
count: `range(100000)` filled the task registry (65536 slots,
`VELO_CONFIG_MAX_TASKS`) and failed with `cannot spawn`, on both backends,
and with a cheap body the spawns cost more than the work.

**Options weighed.**
- (a) **Chunk in the desugar**: spawn at most K children over contiguous index
  blocks. Same result buffer, same writes, same join; both backends inherit
  it from the one front-end rewrite. Chosen.
- (b) **Let the spawner wait for registry room**: a runtime change to every
  spawn (a full registry would park rather than fail), and still one task per
  iteration, so the cost note stands. A spawn that waits also needs a rule
  for the spawner holding the slots it waits on. Not taken.
- (c) **Name the limit in the error**: documents the wall, does not move it.

**What is lowered.** When the loop is chunkable (below), the desugar emits

```python
count = n                                 # evaluated once
out = Array[T](count)
grain = (count + 255) // 256              # chunk length, >= 1 (count >= 1)
with Domain() as p:
    for lo in range(0, count, grain):
        spawn __pfor(out, lo, <captures>) inside p     # the chunk driver
```

where the driver (`synthesize_pfor_driver`) runs
`for i in range(lo, min(lo + grain, len(out))): <iteration>`, the iteration
(`pfor_iter_body`) being the same statements the unchunked form's
per-iteration child runs: the body, then the store of its value into
`out[i]`. The iteration sits inline in the loop rather than in a task the
driver calls: a body that parks (it calls a waiting task) would make that
call a parking sync call writing a passed `Array`, which the C backend
declines (gitea #1745); inline, it writes the driver's own spawned `out`. A
range of at most 256 iterations still gets one child per iteration (grain 1);
past it there are at most 256 children, whatever the range.

**What stays the same.** Every slot is written by exactly one iteration, as
before, so the result is identical. Each iteration binds the body's locals
afresh. A `return` in the body is refused, like `break`/`continue`
(gitea #1741: it was accepted in a `-> None` task and quietly skipped the
slot). So are `fail` and a postfix `!` (gitea #1744): they were already
refused against the body's own `-> None` task, whose diagnostic named no
parallel for; now each names it, and an error is matched in the body into
the slot's value and failed after the loop (`pfor_error_in_slot`). A
faulting iteration faults the loop, reported against the
spawned `__pfor` child at the loop's line, as before. `--cores N` places the
chunk children round-robin, as it placed the per-iteration ones.

**What changes, and why it is safe.** Iterations of one chunk run in index
order on one task instead of concurrently. That is observable only if one
iteration can WAIT on another; a body can reach another iteration only
through a capture (it may not spawn, await, select or sleep, and writes only
its own slot). So the loop is chunked only when no capture can carry such a
wait: every capture is a scalar, a `str`, an `Array`, or a struct that
reaches no `Chan`, `shared` collection or TLS connection
(`pfor_chunkable`). A loop capturing one of those keeps one child per
iteration (`pfor_chan_capture_one_child_each` deadlocks if chunked: it is the
teeth of this rule), and so keeps the registry limit. Cancellation of a
chunked loop takes effect where a chunk yields (between chunks, and at the
driver's coop yields, section 14.1), not inside an iteration: a synchronous
body has no cancellation point of its own in either form.

**Memory of a parking chunk.** On the C backend, a loop whose body parks
does not rewind its scratch per iteration, so a chunk whose iterations park
keeps each iteration's heap temporaries until the chunk's driver ends (a
reviewer probe: 50,000 iterations building 4 KB strings around a park peaked
at 572 MB native, 13.6 MB on the VM; a plain parking `for` in any task
measures the same). One child per iteration bounds it by the iteration, at
the cost of a task each. A per-iteration rewind in native parking loops is
the follow-up.

**Slice length.** A chunk is one synchronous run: it holds its scheduler for
`grain` iterations without yielding, where one child per iteration yielded
between iterations. A heavy body (tens of ms per iteration, a long range) so
keeps other tasks on that core waiting for a whole chunk and trips the slice
watchdog's warning. Section 14.1 cures it: the driver's loop is a
`coop for`, and a coop loop yields on time as well as on ticks.

**The count.** Both forms bind the loop's count once (`range(f())` calls `f`
once) and use it for the allocation and the spawn loop (gitea #1741).

**Pins.** `test_lang_codegen_pfor_chunks` (cases in
`tests/lang_cases/codegen/144_pfor_chunks.velo`): 100,000 iterations with an
Array, a scalar and a struct capture; 257 iterations (one past the bound),
300 N-D rows and the count evaluated once in both forms; a fault inside a
chunk; a body calling a parking task that writes a struct it owns (300
iterations, lowered natively: gitea #1745); a channel capture that must stay
per iteration; and the bound itself,
read off the checked tree (`range(0, count, grain)` with
`grain = (count + 255) // 256`, and `range(count)` for the channel case).


## 14. Chunk fairness and the per-iteration case (gitea #1742, 2026-12-02)

Two gaps section 13 left: a chunk is one synchronous run, so a heavy body
holds its scheduler for a whole chunk; and a loop capturing a `Chan`, a
`shared` collection or a TLS connection still spawns one child per
iteration, so it still meets the task registry (65,536 slots).

### 14.1 Fairness: a time-bounded yield (no DEC; landed, F3)

**Measured** (section 13, reviewer probe): a body of about 24 ms over
`range(25600)` gives chunks of 100 iterations, each a 2.4 s slice; the
watchdog warns for every chunk and a co-resident task (a server, a timer)
waits that long.

**Options.**
- (F1) Make the driver's loop a `coop for`. It is parity-clean and costs
  one decrement per iteration, but the coop budget counts ITERATIONS
  (`VELO_CONFIG_COOP_TICKS`, 1024): a 24 ms body still runs 24 s before
  yielding. Not enough alone.
- (F2) A time check at every iteration of the driver. Correct, but a clock
  read (about 20 ns, vDSO) per iteration multiplies a cheap body's cost
  several times.
- (F3) **Adaptive time-checked coop ticks (recommended).** A coop back-edge
  keeps its one decrement; when the countdown expires a runtime helper reads
  the clock, YIELDS if the slice has run past a time budget (or past the
  existing 1024 ticks), and otherwise sets the next countdown from how long
  the last stride took (doubling while a stride is far under the check
  interval, halving while it is over). A heavy body is checked at every
  iteration (one clock read per 24 ms is free), a cheap one about once per
  check interval. The helper is ONE runtime function both backends call
  (VM `COOP_TICK`, native coop back-edge), so the yield rule cannot diverge.
  Its state is per slice, as the native budget already is (declared before
  the resume dispatch); the VM resets it at each yield.
  The driver's `for` becomes a coop loop.

**Scope decision inside F3.** Applying the time check to EVERY coop loop
(user-written ones too) rather than only the driver: a user `coop for` with
a heavy body has the same starvation, and the change only adds yields at the
back-edges a coop loop already yields at, so it changes no result and no
ordering a program can rely on (coop yields are already scheduling points).
Proposed constants: slice budget 10 ms (a fifth of the 50 ms watchdog),
check interval 1 ms, tick ceiling 1024 kept.

**Pins (planned).** A unit test of the helper with an injected clock
(stride doubling and halving, yield at the budget, yield at 1024 ticks);
a codegen-parity case running a chunked loop with a coop driver; a system
row that a heavy-body chunked loop logs no watchdog overrun (generous
margins: 5 ms bodies, a 10 ms budget against the 50 ms watchdog).

**As landed.** F3, applied to every coop loop. The rule is
`velo_coop_tick` / `velo_coop_tick_check` (`include/velo/lang/coop_tick.h`,
`src/velo/lang/coop_tick.c`, in the runtime library): the VM's `COOP_TICK`
and the C backend's emitted back-edge (`if (velo_coop_tick(&velo__coop))`)
call it, and a named jump out of coop loops charges the crossed loops
through `velo_coop_tick_charge`. Constants: `VELO_CONFIG_COOP_BUDGET_NS`
10 ms, `VELO_CONFIG_COOP_CHECK_NS` 1 ms, `VELO_CONFIG_COOP_TICKS` 1024
kept. The time is measured from the slice's start as the scheduler read it
for the watchdog (`velo_scheduler_slice_start_ns`, a thread-local the
dispatch sets around `run_fn`), so no extra clock read starts a slice; off
a scheduler the first check starts the clock. The native state is declared
per slice; the VM keeps one per task, and a check in a later slice than the
one the state counted starts it again. The desugar marks the driver's loop
`coop`. Pins: `test_lang_coop_tick` (the rule on an injected clock),
`test_lang_codegen_pfor_chunks` (the driver's loop is `coop`, every run
absolute on both backends), `test_lang_codegen_emit_coop` (the emitted
back-edge and crossing charge), and the system row
`lang_coop_heavy_body_yields_on_time` (80 iterations of a few ms in a `coop
for`: one 306 ms slice and a watchdog warning with ticks alone, no warning
now). Measured with a chunked loop of 3 ms (VM) and 4 ms (native) bodies:
256 watchdog warnings of 60 to 72 ms slices before, none after.

### 14.2 The per-iteration case: a DEC (DEC-1742-1)

A body that can wait on another iteration needs every iteration that may
be waited on to be RUNNABLE at once; with more iterations than task slots
that is impossible without changing either the semantics or the runtime.

- (P1) **Backpressure at the spawn: at most W children in flight** (the
  spawn loop waits for a child to finish before spawning past W).
  Changes semantics: iteration `i` waiting on iteration `j >= i + W`
  deadlocks where today it ran (if it fit the registry). Cheap.
- (P2) **A documented bound plus a clear error.** Keep one child per
  iteration; when the loop's count exceeds the free registry room, fault
  up front with a message naming the limit and the fix (capture no
  channel, or split the range), instead of the generic `cannot spawn`
  after spawning thousands. No semantic change; the wall stays.
- (P3) **A growable task registry.** The registry is a fixed 65,536-slot
  array (`VELO_CONFIG_MAX_TASKS`, 512 KB of BSS); growing it on demand
  (a QSBR-published segment table, readers lock-free) lifts the wall for
  every spawner, not only parallel for. No semantic change; a runtime
  change with its own design and the most cost (registry readers are on
  the scheduler's hot paths).
- (P4) **Chunk anyway and document that iterations of a chunk run in
  order.** A semantic change (a waiting body can deadlock), and it removes
  the guarantee section 13 kept.

**Recommendation: P2 now, P3 as its own issue.** P2 keeps every program
that runs today running the same way and turns the failure into a teaching
error; P3 is the real fix and benefits every spawner, but it is a runtime
design of its own. P1 and P4 trade a correctness guarantee for a limit
that P3 removes without one.

**Ruled: P2 (user, 2026-12-02); P3 is gitea #1754.**

**As built (P2).** The desugar (`typecheck_derive_pfor.c`) refuses a loop
that keeps one child per iteration (`!pfor_chunkable`) over more than
`PFOR_MAX_PER_ITERATION` iterations: `VELO_CONFIG_MAX_TASKS - 2` (65,534),
the registry's ids less id 0 and the task spawning the children (the
compiler's own `VELO_CONFIG_MAX_TASKS`, fixed into the program). A count
that folds is a compile error ("parallel for over N iterations: a Chan,
shared or TLS capture needs a task per iteration, at most 65534; split the
range": one fix only, to keep the fault line short); any other count
meets `pfor_count_check`, an `if <count> > bound: fault(...)` spliced
after the count's binding and before the result's allocation, so nothing
is allocated or spawned past it. Both backends run
the one desugar, so the message and its position (the loop's `for`) agree;
pinned by `fault_pfor_per_iteration_past_registry` and the typecheck case
`parallel_for_per_iteration_past_registry`.

The bound is the registry's capacity, not its free room at the loop: other
live tasks (the spawner's own callers, a server's handlers) still take
slots, so a count just under the bound can meet the generic `cannot spawn`
(natively 65,533 children of a task that is itself a child failed where
65,532 ran; the VM, which holds fewer registry slots, ran 65,534). A
free-room check would read the backends' different registry use and could
answer differently on each; the capacity bound answers the same, and P3
removes the wall for both.
