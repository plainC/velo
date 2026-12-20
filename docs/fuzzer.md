<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Differential fuzzer (gitea #322 v1, gitea #372 v2)

A generator that builds random, well-typed `domain.velo` programs and
compares the bytecode VM against the native C backend on each one —
automating the bug class this project's own history keeps finding by hand:
silent VM/native disagreements (evaluation order, tuple aliasing, receiver
mutation; see `feedback_backend_divergence` in the session memory). It is a
tool under `tools/`, not a stdlib module — it does not need the naming
freeze or `api_documented`, and it is never linked into `velo` itself.

## Pieces

| Piece | What it does |
|---|---|
| `tools/fuzz/gen.velo` | The generator + printer, written in velo. `main(args)` takes `--seed N` `--size N` and prints one program to stdout. |
| `tools/fuzz.sh` | Driver: loops a seed range, runs `gen.velo`, hands the result to `tools/parity.sh`, classifies and saves findings. |
| `tools/fuzz_min.sh` / `tools/fuzz_min.py` | Greedy line/block-deletion minimizer for a finding, keeping the same `parity.sh` exit class (and, with `--must-contain`, the same specific diagnostic). |
| `tools/fuzz_smoke.sh` | The ctest case `fuzz_smoke`'s body: a fixed small seed range, fails on generator rot or an unlisted finding. |
| `tests/fuzz_known_findings.txt` | Signature list `fuzz_smoke.sh` checks findings against. |
| `tools/gen_trace_invariants.awk` | The generator-trace invariants `tools/parity.sh` checks under `VELO_PARITY_GEN_CHECK=1` (`--gens`, v2 slice 4). |

Slice 5 adds the checker-soundness knob `--flow S` to `gen.velo` and
`fuzz.sh` (legal units that must agree, plus programs built to be REFUSED,
`# fuzz-expect:`); see "v2 slice 5".

## What is genuinely random vs. templated (read this before extending)

`tools/fuzz/gen.velo`'s own module docstring has the authoritative version;
summary: the fixed-shape pieces every run needs — the side-effecting "tag"
helper tasks, the mutation-receiver `Pair` struct, the empty-dict
constructor `new_counts()` — are plain text templates with seed-chosen
*constants* substituted in. Only `main`'s own statement sequence and its
arithmetic/comparison expressions are built as genuine `ast.Expr`/`ast.Stmt`
**values** (real, depth-bounded recursion: `rand_int_expr`/`rand_bool_expr`/
`rand_top_stmt`/`rand_block_stmt`) and printed by a hand-written
`match`-based printer (`print_expr`/`print_stmt`/`print_task`) — the
"printer written in velo" the issue asks for.

v1 hand-wrote one dict literal as a text helper (`new_counts()`) because
`ast.velo` curated no `DictLit` then; gitea #323 S3 curated it, and v2
slice 1 (gitea #372) builds `{}` and a set literal as `DictLit`/`SetLit`
values and dropped the helper. Still templated as text: the helper tasks,
`struct Pair`, and the edge family's declarations (`error struct EdgeErr`/
`OtherErr`, `struct Sq`/`Circ`, `type Shape = Sq | Circ`) -- the curated
surface prints declarations only as tasks. Every TASK the generator emits
beyond the tag helpers (`mayfail`, `mk_shape`, the `edgeN` tasks, `main`)
is built as an `ast.TaskDecl` value.

## Shape coverage (v1)

Each generated program has, in a fixed skeleton with randomized content:

- 2–3 side-effecting `int -> int` helper tasks (print a tag, return a
  shifted value) plus one `bool -> bool` and one `str -> str` helper — used
  to make evaluation ORDER observable on stdout.
- A genuinely random sequence of `Let`/`if`-`else`/bounded-`while`/bounded-
  `for` statements over an int-only scope (real recursion, depth-bounded
  arithmetic: `+` `-` `*` `&` `|` `^`, deliberately never `/` `//` `%` — see
  "every generated program must type-check" below).
- A two-field `struct Pair` with a method that **mutates its receiver**
  (`self.f1 = self.f1 + k`), called in the same expression as a sibling
  call (`pr.bump() + helper(9)`) — the receiver-mutation-order class.
- A **call-argument evaluation order** probe: two side-effecting calls as
  siblings of one `Binary`.
- A `Tuple[int, int]` built from two side-effecting calls, then both
  elements read back.
- A `List[int]` literal, an `.append()` of a side-effecting call's result,
  and a bounded `for`-loop sum.
- A `Dict[str, int]`: insert via index-assign, membership-guarded read.

Not yet generated in v1 (see "v2" below for what slice 1 added):
`spawn`/`await` in a `with Domain()`; `match` over a sum type; nested
nurseries; `@extern`.

## v2 slice 1 (gitea #372): AST-kind coverage + exit edges

gitea #372 makes the fuzzer the measuring instrument of the #563
convergence plan. v1 had saturated (0 findings on 500 seeds, 2026-10-08)
because of what it could not generate, so v2 is measured by what it
generates.

### AST-kind coverage

`tools/fuzz.sh --coverage` reports, over the seed range it ran, which
curated `ast` variants the programs were built from, against every variant
the `ast` module itself defines. `--no-parity` skips the backend runs for a
quick measurement.

- **Numerator**: gen.velo's `cov_*` walk over the `ast` values it built
  (every task it emits, `main` included) appends one trailing comment line
  per program, `# fuzz-coverage: Expr.Call Stmt.Defer BinOp.12 ...`.
- **Denominator**, read from `src/velo/lang/stdlib/ast.velo` on every run,
  never a hand list: the members of `type Expr`/`type Stmt` (minus `Opaque`,
  the reflect-side valve no generator can mint), the members of the
  `BinOp`/`UnOp`/`AssignOp`/`PatKind` enums, and the fields of `struct Type`
  as type forms (`name` = a bare named type; `args`, `errors`, ... = the
  form that field carries).
- **Honesty checks**: a key outside the derived set is an UNKNOWN key, and an
  `Expr`/`Stmt` variant the walk has no arm for is a WALKER GAP. Either sets
  `walker_ok=0`, which fails `fuzz_smoke`. A variant added to `ast.velo`
  therefore shows up as missing coverage AND as a walker gap until the
  generator learns it.
- **The floor**: `tests/fuzz_coverage_floor.txt` holds one count per
  category; `fuzz_smoke` fails when its seed range (35-45; 35-49 since
  slice 3) produces fewer. Raise it in the slice that raises coverage;
  never lower it to pass.

Coverage, v1 generator (200 seeds) vs this slice (fuzz_smoke's 11 seeds;
300 seeds give the same numbers):

| Category | v1 | slice 1 | still missing |
|---|---|---|---|
| Expr | 10/22 | 17/22 | Float, NoneLit, Char, Bytes, MultiIndex |
| Stmt | 7/16 | 15/16 | Block |
| TypeForm | 2/7 | 3/7 | extents, qualifier, is_func, func_ret |
| BinOp | 12/21 | 15/21 | DIV, FLOORDIV, MOD, POW, SHL, SHR |
| UnOp | 0/3 | 2/3 | INVERT |
| AssignOp | 2/3 | 3/3 | |
| PatKind | 0/5 | 5/5 | |

The v1 column was measured by running this slice's walk over the v1
generator; `Stmt` is out of 16 because this slice also curated `With` and
`Match` (below), which v1 could not have generated.

### Curated `With` and `Match`

`ast.velo` curated neither `with Domain()` nor `match`, the two largest
uncurated kinds (WITH 119, MATCH 666 Opaque nodes in the round-trip
census), so neither could be generated. This slice curates `With`, `Match`,
`MatchArm`, `Pattern` and `PatKind` (naming.md R88): reflect/reify in
`astvalue.c`, the printer arms in `ast.velo`, the `opaque_census` pass. The
census baseline went to WITH 0 and MATCH 12 (a `match` with a sequence,
mapping or refinement pattern still reflects whole as `Opaque`). The
`spawn`/`await`/`select`/`cancel` nodes that the `with` bodies used to hide
are now counted on their own (SPAWN 180, AWAIT 114, CANCEL 22, SELECT 9):
they are the next curation targets (#372 item 7).

### The exit-edge family

Each program now has 1-3 `edgeN(p: int) -> int [! EdgeErr | OtherErr]`
tasks (at least one fallible), a fallible `mayfail` helper and a `Shape =
Sq | Circ` builder, all built as `ast.TaskDecl` values; `main` calls every
edge task for `p` in -2..2 and prints the result, through a `match` on the
error union when the task is fallible. An edge task's body is a random nest
(`rand_edge_stmt`) of:

- obligations: `defer:` / `errdefer:` bodies that print a fresh tag and
  often mutate `acc`, the value the task returns, so the return-value
  capture rule is visible as well as the order;
- scopes: nested `if`/`else`, `for` and `while` loops (labelled or not), an
  int `match` (literal / or-pattern, guarded capture, wildcard) and a
  `Shape` `match` (struct patterns, guards, wildcard);
- exits, each the only statement of an `if` so that nothing after it is
  dead: `return`, `fail EdgeErr/OtherErr(..)`, `acc = mayfail(..)!`, and
  `break`/`continue` naming any enclosing loop; `rand_loop_pair` makes
  exits that name an OUTER loop from an inner one (the multi-level exit,
  which a single-level exit cannot tell apart from one with the wrong
  target).

`main` also gets one `with Domain()` scope inside a labelled loop, with a
defer obligation and a guarded `break`/`continue` out of the scope. Two
restrictions keep every program native-lowerable: a task holding a
`with Domain()` lowers as a state machine and cannot be called
synchronously, so scopes live only in `main`; and an exit buried below a
Domain body's top level declines natively today (the escape walker has no
arm for it), so the scope's exit sits at its top level.

Every program still type-checks by construction (see the next section).
`acc` is the only variable an edge task assigns; loop variables and match
captures are read-only; a `while` counter is bumped first in its body, so
a `continue` cannot skip it; defer bodies hold no exits.

Expressions also widened: unary `-`, conditional `a if c else b`, `==`, and
conditions joined by `and`/`or` or negated by `not`; `main` builds a dict
and a set literal, a slice, and a `sleep`.

### Teeth

Each plant in a `tools/scratch_copy.sh` copy, the copy's own `velo`
rebuilt, then `tools/fuzz.sh` over seeds 1-30 and the `fuzz_smoke` range
35-45 (the unplanted build gives 0 findings on both):

| Family | Plant (native backend only) | seeds 1-30 | seeds 35-45 |
|---|---|---|---|
| defer order at an exit edge | `lower_eu_defer_bodies_down_to` (codegen_stmt.c) runs the armed defers FIFO instead of LIFO | 6 class 5 | 0 |
| errdefer / error unions | the same function runs `errdefer` bodies on a NON-error exit too | 13 class 5 | 3 class 5 |
| labelled multi-level exits | `sync_loop_ctx_resolve` ignores the label (every `break`/`continue` hits the innermost loop) | 14 class 4 | 5 class 4 |
| match arms | `lower_int_match_arm` drops an int arm's guard | 8 class 5 | 4 class 5 |

The label plant is caught as class 4 (the outer loop's C label is left
unused and `-Werror=unused-label` refuses it) before it can diverge, which
is still a catch. The label plant caught nothing until `rand_loop_pair`
existed: a randomly chosen exit target is usually the innermost loop, where
the plant changes nothing. The `with Domain()` family's teeth is the real
finding below. None of these shapes exist in v1's programs, so v1 catches
none of the plants.

The coverage gate has its own teeth, in the same copy: raising the
`PatKind` floor to 6 failed `fuzz_smoke` with `AST-kind coverage
REGRESSED: PatKind 5 < floor 6`, and deleting `cov_stmt`'s `Sleep` arm
failed it with `WALKER GAP: gen.velo's cov_* walk has no arm for
Stmt.Sleep`.

### Campaign (2026-10-15)

300 seeds at mixed sizes (1000-1299, `--size` 1-6 by seed) plus 100 at
`--size 8` (5000-5099), every child caged: 0 checker rejections, 0
generator failures, 0 declines, 394 agreeing, 5 divergences and 1 compile
failure, in two classes (filed as gitea #572 and #573):

1. **A `with Domain()` body's `if` guarding an escape evaluates its
   condition's operands in unspecified C order** (all 5 divergences: seeds
   1006, 1191, 1222, 5014, 5054). An `if` whose
   arm `break`s/`continue`s out of the scope goes through the async
   walker's `emit_async_if` (codegen_async_branch.c), which emits the
   condition as one raw C expression, `if (!(h(1) <= (-1 | h(2))))`, without
   the `velo__aseq` sequencing temps the sync lowering uses; GCC evaluated
   `h(2)` first. Whether it shows depends on GCC's choice per shape
   (`(0 + h(2))` happened to come out in order), so it is latent for every
   such condition. Minimised:

   ```
   task h(a: int) -> int:
       print("h:" + str(a))
       return a

   task main() -> int:
       for i in range(1):
           with Domain() as d:
               if h(1) <= (-1 | h(2)):
                   break
       return 0
   ```
   VM prints `h:1 h:2`, native `h:2 h:1`. Fixed by #572: every
   expression a state-machine walker (or a lambda body) lowers now goes
   through one function-scope sequencing window (`cg_fn_seq_open`); a
   fresh 200-seed run (1000-1199) after the fix found no divergence.

2. **A commutatively swapped self-comparison does not compile natively**
   (seed 1103): `(a ^ b) == (b ^ a)` is GCC's `-Wtautological-compare`
   self-comparison, but the #346 guard (`node_is_pure_dup`) matches only
   operands in the same order, so the program the VM runs is refused with
   `self-comparison always evaluates to true`. It surfaced now because this
   slice added `==` to the generated comparisons.

No divergence came from the sync exit-edge tasks themselves (defer and
errdefer order, return-value capture, labelled exits, match arms, `fail`
and `!`) in these 400 programs.

## v2 slice 2 (gitea #372): the numeric family

`docs/numeric-convergence-design.md` §7 lists the numeric shapes the
generator lacked; this slice builds most of them (`tools/fuzz/gen.velo`,
the "Numeric family" section; the rest are listed at the end of this
section). Each program gets 1-3 sync `numN() -> int`
tasks, called last in `main`, whose statements each print one tagged value,
`print("numN.j:" + str(<expr>))`:

- int `+ - * // % ** << >> & | ^`, unary `-` and `~`; float `+ - * / //
  **` and unary `-`; mixed int/float operands; int `/` (a float);
- compound assignment (gitea #821, after #565): a fresh `mut` local from a
  pool expression, then `*=` `//=` `%=` `**=` (int) or `/=` `//=` `**=` `*=`
  (float) with the divisor / exponent drawn from the same safe-or-fault sets,
  then the local printed (`num_compound_stmts`); AssignOp coverage 8/8 over seeds 1..300 (7/8 on the fuzz_smoke range, floor 7);
- `int()`/`round()` of a float, `abs()`/`min()`/`max()` over ints and over
  floats, `float()` of an int;
- comparisons mixing int and float, NaN on either side, and `int in
  List[float]` (DEC-548-3: the compare widens to double on both backends,
  so past 2^53 that is an agreed answer, not a divergence);
- `range()` loops with pool start/stop/step, capped at 4 iterations by a
  guarded `break` (a 2^64 span still terminates) and printing the count and
  last value; list and str slices with pool bounds and steps (a list slice
  prints as one decimal number, `cnt = cnt * 10 + e`, since `str()` takes
  no list);
- `~` on a bool literal (and, 1 in 40, on a runtime bool: gitea #581);
- `Char`, `Bytes` and `NoneLit` literals where they type-check:
  `str('q')`, `len(b"..")`, `nsq(b) == None` (`nsq` returns a `Sq` or
  `None`).

**The edge-constant pool** (`int_pool`/`float_pool`): `0`, `+-1`, `2`, `+-7`,
`2^53`, `2^53+-1`, `2^62`, `INT64_MAX`, `INT64_MIN` spelled both
`-9223372036854775807 - 1` and `0x8000000000000000`, the shift counts `63`,
`64`, `100`; `0.0`, `-0.0`, `+-1.0`, `0.1`, `0.5`, `-2.5`, `1e16`, `1e19`,
`1e22`, `5e-324`, `2^53` and `2^63` as floats, `nan`, `+-inf`. A leaf goes
through an identity task (`nid`/`fid`/`bid`) 7 times in 8, so it is a
runtime value; 1 in 8 it is a bare literal, which keeps the constant paths
(the #429 fold) in reach.

**Fault edges**: a divisor, exponent, shift count or step is drawn from its
SAFE subset except 1 time in 16 (`NumGen.fault_odds`), when it comes from
its FAULT subset (zero divisor, negative int exponent, shift count `-1`/
`64`/`100`/`INT64_MIN`, zero step). About a quarter of the programs end on
a fault; parity compares the fault line. Values print only through `str()`
(the one float formatter both backends share; no format spec, no f-string),
so a float's spelling comes from the one shared formatter; §7's
f-string and `format(spec)` printing is not generated yet (below).

**Coverage.** `tools/fuzz.sh --coverage` gained the `NumEdge` category: the
pool constants a seed range used, against every `PoolConst("<name>", ...)`
row in gen.velo (the one category whose denominator is the generator's own
table, since the pool is not an `ast` variant). A key says the constant
was USED, not where: `i64` may have been a shift count, a divisor, an
exponent or a plain operand. The keys are recorded when a constant is
drawn, so every builder draws only the operands it keeps (an `lhs` is
built after the arms that do not use it, a fault operand is chosen
before, not instead of, a safe one).

| Category | slice 1 | slice 2 | still missing |
|---|---|---|---|
| Expr | 17/22 | 21/22 | MultiIndex (tensor subscripts) |
| Stmt | 15/16 | 15/16 | Block (the printer flattens it: no source of its own) |
| TypeForm | 3/7 | 3/7 | extents, qualifier, is_func, func_ret |
| BinOp | 15/21 | 21/21 | |
| UnOp | 2/3 | 3/3 | |
| AssignOp | 3/3 | 3/3 | |
| PatKind | 5/5 | 5/5 | |
| NumEdge | -- | 31/32 (35-45), 32/32 (60 seeds) | |

Both columns are `fuzz_smoke`'s range (35-45); the floor file now holds the
slice-2 numbers.

**Known classes** this family reaches, in `tests/fuzz_known_findings.txt`:
#581 (`~` on a runtime bool, class 4) and #429 (a constant-overflow fold,
class 4) by their gcc diagnostic -- both FIXED by #548 S2 (5ff9dadc) and their
signatures removed at landing, so the campaign's 13 class-4 findings no
longer occur; #582 (`int()`/`round()` of nan/inf/out of
range) and #583 (int `min`/`max` as double) are shared answers parity cannot
see, so they need no signature; #587 (the resumable/generator range walkers
wrap on a wide span) is out of reach on purpose -- the pool `range()` loops
live only in the sync `numN` tasks until #587 lands. #581 was drawn 1 in 8
at first and spent ~18% of a 250-seed run on that one class; 1 in 40 keeps
it visible at ~3% (11/400 in the campaign below).

**A class-4 log can hide its error.** `tools/parity.sh` keeps the first 15
lines of the compiler's output, and gcc's demoted
`-Wunused-but-set-variable`/`-Wunused-function` warnings (the exit-edge
tasks' loop variables, copy helpers) can push every `error:` line out of it,
so `fuzz_smoke` read a known #581 finding as NEW. `tools/parity.sh` now
prints EVERY `error:` line (at most 50, read from the compiler's log file)
after a `parity: every compile error:` marker on exit 4, so the saved log
names each compile error whatever came before it (gitea #591; a
`parity_selftest.sh` row puts 20 warnings ahead of the error); the numeric
tasks also declare `xs`/`cnt`/`last` only when a statement uses
them. `fuzz_smoke` in turn calls a class-4 finding known only when EVERY
appended error line matches a signature, so a known #581 error cannot
hide a new error in the same program.

**Not yet generated from §7** (a follow-up slice): f-string and
`format(spec)` printing of float pool values; `& | ^` on bool operands;
`chr()`/`char()` of pool ints; `int(str)`/`float(str)` of the edge
spellings; bool-vs-int comparisons; pool `range()` loops in a parking/coop
loop or a generator (#587).

### Teeth

In a `tools/scratch_copy.sh` copy, native `velo_cgfloordiv_i` (`cgrt.h`)
returned `a / b` (C truncation) instead of `velo_lang_ifloordiv` (floored):
seeds 1-60 gave **3 class-5** findings (23, 35, 41; e.g. `1 // INT64_MIN`
is -1 floored, 0 truncated), and `fuzz_smoke` itself FAILED, reporting
seeds 35 and 41 as NEW, UNLISTED findings. The same seeds agree on the
unplanted build. Slice 1's generator had no `//` at all, so it could not
catch this plant. The class-4 "every error must match" rule was checked by
appending an unknown `error:` line to a saved #581 log: `fuzz_smoke`'s
loop reported `compile error matches no signature` and NEW.

### Campaign (2026-10-15)

300 seeds at mixed sizes (1000-1299) plus 100 at `--size 8` (5000-5099),
every child caged: 0 checker rejections, 0 generator failures, 0 declines,
387 agreeing (90 of them on an agreed fault line: 55 + 35), 0 divergences,
and 13 class-4 findings, all already filed: 11 x #581 (`~` on a runtime
bool) and 2 x #429 (a constant overflow, seeds 1180 and 1250).
Coverage over the 400 seeds: Expr 21/22, Stmt 15/16, TypeForm 3/7, BinOp
21/21, UnOp 3/3, AssignOp 3/3, PatKind 5/5, NumEdge 32/32. No new class, so
nothing to minimise: the numeric family agrees on both backends after #548
S1, apart from the classes #548 S2/S3 own (#429, #581) and the shared
answers parity cannot see (#582, #583). `fuzz_smoke` takes ~10 s on a
busy box (was ~7 s).

## v2 slice 3 (gitea #372): concurrency, generators, the numeric rest

Three families, each with its own teeth (below). Two of them need
statements the curated `ast` surface does not have, so this slice adds a
TEXT-SPLICING layer to gen.velo (`put` / `raw`): a task body is a list of
source lines, a curated statement goes in through `put` (printed by
`stmt_to_source` and counted by the coverage walk) and an uncurated one
through `raw`. What the walk cannot see is counted as a new coverage
category, `Shape` (below).

**Why SPAWN/AWAIT/SELECT/CANCEL and `yield` stay uncurated.** Curating
them is the C side of slice 1's `With`/`Match` (astvalue.c reflect/reify,
the `opaque_census` pass, printer arms, pins) for no gain to the
fuzzer: the generator only PRINTS these statements, it never reflects
them. `Chan[T]`, `send`/`recv`, `sleep`, `coop for` and `with Domain()`
were already curated and are built as `ast` values. Curating the rest is a
follow-up for the macro surface, not a fuzzer prerequisite.

### The concurrency family (`--conc N`)

Behind a knob, per `docs/lang/execution-order.md` §3.2. `gen.velo --conc
N` (0 = off) builds one `conc0() -> int` task, sync-called from `main`,
for N cores; `tools/fuzz.sh --conc N|mix` passes N to the generator and
runs `tools/parity.sh` at that core count (`mix`: seed % 3 picks off, 1 or
2). Its Domain blocks:

- CHANNEL: 1-3 workers `cwK(id, ch)` send 1-3 values each on one channel
  (`Chan[int]` or `Chan[CMsg]`; unbounded, `Chan(1)` or `Chan(2)`), with a
  `time.sleep(1ms)` park (`time.sleep(0ms)`, a zero-delay timer park, at N = 1) or a helper call
  between sends and 0-2 `defer`s; the
  owner or a spawned `ccons` child receives; futures are awaited in a
  random order, some workers are spawned unbound (joined by the scope);
- SELECT: a `cgate` child that waits on a channel beside a `cquick` child,
  so only one arm can be ready at any N; at N = 1 also two `cquick`s made
  ready BEFORE the poll (an owner `sleep` first), which must fire the
  textually first arm (G13);
- CANCEL: `csleep` children signal readiness on a channel and park on a
  long sleep; the owner receives every signal and `cancel`s the Domain, so
  each child's defer runs and its after-sleep line never prints (G10); at
  N = 1 also a cancel before any child has started (D1);
- DEADLINE: `Domain(500ms)` over a `csleep` and a `cquick` (an accepted
  timing margin, as D4 in execution-order.md: `csleep`'s first line needs
  it dispatched within the 500 ms);
- FAULT (N = 1 only, last): a `cfault` child faults on an index and the
  scope's join faults the program (G9). `conc0` is therefore `main`'s LAST
  call, after the numeric tasks (review-found: called before them, a fault
  here silently skipped the whole numeric family).

**Why the one-core channel park is `time.sleep(0ms)` (gitea #685).** The exact
compare at N = 1 cannot hold a TIMED park inside a multi-worker channel
block: two workers' 1 ms wakes fall in one timer tick or two by wall
clock (D4 orders by `wake_ns`), so under load a receiver's `@rx` line
swapped with a worker's line (seed 20134, `--conc 1`, native vs VM). At
N = 1 the worker park is therefore `time.sleep(0ms)`, a zero-delay timer park always due at the
next tick's drain (so no wall-clock race; the timer heap is not stable on
equal `wake_ns`, which only a coarse clock could tie); at N > 1 (sorted compare) it stays `1ms`. The timed parks
that remain at N = 1 sit in the SELECT/CANCEL/DEADLINE blocks, with
margins (20 ms, 5 s, 500 ms).

Shapes whose line multiset depends on timing at N > 1 (the early cancel,
the ready-before-poll select, a faulting sibling) are generated at N = 1
only, where the exact compare holds them to the D order.

**The comparison.** At N = 1 `parity.sh` compares exactly, as before (a
class-D disagreement is a finding, DEC-570-2). At N > 1 it runs with the
new `VELO_PARITY_ORDER=sorted` (DEC-570-7): sorted stdout lines, the rc
and the FIRST fault line. Both add the new `VELO_PARITY_GCHECK`, the
tagged-line discipline of §3.2: every line a concurrent task prints is
`@<key>.<step>[:<payload>]`, and within a key the steps must increase in
each backend's RAW stream. The generator numbers them so that one rule
covers three G orders: a task's own lines (G1), its defers (numbered `100
+` reverse arming order, so LIFO is increasing: G2) and each sender's
values as the receiver prints them (`@rx<sender>.<seq>`: G6). A violation
is exit 5 even when both backends share it (a G order is promised).
`tools/parity_selftest.sh` (`parity_tooling`) pins both knobs, including a
stub `velo` that reverses the VM's stdout: exact fails, sorted passes, and
the G check still fails it when the reversal breaks a key's steps.

`#616` (nested sync calls under a cancel, class D) is not generated: the
family has no sync call of a task beside a sibling. No signature for it.

### The generator family

Every program (no knob) gets 1-3 generators `gN(a) -> yields int [!
EdgeErr]`, 1-2 consumers `guN() -> int [! EdgeErr]` and a `co0() -> int`:

- a generator prints a start and an end tag, may arm a `defer` (an
  ABANDONED generator must agree on whether it runs: today neither
  backend runs it), may `yield from` an earlier one, and yields from a pool
  `range()` loop; a fallible one `fail`s once `v` passes its argument;
- a consumer pulls lazily (`for v in gN(..)`, `!` on a fallible one) and
  leaves early: a counted `break` cap of 1-6 pulls, and sometimes a
  guarded `return`, `break`, `continue` or `acc = mayfail(..)!` (#571);
  a small generator is sometimes collected eagerly (`xs = gN(..)`);
- `co0` runs 1-2 pool `range()` loops as a `coop for` or as a PARKING
  `for` (a `time.sleep(0ms)` in the body), each capped by a `break`.

The pool `range()` loops moved here from the sync numeric tasks now that
#587 has landed: half of the generator/coop ranges are a WRAP PROBE (a
step of 2^62, 2^53 or INT64_MAX and a stop near INT64_MAX), the shape #587
fixed, which only shows when a loop pulls past its last element. The
resumable walkers also lower a negative or run-time step, but the pool
still generates only a positive literal step.

The `with Domain()` scope slice 1 put in `main` moved into its own task,
`dom0()`: a task holding a Domain admits no other parking call, so `main`
would have declined the `co0`/`conc0` calls.

### The numeric rest (docs/numeric-convergence-design.md §7)

The shapes slice 2 listed as not generated, all in the `numN` tasks:
f-string holes and `format(x, spec)` over float pool values (`""`,
`.3f`, `.2e`, `g`, `10.4f`, `.17g`, `.1f`, `.0f`, `e`, `^12.3g`, `<9.2e`;
an f-string is printed through `Str`'s raw text, since the parser
desugars it and `ast` has no node for one); `& | ^` on bool operands;
`chr()` of pool ints (beside a char literal's `str()`; out-of-range
codes are the fault edge); `int(s)`/`float(s)` of edge spellings
(`9223372036854775808`, `0x10`, `1_000`, `" 7"`, `nan`, `1e400`,
`Infinity`, `0x1p3`, ...) through a `match` on `ValueError`; bool-vs-int
comparisons. A `numN` task now holds 5 + 0..size statements (was 3 +).

The bool-vs-int comparison's int side is the bare pool literal or (1 in 2)
a runtime `nid(..)` of it. Slice 3 shipped it runtime-only: against a bare
int literal the native C did not compile (`bid(True) < 7` is gcc's
`-Werror=bool-compare`, `... < 9007199254740993` also `-Wtype-limits`), a
new class-4 finding of this slice's first runs (minimised under
"Campaign" below). Filed and fixed as gitea #623 (the bool side is widened
through the opaque identity), and the literal re-admitted with the fix.

### Coverage

`Shape` is a generator-table category like `NumEdge`: its denominator is
every `"Shape.<name>"` literal in gen.velo (38 shapes: `gen_*`, `loop_*`,
`range_wrap_probe`, `chan_*`, `conc_*`, `num_*`), its numerator what a seed
range produced. `fuzz_smoke` now runs 35-49 with `--conc mix` (11 seeds no
longer reached the slice-2 floors once the new families thinned each
shape's share).

| Category | slice 2 (35-45) | slice 3 (35-49, `--conc mix`) | still missing |
|---|---|---|---|
| Expr | 21/22 | 21/22 | MultiIndex |
| Stmt | 15/16 | 15/16 | Block |
| TypeForm | 3/7 | 3/7 | extents, qualifier, is_func, func_ret |
| BinOp | 21/21 | 21/21 | |
| UnOp | 3/3 | 3/3 | |
| AssignOp | 3/3 | 3/3 | |
| PatKind | 5/5 | 5/5 | |
| NumEdge | 31/32 | 31/32 | f1e16 (in range at 60+ seeds) |
| Shape | -- (0/38) | 35/38 | conc_cancel_early, gen_yield_from, num_format (all reached by the campaign) |

The floor file adds `Shape 35`.

### Teeth

Each plant in one `tools/scratch_copy.sh` copy, native backend only, ONE
at a time, the copy's `velo` rebuilt for each (and once more after the
last revert); the unplanted build agrees on every seed listed:

| Family | Plant | caught |
|---|---|---|
| generators (#587) | the generator range walker's next-below-stop test disabled (`codegen_async_gen.c`: the advance wraps again) | seeds 1-40: 3 class 5 (24, 30, 32); `fuzz_smoke`'s 35-49: 1 |
| coop/parking loops (#587) | the resumable walker's `emit_range_next_below_stop` compares the span against 0 (`codegen_async_branch.c`) | seeds 1-40: 35 class 5 |
| numeric rest | native `velo_cgstr_chr` faults above 99 instead of 255 (`cgobj.h`) | seeds 1-40: 1 class 5 (40); 35-49: 1 |
| concurrency, N = 1 | `select` polls its arms in REVERSE order (`codegen_async_park.c`; G13) | `--conc 1` seeds 1-40: 10 class 5; 35-49 `mix`: 3 |
| concurrency, N = 2 | an exit edge runs its defers FIFO (`lower_exit_defers_range`, `codegen_stmt.c`; G2) | `--conc 2` seeds 1-40: 23 class 5, every one `G-order violated` with the SORTED stdout agreeing -- only the G check sees it |

The generator plant caught nothing at first: the consumers' break cap was
at most 4 pulls and the generator ranges were mostly small, so no loop
ever pulled past its last element. The cap went to 6 and half the wide
ranges became wrap probes; the FIFO plant is the proof that the N > 1
comparison has teeth beyond a sorted compare.

### Campaign (2026-10-16)

Every child caged; 500 seeds: 300 at mixed sizes (1000-1299), 100 at
`--size 8` (5000-5099), 50 at `--conc 1` (7000-7049) and 50 at `--conc 2`
(7050-7099). 0 checker rejections, 0 generator failures, 0 declines, 500
agreeing, 0 findings. Coverage over the 500: Expr 21/22, Stmt 15/16,
TypeForm 3/7, BinOp 21/21, UnOp 3/3, AssignOp 3/3, PatKind 5/5, NumEdge
32/32, Shape 38/38 (the `--conc 1` range alone reaches all 38).

One NEW class came out of the development runs before the campaign (a
60-seed `--conc mix` run, seeds 100-159: 4 class-4 findings, seeds 102,
123, 127, 158) and is why the bool-vs-int comparison keeps its int side a
runtime value: **a bool compared with an int literal does not compile
natively.** Minimised by hand:

```
task bid(a: bool) -> bool:
    return a

task main() -> int:
    print(str(bid(True) < 7))
    return 0
```

The VM prints `True`; the emitted `(velo__aseq0 < ((int64_t)7))` over a C
`bool` is gcc's `-Werror=bool-compare` (`comparison of constant '7' with
boolean expression is always true`), and a literal past the int range of
the comparison adds `-Werror=type-limits`. `== 1`, `!= 0` and `== 0`
compile; `<`, `<=`, `>`, `>=` against any literal other than 0/1 and
`==`/`!=` against one outside {0, 1} do not. Filed as gitea #623 and FIXED
there (codegen_feature.c's binop_is_bool_int_cmp: the bool side goes
through velo_cgbitcmp_opaque); the generator now emits the literal form.

## v2 slice 4 (gitea #372): the convergence families

The fuzzer rows of the three convergence epics -- #568 S7 (generators,
`docs/generators-design.md` §7), #569 S6 (`@extern` marshalling,
`docs/extern-marshalling-design.md` §6) and #567 S6 (function values,
`docs/function-values-design.md` §6). Each family is behind its own knob,
on both `tools/fuzz/gen.velo` and `tools/fuzz.sh`: `--gens S`, `--ext S`,
`--fnval S`, where S is `all` or a comma list of the section's shape
numbers. A family draws from its OWN random stream (`seeded(seed * 1000003
+ <issue>)`), so a knob APPENDS to the program the knob-less run of the
same seed prints and changes none of it: every earlier slice's campaign
and floor stay reproducible. `fuzz_smoke` runs all three on its seeds
(below). What `ast` cannot express (a lambda, a `yield`, an `@extern`
declaration) is spliced as text and counted as `Shape.<name>` keys, as in
slice 3.

### Generators with the trace on (`--gens S`, #568 S7)

Eight shapes (gen.velo's "generator-convergence family" header): an armed
`defer` (and an `errdefer` in a fallible generator) abandoned by `break`,
`return`, `!` and a named `break` / `continue` through two lazy levels;
one decl eager then lazy in one task, and a generic generator at two type
arguments; a generator METHOD on a receiver that is sometimes None, at a
lazy and an eager site; a delegation chain `gcd(k)`, k from {1, 150, 199,
201}; yielded structs / strs kept past exhaustion; a list argument the
consumer mutates between pulls; two instances of one decl nested, and an
eager collect as a generator argument; `continue`-heavy consumers with
body defers. Shapes 3 and 4 may fault, so they live in `gxt()`, `main`'s
faulting tail, called after `conc0` (with `--ext`/`--fnval` on too, ONE
family's tail runs per seed, `seed % <tails>`: each can end the program,
so two in a row starve the second). NOT generated, by name: a `yield` inside a
`with open(...)` (native declines a yield in a `with` block -- the whole
program would decline) and a parking consumer (F9).

**The oracle.** `fuzz.sh --gens` runs parity with the new
`VELO_PARITY_GEN_CHECK=1`: `VELO_PARITY_GEN_TRACE=1` (the `--trace-gen`
stream on both sides) plus the §7 INVARIANTS, checked by
`tools/gen_trace_invariants.awk` on EACH side's raw stream -- a violation
both sides share is still exit 5. Laziness needs to know which mode a site
is PROMISED, so every generated pull site prints a marker first,
`lazy-site <decl> <prefix>` or `eager-site <decl> <prefix>`, and a lazy
consumer body prints a `<prefix>:` line first: the next parent-0 mint of
`<decl>` must carry that mode, a lazy instance must show a consumer line
between two yields, an eager one none while live. Also: seq order and
nothing after a `free`; no leak (`why=task-end`, or an instance never
freed) in a run that did not fault; a `fault`/`fail` is followed only by
the `free`. `tools/parity_selftest.sh` pins the knob (an invariant both
sides break is exit 5).

**Teeth** (each plant in a `tools/scratch_copy.sh` copy, run through
`tools/teeth_run.sh -d`, one at a time, the family run ALONE; "smoke" is
`fuzz_smoke`'s 15 seeds
with `--conc mix --gens all`, "1-40" is `--gens all`; the unplanted build
agrees on all of them):

| Plant | smoke | 1-40 |
|---|---|---|
| the BOTH-EAGER revert (VM `for_iter_gen_fn` -> -1, native `velo_lang_iter_lazy_pull_lowered` -> NULL) | 11 class 5, every one `lazy-site ... minted mode=eager` on BOTH sides (4 declined) | 25 class 5 |
| the same plant, plain parity (no `--gens`) | 2 class 5, both memory-cap kills of an eagerly collected wrap probe | -- |
| native skips an abandoned instance's close (`cg_gen_close_call`) | 5 class 5 | 23 (12 without `--gens`) |
| native drops the None check at a lazy method pull | 1 class 5 | 2 |
| native drops the `yield from` depth cap | 3 class 5 | 9 |
| a `continue` edge skips the loop body's defers | 8 class 5 | 18 (11 without `--gens`) |

The both-eager revert is the one parity alone cannot see: both backends
agree with each other; only the 2^63-wide eager collect (F7's infinite
probe) ever showed it, as a memory-cap kill. Shapes 5 and 6 (lifetime,
a shared list) have no single-point plant; they stand as regression shapes.

**Campaign:** 2000 seeds (10000-11999, `--conc mix --gens all`, sizes 1-6,
every child caged): 1997 agree under the trace invariants, 0 findings,
0 declines, 3 checker rejections -- all three the numeric family's
`int()`/`round()` of a call-free float the checker folds and refuses
(pre-existing generator rot, fixed in this slice: such an argument is
laundered through `fid`). Every `gen7_*` shape reached.

### `@extern` marshalling over a generated C library (`--ext S`, #569 S6)

The generator could not reach an `@extern` before (its declarations were
text). Now each `--ext` program carries its OWN C library: gen.velo prints
the header as `#H| ` comment lines and the source as `#C| ` lines, and
`fuzz.sh` extracts them per seed into `<outdir>/seed_<N>.ext/`, compiles
`libvelo_fuzzext.so` there (`-Wall -Wextra -Werror`; a library that does
not compile is a GENERATOR failure) and runs parity with
`VELO_PARITY_LIB_PATH` on that directory and `VELO_EXTERN_SCHEDULERS=1`. A
finding keeps its `.ext/` directory beside it. Generating the C with the
velo is what lets shape 3 draw a random layout on both sides; the S0
fixture library is not used. The C never prints (C stdio has no defined
order against velo's print stream) and stays clear of undefined behaviour
(unsigned arithmetic, conversion-only wraps; an out-of-range double ->
`float` relies on Annex F, as gcc/glibc provide). Shapes (§6's numbers):

1. a random scalar row (all 12 of `VELO_EXTERN_SCALAR_ROWS` plus the
   `float` alias, each a `Shape.ext_row_<row>` key) at a random position --
   argument, return, `Out[T]` -- with a value from the edge pool or the
   width edges (127/128, 255/256, ..., 2^32), a CONSTANT or laundered
   through `nid` (D5's pair);
2. argument order: `xp2`..`xp4` (a non-commutative fold in C) over
   side-effecting `helperI*` tags, pure values and NESTED extern calls up
   to three deep (D1);
3. a random transparent struct of 2-6 fixed-width fields in C order and its
   C twin: built, passed by pointer and mutated by the callee (writeback),
   digested in C, returned by value;
4. `str` arguments with `chr(0)`, empty, long; `str` returns NULL, static
   and `free="free"`-owned (`malloc` in the library) -- the leak class,
   which needs `fuzz.sh --asan` (below);
5. `List[u8]` with out-of-byte elements and empty, `Array[U8]` filled in
   place, whole and sliced; a slice past the end is the fault edge, so the
   shape lives in the faulting `xt()`. NOT generated: a STRIDED view --
   `a.slice[lo, hi, step]()` needs a statically shaped source, and
   `Array[U8](n)` has a run-time length (a type error);
6. handles: NULL in and out, `== None`, a handle stored in a List and a
   Dict and passed back (a 16-entry static pool in C, nothing to free);
7. dispatch: shape 1's return position and shape 3's by-value result
   behind `runtime="complex"` -- as a binding over a LOCAL argument (a call
   argument there declines) -- and, half the time, a bounded `Domain` over
   a slow complex call that abandons the wait (`xtd()`, its own task: a
   task holding a Domain admits no other parking call; a fault).

**`--asan`** runs `tools/parity-asan.sh` (needs `build-asan/`) in place of
`tools/parity.sh`: the sanitizer pass over the native side, which is where
a dropped `free=` shows (parity cannot see a leak).

**Teeth** (one plant at a time, through `tools/teeth_run.sh -d`) over
`fuzz_smoke`'s 15 seeds with `--conc mix --ext all` (smoke) and
targeted runs of one shape (seeds 1-40); the unplanted build agrees on all
of them, and the unplanted `--asan` control is clean:

| Plant | smoke | targeted | class |
|---|---|---|---|
| the VM reads an `i16` 4 bytes wide | 6/15 (shapes 3 and 7) | `--ext 1`: 2/120 (an `Out[i16]` < 0) | 5 |
| D1: an extern call leaves the call-arg sequencing | 8/15 | `--ext 2`: 29/40 | 5 |
| D4 in the generator: two fields swapped on the velo side only | 9/15 | `--ext 3`: 25/40 | 4 only (the `_Static_assert`), never 5 |
| native drops `free=` | `--ext 4 --asan`: 15/15 (plain parity 0/15) | -- | 5 (LeakSanitizer) |
| a sliced `Array[U8]` crosses from its base | 0/15 (an earlier fault ends most smoke programs before `xt`) | `--ext 5`: 8/40 | 5 |
| the VM returns a NULL handle as a live one | 15/15 | `--ext 6`: 40/40 | 5 |

**Campaign:** 2000 seeds (20000-21999, `--conc mix --ext all`, sizes 1-6,
every child caged): 1999 agree, 0 declines, 0 checker rejections, 0
library failures, every `ext_*` key reached. A first 322-seed attempt
found one generator bug (6 seeds): an all-float struct's C digest left
its parameter unused, refused by the library's `-Werror` (fixed:
`(void)p;`). The one class 5 (seed 20134, `--conc 1`) is in the slice-3
CONCURRENCY family, not in an `@extern` line: two channel workers'
lines swap around a `time.sleep(1ms)` park, i.e. the N = 1 order depends on
the wall clock under a loaded box; 0 of 24 caged reruns reproduce it
(saved under the lane's findings for filing as a generator-timing
issue, not a backend one).

### Function values (`--fnval S`, #567 S6)

`ast` curates no `Lambda` (a lambda reflects as `Opaque`), so lambdas are
spliced as text and counted as `Shape.fn_*` keys; every function-typed
annotation, though, is a real `ast.Type` (`is_func` + `func_ret`) printed by
`type_to_source` and counted by `cov_type`, so the `TypeForm` category
gains `is_func` and `func_ret` (5/7). Shapes (§6's numbers), in `fv0()`:

1. capture classes: a free outer local (sometimes written after the
   capture: the snapshot), the lambda's own parameter, a parameter that
   SHADOWS a task local -- the outer lambda's, or a NESTED lambda's (#341)
   -- and a task name, called in the body and read as a value;
2. lambdas nested in argument position (#558): `fapp(lambda w: ..., v)` /
   `fapp2(<task value>, lambda w: ..., v)` one to three deep;
3. the typed ABI: `(float, int) -> float` over a pool float capture,
   `(bool) -> bool`, `(str, int) -> str`, `(Pair) -> Pair` with field
   reads, and `(int, int) -> int` whose body and call site both call the
   side-effecting helpers (#572's order class);
4. a `List[(int) -> int]` minted in a loop over the loop variable (N from
   the size knob: p33), a task value appended, a Dict, a tuple and a
   struct field (`FnBox`), each read back and called;
6. a fault inside a lambda body (`ft()`, the family's faulting tail): a zero
   divisor, an index out of range, a None field read, lambda -> lambda ->
   task; two in three hit, and the blamed line must be the CALLING
   statement's on both (fault_plan corollary 2).

5. CROSSING (#567 S4, the FUNC crossing row; its own `fvx()` task, bound in
   main by a plain `Let` since it parks): a closure with a List capture as a
   spawn argument with the parent appending to the list AFTER the spawn
   (COPY vs SHARE is observable: the child must see the snapshot), an
   awaited closure minted in the child over a child local and a child list,
   a closure inside a struct (`FnBox`) and inside a List that cross; the
   awaits in a random order, one print after them. Teeth: the E1 cell as
   SHARE (crossing.c's FUNC row) -- the VM reads the appended length, native
   the snapshot.

**Teeth** (one plant at a time through `tools/teeth_run.sh -d`; smoke =
`fuzz_smoke`'s 15 seeds with `--conc mix --fnval all`, targeted = seeds
1-40 of one shape; the unplanted build agrees on all of them):

| Plant | smoke | targeted | class |
|---|---|---|---|
| #341: the capture plan's nested lambda binds no parameters | 15/15 | `--fnval 1`: 40/40 | 4 |
| #558: no prototype block | 15/15 | `--fnval 2`: 40/40 | 4 |
| #572: no sequencing window around a lambda body | 1/15 | `--fnval 3`: 6/40 | 5 |
| one shared closure record per lambda | 12/15 | `--fnval 4`: 32/40 | 5 |
| native `//` loses its zero check | -- | `--fnval 6`: 10/40 (no `--fnval`: 0/40) | 5 |

The #572 plant caught nothing until the generator varied the body's
operand nesting (`c - h1(x) + (c | h2(y))`, a call inside a nested
right operand): GCC keeps the simple `h1(x) - h2(y)` in source order, the
same "whether it shows depends on GCC's choice per shape" #572 itself
recorded. A plant on the lambda body's own fault-site stamp found nothing
on 55 seeds, as designed: the blame is the calling statement's edge.

**Campaign:** 2000 seeds (30000-31999, `--conc mix --fnval all`, sizes 1-6,
every child caged): 2000 agree (the faulting `ft()` included: the fault
lines agree), 0 declines, 0 checker rejections, every `fn_*` key and
`TypeForm.is_func` / `func_ret` reached. No finding.

### Coverage and `fuzz_smoke`

`fuzz_smoke` now runs its seeds (still 35-49, `--conc mix`) with `--gens
all --ext all --fnval all`; on an idle box it went from ~14 s to ~20 s.
Its coverage (the floor file holds these numbers):

| Category | slice 3 | slice 4 | still missing |
|---|---|---|---|
| Expr | 21/22 | 21/22 | MultiIndex |
| Stmt | 15/16 | 15/16 | Block |
| TypeForm | 3/7 | 5/7 | extents, qualifier (`is_func`, `func_ret` from `--fnval`) |
| BinOp / UnOp / AssignOp / PatKind | all | all | |
| NumEdge | 31/32 | 32/32 | (the `--ext` values draw from the pool too) |
| Shape | 36/38 | 116/118 | conc_cancel_early, conc_fault (reached at 60+ seeds) |

(Slice 5 adds `--flow all` to that command: `Shape` 143/147, the floor
file now holds 143 -- the old 116 was already below HEAD's real 121/123);
of the 24 new `flow_*` keys 22 are reached, all but `flow_handle_after_loop`
and `flow_handle_defer_close`, which need the illegal-unit draw or a rarer
variant and are reached at ~60 seeds.)

The 80 new `Shape` keys: 19 `gen7_*`, 37 `ext_*` (13 of them one per
scalar row), 24 `fn_*`. Every one is reached AT GENERATION by the smoke
seeds (a key is counted when the shape is built; a faulting tail that an
earlier fault cuts off still counts). The teeth tables above were
measured with one family on at a time; the both-eager revert re-measured
on the full `fuzz_smoke` command (all three on) is still 11/15.

## v2 slice 5 (gitea #745): the checker-soundness family (`--flow S`)

The other families ask whether the two BACKENDS agree. The checker-soundness
family asks whether the CHECKER is sound where it merges its symbol table
-- loop edges, branch joins, defer bodies, lambda scopes -- the places
gitea #725, #733, #690 and #696 each found a wrong acceptance by hand. It
is one knob, `--flow S` (S = `all` or a comma list of shape numbers), on
`tools/fuzz/gen.velo` and `tools/fuzz.sh`; like the slice-4 families it
draws from its own stream (`seeded(seed * 1000003 + 745)`), appends to the
program the knob-less run prints and moves nothing else, and splices text
(`ast` curates no `Lambda`/`Spawn`/labelled loop) counted as `Shape.flow_*`
keys. `fuzz_smoke` runs it (`--flow all`).

Shapes (the issue's numbers):

1. **handles** -- a `Socket` (from `listen(0)`, so no fixed port) moved by
   `spawn flwserve(c)`: on a loop's `break` / `break outer` edge with a use
   at the loop head, per iteration on one arm of an `if`/`else` (`close` on
   the other), with a `defer` body that names it or closes it. Parks, so
   each unit is its own task bound by a plain `Let` in `main`.
2. **refined locals** -- `type FlwPos = int where self > 0`; a local rebound
   (through `flw_mk`, sometimes via a plain `-5` first) on a `while`'s
   `continue` edge and fall-through back edge, a `for`'s `continue` edge and
   both arms of an `if` join, then passed to `flw_want(p: FlwPos)`.
3. **defer / errdefer** -- a body that reads AND writes an outer local, armed
   at the top of a fallible task (with an `errdefer`), in an `if` block and in
   a loop body, run clean and failing; the local is retyped (`x = x / 2`, a
   `for x`, a `match` capture, a re-declaration) after the defer (illegal) or
   after its block / before it is armed (legal).
4. **labelled jumps** -- `continue outer`, `break outer`, `continue inner`
   out of nested `while`/`for`, with an inferred local on the jump path.
5. **lambda shadowing** -- `lambda x: x + "!"` where `x` is a task local, a
   task parameter or a loop variable of another type, nested lambdas
   shadowing `y`, a float-typed shadow; the outer name used afterwards.

### The oracle: accept and agree, or refuse with THAT diagnostic

Every unit is LEGAL by default and must be accepted and agree under parity;
a legal unit the checker refuses is an ordinary `CHECKER REJECTED` line and
fails `fuzz_smoke` (a plant that makes the checker stricter shows there).
One program in four also carries ONE illegal unit (only when no other knob
family is on: a refused program never reaches parity, which would leave that
family's units unrun; `fuzz_smoke` therefore gives `--flow all` a short run of
its own, 6 seeds from 5004, and requires at least one expected refusal) -- the same shape with one
wrong edge (the moved handle used again, a plain int where a `FlwPos` is due,
the retyped local read, the outer name read at the shadow's type) -- and a
last line `# fuzz-expect: <diagnostic substring>`. `tools/fuzz.sh` runs the
dry-run `--emit-c` and holds the checker to it:

| Outcome | Verdict |
|---|---|
| refused, diagnostic contains the substring | `expected_rejected` |
| ACCEPTED (any exit 0, or a native decline, which is after the check) | class 7 `wrong_accept`, saved `seed_N_flow_class7_wrongaccept` |
| refused with a different diagnostic | class 8 `wrong_diag`, saved `..._class8_wrongdiag` |

The accepted program is not run: a wrong acceptance is the finding, whatever
the two backends then do with it (for #733 they print the same wrong value,
which is why parity alone never saw it). Every refusal, expected or not, is
tallied per diagnostic (quoted names and numbers normalised) in the closing
`refusals:` block of the run, so a sweep shows the refusal mix; a plant that
swaps the diagnostic ("no single type here" instead of "cannot retype") shows
there as `wrongdiag` rows.

### Teeth

Each plant is one edit in a `tools/scratch_copy.sh` copy (its own `build-p/`,
`-j4`), the family run ALONE over seeds 5000-5199 with the planted binary; the
unplanted control over the same range is clean (flow 3: 44 expected refusals,
0 findings). "bad" = the programs carrying an illegal unit.

| Plant | Shape | bad | wrong_accept | wrong_diag | other |
|---|---|---|---|---|---|
| #725: `loop_edge_record` (now `flow_loop_edge_record`) folds nothing (break/continue state dropped) | `--flow 1,4` | 53 | 38 | 0 | |
| #733: `sym_merge` keeps the refinement of the entry (the drop disabled) | `--flow 2` | 44 | 17 | 0 | |
| #690: `fail_defer_retype` no longer refuses a pinned retype | `--flow 3` | 44 | 11 | 33 (`no single type here`) | |
| #696: lambda parameters through `sym_define`, not `sym_define_shadow` | `--flow 5` | 40 | 0 | 4 | 57 legal programs REFUSED, 22 class 5 |

#725 and #733 are loosening plants: only a program built to be refused sees
them (parity ran clean on all the accepted ones). #696 is the opposite: it
refuses LEGAL shadowing programs (outer `x` retyped to the lambda's `str`)
and the VM and native then disagree on a number of the rest.

### Sweeps, findings

1000 seeds per shape (`--flow 1` .. `--flow 5`, seeds 5000-5999, sizes 1-6,
every child caged), the unplanted build: 5000 seeds, 0 findings, 0 declines,
0 unexpected refusals; 243 of every 1000 programs carry an illegal unit and
all 243 are refused with the expected diagnostic. The refusal mix:

| Shape | expected refusals (per 1000) |
|---|---|
| 1 handles | 243 "was moved into a spawned task ... cannot be used again" |
| 2 refined | 243 "argument 'p' of 'flw_want' expects FlwPos, got int" |
| 3 defer | 178 "cannot retype ... from int to float", 65 "... to str" |
| 4 loops | 243 "'v' has no single type here: different paths reach this use" |
| 5 lambdas | 243 "'+' cannot mix int and str" |

(A program carrying an illegal unit is refused, so it never reaches parity: about a quarter of a `--flow` run's seeds exercise the checker only. The illegal-unit draw follows the per-shape duplication draws, so the same 243 seeds carry
one in every shape's sweep.) While the generator was being built the family
found two things, neither a bug of this family:

* **F1, a legal program that aborts the VM** (Debug build): a retype
  restored before a `continue` --
  `mut v = 4; for j in range(3): v += j; if j == 1: v = "s"; v = 3; continue; acc += v`
  -- is accepted and `velo` dies with `vm kinds lane: ... ADD_INT: operand
  slot 3 is stamped any, the map says int` (parity: class 5, VM rc 134, native
  fine). Minimal repro:

  ```
  task main() -> int:
      mut v = 4
      mut acc: int = 0
      for j in range(3):
          v += j
          if j == 1:
              v = "s"
              v = 3
              continue
          acc += v
      return acc + v
  ```

  **Fixed by gitea #769** (the VM minted a second int row for the restore;
  a retype back to an earlier kind now reuses the name's row). Shape 4's
  `flow_loop_arm` generates the `v = "s"; v = N` restore before each jump
  again (gitea #779); `--flow 4` over seeds 5000-5999 (Debug build, every
  child caged): 1000 generated, 757 native, 243 expected refusals, 0
  findings. With the #769 fix reverted, seed 5001 diverges again (VM rc 134).
* **F2** (no `--flow`): seed 5063 size 6 of the base generator (numeric
  family) is a class-4 C compile failure, `integer overflow in expression of
  type 'long int'` (`-Werror=overflow`) in a constant fold; also reproduces
  without any knob (to be filed). `--no-parity` skips the `# fuzz-expect:`
  check along with the dry run; `tools/fuzz_min.sh` keeps a parity class and
  does not apply to a class 7/8 finding.

### Generator rules this family needed

* A LEGAL retype of the defer-read local is a plain assignment or a
  re-declaration, never a `for x` / `match` capture: those bind `x` only
  inside, so any later read of `x` is "no single type here" (a refusal).
* A retype of an unread local inside a LOOP body (`y = y / 2`) is refused at
  the loop's own back edge; the unread-local flourish is block-only.
* A retype RESTORED before a jump (`v = "s"; v = 3; continue`) is legal and
  generated by shape 4 (finding F1 above aborted the VM's kinds lane until
  gitea #769).

## Every generated program must type-check

A program the checker rejects is counted as a **generator bug**, separately
from a backend finding — `tools/fuzz.sh`'s `checker_rejected` counter, and
`fuzz_smoke`'s hard failure on any nonzero value of it. To keep that true by
construction:

- no division/modulo outside the numeric family (v2 slice 2); there a
  zero divisor, an out-of-range shift count, a negative int exponent and a
  zero `range()`/slice step are deliberate, rare FAULT edges (a fault is
  compared as the stderr fault line, not a checker rejection) -- except a
  literal zero slice step, which the checker rejects, so that one is always
  a runtime `nid(0)`;
- every list/dict index used is a literal or a value the generator itself
  produced as a key beforehand — never an arbitrary expression;
- every `while` is bounded by its own freshly introduced counter variable,
  which is **deliberately kept out of the shared scope** `rand_block_stmt`
  reassigns from — see the "generator bugs found and fixed" section below
  for why;
- nested blocks (`if`/`while`/`for` bodies) only assign an *existing*
  variable or call a helper for its side effect — never introduce a new
  binding, sidestepping definite-assignment-across-branches reasoning
  entirely.

A 400-seed run (seeds 1000–1399, `tools/fuzz.sh -n 400 -s 1000`) produced
**zero** checker rejections, confirming this in practice as well as by
construction.

## Running it

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build -j8
./tools/fuzz.sh -n 200 -s 1            # 200 seeds, results under $VELO_SCRATCH
./tools/fuzz.sh -n 50 -s 1 -o /var/tmp/velo-scratch/my-run   # explicit outdir
./tools/fuzz_min.sh my-run/findings/seed_40_class4_compile.velo -o min.velo
./tools/fuzz.sh -n 100 -s 1 --conc mix  # + the concurrency family (slice 3)
./tools/fuzz.sh -n 100 -s 1 --gens all  # + the generator family, trace invariants on
./tools/fuzz.sh -n 100 -s 1 --ext all   # + @extern over a per-seed C library
./tools/fuzz.sh -n 50 -s 1 --ext 4 --asan  # the free= leak class (build-asan/)
./tools/fuzz.sh -n 100 -s 1 --fnval all # + function values
./tools/fuzz.sh -n 100 -s 1 --flow all  # + checker soundness (expect-refuse programs, refusal mix)
# a --conc 2 finding re-runs with the same comparison in the environment:
VELO_CORES=2 VELO_PARITY_ORDER=sorted ./tools/fuzz_min.sh \
    my-run/findings/seed_8_conc2_class5_diverge.velo -o min.velo
```

Every finding is saved as `seed_<N>[_conc<N>][_gens][_ext][_fnval][_flow]_class<C>_<name>.velo` plus a `.log`
(the full `tools/parity.sh` output) under `<outdir>/findings/`. Nothing this
tool runs ever lands on `/tmp` — `tools/scratch_root.sh`'s rule applies here
exactly as everywhere else in this tree.

### Exit classes (from `tools/parity.sh`, reused verbatim)

| rc | Meaning | Counted as |
|---|---|---|
| 0 | VM and native agree | `native_ok` |
| 3 | native backend declined to emit | `declined` (safe, not a finding) |
| 4 | generated C did not compile | finding (`compile`) |
| 5 | VM and native **disagree**, or either faulted/timed out | finding (`diverge`) |
| 6 | the emitter itself crashed | finding (`crash`) |
| 7 | (`--flow`, not parity.sh) the checker ACCEPTED a program built to be refused | finding (`wrong_accept`) |
| 8 | (`--flow`) the checker refused it with a different diagnostic than the program's `# fuzz-expect:` line | finding (`wrong_diag`) |

### Telling a checker rejection apart from a whole-program native decline

Both exit `--emit-c` with status 1. `tools/fuzz.sh` does one dry-run
`--emit-c` ahead of `parity.sh` and greps the first `error:` line: a
whole-program decline's message is the fixed sentinel
`"the C backend cannot natively compile this program"`
(`src/velo/lang/codegen_program.c`); anything else is a real type error, i.e.
this generator produced ill-typed source. `fuzz.sh` greps the live source
for that exact sentinel at startup and refuses to run if it has changed, so
a reworded message fails loudly instead of silently swapping the two
counters' meaning.

## The ctest gate: `fuzz_smoke`

Registered in `tests/system/system_gates.cmake`, body in `tools/fuzz_smoke.sh`.
Runs the fixed seed range 35–45 (35–49 since v2 slice 3; chosen in v1
because it held a known finding, since fixed; ~7s idle before v2 slice 2,
~10s on a busy box after, ~18s since slice 3; ~14s idle before slice 4,
~20s after) with `--coverage` and, since slice 3, `--conc mix` (a third of
the seeds without the concurrency family, a third at one core, a third at
two), and since slice 4 `--gens all --ext all --fnval all` (see "v2 slice 4"). Fails if:

1. any generated program is rejected by the checker (generator rot), or
2. any finding's `parity.sh` log does not contain a signature line from
   `tests/fuzz_known_findings.txt` — printed **in full** (program + log)
   into the ctest output before the scratch directory is cleaned up, so the
   failure is self-contained even though the directory itself does not
   survive, or
3. (gitea #372) the AST-kind coverage of the range falls below
   `tests/fuzz_coverage_floor.txt` in any category, or the coverage walk
   is incomplete (`walker_ok=0`) -- see "AST-kind coverage" above.

A *listed* finding still prints (so it stays visible) but does not fail the
run — the same "report becomes a gate over a fixed small input, without
turning its own numbers into a threshold" shape as `decline_census`/
`bench_lang_eval_runs`.

### Teeth

Three plants, each in a `tools/scratch_copy.sh` copy (never the tree under
review), each cleaned up immediately after:

1. **A real divergence**, to prove the driver reports class 5: in
   `src/velo/lang/codegen.c`'s `VELO_AST_BINARY` arm, the ordinary
   assignment

   ```c
   la = in_op ? bvals[1] : bvals[0];
   lb = in_op ? bvals[0] : bvals[1];
   ```

   was changed to unconditionally `la = bvals[1]; lb = bvals[0];`
   (swapping which gathered operand lands on which side of the emitted C
   operator). A rebuild + `tools/fuzz.sh -n 20 -s 1` against that planted
   binary reported **20/20 class-5 divergences** (the generator's `SUB` arm
   is the non-commutative operator this swap corrupts; `ADD`/`MUL`/the
   bitwise ops are commutative and would not have shown it — a reminder
   that a generator needs at least one non-commutative operator to catch an
   operand-order bug at all).

2. **A broken generator**, to prove `fuzz_smoke` fails rather than passing
   vacuously: appending a syntax error to the copy's `tools/fuzz/gen.velo`
   and running `tools/fuzz_smoke.sh` (no rebuild needed — the generator
   runs on the VM, so only its own source changed) reported
   `generated=0 gen_failed=11` and **exited 1**, printing all 11 seeds'
   parse errors. This plant is also how the Should-fix review finding
   below was itself found: an earlier revision of this gate checked only
   `checker_rejected` and so passed GREEN at `generated=0` when the
   generator could not run at all — fixed by also requiring `gen_failed`
   to be zero and `generated` to equal the seed count.

3. **An unlisted finding**, to prove the known-findings path distinguishes
   "new" from "already known": temporarily emptying a copy's
   `tests/fuzz_known_findings.txt` and re-running `fuzz_smoke` reported the
   seed-40 finding as `NEW, UNLISTED FINDING` (full program + log printed)
   and exited 1; restoring the file's one signature line made it read
   `known finding` again and the run passed.

## Generator bugs found and fixed while building this (not backend findings)

- **Non-terminating `while` loops.** An early revision added a `while`
  loop's own dedicated counter variable to the shared `scope` list, so
  `rand_block_stmt` — which reassigns a uniformly random *existing* scope
  variable — could (and, over a 40-seed sample, did 7 times) randomly
  reassign the counter itself back below the loop's trip bound from
  *inside* the loop body, producing a program that never terminates. Fixed
  by keeping loop counters out of `scope` entirely (`rand_top_stmt`'s own
  doc comment has the full argument) — naming is now driven by the
  statement's own slot index instead of `len(scope)`, so it stays unique
  without needing to be visible to the reassignment logic at all.
- **A relative `--velo` path.** `tools/parity.sh` `cd`s into its own
  scratch build directory before running the VM-comparison side; a
  relative velo path (e.g. the natural `build/src/velo` typed at a repo
  root) then resolves against the wrong directory there, and the VM side
  fails with a bare "command not found" (rc 127) that reads exactly like a
  VM/native divergence until inspected closely — it is what produced an
  apparent 10-out-of-11-seed "divergence storm" while first wiring up
  `fuzz_smoke.sh`, traced to this and not a real bug. `tools/fuzz.sh`,
  `tools/fuzz_min.sh` and `tools/fuzz_smoke.sh` all now absolutize their
  velo-binary path before using it.

## Findings from this slice's fuzz runs

One class, filed in `tests/fuzz_known_findings.txt` (gitea issue to be
filed by the project owner, per this slice's own instructions): a generated
bitwise condition like `(9 & x) != (4 | 9)` is provably tautological to
GCC's range analysis (`9 & x` is bounded to a 4-value set that structurally
excludes 13), so `-Werror=tautological-compare` turns an ordinary,
well-typed, VM-runnable `domain.velo` program into a native compile
failure. The same compile unit also reports a struct copy-helper as
unused (`-Wunused-function`) — removing the tautological `if` makes both
warnings disappear together, so this is one finding, not two. See that
file's own comment for the minimized reproducer. Over the 400-seed batch
(1000–1399) this was the **only** finding class: 0 checker rejections, 0
declines, 0 divergences, 0 emitter crashes, 2 instances of this one class.

## #34 (genetic programming) alignment

`rand_expr`/`rand_top_stmt`/`rand_block_stmt`/`rand_program` in
`tools/fuzz/gen.velo` are free functions over an explicit `Random` and an
explicit scope — not methods on some stateful generator object, and not
entangled with `main`/the CLI. A future mutation operator for #34 can:

- **mutate** an existing program by re-rolling one random subtree: take any
  `ast.Expr`/`ast.Stmt` value already built (or reflected from a real
  program via the macro system's `reflect` direction, once a `@macro`
  surface reads an arbitrary program rather than one call site) and replace
  it with the output of `rand_int_expr`/`rand_block_stmt` at that same
  position — the functions already take a `Random` + scope and return a
  plain value, so no plumbing is needed beyond calling them somewhere other
  than `rand_program`'s own fixed call sites;
- **crossover** two programs by swapping same-shaped subtrees between their
  `ast.Stmt`/`ast.Expr` values — again plain value surgery, since nothing
  here holds generator state outside the `Random` struct and the local
  `scope`/`helpers` lists passed explicitly;
- use **fitness** signals already produced by this tool and its siblings:
  a new decline (`tools/decline_census.sh`, gitea #326), a new gate arm
  reached (`--decline-report`, `tools/decline_census.py`), or a new
  divergence (this tool's own class-5 count) are all machine-readable
  without scraping prose.

The one adaptation #34 will want and v1 does not need: `rand_program`
currently threads a single `Random` end-to-end for reproducibility by seed;
a mutation/crossover operator instead wants to start from an *existing*
concrete `ast` value (not reconstruct one from a seed), so it would call
`rand_int_expr`/`rand_block_stmt` directly rather than `rand_program`.
Nothing in this file's structure prevents that — it is why those functions
are separable from `main` in the first place.
