<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Automatic parallel comprehensions (design round, gitea #2041)

## Current state (2026-12-10): ALL DECs RULED (user, 2026-12-10); AP1-AP5 and AP1b landed (the idle demo timings pending)

**What this is.** A list comprehension the compiler can prove race-free,
`[f(i) for i in range(n)]`, runs its elements on several cores with no
`parallel` keyword, when the run has more than one core and the work is big
enough to pay for the fan-out. The result is the same value, bit for bit, as
the sequential comprehension's. DEC-AUTOPAR-1..5 are ruled (user,
2026-12-10, section 1); DEC-AUTOPAR-6..16 were ruled as recommended the
same day (section 9): 6 (b), 7 (c), 8-16 (a).

**Measured (section 3, super, Release, load 6-10 of 32).** The `parallel
for` desugar costs about 20 us fixed at one core, 30-95 us at 4-16 cores.
Compute-bound bodies pay once the sequential work is over about 100 us: 1 ms
gives 3-4x at 8 cores, 10 ms and up 4-7x at 8 and 7-15x at 16; a tiny body
(`i * 2`) never passes 1.1x (section 5.6). The demo as a `parallel for`:
7.3 s at 1 core, 1.06 s at 8, 0.75 s at 16.

**Findings the round made (section 2).** (1) `r: Array[F64] = [comp]` was
refused (AP1 made it a conversion). (2) `parallel for x in xs` over a
container was lowered by neither backend and (3) a captured `List` was
copied into every chunk: AP4 fixes both. (4) A fault inside a `parallel for`
reads "a spawned task failed: __pfor ...": the rewrite keeps the plain text.

**The design as ruled, in one paragraph.** A NEW EFFECT the checker infers for
every task and method, `touches` (I/O, channels, `shared`, TLS, `@extern`,
clock, parks, outer writes; section 4), seen through
`--facts`. A FRONT-END REWRITE (section 5) turns an eligible comprehension
into a call of one runtime fork-join primitive with CALLER PARTICIPATION
(DEC-AUTOPAR-6 (b)): the caller runs chunks itself, helper tasks (at most
one per other core) claim the rest from an atomic counter, and the caller
waits only for chunks already started. It does not park, so the
comprehension stays an expression: no new cancel point, no `parks` effect,
legal in every block context. The COST RULE (DEC-AUTOPAR-7 (c)) is decided
at run time inside the primitive: one core, or a first stride that
extrapolates to under ~100 us of work, runs inline. `--why-parallel`
(DEC-AUTOPAR-4) prints the verdict per comprehension.

**Slices (section 8).** AP1 Array target, LANDED (sequential, both
backends; `for.velo` compiles; as built: section 6). AP1b, LANDED: a
static length, `Array[F, n]` or the rank-1 `Tensor[F, [n]]` (one type),
sequential and parallel; the count is held to it (section 6). AP2 the `touches` effect + `--facts` row +
`--why-parallel` (verdicts only), LANDED: computed after the check over the
reach walk, not on the effect settle (as built: sections 4.3 and 7). AP3 the primitive + the rewrite,
LANDED for an Array binding over a `range` whose captures are int, float,
bool or a rank-1 Array (as built: section 5.9). AP4 LANDED (as built: section
5.10): a `List` or rank-1 `Array` iterable and a `List` of int, float or bool
capture shared read-only by pointer, and a `List` of int, float or bool that
a binding, an assignment or a `return` takes whole filled in place; `parallel
for` over a container and its `List` captures shared the same way. AP5 user
guide (ref-06 "Parallel comprehensions: no keyword"), the demo and its
timings, LANDED (section 5.11).

**Names (DEC-AUTOPAR-14, ruled):** R219 `--why-parallel`, R220 the
`touches` row of `--facts`; AP2 records both in naming-rulings-2.md.

**The settling copy is taken only for a candidate (gitea #2058):** an Array
binding, or a List form whose element calls a task (section 5.10); a
`[0.0 for i in range(n)]` initializer no longer pays for a second check
(loopboard.velo's emit -31%).

**Next slice reads.** Sections 4.3 and 7 "As built" and 5.9-5.10;
section 6 "As built" for anything touching the Array target.

**DEC-AUTOPAR-17 (a), ruled and built:** every native registry row says
what it touches in its own column; AP2's allow-list by module is gone
(section 4.3).

---

## 1. The ask and the rulings

> "i think we should have a highlight demo, the first video. just 1-2
> minutes. it shows parallel for but in list or array comprehension form.
> without saying parallel in it would be even better. compiler detects that
> it is doing something complex ... without races. it does front end rewrite
> to spawn tasks based on available cores, the list comprehension. that
> would be a killer show" (user, 2026-12-10)

The demo is "common math but a much more complex formula": a square wave
from 1000 odd harmonics of its Fourier series, one sample per slot
(the earlier `for.velo` demo, unchanged by this work):

```velo
r: Array[F64] = [square_wave(float(i) / float(N), H) for i in range(N)]
```

Ruled on the board (user, 2026-12-10):

- **DEC-AUTOPAR-1 (a)** every provably race-free comprehension over a
  SIZED iterable, MAP form (no `if` filter), runs in parallel, but "measure
  first: a simple comprehension probably slows down if there is no heavy
  math and/or the range is small", so a COST RULE decides, and the user
  rules the rule (DEC-AUTOPAR-7). Race-free: writes no outer variable, does
  no I/O (print order), touches no `Chan`, `shared` or TLS, and calls only
  tasks with the same property, a NEW fact the checker computes, visible
  through the compiler queries.
- **DEC-AUTOPAR-2 (a)** `r: Array[T] = [... for i in range(n)]` (and
  `Tensor`) fills that container directly, no copy; an unannotated
  comprehension stays a `List` (which may also go parallel).
- **DEC-AUTOPAR-3 (a)** the default core count is unchanged: a program
  runs on one core unless `--cores N` / `VELO_CORES`. The demo shows
  `--cores 8`.
- **DEC-AUTOPAR-4 (a)** a compiler query explains the decision per
  comprehension, paired with `--why-not-native` (section 7).
- **DEC-AUTOPAR-5 (a)** this design document first.

## 2. Census: what exists (grounded)

- **The comprehension.** One node, `VELO_AST_COMPREHENSION` (ast.h): `a`
  the element, `c` the iterable, `text` the loop variable, `items[0]` the
  filter, `aux` list/set/dict, `flag` genexp-born (the argument of
  `sum`/`min`/`max`/`set`/`join`). A multi-`for` comprehension is desugared
  by the parser into nested ones under `_flatten` calls. Checked by
  `check_comprehension` / `check_comprehension_expected`
  (typecheck_expr.c), which accepts only a `List`/`Set`/`Dict` expected
  type: **an `Array` or `Tensor` target is refused today**, so `for.velo`
  and `mba.velo` fail with "cannot assign List[float] to 'r' of type
  Array[F64]".
- **`parallel for`** (docs/parallel-for.md). The checker's block walk
  (typecheck_stmt.c, the `is_parallel` arm) collects the captures
  (`collect_pfor_captures`), proves the shape (`parallel_desugarable`) and
  splices the desugar (`desugar_parallel_for`, typecheck_derive_pfor.c): a
  pre-allocated `Array[T](count)`, a `with Domain()` and a spawn loop of at
  most 256 chunk drivers (`synthesize_pfor_driver`, a `coop for` over its
  chunk), or one child per iteration when a capture can make one iteration
  wait on another (`pfor_chunkable`). Both backends lower the spliced
  Domain/spawn with no bespoke emitter; the only backend piece is the
  shared (uncopied) Array argument (`VELO_SPAWN_PFOR_BIT`, the
  `ARG_COPY_NONE` share). The mutation rule, the frozen-binding rule and
  the synchronous-body fence (`check_parallel_body_sync`) refuse what would
  race.
- **Only `range(n)` is lowered.** `parallel for x in xs` type-checks; the VM
  faults at run time ("'parallel for' is not yet supported by this
  backend") and the C backend declines (codegen_gate_stmt.c, "'parallel
  for' is not yet lowered natively"). The index form
  `parallel for i in range(len(xs)): xs[i] + 1` lowers, but a captured
  `List` is COPIED into every chunk as a spawn argument: 256 copies
  (section 3.1, row `xs`).
- **Faults.** `[g(i) for i in range(10)]` with `g(3)` dividing by zero
  reports `f1.velo:6:5: runtime error: division by zero`; the same body in
  a `parallel for` reports `f2.velo:11:30: runtime error: a spawned task
  failed: __pfor (spawned at line 11): division by zero`. `fail` and a
  postfix `!` in a `parallel for` body are refused.
- **Function effects** (docs/function-effects-design.md, typecheck_effects.c).
  Every function type carries `{parks, mutates}`, inferred for tasks and
  lambdas from the recorded bodies; the settle runs on throwaway copies and
  carries SEEDS keyed by source position, so the real check sees exact
  stamps even for a callee declared below its caller. A new effect can ride
  the same lattice and the same settle (section 4.3).
- **Queries.** `--facts <module>.<name>` prints one row per fact (`parks`,
  `fails`, `exits`, `mutates`, `captures`, `placement`, `escapes`,
  `rewrites`, `rewinds`, `native`, `uses`; query_facts.c reads each from
  the report of the pass that decides it). `--why-pinned` and
  `--why-not-rewind` print one line per site:
  `spawn: main@23: remote-safe (parallel for child)`.
- **Native lists and the VM's lists share one body**: an 8-byte slot per
  element (list.h), a scalar element stored directly. A pre-sized
  `List[int]`/`List[float]` can be filled by disjoint slot writes on both
  backends, but a write by a task that does not own the list copy-on-writes
  it today (the FOREIGN rule), so a parallel fill needs the same exception
  the shared Array argument has.
- **The adaptive coop tick** (docs/parallel-for.md section 14.1) is the
  precedent for a run-time, clock-sampled decision that both backends call
  through one runtime helper.

## 3. Measurements (super, Release build of 5c16badd2, 2026-12-10)

Every program was emitted with `--emit-exe`, run caged (2-3 GiB), with
`VELO_CORES` set; the box was not idle (load 6-10 on 32 threads, other
lanes' work, none of mine), so read the ratios, not the last digit. Each
cell times the construct inside the program (`datetime.monotonic_ns`), the
median of 3 to 2000 repetitions. Programs, the generator and the raw rows:
`/var/tmp/velo-scratch/autopar1-meas/` (`gen.py`, `run.py`, `nat_all.tsv`,
`vm.tsv`). The parallel form measured is TODAY's `parallel for` (option (a)
of DEC-AUTOPAR-6); option (b) has no implementation to time.

### 3.1 Native: sequential time, then parallel speedup

Cell: `<sequential list comprehension>; <speedup at 1> / <at 4> / <at 8> /
<at 16 cores>`, speedup = sequential / `parallel for` (above 1 = faster).
Bodies: `tiny` `i * 2`; `xs` `x + 1` over a `List[int]` (parallel: the index
form, the list copied per chunk); `sin` one `A * math.sin(...)`; `wK` a task
of K dependent float steps; `sqH` the demo's `square_wave` with H harmonics.

| body | 100 | 1,000 | 10,000 | 100,000 | 1,000,000 |
|---|---|---|---|---|---|
| tiny | 0.1 us; 0.00 / 0.0 / 0.0 / 0.0 | 2.0 us; 0.03 / 0.0 / 0.0 / 0.0 | 22 us; 0.21 / 0.3 / 0.1 / 0.1 | 189 us; 0.46 / 0.7 / 0.4 / 0.5 | 1845 us; 0.51 / 0.8 / 1.0 / 1.1 |
| xs | 0.1 us; 0.00 / 0.0 / 0.0 / 0.0 | 1.9 us; 0.01 / 0.0 / 0.0 / 0.0 | 18 us; 0.01 / 0.0 / 0.0 / 0.0 | 96 us; 0.01 / 0.0 / 0.0 / 0.0 | 2236 us; 0.01 / 0.0 / 0.0 / 0.0 |
| sin | 0.7 us; 0.03 / 0.0 / 0.0 / 0.0 | 8.2 us; 0.12 / 0.1 / 0.1 / 0.0 | 90 us; 0.50 / 0.8 / 0.5 / 0.3 | 838 us; 0.79 / 1.6 / 2.2 / 1.7 | 8255 us; 0.83 / 1.6 / 2.6 / 2.9 |
| w10 | 0.3 us; 0.01 / 0.0 / 0.0 / 0.0 | 3.6 us; 0.06 / 0.1 / 0.0 / 0.0 | 39 us; 0.30 / 0.5 / 0.4 / 0.3 | 369 us; 0.56 / 1.2 / 1.4 / 0.8 | 3560 us; 0.62 / 1.4 / 1.6 / 1.8 |
| w100 | 7.7 us; 0.26 / 0.2 / 0.1 / 0.1 | 76 us; 0.49 / 0.6 / 0.7 / 0.3 | 765 us; 0.88 / 2.6 / 3.6 / 2.2 | 7674 us; 0.99 / 3.7 / 5.7 / 9.4 | 77k us; 1.00 / 3.5 / 6.6 / 10.8 |
| w1000 | 107 us; 0.83 / 1.6 / 2.4 / 1.1 | 1066 us; 0.92 / 3.0 / 3.4 / 4.0 | 11k us; 0.99 / 3.7 / 7.3 / 11.9 | 106k us; 1.00 / 3.9 / 7.7 / 14.4 | 1063k us; 1.00 / 3.9 / 7.4 / 14.7 |
| sq10 | 7.0 us; 0.24 / 0.2 / 0.1 / 0.1 | 84 us; 0.51 / 0.9 / 0.7 / 0.3 | 747 us; 0.84 / 2.5 / 3.0 / 2.0 | 7084 us; 0.91 / 3.2 / 4.6 / 5.1 | 71k us; 0.90 / 3.3 / 5.6 / 7.3 |
| sq100 | 77 us; 0.73 / 1.9 / 2.0 / 1.0 | 788 us; 0.89 / 2.8 / 3.6 / 2.7 | 7033 us; 0.93 / 3.0 / 4.4 / 6.6 | 69k us; 0.94 / 3.4 / 6.5 / 9.1 | 685k us; 0.94 / 3.7 / 6.7 / 9.8 |
| sq1000 | 738 us; 0.91 / 2.2 / 4.0 / 4.7 | 7172 us; 0.93 / 2.6 / 4.5 / 7.2 | 70k us; 0.93 / 3.5 / 5.1 / 8.3 | 697k us; 0.95 / 3.7 / 6.9 / 9.7 | - |

What it says:
- **Fixed cost** of today's form: about 19 us at one core (an empty
  `tiny`/100 run), 30-60 us at 4-8 cores and 60-95 us at 16 (more cores
  wake more schedulers; 16 is often slower than 8 below 10 ms of work).
- **Per-element cost at one core**: 0-10 % for a heavy body, up to 2x for a
  tiny one (the chunk driver's loop and its coop tick per iteration, and a
  task call per element where the sequential loop inlines). A tiny body
  never passes 1.1x, even at 1,000,000 elements: it is bound by memory.
- **Break-even** is about 100 us of sequential work at 4-8 cores: below it
  every body loses, at 0.1-1 ms the heavy ones gain 2-4x, from 10 ms
  they reach 4-7x at 8 cores and 7-15x at 16 (load-limited: 16 of 32
  threads on a box at load 8).
- **Neither the count nor the body alone decides**: `sin` at 10,000 (90 us)
  loses, `sq100` at 100 (77 us) wins 2x. The product does (section 5.6).
- **A captured `List` is copied per chunk** (`xs`): 100x slower at every
  size; at 100,000 and 1,000,000 elements a run of 2000 repetitions was
  killed by its 3 GiB cage.
- **The sequential `Array` fill (`mut b = Array[T](n)` and `b[i] = ...`)
  is within 15 % of the `List` comprehension** for most rows (from 0.6x to
  1.4x; slowest for `w10`, 1.3x at 1,000,000 elements), so a direct Array
  fill (DEC-AUTOPAR-2) is no regression in kind; AP1 measures its emitted
  loop against the list comprehension's.

### 3.2 The VM (same programs, `velo --cores N`)

| body | N | sequential | speedup at 1 / 8 cores |
|---|---|---|---|
| tiny | 1,000 | 40 us | 0.21 / 0.12 |
| tiny | 100,000 | 4.0 ms | 0.79 / 2.9 |
| sin | 1,000 | 124 us | 0.44 / 0.34 |
| sin | 100,000 | 11.8 ms | 0.93 / 4.4 |
| w100 | 1,000 | 1.9 ms | 0.80 / 2.0 |
| w100 | 100,000 | 192 ms | 0.97 / 4.1 |
| sq100 | 1,000 | 11.5 ms | 0.98 / 5.8 |
| sq100 | 100,000 | 1.19 s | 1.00 / 6.9 |

The VM's fixed cost is larger (about 150 us at one core, 300 us at 8) and
so is its per-element work (15-40x native), so the same 100 us rule (on the
VM's own clock) is conservative there: a measured rule (DEC-AUTOPAR-7 (c))
adapts to either backend by itself.

### 3.3 The demo programs (wall time of the whole program, 3 runs)

| program | 1 core | 4 | 8 | 16 |
|---|---|---|---|---|
| square wave, `parallel for` (`for-today.velo`) | 7.34-7.99 s | 1.94-1.96 | 1.06-1.12 | 0.75-0.78 |
| Mandelbrot 1200x800, `parallel for` (`mb.velo`) | 1.78-1.87 s | 0.48-0.49 | 0.29-0.33 | 0.16-0.19 |
| Mandelbrot as a list comprehension (`mbc.velo`) | 1.78-1.79 s | 1.72-1.80 | 1.72-1.75 | 1.73-1.74 |

Median speedups: the square wave 3.8x / 6.8x / 9.8x, Mandelbrot 3.8x / 5.6x /
10.5x.
The comprehension form is the demo's target: after AP1 and AP3 the
`mbc.velo` row should read like the `mb.velo` row.

## 4. The race-free fact: the `touches` effect

### 4.1 What it is

A task or method TOUCHES something when a call of it can do what a
concurrent copy of the same call could observe or disturb. Its `touches`
set is the union of these, each with the first site that adds it:

| member | added by |
|---|---|
| `io` | `print`, `input`, file and socket operations, the `os`, `fs`, `sys`, `subprocess`, `logging`, `term`, `tui`, `http*`, `sqlite3`, `pq` natives |
| `chan` | a send, a receive, a `select`, a `Chan` argument or capture |
| `shared` | any read or write of a `shared` Dict/Set (a read races a writer elsewhere) |
| `tls` | a TLS connection |
| `extern` | an `@extern` call (DEC-AUTOPAR-9) |
| `clock` | `monotonic_ns`, `now`, a timer: the value depends on when the element runs |
| `parks` | anything the `parks` effect already sees (`sleep`, `await`, `spawn`, a Domain) |
| `writes` | a write to a binding the body did not create: the parallel-for mutation rule, a `mut self` method on an outer receiver, an outer binding passed to a `mut` parameter, a `mutates` function value |
| `dynamic` | a call through a function value or a protocol dispatch whose target set is not closed (DEC-AUTOPAR-11) |

A task with an empty set is RACE-FREE: any number of calls of it may run at
once on any cores and each returns what it would return alone. Faults and
allocation are NOT members: a fault is reported as the sequential
comprehension reports it (section 5.5), and each chunk allocates its own
temporaries.

**Why `clock` counts, and where random numbers land.** A clock read is no
data race, but `[f(monotonic_ns()) for ...]` reads increasing times in index
order sequentially and arbitrary ones in parallel. The rule the rewrite keeps
is "the same value as the sequential comprehension", not just "no data
race". The `random` module has no hidden state (a `Random` struct, advanced
by `mut self`), so `[r.next() for _ in range(n)]` is a `writes` (an outer
receiver), and `secrets` is `io`.

### 4.2 What it sees through

- **Task and method calls**: the callee's own set, transitively; recursion
  by the same fixpoint the `parks` settle uses (start empty, grow until no
  stamp grows). A generic task: per instantiation (each clone is checked).
- **Builtins**: one column in the builtin table (`len`, `str`, `float`,
  `abs`, `min`, `max`, `range`, container reads: none; `print`, `input`,
  `open`: `io`).
- **`@native` rows**: a `touches` column in the native registry (C side, no
  surface syntax): `math`, `bits`, `str`/`bytes` helpers empty; `os`, `fs`,
  `subprocess`, `tls`, `sys` `io`; `datetime.monotonic_ns` `clock`.
- **`@extern`**: `extern` unless the declaration says otherwise
  (DEC-AUTOPAR-9).
- **Function values**: `dynamic` in v1. The function type's written effect
  set (`parks`, `mutates`) does not carry I/O, and widening it would make
  every printing lambda need an annotation (DEC-AUTOPAR-11).
- **Methods of a sum or protocol**: the union over the closed set of
  implementations the checker already enumerates for dispatch.

### 4.3 Where it is computed

As a third member of the inferred effect set in typecheck_effects.c, on the
same probe copies and seeds: a task's `touches` is grown from its recorded
body exactly as `parks` is, and settles in the same loop (the lattice gains
height, so the copy bound grows with it; a program that calls no function
value settles in the copies it takes today). It is NOT written on function types
(section 4.2), so no annotation and no assignability rule changes. The
comprehension verdict reads the settled set of every callee in its element
expression plus the element expression's own sites.

`--facts` gains one row, read from the pass's report like the others:

```
touches: none
touches: io (print at 14:5), clock (datetime.monotonic_ns at 18:9)
```

**As built (AP2).** Not on the effect settle: `touches` is never written on
a function type, so nothing types from it and it needs no copies. It is
computed on the CHECKED tree by the reach walk (velo/lang/reach.h, which
gained an expression root and a function-value hook), in
typecheck_touches.c (velo/lang/touches.h). A member is reported at a node
of the root's own code: the node itself (`sleep`, a Chan value) or the call
through which the walk found it, children first, so `io (echo at 59:12)`
names the call in the asked task; a backstop walk of the whole root then
catches what no call of its own reaches (an implicit dunder: a dict key's
`__hash__`), reported at the root. Every native registry row, an `@native`
declaration's or a bare builtin's, carries a `touches` column
(DEC-AUTOPAR-17 (a); velo/lang/native.h VELO_NAT_TOUCHES_*): `none`, `io`,
`tls`, `clock`, and `state` (process state the effect has no member for:
the `debug` and `sim` tables, the `velo` module's switches), reported as
`dynamic`. A row left at zero is `dynamic` too (it fails closed), and the
`native_touches_filled` gate (test_lang_uses) refuses one. The column was
filled from the interim rule it replaced, so no verdict moved except
`velo.version`, now `none`: the capability class's fs, net, proc, env and
entropy are `io`, clock `clock`, a `tls` row `tls`; a row of no class is
`none` in `math`, `bits`, `regex`, `path` and the array conversions and
among the global builtins except the stream ones (`io`), `io` in `logging`
and `os`, `state` elsewhere. The handle rule stays at the call: `close` of
a value that is no File or Socket touches nothing. The checker's own
builtins have no row: `print` and `input` are `io`, the rest map from
their capability class (`uses` counts the streams as nothing).
`writes` is not transitive: a task's own `mut` parameters and `mut self`,
and, for an element, a call that can write a binding it did not create (a
builtin method unless the checker's `tc_builtin_is_pure` knows it, a `mut
self` method, a method or task with a `mut` parameter); a callee's `mut`
parameter writes only what its caller passed, and immutability is deep, so
nothing else can. Velo has no
method call on a sum value, so the closed-set union is the protocol
dispatch's (every reachable satisfier). AP3 needs the verdict while the
rewrite runs, before the callees' bodies are recorded: it computes the
verdicts on a settling copy, keyed by source position, as the effect seeds
are. Pins: the facts_touches_* rows of the query goldens; every `--facts`
golden gained the row.

## 5. The rewrite

### 5.1 Which comprehensions (eligibility, checked in this order)

1. A LIST comprehension (not set, dict or genexp-born), one `for`, no `if`.
2. A SIZED iterable: `range(...)` (one to three arguments), or a `List`,
   `Array` or rank-1 `Tensor` binding (section 5.4). Not a generator, a
   `Chan`, a `str`, a dict view.
3. A SCALAR element: `int`, `float`, `bool`, `char`, an enum, a fixed-width
   dtype (`I64`, `F64`, ...). A `str`, struct or container element is
   allocated by whoever computes it, and a chunk's allocations live in its
   own region (DEC-AUTOPAR-10).
4. The element expression's `touches` set is empty (section 4), counting
   the callees' settled sets.
5. No postfix `!` or `fail` in the element: an error leaves at the first
   failing index, which a parallel run would have to reconstruct.
6. Not already running inside a parallel body: a `parallel for` body or an
   element of another eligible comprehension. Checked statically where the
   nesting is visible, and at run time by the primitive (a nested call runs
   inline, section 5.3), so a race-free task containing a comprehension and
   called from a parallel element stays correct.

A comprehension that passes 1-6 is ELIGIBLE. Whether an eligible one runs in
parallel is the cost rule's call at run time (section 5.6); `--why-parallel`
prints the first rule that fails, or "eligible" and why (section 7).

### 5.2 The lowering model (DEC-AUTOPAR-6)

**(a) Rewrite to the existing `parallel for`.** A statement
`x[: T] = [E for i in range(n)]` becomes `x: Array[T] = parallel for i in
range(n): E` before the block walk reaches it, and the existing desugar does
the rest. Cheapest to build; both backends identical by construction. But
the comprehension is then a `with Domain()` and a join, so:
(i) the enclosing task PARKS: its `parks` effect, its callers', and their
state-machine lowering change, and a comprehension in a context that may not
park (a dunder under the no-suspend rule, a defer body) cannot be rewritten;
(ii) the join is a new cancel point; (iii) only statement position;
(iv) measured overhead 20 us fixed at one core, 30-95 us at 4-16 (section
3), with 256 chunks whatever the core count; (v) at `--cores 1` (the
default) it is pure overhead unless the rewrite also keeps a sequential arm;
(vi) the fault text changes (section 2) and needs a fix; (vii) a captured
`List` is copied into every chunk.

**(b) A fork-join primitive with caller participation (ruled).** The
front end still rewrites (once, both backends read the result): the
comprehension becomes a call of one internal builtin over a synthesized
chunk task,

```
__par_fill(out, count, __par_k, <captures>)    # out pre-sized, count >= 0
task __par_k(out, lo, hi, <captures>):          # synthesized, synchronous
    for i in range(lo, hi): out[i] = E
```

and ONE runtime function, `velo_par_fill` (lang_rt), called by the VM op
and by the emitted C, runs it:

1. If the run has one core, or the job is already inside a parallel job (a
   thread-local mark), run `__par_k(out, 0, count)` inline and return.
2. Run a first STRIDE inline, timed (section 5.6). If the extrapolated
   rest is under the threshold, run the rest inline and return.
3. Otherwise publish a refcounted JOB (chunk length, an atomic next-chunk
   counter, an in-flight count, the first fault) and spawn at most
   `min(cores - 1, chunks - 1)` HELPER tasks, placed one per other core.
   The caller claims chunks itself, like every helper.
4. When the counter is exhausted the caller waits for the chunks already
   CLAIMED (at most one per helper), never for a helper that has not
   started: a late helper finds the counter exhausted, drops its job
   reference and ends without touching `out` or a capture.

The caller does not park: it either works or waits at most one chunk for a
helper on another core, so the comprehension stays an expression. No `parks`
effect, no new cancel point, no state machine, legal in every context an
expression is (section 5.7). Captures are shared by pointer, read-only (the
caller's frame is live until every claimed chunk ends), so a `List` capture
costs nothing. Chunks are sized to the cores (about `4 * cores`, so a slow
core does not hold the tail), not a fixed 256. The task registry sees at
most `cores - 1` helpers per job. Costs: a new runtime piece both backends
call (one C function, as the adaptive coop tick is), helper tasks on the
VM running bytecode on other cores (the VM's `--cores` spawn already does),
and a scheduler thread that blocks for at most one chunk.

**Why not a third, sequential-only arm under (a) instead.** Keeping a
sequential copy of every rewritten comprehension for `--cores 1` doubles the
code per site and still parks at more than one core.

### 5.3 Nested comprehensions

`[[g(i, j) for j in range(m)] for i in range(n)]`: the outer element is a
`List`, so the outer stays sequential (rule 3) and the inner is judged on
its own (usually small: the cost rule keeps it inline). `[sum(...) for i in
range(n)]` with a scalar element is eligible at the outer level; the inner
genexp stays sequential inside each chunk. An eligible comprehension inside
a task called from a parallel element runs inline at run time (rule 6), so
nested parallelism never multiplies helpers. A `Tensor[F64, [n, m]]` target
from a row-yielding outer comprehension is a later slice.

### 5.4 Sized containers

`[x + 1 for x in xs]` over a `List`/`Array`/rank-1 `Tensor` binding becomes
the index form over `len(xs)` with `xs` passed to the chunk task BY POINTER.
Sound because the element is race-free (nobody writes `xs` during the job:
the caller is inside the call, and a `List` never crosses a task boundary
any other way). An iterable that is an arbitrary expression is bound to a
fresh local first (evaluated once, as today).

### 5.5 Determinism and faults

Every slot is written once, by the same code, from the same inputs, so the
result is bit-identical to the sequential comprehension at any core count
(no reduction, no reassociation). A FAULT in an element: each chunk records
its first faulting index and the fault record; once any chunk faults, no new
chunk is claimed; after the claimed chunks end, the caller re-raises the
fault of the LOWEST index, with the position and text the sequential
comprehension would print (`f1.velo:6:5: runtime error: division by zero`),
not a spawned-task wrapper. Elements past the sequential fault point may
have been computed and are discarded, which nothing can observe (they touch
nothing). The one difference left: an element past the faulting one that
never ends (an infinite loop) hangs the parallel run where the sequential
one had already faulted (DEC-AUTOPAR-12).

### 5.6 The cost rule (DEC-AUTOPAR-7)

Measured (section 3): the fork-join pays once the sequential work is over
about 100 us, and the element count alone does not say that (`sin` over
10,000 elements is 90 us and loses; the square wave over 100 elements is 77
us and wins 2x). The count is usually known only at run time
(`range(W * H)`), so a static rule needs both a weight estimate and a
run-time count.

- **(a) Static weight only.** A body with a loop (its own or a callee's) is
  HEAVY and runs parallel; else sequential unless its count folds to at
  least 1,000,000. Cheap, but misjudges both ways (`w10` has a loop and
  loses below 100,000 elements).
- **(b) Static weight times run-time count.** The checker estimates ns per
  element (loop trip counts are rarely constant); the primitive compares
  `count * estimate` to the threshold. Same misjudgments, plus an estimate.
- **(c) Measured at run time (ruled).** The primitive runs a first
  stride inline (`max(1, count / (64 * cores))` elements, or until 20 us),
  reads the clock once, and fans out only if the rest extrapolates to over
  the threshold, 100 us (one constant in `velo/config.h`, re-measured on
  each box class). Never slower than sequential by more than one clock
  read at one core or for a small job, and it sees the real cost of any
  body, including one whose cost depends on the data (Mandelbrot). It
  judges SEQUENTIAL time only, so it cannot see a memory-bound body: under
  today's form `tiny` at 100,000 (189 us, 0.4-0.7x) and at 1,000,000
  (1.8 ms, 0.8-1.1x) and `w10` at 100,000 on 16 cores (0.8x) lose above
  the threshold. AP3 re-measures these rows with the (b) primitive (no task
  call or coop tick per element) and either raises the threshold or records
  them as residue. The compiler states only eligibility; the query says the
  decision is taken at run time.

### 5.7 Block contexts

Under (b) the rewrite replaces an EXPRESSION, so it is valid wherever a
comprehension is: a task body, nested `if`/`while`/`for`, a struct method,
`try`/`except`/`finally`, a `match` arm, a `select` arm, a `with Domain()`
body (a `native_domain_ok` row for the new builtin call), a `with <file>`
block, a defer body, a generator body, a lambda body, a dunder. Each gets a
codegen-parity case in AP3. The shared plans (exit, fault, cancel, capture)
need one arm: the call neither exits nor parks; its fault position is the
comprehension's (fault_plan.c has no comprehension arm: the enclosing
statement's row covers it; cancel_plan.c has one). The synthesized chunk
task is a new body the plans walk on their own.
Under (a) only a statement in a context that may park.

### 5.9 As built (AP3)

**The rewrite.** typecheck_derive_par.c, inside AP1's desugar: an eligible
`r: Array[F] = [E for v in range(a, b, s)]` keeps the pre-sized buffer and
becomes `__par___I___<n>(buf, 0, count, a, s, <captures>)` (a CALL marked
`par_fill`), with a synthesized task `__par___I___<n>(mut out, lo, hi, a0,
s0, <captures>)` whose body is `for j in range(lo, hi): v = a0 + j * s0;
out[j] = E`. Captures are what E reads of the enclosing scope
(collect_pfor_captures). V1 LIMIT: a capture is shared only when it is an
int, float, bool or rank-1 Array, the values a helper thread can read with
no write behind it (a struct, `self`, a List or a str is a heap object whose
VM pools and copy-on-write owner belong to the caller's task; AP4 widens it
with containers shared read-only). Anything else stays sequential, and the
verdict reads the same rule ("the element reads self, a struct"). The
List-valued form (DEC-AUTOPAR-16's in-place fill, a comprehension in
expression position) is folded into AP4, which needs the same pre-sized
List for its container iterables.
Eligibility needs `touches`, which needs a checked tree, so the driver
(typecheck.c par_presettle) checks a throwaway copy first when some Array
binding comprehends over a `range`, and carries each binding's verdict as a
seed keyed by module and position (every generic instance must agree). A
chunk task made while checking a generic clone is checked in the
monomorphize round (tc_par_check_pending).

**The runtime.** velo_par_fill (lang_rt, par_fill.c): inline with one core
booted, inside another chunk, or off an ordinary scheduler; else a timed
first stride of `max(1, count / (64 * cores))` elements, and a fan-out only
when the rest extrapolates over VELO_CONFIG_PAR_THRESHOLD_NS (100 us).
Chunks are `rest / (4 * cores)` elements, capped at about 1 ms of measured
work. Helpers (one per other core, at most chunks - 1) are queued READY on
their core's queue under its lock, hold no registry slot, keep the job alive
by a keepalive on the job's header (dropped by their last release, so a
helper torn down before it ran leaks nothing; a stopping core still
dispatches the helpers queued on it, observed by instrumented runs, and
test_par_fill's stopped-run case exercises it), and yield between chunks once
the slice passes VELO_CONFIG_COOP_BUDGET_NS, never counted in across the
yield. The claim protocol and why the caller never waits on an unstarted
helper: par_fill.c's file comment.

**The backends.** VM: the par_fill CALL carries VELO_INSTR_PAR_FILL; when
velo_par_may_fan_out() it runs each chunk in a fresh sub-VM on the thread
that claimed it (vm_par.inc), else it is the plain call. C: the call names
`velo_par_<chunk>` (codegen_par.c), which packs the arguments into an env
record and runs velo_par_fill with emitted callbacks; the fault slots are
per translation unit, so the emitted `run` swaps them around each chunk and
the caller latches the record (cgpar.h). A fault is the lowest chunk's,
with the sequential position and text. A `coop` loop inside an element makes it
touch `parks`, so it never fans out; a fanned-out VM chunk would run such a
back-edge without yielding (no new cancel point, by design).

**Measured** (super, Debug build, load about 21 of 32): `for.velo` natively
7.31 s at one core, 1.69 s at 8, 1.11 s at 16; the VM's square wave at
100,000 x 200 harmonics 41.6 s at one core, 6.0 s at 8. AP5 measures a
Release build on an idle box.

**Pins.** tests/lang_cases/codegen/172_par_comprehensions.velo (every block
context, the range shapes, the lowest fault; one core), the `cores` group's
`cores_par_comp*` rows (VM and native at 1, 2 and 8 cores, the fault, the
query, a helper's slices on core 1).

### 5.10 As built (AP4)

**Container iterables.** An Array binding over a local `List` or rank-1
`Array` (any other iterable expression is first bound to a minted local, as
AP1 does) takes the same chunk task with the container as its fourth
parameter in place of the range's start and step: `v = <xs>[j]` before the
store. The container is shared by pointer: the element touches nothing, so
nothing writes it while the job runs.

**Shared values** (par_type_shared, typecheck_derive_par.c; the verdict's
reads_visit keeps the same rule): int, float, bool, a rank-1 Array and a
`List` of int, float or bool, for a capture and for the iterable. A List of
anything else (str, a struct) is a heap of objects whose VM pools belong to
the caller's task; it stays sequential.

**The List result (DEC-AUTOPAR-16 (a)).** A list comprehension that a
binding (`ys = [..]`, `ys: List[T] = [..]`), an assignment to a name or a
`return` takes whole, whose element calls something not named like a
builtin (par_elem_calls_task: a task, a method or a module member, read off
the source, so a task that takes a builtin's name does not count; gitea
#2058) and whose seed says eligible with an element of int, float
or bool, becomes `mut <buf>: List[T] = [<zero>] * <cnt>` and the par_fill
call writing it in place (desugar_list_comprehension, before the statement
is checked); the statement then reads `<buf>`. The seed carries the
element's kind from the settling copy (every generic instance must agree). An
annotation or an existing binding of another element type keeps the
comprehension (the in-place fill does not convert), and so does an element
that holds a comprehension of its own (in the chunk task it would sit inside
an expression, which the native gate declines; where it is, the native hoist
lowers it). A comprehension inside a
larger expression stays sequential: hoisting it would move its iterable's
evaluation before the rest of the statement. The VM's sub-VM would
copy-on-write the caller's List at the chunk's COW_LOCAL (it is foreign to
the sub-VM's pools): `vm_state_t.par_out` names the one List the chunk may
write in place. Natively the List crosses by pointer as the Array does.

**A debug session** (`--debug`, `--dap`) checks with the rewrite off
(velo_lang_par_rewrite_set): the debugger shows the program as written, a
comprehension's own variable in `locals` and no chunk task frame in `bt`;
`--debug` runs on one core anyway.

**`parallel for` (gitea #2043, #2044).** `parallel for x in xs` over a List
or rank-1 Array becomes `parallel for k in range(len(xs)): x = xs[k]; ...`
before the loop is checked (pfor_container_desugar), so the existing desugar
lowers it on both backends. A `List` of int, float or bool a `parallel for`
child reads crosses on E8 by pointer (velo_lang_cross_pfor_shares, read by
the VM spawn, the VM compiler's spawn copy and native param_arg_copy_kind)
instead of a copy per chunk: measured 200,000 elements, 416 MB and 3.2 s
to 46 MB and 1.3 s.

**Measured** (super, Debug, load about 20 of 32): a List result and a
container comprehension of a few thousand sines per element, 3000
elements, three comprehensions: 27.9 s at one core, 3.8 s at 8, both
backends agreeing.

**Pins.** tests/lang_cases/codegen/174_par_containers.velo (every new shape,
the ones left sequential, a List fill's lowest fault, `parallel for` over
containers); the `cores` group's `cores_par_list` rows (VM and native at 1
and 8 cores).

### 5.11 As built (AP5)

**The user guide** is docs/lang/ref-06's "Parallel comprehensions: no
keyword": the rules of section 5.1 and 5.10 in the reader's words, the
query, the cost rule and the fault rule.

**The demo** (`for.velo`: one million samples of a 1000-harmonic square
wave, `r: Array[F64] = [square_wave(...) for i in range(N)]`) runs in
parallel unchanged on a Release build, both backends. Measured on super
(Release, load 18-26 of 32, so NOT idle; the idle run is pending):

| backend | 1 core | 4 | 8 | 16 |
|---|---|---|---|---|
| native | 8.43 s | 2.15 s (3.9x) | 1.18 s (7.2x) | 0.76 s (11.0x) |
| VM | 140 s | 36.8 s (3.8x) | 19.8 s (7.1x) | 12.6 s (11.1x) |

Every run printed the same three values. The measurement script and the
query's output are kept beside the video's notes, outside the tree.

### 5.8 What stays sequential, and why

| shape | why | later? |
|---|---|---|
| an `if` filter | the count is unknown, so the slots are | parallel map + sequential compaction |
| set, dict comprehension | insertion order is observable | per-chunk build + ordered merge |
| genexp into `sum`/`min`/`max` | a reduction: float reassociation changes the result | an explicit reduction ruling |
| multi-`for` | the parser's `_flatten` nesting | count = product, when sized |
| `str`, struct, container element | the element is allocated in the chunk's region | per-chunk regions adopted by the caller |
| a generator, `Chan`, `str` iterable | not sized | never (stream) |
| a List comprehension inside a larger expression | hoisting it moves its iterable before the statement's other parts | an evaluation-order proof |
| a List of str, structs or containers (iterable, capture or result) | its objects live in the caller task's pools | per-chunk regions (DEC-AUTOPAR-10 (b)) |
| `!` / `fail` in the element | first-error order | an error slot per element |
| a non-empty `touches` set | section 4 | never |
| a call through a function value | `dynamic` (DEC-AUTOPAR-11) | an effect member on function types |
| one core, or small work | the cost rule | never |

## 6. The Array and Tensor target (DEC-AUTOPAR-2, slice AP1)

`r: Array[T] = [E for v in it]` and `r: Tensor[T, [n]] = [...]` check the
comprehension against the expected `Array`/`Tensor` (a new arm of
`check_comprehension_expected`) and lower, sequential or parallel, to a
pre-sized buffer filled in index order: `Array[T](count)` and
`r[i] = E`, no `List` built and no copy. Conditions (DEC-AUTOPAR-13):

- the map form over a sized iterable (section 5.1 rules 1-2); anything else
  is a compile error naming the fix ("an Array comprehension needs a sized
  iterable and no `if`: its buffer is allocated before the first element");
- `E` converts to `T` by the rule `r[i] = E` already applies (the store
  path, not a new conversion);
- the count is evaluated once (`range(f())` calls `f` once), as the
  `parallel for` desugar does.

AP1 lands this sequentially on both backends, independent of the rewrite:
`for.velo` then compiles and runs at 1 core, and AP3 makes the same line
parallel. An unannotated comprehension stays a `List` (DEC-AUTOPAR-2); its
parallel fill writes the pre-sized list body directly (DEC-AUTOPAR-16).

**As built (AP1).** The checker's block walk rewrites the binding before
checking it (typecheck_derive_acomp.c; never in the provisional pass, which
types the comprehension as the Array): range's arguments bound once, the
count (`len(range(..))`, `len(xs)`, or a counting loop for a three-argument
range, whose `len` with a variable step does not lower natively), `mut buf =
Array[F](cnt)`, a `for` over the comprehension's own (parser-renamed)
variable storing `buf[k] = E`, then `if k != cnt: fault(...)` (an element
that resized the List it iterates), and the binding reads `buf`; the
derived statements sit at the binding's position, so a fault reports the
binding's line as a List comprehension reports its statement. Any other
iterable expression is first bound to a minted local; a generator call at
its top (a task, a module member or a method) is refused, one nested in
another call (`sorted(gen())`) is that call's List. An unqualified `Array[F]` annotation is rewritten (AP1b adds the
static lengths below); a keyword and a type alias are refused with one message. Pins: `test_lang_codegen_pfor_chunks`
(169_array_comprehensions.velo), `test_lang_typecheck_tensors_arrays`
(the refusals).

**As built (AP1b).** `Array[F, n]` and `Tensor[F, [n]]` (the same type:
`Array` is the rank-1 spelling) are rewritten too: acomp_target_length
resolves the annotation and takes a rank-1 host type of static length (a
rank above 1 or a `device=` is refused; a const-generic task's clone has a
static length and is filled). The buffer is `Array[F, n]()`; a count that
folds (`range` over int literals, through the one constant folder; a
`const` name is checked at run time) must equal `n`, else a compile error, and any other is
checked before the buffer by `if <cnt> != n: fault(...)` at the binding's
position. The parallel chunk task takes the buffer as an `Array[F]`
parameter, which a static length passes by reference on both backends. A
rank-1 `Tensor` iterable is the same type as a rank-1 `Array`, so AP4's
container fill already reads it. Pins: `test_lang_codegen_pfor_chunks`
(array_comp_fixed_targets, array_comp_fixed_length_faults),
`test_lang_typecheck_tensors_arrays` (rank 2, `device=`, a folded count
mismatch), and cores_par_list.velo's last line at 1 and 8 cores.

## 7. The query (DEC-AUTOPAR-4, DEC-AUTOPAR-14)

`velo --why-parallel <prog.velo>` type-checks the program and prints one line
per list comprehension, in the `--why-pinned` / `--why-not-rewind` format,
front end only (independent of `--emit-c`):

```
comprehension: main@20: eligible: no writes, no I/O; calls square_wave (touches nothing); runs in parallel when the run has more than one core and the work is over 100 us
comprehension: report@31: sequential: square_wave_debug touches io (print at 12:5)
comprehension: main@40: sequential: an `if` filter (the count is not known before the loop)
comprehension: main@44: sequential: the element is str (allocated per chunk; DEC-AUTOPAR-10)
comprehension: total@52: sequential: inside a parallel element (nested jobs run inline)
```

`--json` gives the same rows as objects (`site`, `verdict`, `rule`,
`calls`). The rule text comes from the one eligibility function the rewrite
uses (a report row per comprehension, as `--why-pinned` reads placement's),
so the query cannot disagree with the compiler. `--facts` gains `touches:`
(section 4.3).

**As built (AP2).** velo/lang/par_verdict.h `velo_lang_par_trace`
(typecheck_par_verdict.c) prints the rows above for the main module, an
Array binding's comprehension judged on its AP1 fill loop
(`acomp_fill_element`). The rule order is section 5.1's: shape (generator
expression, set, dict, `if`, more than one loop variable, more than one
`for`, the last read off the prelude's `_flatten` wrapper), sized, scalar,
touches, `!`, nested. The eligible text is `touches nothing; calls f
(touches nothing)`, then (AP3) `; runs in parallel when the run has more
than one core and the work is over 100 us` for a rewritten site, or `; runs
sequentially for now (the rewrite takes ...)` naming the shapes AP4 rewrites. A touches refusal
names the callee whose own code touches, `loud touches io (echo at
59:12)`. Found: `sum(x for x in ...)` reaches the verdict as a plain list
comprehension (the checker clears the genexp mark), so it reads eligible:
filling it in parallel and summing in order is the sequential value, and
AP3 must keep that order. Ruled names (DEC-AUTOPAR-14): `--why-parallel` (R219) pairs
with `--why-pinned` and `--why-not-rewind` (a positive question, like
`--why-pinned`); `touches` (R220) reads as a verb like `parks` and
`mutates`. AP2 records both rows in docs/lang/naming-rulings-2.md when the
names ship.

## 8. Slices

- **AP1 Array target (LANDED).** Section 6, sequential, both backends;
  codegen-parity cases (int to F64, I64, count evaluated once, an empty
  range, the refusals); `for.velo` compiles. No new name.
- **AP1b rank-1 Tensor target (LANDED)** (and `Array[F, n]`): the
  constructor takes the static extent, and the count must equal it (a
  compile error when both fold, else a positioned fault). Section 6.
- **AP2 the `touches` effect (LANDED).** Section 4; `--facts` row; `--why-parallel`
  printing eligibility (every eligible site still runs sequentially);
  checker unit cases per member and per see-through edge (recursion, a
  generic, a method, a sum dispatch, a native row, an `@extern`).
- **AP3 the primitive and the rewrite.** `velo_par_fill` (lang_rt), the VM
  op, the emitter arm, the gate row (`native_domain_ok` too), the rewrite
  for `range` iterables and scalar elements, the cost rule, the fault rule;
  a codegen-parity case per block context (section 5.7), fault cases
  (lowest index wins, sequential text), the nested-inline case;
  `parity-asan.sh` and a TSan run of the parallel cases; a `--cores 8`
  system row that reads the query and the result.
- **AP4 sized containers (built, section 5.10).** Section 5.4, `List`/`Array`
  iterables shared by pointer; the `List` result filled in place; `parallel
  for` over a container (gitea #2043) and its `List` capture shared (#2044).
  A rank-1 `Tensor` iterable is a rank-1 `Array` (AP1b).
- **AP5 docs and the demo.** User guide section (ref-06 neighbour), NEWS,
  `for.velo` verified on a Release build on both backends, timings at
  `--cores 1/4/8/16` on an idle super, the query's output, into
  `notes/autopar-demo/`.

## 9. Decisions (DEC-AUTOPAR-6..16): ALL RULED AS RECOMMENDED (user, 2026-12-10)

Each item keeps its options for the record; the recommendation is the ruling:
6 (b), 7 (c), 8 to 16 the recommended option ("(a)" on the board).

- **DEC-AUTOPAR-6, the lowering model.** (a) rewrite into the existing
  `parallel for` desugar (the enclosing task parks; statement position only;
  20-95 us overhead; a `List` capture copied per chunk); (b) a non-parking
  fork-join primitive with caller participation, targeted by the same
  front-end rewrite (section 5.2). **Ruled: (b)**: the comprehension
  stays an expression, so effects, cancellation and block contexts are
  unchanged, and its cost floor at one core is zero.
- **DEC-AUTOPAR-7, the cost rule.** (a) static weight; (b) static weight
  times run-time count; (c) a timed first stride at run time, fan out when
  the rest extrapolates to over 100 us and the run has more than one core.
  **Ruled: (c)** (section 5.6); the threshold is one constant.
- **DEC-AUTOPAR-8, what counts as touching.** The members of section 4.1,
  including `clock` (it makes the result schedule-dependent) and READS of
  a `shared` collection. **Ruled: as listed.**
- **DEC-AUTOPAR-9, natives and `@extern`.** (a) `@native` rows get a
  `touches` column in the C registry (no surface syntax); `@extern` always
  touches `extern` in v1; (b) also an opt-in `@extern[..., touches=none]`
  key now. **Ruled: (a)**, (b) when a user asks.
- **DEC-AUTOPAR-10, element types.** (a) scalars only in v1 (section 5.1
  rule 3); (b) also `str` and structs, which needs per-chunk regions the
  caller adopts. **Ruled: (a)**; (b) is its own design.
- **DEC-AUTOPAR-11, calls the checker cannot resolve.** A call through a
  function value is `dynamic` (sequential) in v1; a method of a sum or
  protocol is the union over its closed set of implementations.
  **Ruled: as stated**; an I/O member on function types is a later,
  separate effects round.
- **DEC-AUTOPAR-12, fault semantics.** The lowest-index fault is re-raised
  with the sequential comprehension's position and text; no new chunk
  starts after a fault; accepted residue: an element after the faulting
  one that never ends hangs the parallel run. **Ruled: accept.**
- **DEC-AUTOPAR-13, the Array target's limits.** Map form over a sized
  iterable only, `E` converted by the Array store rule, anything else a
  compile error naming the fix (section 6). **Ruled: as stated.**
- **DEC-AUTOPAR-14, the names.** `--why-parallel` for the query, `touches`
  for the fact (section 7). Alternatives: `--why-not-parallel` (mirrors
  `--why-not-native`, but most lines will say "parallel"), the fact
  `effects` or `world`. **Ruled: `--why-parallel` and `touches`**; R219 and
  R220.
- **DEC-AUTOPAR-15, an opt-out.** None in v1: the result is the same value
  either way, `--cores 1` (the default) never fans out, and an explicit
  `for` loop is always sequential. **Ruled: none.**
- **DEC-AUTOPAR-16, the `List` result.** (a) fill the pre-sized list body
  in place (the FOREIGN copy-on-write rule gets the job's exception, as the
  shared Array argument has); (b) fill an `Array` and copy into the list.
  **Ruled: (a)**; (b) costs about one memcpy per element (8 bytes) and a
  second buffer.
- **DEC-AUTOPAR-17, the `@native` side of `touches`.** (a) a real `touches`
  column on every registry row, replacing AP2's interim allow-list by
  module; (b) keep the allow-list. **Ruled: (a)** (user, 2026-12-10), fail
  closed: an unfilled row is `dynamic` and a gate refuses it. Built:
  section 4.3.
