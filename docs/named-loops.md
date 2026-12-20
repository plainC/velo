<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Named loops — design of record (gitea #63)

## Current state (2026-10-10): COMPLETE (#63 slices S1-S8, 2026-09-05); later widening #394

**Status:** complete. All rulings made (user 2026-09-04): DEC-63-1 ruled (b),
the `as` clause (`for x in xs as name:`), diverging from the census's (a)
recommendation; DEC-63-2/3/5/6 ruled as recommended. R15 in
docs/lang/naming.md records it. The census text (sections 3+) keeps its
superseded (a) recommendation verbatim - read the top ruling block first.

**Landed slices (git log):**
- design/rulings `3a209a4f`
- S1 `0fddfed6` grammar, AST, checker; both backends decline the target
- S2 `2d4ae922` VM lowers named break/continue
- S3 `de517919` async native backend lowers it
- S4+S5 `079ee6b9` sync native backend lowers it (gate lifted with emitter)
- S6 (parity+ASan), S7 (velofmt), S8 (docs) closed together, `30335cc1`
  (S6 was already satisfied by S3-S4 pins; S7 needed no code change)
- Later: `acba8989` (gitea #394) a labelled continue/break across defer +
  `with Domain()` now lowers natively; `3cf5b6de` generator depth-cap label
  (gitea #103, tangential).

**Permanent/known declines (section 8 AS LANDED notes):**
- DEC-63-5: a named crossing of a `coop` loop declined natively until
  gitea #563 S6 LIFTED it: the crossing lowers and the jump CHARGES each
  crossed coop loop's reduction (`velo__reductions -= N`; the yield comes at
  the next coop back-edge check, so a loop that only ever crosses still never
  yields — on both backends, the VM charges nothing on the jump). The lift
  was accepted by the user 2026-10-16; the budget CHECK at the jump is
  backlogged as gitea #607.
- A generator loop as break/continue target or intervening loop declined
  (`native_gen_body_ok_r`) until gitea #563 S6: named jumps, match-arm jumps
  and a labelled jump out of a yield-free loop now lower in a generator body.
- Whether #394 narrowed any of these declines: unverified.

**Open DEC items:** none; DEC-63-1..6 all ruled (there is no DEC-63-4).

**Next slice reads:** the opening ruling block; "2. Census: what a named break
may cross" (whitelist table); "4. DEC-63-2", "5. DEC-63-3", "6. DEC-63-5",
"7. DEC-63-6"; "8. Slice ladder" - the per-slice "AS LANDED" bullets hold
the sync/async/VM implementation findings. Skip sections 3 and 9 unless
reopening syntax.


**ALL RULINGS MADE (user, 2026-09-04).** DEC-63-1 is ruled **(b)** — the
`as` clause: `for x in xs as name:` / `while cond as name:` — DIVERGING
from the census's own (a) recommendation, on an argument the census
under-weighted and the maintainer's review surfaced: `with Domain() as d`
ALREADY introduces a compile-time-only scope name that control keywords
reference by bare identifier (`d.cancel()`, `spawn ... inside d` — the
census's §1.1 quotes the parser's own "d is not a value in this language"
comment), so a loop label via `as` is that precedent's exact sibling, not
the first value-less `as`. `break name` / `continue name` mirroring
`d.cancel()` completes the symmetry. The other advantages: zero parser
lookahead (the label sits at the header's end, after `coop`, before the
colon), and the Python-family shape velo mimics (`as` is Python's naming
particle; a Java-style `label:` prefix is foreign to it). The one honest
cost — a reader momentarily parsing `xs as name` as aliasing the
ITERABLE — is mitigated by the end-of-header position `with ... as`
already trains, and cannot compile into a bug (the checker rejects any
value use of the label).

The remaining DECs are ruled AS RECOMMENDED below: 63-2 (the crossing
whitelist = whatever threads an unnamed break today; Domain/select joins
generalize unchanged; the defer-escape rule generalizes to
target-inside-the-defer's-loop), 63-3 (continue-to-name = break-semantics
for every intervening level, continue only the target — the asymmetry is
load-bearing), 63-5 (coop tick-budget crossing DECLINES natively v1),
63-6 (duplicate label among enclosing loops = compile error; unresolvable
= error; labels are never values). R15 in docs/lang/naming.md records the
ruling. The census below is the argument of record, kept verbatim
(including its (a) recommendation, superseded by the ruling above).

---

# Gitea #63 — Named Loops (break/continue targeting an outer loop by name)

**Round type: CENSUS + DEC.** No code was written for this round; the naming
freeze (`docs/lang/naming.md`) requires a ruling on new grammar *before* it
ships, and named loops are entirely new syntax. Master at census time:
`af3ded91`, tree clean. The tracker's issue body could not be fetched from the sandbox (the
tracker was unreachable); this census proceeds from the task brief's restatement of #63 and
from the codebase itself. **Re-check the issue body once gitea is reachable
before ruling**, in case it states constraints not captured here.

Census performed by three parallel read-only sub-agents (parser/VM, C-backend
goto machinery, terminates/defer/Domain/select/generator) plus direct reads
of `docs/lang/naming.md`, `docs/lang/README.md`, and `parser.c`/`ast.h`. All
file:line citations below were independently verified, not assumed.

---

## 1. Census: the loop machinery today

### 1.1 AST — no operand, no slots

`include/velo/lang/ast.h:140-142`:

```
VELO_AST_BREAK,      /**< exit the innermost enclosing loop. (no slots) */
VELO_AST_CONTINUE,   /**< skip to the next iteration of the loop. (no slots) */
```

`src/velo/lang/parser.c:2944-2960` parses `break`/`continue` as a bare
keyword statement: `('break'|'continue') NEWLINE`, no operand accepted at
all — `expect(p, VELO_TOK_NEWLINE, ...)` runs immediately after the keyword.

**Existing precedent for a bare trailing-identifier operand on a
keyword-only statement**: `d.cancel()` (`parser.c:2964-2979`) parses exactly
`'cancel' IDENT NEWLINE`, storing the Domain name in `n->text` — `d` is
"not a value in this language ... the checker tracks it, no binding
exists" (comment at 2965-2969). This is the closest existing shape for
`break outer` / `continue outer`: a compile-time-only name riding in
`text`, not an expression.

### 1.2 The VM (`compiler.c`) — a real per-loop STACK that only ever reads its top

`compiler.c:158-181` (`compiler_t`):

```c
struct {
    int continue_target;
    int break_chain;
    int pop_on_break;
    int entry_n_defers;
    bool gen_on_break;
    int domain_depth;
} loops[VELO_LANG_MAX_SELECT_CASES];   /* 32 */
int n_loops;
```

This is genuinely **array-backed and per-level** (pushed at FOR-generator
entry `4110-4116`/pop `4123`, FOR-array entry `4202-4208`/pop `4223`, WHILE
entry `4271-4277`/pop `4290`) — each nesting level keeps its *own*
`entry_n_defers` and `domain_depth`. But the read side is hardcoded to the
top: `int li = co->n_loops - 1;` (`compiler.c:4339`), and break/continue
(`compiler.c:4323-4358`, full case read) always resolve `li` that way —
there is **no lookup by name today**, and no code path ever reads any
element but the last.

**The Domain-crossing dimension is ALREADY multi-level**, and is the
closest template for what named loops need: `co->n_domains -
co->loops[li].domain_depth` (`compiler.c:4342`) is a *count*, not a
single-level flag — it already closes however many Domains were opened
since the (single, innermost) loop's entry. What is missing is the
analogous generalization across **loop** levels, not Domain levels.

The checker (`typecheck.c`) has *less* structure than the VM: `loop_depth`
is a bare `int` (`typecheck.c:617`, "`>0` while inside a `for`/`while`
body"), incremented/decremented in pairs at `13875-13877, 13886-13888,
14154-14156, 14304-14306, 14324-14326` — not a stack, and it carries no
loop *identity*, only a count. The break/continue validity check
(`typecheck.c:14062-14088`) is a plain depth test:

```c
case VELO_AST_BREAK:
case VELO_AST_CONTINUE:
    if (tc->loop_depth == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "'%s' outside a loop", ...);
```

`defer_loop_depth` (`typecheck.c:550-555`) is the same scalar-snapshot
idiom, used to ban a break/continue that would escape a `defer:` body
(`14062-14088`, the `in_defer && loop_depth <= defer_loop_depth` guard).
**Named loops need the checker to grow a genuine name-tagged stack** where
today there is only a counter — there is nothing to hang a label lookup on
yet.

### 1.3 The C backend — TWO different existing idioms, one much closer than the other

**Sync (`codegen.c`, no parks/yields in the loop)**: `VELO_AST_BREAK`/
`CONTINUE` (`codegen.c:17996-18017`) lower to **literal C `break;`/
`continue;`** after `lower_eu_defer_bodies_down_to(cg, mod,
cg->eu_defer_loop_entry, false)`. There is **no loop-context struct at
all** — `eu_defer_loop_entry` is a single `int` scalar, saved/restored
around each loop (`18077-18080` WHILE, `18085-18088` FOR), not a stack.
Plain C has no labeled break/continue, so a named multi-level exit here
cannot reuse the native keyword at all — it needs `goto`+labels, which this
path does not use today.

**Async/coroutine (`codegen_async.c`) — ALREADY goto+label based.** This is
the #68-memory's "goto machinery exists," and it is real:
`loop_ctx_t` (`codegen_async.c:1974-2002`):

```c
typedef struct {
    const char *brk;  /* break target: the loop's done label */
    const char *cont; /* continue target: before the advance */
    int domain_depth; /* Domains open when this loop was entered */
} loop_ctx_t;
```

`brk`/`cont` are literal **C label name strings** (`_loop%d_done` /
`_loop%d_cont`, coop variant `_s%d_done`/`_s%d_cont`,
`codegen_async.c:4740-4744`), consumed as `goto velo__<task>_loop<N>_done;`
at the break/continue site (`codegen_async.c:3704-3760`, and the generator
walker at `7768-7794`). **But `loop_ctx_t` does not chain**: its own doc
comment (`1978-1979`) states "An inner loop OVERRIDES it for its own body
(innermost targeting)" — every nested loop's body walk gets a brand-new
`loop_ctx_t body_ctx = {brk, cont, cg->n_domain_marks}` that fully replaces
the pointer (`4744`, `7819`, `7971`, `8105`). An inner emit has no way to
reach an outer loop's `brk`/`cont` today.

**The Domain-escape machinery here is the strongest existing precedent for
"reach past your own scope, by a *count*, and still join correctly"**:
`emit_async_branch`'s break/continue case (`codegen_async.c:3704-3760`)
computes `escapes_domain = cg->n_domain_marks > lctx->domain_depth`
(`3729`) and, when true, calls `emit_domain_exit_joins(...,
lctx->domain_depth, ...)` **before** the `goto` — i.e. **a single-level
break/continue crossing a `with Domain()` boundary already joins the
children (waits, does not cancel) before jumping out**, exactly the
semantics a named multi-level break must preserve at every Domain boundary
it crosses. `loop_ctx_t`'s own doc comment (`1992-1996`) explicitly records
that this was hardened from a boolean into a *count* because "a `break`
crossing TWO scopes joined one and left the other to be cancelled" — a
real, previously-fixed bug of exactly the shape a named break generalizes.

**The gate (`codegen_gate.c`) is permissive on break/continue itself,
restrictive on what it may cross.** `VELO_AST_BREAK`/`CONTINUE` as a
statement kind unconditionally `return true` (`4813-4819`). The actual
fence is `block_has_unthreadable_loop_ctrl` (`3825-3884`): a break/continue
directly in a loop body, or nested only in `if`s, `with Domain()`, or
`select` arms, is **threadable** (each of those three now explicitly
carries the enclosing loop's `loop_ctx_t` into its body and threads the
`goto`, per the comments at `3816-3824`, `3842-3850`, `3858-3875`); a
break/continue buried in `match`/`try`-shaped arms is **not**, because
those walkers are context-free.

**`#68`'s goto idiom is the wrong shape to copy directly.** `bd66a1a8`
established a **many-sources / one-sink** jump: every fault site does
`goto velo__terminate;` (`emit_fault_bail_goto`, `codegen_async.c:461-484`;
sync's `lower_native_error_bail`, `codegen.c:16537-16574`), replacing an
earlier *per-edge* `_faultjoin` label scheme specifically because per-edge
labels are easy to miss one of (`codegen_async.c:450-459`). A named break
is architecturally the opposite: **one source, many possible sinks**,
selected by which label the programmer wrote. `loop_ctx_t`'s brk/cont
labels are the right existing idiom to generalize (already
one-per-loop-level, already goto-based); `#68`'s single terminate label is
not.

---

## 2. Census: what a named break may cross

| Construct | May break/continue cross it today (unnamed, single-level)? | What happens | Named-break implication |
|---|---|---|---|
| `if`/`elif`/`else` | Yes, trivially | Pass-through, no state | No change |
| `match` arm | **No** for generators (declined); **yes** for sync/plain async loops (an arm ending in `break` just emits the goto/break) | `block_has_unthreadable_loop_ctrl`'s default case walks into arms; `native_gen_body_ok_r` explicitly declines a break/continue "buried in a match arm" inside a **yield-bearing generator loop** (`codegen_gate.c:5363-5367, 5419-5423, 5436-5440`) because "the arm walk is context-free" (comment, `5360-5361`). Outside a generator, an ordinary loop's match arm threads fine. | A **named** break out of a match arm inherits whichever of these two answers already applies to its enclosing loop kind — no new asymmetry, but the generator asymmetry now applies to *both* single-level and multi-level named exits identically. See totality note below. |
| `try`/`except`/`finally` | N/A — **removed from the language** (`parser.c:2988-2999` is a parse error naming the replacement) | — | Not a concern |
| `defer`/`errdefer` | Yes, but checker BANS a break/continue that would escape the defer body's own loop scope (`typecheck.c:14062-14088`, `in_defer && loop_depth <= defer_loop_depth`) | Codegen unwinds armed defers LIFO down to `eu_defer_loop_entry` (native, `codegen.c:16603-16646`) / the async equivalent, a **single scalar per loop**, not a per-level stack | **This is the central engineering gap.** A named break/continue crossing N loop levels must unwind each level's *own* defer floor, but only the VM already stores that per level (`loops[li].entry_n_defers`, one per stack frame); both C backends currently keep only the innermost loop's floor. |
| `with <file>` | Yes, trivially | Desugars in the **parser** to a plain `BLOCK` + a synthetic `defer: close(name)` (`typecheck.c` comment at `19644-19646`, `codegen.c:11312`) — it is never its own AST kind by the time checker/codegen see it | Inherits the defer answer above; no separate mechanism |
| `with Domain()` | **Yes, already, and it JOINS** — this exists today, single-level | `emit_domain_exit_joins` runs before the `goto` (`codegen_async.c:3704-3760`); VM computes `n_domains - domain_depth` as a *count* (`compiler.c:4342`) — **already N-level-capable on both backends**, because Domains already nest (backlog #60) | The Domain dimension of a named break is **already solved**; a named break just needs to reuse the existing count-based join exactly as today's single-level break does, unchanged. `docs/lang/ref-08-deriveiter-a-derived-traversal.md:599-606, 737-758` documents the general rule: "An escape (`return`/`fail`/`!`/`break`/`continue`) joins every scope it leaves, innermost first, running each level's `defer`s before that level's join." A named break is just a longer escape along the same rule. |
| `select` arm | **Yes, already, single-level**, via the identical Domain-shaped gate/emitter path (`codegen_gate.c:2602-2622, 3858-3875`; `lower_native_select` threads the enclosing `loop_ctx_t` into `emit_async_branch` per arm) | Same as Domain | No new machinery beyond the loop-chaining fix below |
| `coop` loop (tick budget) | N/A (single-level break only ever exits its own loop, whose own back-edge would have charged the budget anyway) | Budget check (`if (--velo__reductions <= 0) {...}`) sits at the loop's **back-edge** (`codegen_async.c:4674-4900`, check at `4879-4891`), not the top; `continue`'s target is placed *before* the advance so it still passes through the check (comment `4726-4739`) | **New gap, unique to multi-level exits.** A named break to an OUTER loop from inside N nested `coop` loops skips every intervening loop's back-edge/budget-charge entirely — nothing charges `velo__reductions` for the levels jumped past. See DEC-63-5. |
| generator body | Yes for a bare break/continue reachable through the enclosing yield-bearing loop (`codegen_gate.c:5448-5457`, "reaching here at all means such a loop encloses it"); **no** if buried in a match arm (see row above) | — | Named break inherits the same decline; no new generator-specific work beyond the general loop-chaining fix |

### 2.1 Totality / reachability (`stmt_terminates`, `match_terminates`)

`typecheck.c:19621-19627` (comment directly above `stmt_terminates`):

> "A loop is NEVER a terminator: `for` may iterate zero times and `while`
> may exit on its condition. `while True:` with no `break` is the one
> shape that genuinely cannot fall through, and it is left out until the
> corpus asks for it."

`stmt_terminates` (`19629-19658`) has **no case for `VELO_AST_BREAK`,
`VELO_AST_CONTINUE`, `VELO_AST_FOR`, or `VELO_AST_WHILE`** — all four hit
`default: return false`. Consequently `match_terminates`
(`19595-19613`, via `block_terminates`, `19663-19674`) already treats an
arm ending in `break` as **non-terminating** — the conservative answer,
because the checker never models "this construct provably transfers
control out of the enclosing loop."

**Named loops change nothing here, and need nothing new for soundness.**
The analysis is already maximally conservative in the direction that
matters: it never claims a loop-exiting construct terminates, so it can
never wrongly permit unreachable code after a match/loop on the strength
of an inner break — named or not. (There is a separate, pre-existing,
unrelated missing-return-divergence gap noted in project memory; this
census did not find it entangled with break/continue at all, and named
loops do not touch it.) Tightening `stmt_terminates` to recognize a
provably-loop-exiting `break outer` as a terminator of the *arm* it sits
in would be a legitimate, purely-precision-improving follow-up, but is
**not required** for named loops to be sound — flagged as a nice-to-have
in the slice ladder, not a blocker.

### 2.2 The label's own scoping — a new question naming didn't have to answer for Domains

Domain names are the opposite shape: "the INNERMOST block binds `spawn …
inside d`... so an inner block shadows an outer one and **naming an
enclosing Domain from inside a nested block is a compile error —
addressing an outer scope by name is not supported yet**"
(`docs/lang/ref-08-deriveiter-a-derived-traversal.md:730-734`). Loop labels need the **opposite**
capability by design (the entire point of #63 is addressing an outer
scope by name), so this is genuinely new checker territory: a name-tagged
stack (§1.2) plus a **duplicate-label rule**. See DEC-63-2(b).

---

## 3. DEC-63-1 — Syntax for introducing a loop label

Three options, each censused against the actual parser (not assumed).

### (a) Colon-prefixed statement label — `outer: for x in xs:` / `outer: while cond:`

**Precedent**: Java (`outer: for (...) { break outer; }`), C's ordinary
statement labels, JavaScript. The single most common spelling across
imperative languages with labeled break.

**Collision, verified**: `parse_simple_stmt` (`parser.c:1730-1745`)
already treats *any* `IDENT COLON` at simple-statement position as the
start of an annotated `let`:

```c
if (check(p, VELO_TOK_IDENT) && peek2(p)->kind == VELO_TOK_COLON) {
    return parse_let(p, false);
}
```

(`parse_let`, `1604-1628`: `IDENT [':' type] ['=' expr]`.) So
`outer: for x in xs:` is, as written today, an attempt to declare `let
outer: <type>` whose type parse then fails on the keyword `for`.

**This collision is provably resolvable with zero true ambiguity**, not
just "resolvable with effort": `parse_type` never accepts `VELO_TOK_KW_FOR`
or `VELO_TOK_KW_WHILE` as the start of a type (no program's `let`
annotation can ever legitimately be spelled `for`/`while` — they are
reserved keywords, not type names), so a 3rd-token lookahead
(`IDENT COLON (KW_FOR|KW_WHILE)`) unambiguously identifies "this is a
label," never a `let`. **The lookahead primitive already exists**:
`peek_at(p, N)` is used today at exactly this kind of disambiguation site —
the match-pattern refinement capture at `parser.c:2190-2226` uses
`peek2`/`peek_at(p, 2)`/`peek_at(p, 3)` together to tell `Pos as p` apart
from everything else, with the comment "`as` is already reserved
(import/with/except), so the lookahead is exact and conflicts with
nothing" (`2190-2192`) — the same shape of argument applies here.

**Interaction with `coop` needs explicit handling.** `coop` is a soft
keyword recognized only by lexeme immediately before `for`/`while`
(`parser.c:2900-2915`, "only special immediately before `for`/`while`, so
it needs no lexer token"). A label must wrap the *whole* (possibly-coop)
loop statement — `outer: coop for x in xs:` — so the dispatch-level
lookahead needs one more token of depth when `coop` is present (`IDENT
COLON IDENT("coop") KW_FOR`), or the label check must run, see it isn't
immediately `for`/`while`, and re-check past an optional `coop` lexeme.
Not a blocker, but a concrete detail the implementing slice must get
right — worth naming explicitly so it isn't found the hard way mid-slice.

**AST representation.** `VELO_AST_FOR` already uses `text` for the loop
variable and `items` for extra destructuring targets (`ast.h:121`); a
label cannot reuse either slot on FOR without new bookkeeping. `WHILE`'s
`text`/`items` are free (`ast.h:124`), so WHILE alone could hold a label
directly, but a uniform FOR/WHILE representation is worth more than saving
one field on WHILE. **Recommend a synthetic wrapper node** (e.g.
`VELO_AST_LABELED_LOOP`: `text` = label name, `a` = the FOR/WHILE node) —
zero changes to FOR/WHILE's existing slot layout, the label is absent by
default (no wrapper node at all on an unlabeled loop), and every existing
FOR/WHILE-walking site (checker, both backends, `velofmt`) that doesn't
care about labels never has to change.

**Keyword-table cost**: none — no new token, `IDENT` is already lexed.

**Readability cost**: a human reading `outer:` alone (before seeing the
rest of the line) cannot yet tell it apart from the start of a `let`
annotation — mitigated by the fact that the *whole line* is visible in
practice and `for`/`while` immediately follow, but worth naming as the one
real cost of this option.

### (b) An `as` clause — `for x in xs as outer:` / `while cond as outer:`

**Precedent**: none directly (Python has no loop labels at all); the
spelling borrows velo's own `with ... as name` idiom.

**Collision, verified**: none. `as` never appears between the iterable
expression and the trailing colon in a `for` header today — the parser
goes straight from `n->b = parse_expr(p)` to `expect(p, VELO_TOK_COLON,
...)` (`parser.c:1966-1967`); same shape for `while`. Inserting
`accept(p, VELO_TOK_KW_AS)` + `expect(p, VELO_TOK_IDENT, ...)` right before
that `expect(COLON)` call needs **no new lookahead at all** — this is the
mechanically cheapest of the three options.

**But every existing `as` site binds a *runtime value* to a name**: a
match-refinement capture (`Pos as p`, `parser.c:2203-2226`), a `with
<file> as name` resource (`2494-2511`, desugars to a real `let` —
`2532`), a `with Domain() as name` scope (`2634`), an `import X as Y`
module alias (`4269`), a `from M import x as y` item alias (`4318`). A
loop label is **compile-time-only and never a value** — structurally like
`d.cancel()`'s Domain name (§1.1), which *deliberately does not* use `as`
for exactly that reason (comment: "`d` is not a value in this language").
Spelling a compile-time-only label with `as` would be the first use of
`as` in the language that does not bind a value, which is exactly the kind
of quiet semantic drift the naming freeze exists to catch before it ships.

**AST representation**: same FOR/WHILE-slot conflict as (a) — FOR's `text`
is taken, so the same wrapper-node recommendation applies (or a new field,
weighed the same way).

**Keyword-table cost**: none (`as` already lexed and mirrored in
`apps-velo/veloscan.velo:64`).

### (c) A decorator/meta form — `@label[outer]` before the loop

**Collision, verified**: decorators are, today, attached **only to a
top-level declaration** (task/struct/enum), via that declaration's
`metas` list, collected immediately before it and assigned in the
declaration-parsing dispatch (`parser.c:4564-4654`, e.g. `decl->metas =
metas` at `4621, 4627, 4644, 4653`). **There is no statement-level
decorator attachment point anywhere in the grammar today** — a `for`/
`while` statement has no `metas` field and nothing in the parser looks for
`@…[…]` immediately before an arbitrary statement. This is not a
collision so much as a **missing category**: adopting (c) means inventing
statement-level decorators from nothing, for loops specifically, the first
of their kind.

It is true that `@` already means "compile-time only, never reaches a
backend as code" (`docs/velo.md`'s meta-layer summary in this repo's
architecture notes), which is *directionally* honest for a loop label
(also compile-time-only) — but the meta layer's own architecture keys a
decorator's *position* to "parameterises the declaration below it," and
every `g_attrs` row is understood in terms of decorating a **declaration**.
Stretching that to "parameterises the statement below it" is a change to
the meta layer's own contract (`meta.c`'s position/form table), not an
additive row — the biggest and least-precedented of the three options.

**Recommendation for DEC-63-1: (a), the colon-prefixed statement label.**
Rationale, weighed against (b) and (c):

- It is the only option with essentially universal precedent across
  imperative languages with this exact feature (Java/C/JS), which matters
  because Python — velo's model — offers none; borrowing an *established*
  spelling for a genuinely new construct is safer than inventing one.
- The parser collision it has is **proven zero-ambiguity**, not merely
  "probably fine" — `for`/`while` can never be typed as a `let`
  annotation, so the disambiguating lookahead is exact, and the lookahead
  primitive (`peek_at`) and the general idiom (a soft/contextual dispatch
  check ahead of the ordinary statement grammar, as `coop` and the
  match-`as` refinement already do) both already exist in this file.
- It does not stretch any existing keyword's meaning. (b)'s mechanical
  cost is lower, but it teaches `as` a new, value-less sense that nothing
  else in the language has; (c) requires inventing a whole new grammar
  category.
- If the maintainer weighs raw implementation cost over precedent and
  semantic purity, (b) is the documented fallback — it is a legitimate,
  lower-risk-to-implement option, just a worse fit for what `as` already
  means everywhere else in velo.

**R15 (naming.md) — recorded here for the ruling, not yet written into
naming.md**: whichever of (a)/(b)/(c) is chosen becomes a new entry in
`docs/lang/naming.md`'s R-list (next number is **R15** — R14 is the last
entry today, `docs/lang/naming.md:498-529`), per the freeze's own rule
that "a new name gets its ruling BEFORE it ships" (`naming.md:199`). No
new *keyword* is required by any of the three options (a/b reuse existing
tokens; c reuses `@`), so R10 (Keywords) is unaffected either way — this
is purely a new **grammar position**, which is exactly the shape the
freeze asks to be ruled explicitly (cf. the tensor epic's R12/R13/R14,
each raised here rather than shipped silently for the same reason).

### 3.1 `break`/`continue` operand syntax

Independent of which loop-labeling option is chosen, the operand syntax on
`break`/`continue` itself has one clean, precedented answer:

```
break_stmt    := 'break' [IDENT] NEWLINE
continue_stmt := 'continue' [IDENT] NEWLINE
```

directly mirroring `d.cancel()`'s `'cancel' IDENT NEWLINE`
(`parser.c:2964-2979`) — a bare trailing identifier, compile-time-only,
stored in the node's (currently unused, "no slots") `text`/`text_len`.
No new keyword, no lookahead ambiguity: `NEWLINE` vs `IDENT` is a
one-token decision immediately after `break`/`continue`, and nothing else
can legally follow either keyword today.

### 3.2 Lexer-parity / velofmt implications

No option requires a new lexer token, so the `velofmt_lexer_parity` gate
(which pins `lexer.c`'s keyword table against `apps-velo/veloscan.velo`'s
mirror, `veloscan.velo:55-64`) is **unaffected** by DEC-63-1 itself.
However, `apps-velo/velofmt.velo` is a **grammar-shaped formatter**, not
just a lexer mirror (only `velodump.velo`, `velofmt.velo`, `veloscan.velo`
exist under `apps-velo/` today — no self-hosted parser yet to keep in
lockstep). Whatever syntax is chosen must be taught to `velofmt.velo`
before it ships, or velofmt will either mis-format or outright reject a
program using it — this is a concrete slice-ladder item (§5), not a gate
that fires automatically.

---

## 4. DEC-63-2 — What a named break/continue may cross (the whitelist)

Keyed on the **property** the census surfaced, not the construct's name
(per `feedback_decisiveness_and_edit_hygiene`'s "key on the PROPERTY not
the KIND" lesson from the refinement-types epic):

**(a) A named break/continue may cross any construct that already threads
an *unnamed* break/continue to its enclosing loop today.** This is not a
new rule — it is the existing `block_has_unthreadable_loop_ctrl` fence
(`codegen_gate.c:3825-3884`), unchanged: `if`, `with Domain()`, `select`
arms already thread (§2); `match`/generator-match arms already don't. A
named target changes *which label the goto targets*, never *whether* the
construct in between can carry a goto through it — so this fence needs no
new logic, only a chaining `loop_ctx_t` (or equivalent) so the *choice* of
target can walk past more than one loop level.

**(b) Every Domain/select scope a named break crosses JOINS, innermost
first, exactly as today's single-level escape does.** This is not new
semantics to invent — `docs/lang/ref-08-deriveiter-a-derived-traversal.md:738-739` already states the
general rule ("An escape ... joins every scope it leaves, innermost
first, running each level's `defer`s before that level's join") for
`return`/`fail`/`!`/`break`/`continue` uniformly; a **named**, multi-loop
break is simply a longer instance of the same rule, and the VM's
`n_domains - domain_depth` / async's `n_domain_marks > lctx->domain_depth`
counters (§1.3) are already expressed as counts, not booleans, precisely
because a previous bug ("a break crossing TWO scopes joined one and left
the other to be cancelled") forced that generalization already. **No
DEC needed here beyond confirming the existing rule extends unchanged** —
recorded as DEC-63-2(b): *ship it unchanged; do not special-case a named
multi-level break's Domain interaction.*

**(c) A named break/continue is banned from escaping a `defer` body
exactly as today's unnamed one is, generalized to "the target lies outside
the defer's own loop."** Today's rule (`typecheck.c:14062-14088`) is `if
(in_defer && loop_depth <= defer_loop_depth)`. The natural generalization
for a named target: **legal only if the resolved target loop's nesting
depth is strictly greater than `defer_loop_depth`** (i.e. the named loop
is still inside the defer body that's running) — otherwise it is exactly
the same "a defer runs AT an exit, so it cannot introduce one" error,
reworded to name which loop it tried to reach.

**(d) A named break/continue that would cross a `coop` loop's iteration
boundary needs an explicit ruling — this is the one genuinely new
question the census surfaced (not a generalization of an existing rule).**
See DEC-63-5.

**(e) Whitelist recommendation for v1**: admit (a)/(b)/(c) above on both
backends as the initial scope; where the gate already declines a
crossing construct today (match arm inside a generator's yield-bearing
loop), keep declining it identically for a named target — this is a
**decline**, not a rejection (per the codebase's own decline-vs-reject
distinction), so such a program still runs correctly on the VM. Do not
attempt to widen the match/generator fence as part of #63 — that is
orthogonal, pre-existing scope (the generator match-arm gap the census
found in §2 predates #63 and is not this issue's to close).

---

## 5. DEC-63-3 — `continue`-to-name semantics

**Not the same machinery as `break`-to-name, but a small, precise
delta from it — worth stating explicitly because it is easy to get
wrong.** A named `continue` to an *outer* loop must, for every loop
level strictly between "here" and the named target: fully exit that
level exactly as a `break` would (run its defer-floor unwind, its
Domain-exit-joins, and — VM only — its `pop_on_break`/`gen_on_break`
operand-stack cleanup), because none of those intervening loops are
being iterated again. Only the **final**, named target loop is
"continued" rather than "broken": it must **not** run its own
`pop_on_break`/`gen_on_break` (continuing reuses that loop's own
iteration-state, which is exactly why today's VM `CONTINUE` case
(`compiler.c:4346-4349`) returns immediately after the `JUMP` to
`continue_target`, before reaching the `pop_on_break`/`gen_on_break`
code that only the `break` path executes) — and it jumps to that
target's `continue_target`/`_cont` label, not its `break_chain`/
`_done` label.

So: **a named `continue outer` = break out of every loop strictly
between here and `outer`, then continue `outer` itself.** This is
exactly Java's and Rust's own semantics for `continue 'outer` and is not
a velo-specific invention — recorded here because the census found the
asymmetry is *load-bearing* in the existing VM code (the early-return
before `pop_on_break`) and a naive "just retarget the jump" implementation
would silently apply continue's exemption to every intervening level
instead of only the last one, corrupting the intervening loops' iteration
state.

---

## 6. DEC-63-5 — coop loop tick-budget crossing (new question, not a generalization)

The census (§2, coop row) found a genuinely new gap: a named break/continue
that jumps past N nested `coop` loops' back-edges never executes any of
their `if (--velo__reductions <= 0) { ... }` checks (`codegen_async.c:
4879-4891`), because that check is injected only at each loop's own
back-edge, and a labeled jump to an outer loop's `_done`/`_cont` label
skips every intervening back-edge entirely. Left unhandled, a labeled
break/continue becomes a way to leave a `coop` loop nest without ever
being charged for however many ticks its own single-level break/continue
would have charged — a fairness/scheduling-latency hole, not a
correctness one (nothing produces a wrong answer), but real.

**Recommendation: DECLINE natively for v1.** Gate any named break/continue
whose target loop lies *outside* an intervening `coop` loop with a
`CG_DECLINE("a named break/continue crossing a coop loop boundary is not
yet supported natively")`, exactly the codebase's existing decline
idiom — such a program still runs correctly on the VM (the VM's own
budget mechanism, `OP_COOP_TICK`, is a normal bytecode instruction that a
generalized multi-level JUMP sequence can still emit once per crossed coop
loop, so the VM side may not even need the decline — worth checking
during implementation whether the VM can charge each crossed level's tick
trivially, in which case only the *native* backend needs the decline).
This keeps #63's scope from growing into a coop-scheduling redesign, and
matches how the codebase already handles a genuinely new, narrow risk it
isn't ready to solve everywhere at once (cf. nested Domain's native
decline, `docs/lang/ref-08-deriveiter-a-derived-traversal.md:746`).

---

## 7. DEC-63-6 — label scoping and duplicates (new question, §2.2)

Loop labels need a capability Domain names deliberately don't have
(addressing an *outer* scope by name — see §2.2's contrast with
`docs/lang/ref-08-deriveiter-a-derived-traversal.md:730-734`), so this needs its own small ruling:

- **A label is visible to every break/continue lexically inside it,
  including inside nested loops, nested `if`/`match`/`with`/`select`/
  `defer` (subject to §4(c)'s defer-escape rule), and — per §5's decline
  — not yet across a `coop` boundary natively.**
- **Recommend: a duplicate label name among a loop's own enclosing chain
  is a compile-time error** ("label 'outer' is already used by an
  enclosing loop"), not silently-innermost-wins shadowing. Unlike a
  variable name, a label with two live meanings in the same lexical
  reach makes `break outer` genuinely ambiguous to a human reader in a
  way shadowing does not for ordinary bindings — and the checker already
  has everything it needs to detect this cheaply once §1.2's name-tagged
  stack exists (walk it once when a new label is pushed).
- **A label that names something other than an enclosing loop
  (misspelled, or names a sibling/unrelated loop) is a compile-time
  error** ("'outer' is not an enclosing loop"), resolved the same way
  `d.cancel()` resolves and validates its Domain name today.
- Labels are **not** values and mint no binding — same footing as a
  Domain's compile-time name.

---

## 8. Slice ladder (once DEC-63-1 is ruled)

Ordered so each slice is independently pinnable and the fence stays up
until the emitter arm it admits ships in the same commit (per this repo's
"Adding a Language Construct" checklist and the gate-widening discipline).

1. **Grammar + AST, checker-only (no lowering changes).** Parse the ruled
   label syntax (wrapper node or field, per DEC-63-1) and the `break
   outer`/`continue outer` operand (§3.1). Checker: replace `loop_depth`
   with a name-tagged stack (§1.2); validate label uniqueness (DEC-63-6)
   and existence; generalize the defer-escape check (§4(c)); leave
   `stmt_terminates`/`match_terminates` untouched (§2.1 — no change
   needed for soundness). **Both backends DECLINE any named-target
   break/continue at the gate for now** (`CG_DECLINE`), so an unlabeled
   program is provably unaffected and a labeled one runs on the VM only
   at this point if the VM isn't done yet — or, if ordered VM-first,
   lowers on the VM and declines natively. Pin: parser/checker unit
   cases for accept/reject shapes (duplicate label, unknown label, label
   escaping a defer, label crossing nothing unusual = ordinary
   single-loop case, which must still behave identically to today's
   unlabeled break — the parity case for that is the safety net that a
   trivial single-level named break didn't silently change behavior).

   **AS LANDED (2026-09-04).** Grammar, AST, checker, and both backends'
   loud slice-1 declines shipped as designed, with one deliberate
   deviation from this section's own representation recommendation:

   - **Representation: a NEW FIELD (`label`/`label_len` on the AST node
     struct), not the `VELO_AST_LABELED_LOOP` wrapper node this section
     recommended.** The wrapper was re-weighed against the codebase as it
     stands today rather than as estimated at design time, and the count
     tipped the other way: `VELO_AST_FOR` and `VELO_AST_WHILE` together
     appear in **94** kind-switch call sites across the checker and both
     backends (47 each, `grep -c` at the field's introduction) — the
     checker's per-statement dispatch, the VM compiler, both C emitters,
     the codegen gate, `block_has_unthreadable_loop_ctrl`, the Domain-body
     allow-lists, and more. A wrapper kind needs an explicit arm — recurse
     into the wrapped loop, or decline — at every one of those, and
     several end in a `default:` that does something PLAUSIBLE but WRONG
     for an unrecognized kind rather than refusing to compile (e.g.
     `block_has_unthreadable_loop_ctrl` would silently fall an unwrapped
     `VELO_AST_LABELED_LOOP` into its match/try arm — "not threadable,
     box the whole loop" — a behavior change for a node its own doc
     comment never anticipated, with no compiler error to catch the
     omission). A same-purpose field costs none of that: every reader that
     doesn't care about labels doesn't change, exactly as none of them
     change today for a node's unused `task_flags` or `is_generator`. The
     new fields are borrowed slices exactly like `text`/`text_len`, so
     `velo_ast_clone`'s whole-struct copy and `velo_ast_free`'s
     kind-agnostic teardown need no changes either — verified, not
     assumed: the build is clean and the full unit ladder (parser,
     typecheck, VM, codegen: 74+172+240+866 tests) is green with zero
     touched switch statements outside the ones that now READ the label.
   - **VM refusal mechanism: a loud `co_fail` (`VELO_ERROR_LANG_RUNTIME`),
     not a silent fallback.** `compiler.c`'s `VELO_AST_BREAK`/`CONTINUE`
     case checks `node->text != NULL` before anything else and fails with
     a message naming slice 2 by number. This is not the "should never
     happen, the checker already rejected it" backstop the two arms
     immediately below it are (a named target is exactly what the checker
     now ACCEPTS) — it is an ordinary, expected-to-fire refusal for a real
     program shape the VM cannot yet lower. The alternative the design
     round flagged as forbidden — ignoring `node->text` and letting the
     existing `n_loops - 1` lookup silently target the innermost loop —
     was not attempted; per CLAUDE.md's backend-divergence lesson, a
     silently-wrong compile is worse than a loud one, and here it would
     have been worse still: a program the checker text says targets
     `outer` would silently break the WRONG loop with no diagnostic at
     all. The design round's aside ("the VM may not even need the
     decline, worth checking at implementation time") was checked and
     found not to hold for slice 1: `co->loops[]` genuinely has no name
     to search yet, so there is nothing to check the target against
     without slice 2's `loops[]` generalization.
   - **Gate: `CG_DECLINE` in `native_stmt_ok`'s existing `VELO_AST_BREAK`/
     `CONTINUE` case**, checked before the unconditional `return true` — a
     single check point rather than one per call site, since every native
     statement-gating path (sync, async, Domain bodies, generator bodies)
     already funnels through this one function.
   - **`velofmt.velo` already handles the new syntax correctly**, ahead of
     its slice 7 — censused directly rather than assumed: `for x in xs as
     name:`, `while cond as name:`, a coop variant, a multi-target form,
     and `break`/`continue name` all round-trip byte-identical through
     `velo --quiet-result apps-velo/velofmt.velo`. Neither of the two
     outcomes this ladder entry anticipated (loud rejection, or silent
     mangling) occurred; the formatter's token-driven reprinting is
     apparently generic enough not to need per-construct teaching for a
     clause that only adds an `as IDENT` at a header's end and an
     optional trailing IDENT on two keyword statements. Left unclaimed as
     "done" for slice 7 — this is one census on one input shape, not the
     fixture sweep that slice's own pin should still run — but the
     immediate risk (a `.velo` file that a checker-accepting, VM-declining
     program corrupts when reformatted) is not present today.
   - Diagnostic lengths were measured against the built binary for every
     new message (`label 'x' is already used by an enclosing loop`,
     `'x' is not an enclosing loop`, the reworded defer-escape message,
     and the two VM/gate decline messages) — all comfortably inside
     `VELO_LANG_EVAL_ERROR_MAX` (160 bytes) even for realistic label
     lengths, so none is truncated in practice.
   - Teeth: `tools/teeth_run.sh -t test_lang_typecheck -a 'gitea #63'
     src/velo/lang/typecheck.c` reverts the checker alone and reruns the
     unit binary — `test_tc_named_loops` fails (the duplicate-label,
     unknown-label, and defer-escape-message assertions all lose their
     signal once the old bare `loop_depth` counter can't see a label at
     all), proving the pins are load-bearing rather than vacuously true.

2. **VM (`compiler.c`).** Generalize `loops[]` lookup from hardcoded
   `n_loops - 1` to a name search (walk backward for a matching stored
   label). For a resolved target at index `li < n_loops - 1`: for every
   level `n_loops-1 .. li+1`, run that level's own `pop_on_break`/
   `gen_on_break` and defer/domain unwind (already per-level data,
   §1.2 — nothing new to store); for the target level `li` itself, apply
   `break`'s full logic or `continue`'s exemption per DEC-63-3. Store
   each frame's label text in the existing `loops[]` array (one new
   field). Lift the native decline is NOT yet safe to do here — do this
   slice with native still declining, so codegen-parity can compare
   against a correct VM answer once native catches up.

   **AS LANDED (2026-09-04).** Landed close to this section's own design,
   with two findings worth recording because they changed the shape of the
   fix:

   - **Defers and Domain-joins needed NO per-level loop, only a per-level
     TARGET.** This section's own text ("for every level ... run that
     level's own ... defer/domain unwind") reads as though the defer and
     Domain machinery need N separate per-level calls. Censused against
     `emit_exit_defers` before implementing (per the gate-widening
     discipline's "read the diagnostic, don't guess" spirit, applied here to
     reading the EXISTING mechanism instead): `co->defers[]`/`co->domains[]`
     are flat, monotonic, compile-time arrays the loop nesting never
     partitions — a break/continue's existing single call to
     `emit_exit_defers(down_to, join_scopes)`, computed against the
     RESOLVED TARGET's own `entry_n_defers`/`domain_depth` (not the
     innermost loop's), already unwinds every defer and joins every Domain
     between "here" and the target correctly, regardless of how many loop
     LEVELS lie in between — with zero change to that function. Computing
     each intervening level's own join count independently (naively
     reading `n_domains - loops[lvl].domain_depth` per level and summing)
     would have DOUBLE-JOINED a Domain opened outside every intervening
     loop but inside an enclosing one; only the target's own depth is ever
     read, exactly as the pre-#63 single-level code already did. **What
     IS genuinely per-level** is each intervening loop's own OPERAND-STACK
     residue — `pop_on_break`/`gen_on_break`, invisible to
     `co->defers[]`/`co->domains[]` — which a new loop over
     `n_loops - 1 .. li + 1` (innermost first, matching the runtime
     stack's own top-to-bottom order) does need, and does run, before the
     target level's own break-full-path or continue-exemption (DEC-63-3).
   - **DEC-63-5's VM coop-tick aside does NOT hold up, and the VM emits no
     extra `OP_COOP_TICK`.** The design round flagged "worth checking
     during implementation whether the VM can charge each crossed level's
     tick trivially." Checked, and found not to apply: an ordinary,
     UNNAMED single-level break/continue in this VM ALREADY skips its own
     loop's tick charge unconditionally on every exit — `OP_COOP_TICK`
     sits only on the loop's fall-through tail
     (`compile_block(body); if (flag) COOP_TICK; JUMP top;`), and both
     BREAK's jump to `break_chain` and CONTINUE's jump to
     `continue_target` bypass that tail identically, reaching it only on
     an uneventful iteration that does neither. So the ticks a
     multi-level named jump leaves uncharged on its intervening levels are
     exactly what an equivalent hand-written CHAIN of nested single-level
     breaks would also leave uncharged (each exiting its own loop the same
     way) — bounded by nesting depth, not a new gap a named jump
     introduces, and charging them anyway would have been NEW, asymmetric
     behavior relative to the existing rule rather than a generalization
     of it. `co->loops[]` still gained an `is_coop` field (one bool per
     frame, free to set at all three loop-push sites) recording which
     frames are `coop` — currently unread, kept as the census artifact for
     whichever future slice re-examines DEC-63-5's *native* side (which is
     unaffected: the native decline is untouched by this slice, coop or
     not).
   - Pins: 11 new `@case` (2845/2845 registered), replacing (not
     supplementing) slice 1's `test_vm_named_loop_decline` — its co_fail
     message is gone for every shape below, so its pin is retired rather
     than left pinning a message that no longer fires. One same-level
     sanity pin (an equality against the unnamed twin, not a hand-copied
     number) plus ten genuinely multi-level VM-absolute pins: break from
     depth 2 and depth 3 (exact print streams — parity cannot exist yet,
     since native still declines), continue-to-outer's asymmetry at depth 2
     (only one of three outer iterations triggers it, so the other two are
     the control) and again at depth 3 crossing TWO intervening levels,
     a continue whose TARGET is itself a for-generator loop (DEC-63-3's
     exemption must hold there too — no GEN_FREE on the continued frame),
     break/continue each crossing a `with Domain()` (print order AND
     wall-clock time — a cancel-instead-of-join returns in milliseconds, a
     real join costs the full sleep), break/continue each crossing a
     `defer` (exact LIFO print order across both levels), and a
     `coop`-crossing break (correctness only, per the finding above — a
     scheduling-fairness pin was judged infeasible/inapplicable, not
     merely skipped). Every expected string was taken from an ACTUAL run
     of the built VM against a scratch copy of each program, not
     hand-derived, per this project's own "verify examples before citing"
     rule.

     **Review correction (2026-09-04): the depth-3 BREAK pin's own
     discriminating claim was FALSE, disproven by plant.** The first draft
     of `named_loop_break_depth3`/`test_vm_named_loop_break_depth3` claimed
     popping every intervening level's residue was what the case pinned; a
     review plant (mutate the intervening-level walk to pop only the
     innermost level) passed that case byte-for-byte, because a BREAK exits
     the whole task via `return` immediately afterwards and frame teardown
     discards whatever the operand stack still holds — the leaked residue
     is never observed. The TRUE discriminator needs a CONTINUE crossing
     two-or-more intervening levels, so the loop nest is re-entered many
     times instead of exited once and the un-popped residue accumulates
     rather than vanishing: `named_loop_continue_depth3` (five outer
     iterations; independently re-verified in a caged scratch copy — the
     same plant against this case HANGS, killed by the cage's wall clock,
     while the correct code returns 5 instantly). Both the `.velo` comment
     and the unit-test comment for `_break_depth3` were corrected to state
     only what it actually pins (the exit-through-two-levels print stream)
     and to point at `_continue_depth3` for the residue-accumulation claim.
     `named_loop_continue_gen_target` was added alongside it (a second
     review Should-fix): no case had exercised a for-GENERATOR loop as a
     continue TARGET, only as an intervening level being broken out of;
     g(4)'s sum (6) can only be right if the generator handle survives
     every named continue back to it.
   - Teeth: `tools/teeth_run.sh -t test_lang_vm -a 'is_coop' -r
     './build/tests/unit/test_lang_vm' src/velo/lang/compiler.c` — `is_coop`
     exists nowhere at HEAD, so its absence after the revert proves the
     revert landed; reverting compiler.c alone restores slice 1's co_fail,
     and exactly the 11 new named-loop tests fail with its `1304`
     (`VELO_ERROR_LANG_RUNTIME`) code, none of the other 239 in the binary
     (250 total, up from 248 after the review's two additions).
   - Full ladder green: 144/144 ctest, 168/168 native, zero tidy findings.
   - The native decline (gate, `codegen_gate.c`) is untouched by this slice
     and its slice-1 pins still pass unchanged — codegen-parity cannot
     exist for any named target until slices 3-5 lift it.

3. **Async native (`codegen_async.c`).** Turn `loop_ctx_t` from a single,
   non-chaining struct into a stack/chain (§1.3) carrying each level's
   label, `brk`/`cont` labels, `domain_depth`, and (new) its own
   defer-floor equivalent to the VM's per-frame `entry_n_defers` (today
   only a single scalar `eu_defer_loop_entry` — needs to become
   per-level, mirroring what the VM already has). Named break/continue
   walks the chain to the matching label and, for each intervening level,
   emits that level's own `emit_domain_exit_joins` + defer unwind before
   the final `goto`. Apply DEC-63-5's coop decline at the gate for any
   crossing that passes through an intervening `coop` loop. `--why-not-
   native` message for that decline, per the decline-trace discipline.

   **AS LANDED (2026-09-04).** Landed close to this section's own design for
   the emitter, but the CENSUS's own "for each intervening level, emit
   that level's own join + defer unwind" reading turned out to be wrong in
   the same way slice 2's did, and the GATE side needed real design work
   this section did not anticipate:

   - **`loop_ctx_t` chains with a `parent` pointer** (mirroring the VM's
     array, one linked frame per nested loop instead of an array slot), and
     gained `label`/`label_len`, `defer_floor`, and `is_coop` — `brk`/`cont`/
     `domain_depth` unchanged. `loop_ctx_resolve(lctx, ctrl)` walks the chain
     by label exactly as `compiler.c`'s own backward search over
     `co->loops[]` does; unnamed resolves to `lctx` itself, byte-identical
     to every pre-#63 emission.
   - **ONE call against the RESOLVED TARGET's own floor/depth, not a
     per-intervening-level loop.** Re-censused against `emit_domain_exit_
     joins` and `lower_eu_defer_bodies_down_to` before implementing (the
     gate-widening discipline's "read the mechanism, don't guess," same
     spirit as slice 2's own finding): `cg->domain_marks[]`/the armed-defer
     set are flat, monotonic arrays the loop nesting never partitions, so
     the existing single-level call — read against the target's own
     `domain_depth`/`defer_floor` instead of the innermost loop's — already
     unwinds everything between "here" and the target correctly, regardless
     of how many loop LEVELS lie in between. **Async has no per-level
     OPERAND-STACK residue to walk in addition, unlike the VM's
     `pop_on_break`/`gen_on_break`**: a loop's iteration state here is a
     persisted C local, never pushed anywhere, so there is nothing else to
     clean up level by level — the async backend's whole multi-level
     emission is exactly as small as the single-level code it replaces, one
     resolved-target lookup and nothing more.
   - **TWO independent under-counts surfaced by PLANTING (real compile
     failures, not reasoning) — the mandated "lift the fence in a throwaway
     copy first" step earned its keep twice over on this slice.** Both are
     the exact same shape: a helper that decides "does this concern THIS
     loop/Domain" by stopping at the first nested `for`/`while` it meets,
     correct before #63 (a break/continue inside a nested loop could only
     ever target THAT loop) and silently wrong once a NAMED one can cross
     it:
     - `block_has_own_continue`'s two answers (does the loop's own `_cont`
       label need emitting at all, and — the direction nothing had
       previously needed — does a continue textually IN this loop's body
       but NAMING something further out wrongly claim it) produced an
       `-Werror=unused-label` / `-Werror=undeclared-label` pair in the SAME
       build: the outer loop's `_cont` was never emitted (its own
       continue-detector never looked past the inner loop) while the
       inner's was emitted and never used (the crossing continue now
       resolves past it). Fixed with two new predicates,
       `subtree_targets_this_continue` (the loop's own need_cont, replacing
       `block_has_own_continue` at this one call site — un-nested unnamed
       OR self-named counts, un-nested named-to-something-else does not,
       nested named-to-self counts arbitrarily deep) and
       `subtree_has_named_continue_to` (the nested-search half it delegates
       to). DEC-63-6's duplicate-label ban is what makes the name-matching
       side safe: no loop between a crossing continue and its target can
       share the target's label, so a textual match can never be a false
       positive from a closer loop of the same name.
     - `node_count_domain_loop_escapes` (the PARK-COUNT estimator
       `native_domain_park_count` feeds `VELO_CG_MAX_TASK_STATES`) has the
       identical "stop at nested for/while" rule, and under-counted a named
       continue nested inside a further loop within a `with Domain()` — an
       UNDER-count, the one direction `emit_native_async_run`'s
       `assert(!state_drift)` exists to catch, and it fired: a Debug abort
       on the first program that put a named continue inside a nested loop
       within a re-entered per-iteration Domain. Fixed the same way — a
       named-aware pair, `node_count_nested_domain_escapes` (searches only
       for a label NOT declared by any loop inside the domain body) and
       `subtree_declares_label` (the "is this label one of mine" test) —
       keeping the pre-#63 un-nested case (always escapes, named or not,
       since nothing inside the domain body could be its target) unchanged.
       Both fixes are release-safe on their own terms: `need_cont`'s
       under-count would have compiled cleanly and MISCOMPILED (a
       used-but-undefined label is a compile error, so this specific
       shape was caught by the C compiler, not silently); the park-count
       under-count is caught by the codebase's own one-sided `state_drift`
       assert, exactly as designed.
   - **The GATE could not simply mirror slice 1's blanket
     `n->text != NULL` decline in `native_stmt_ok`'s BREAK/CONTINUE arm**,
     because that ONE choke point is reached identically from the SYNC
     path's baseline walk (`native_block_ok`, run on EVERY task regardless
     of async-ness, via its own WHILE/FOR/IF recursion) and from the ASYNC
     path's specialised walkers (`async_branch_ok`/`domain_branch_ok`'s
     "anything else" fallback) — censused directly by tracing which
     function actually reached the decline for a hand-built async program,
     rather than assumed. A flag armed only around the specialised async
     walkers left the SAME baseline walk still declining the exact shape
     this slice exists to admit. The fix threads ONE new piece of context —
     `cg_async_gate_active()` (`codegen.c`, a global with save/restore
     push/pop, the identical shape to the existing `g_cg_decline_decl` /
     `cg_decline_scope_push` machinery and for the same reason: dozens of
     `_ok` functions take `const cg_t *cg`, and widening all of them for one
     boolean would cost more than one more global) — armed by
     `task_inst_is_native_impl` around its own `native_block_ok` call AND
     the `top_level_park` loop that follows it (hoisting the single
     `task_is_async_eff` call the two used to make separately), keyed on the
     TASK CURRENTLY BEING GATED. Nesting is correct by construction: a
     spawned child's own `task_is_native` call re-enters
     `task_inst_is_native_impl` and pushes/pops ITS OWN async-eff-ness, so a
     sync callee gated from inside an async caller's own gate still reads
     the flag as false. Coop-crossing (DEC-63-5) is NOT decided at this
     choke point — that lives at the loop-shape gates themselves
     (`native_coop_for_ok`/`native_coop_while_ok`), which are the only
     functions that know which loops a given crossing passes through.
   - **DEC-63-5, implemented as a SEPARATE walk from the existing
     unthreadable-loop-ctrl fence, on purpose.** `subtree_has_coop_escaping_
     ctrl` (with a small `coop_chain_t` label stack, seeded with the coop
     loop's own label) descends through EVERY node kind — including nested
     loops, unlike `block_has_unthreadable_loop_ctrl` — checking whether a
     named break/continue's label is bound by NONE of the loops the chain
     covers; if so, it escapes that coop loop's own back-edge and the whole
     loop declines with a named `--why-not-native` message. It does not need
     to agree with the match/try-burial fence about which reason fires
     first: either is a decline, and match/try burial is already caught
     independently (a break/continue buried in a match arm, named or not, is
     declined regardless of naming — unaffected by this slice, verified by
     inspection rather than assumed to still hold).
   - **A DEFENSIVE fix, not a live one: `native_gen_body_ok_r`'s own
     BREAK/CONTINUE arm never checked `node->text` at all**, pre-dating
     #63 entirely — a latent gate/emitter mismatch this census found while
     tracing the choke-point question above (a generator step fn's break/
     continue is handled by its OWN explicit arm, never falling through to
     `native_stmt_ok`, so slice 1's blanket decline never reached it
     either). Currently unreachable in practice: EVERY task, generator
     bodies included, must ALSO pass `task_is_native`'s separate EAGER
     "materialise a list" walk (`native_block_ok(task->b)`), which declines
     any named target via the ordinary sync path since a generator's own
     `task_is_async_eff` is false — so this arm's silence has never yet
     let a named crossing reach `emit_gen_branch`'s own unconditional
     `lctx->brk : lctx->cont` (which also never reads `node->text`). Left
     unfixed it would become a LIVE gate/emitter mismatch the moment a
     future slice widens the SYNC side to admit named targets too. Declined
     explicitly now, closing it before it can open — generator loops stay
     out of this slice's scope entirely, matching §2's whitelist recommend­
     ation, which named no generator work for #63.
   - **Real-world crossing shapes needed a Domain-nesting fact this slice
     had to discover, not assume**: a PLAIN (non-coop) resumable loop
     nested inside ANOTHER plain resumable loop is admitted by
     `domain_branch_ok`'s own recursive arm (native_park_loop_ok with
     `in_domain=true` routes back through `domain_branch_ok`), but has NO
     equivalent admission in `async_branch_ok` (only a NESTED COOP loop is
     admitted there) — a pre-existing, orthogonal gap, unrelated to #63,
     that determines which shapes this slice's pins could even express:
     every genuine two-loop-level admitted pin needed a `with Domain()`
     around both levels, since that is the only way native lowering
     supports two nested non-coop park loops today.
   - Pins: `tests/lang_cases/codegen/` gained six `@case`s exercising
     the DEC-63-2(e) whitelist — a trivial single-level crossing
     (`named_loop_break_multilevel`, actually two loop levels + a Domain,
     since a genuinely single-level named target is indistinguishable from
     an unnamed one), the continue-to-name asymmetry
     (`named_loop_continue_multilevel`), a Domain the escape must JOIN
     rather than cancel (`named_loop_domain_join`, pinned by the joined
     child's own side effect appearing in the output, not by wall-clock
     time — `assert_codegen` cannot see timing), the exact
     REGRESSION shape both planted findings above were found on
     (`named_loop_continue_crosses_domain_from_nested`, also exercising the
     LIFO defer order across both loop levels), a select arm
     (`named_loop_select_arm`), and DEC-63-5's decline pinned as a decline
     rather than a crash (`named_loop_coop_crossing_declines` — a dedicated
     unit test, not `assert_codegen`, since the point is that native
     compilation must FAIL: it runs the VM oracle for the expected answer,
     then asserts `velo_lang_codegen_c` declines with the top-level
     "cannot natively compile" message). `test_lang_codegen.c` gained two
     test functions (`test_codegen_named_loop_async_admits`,
     `test_codegen_named_loop_coop_crossing_declines`) plus an updated
     comment on slice 1's own `test_codegen_named_loop_declines` recording
     that its three programs pin the SYNC half of the boundary slice 3 left
     untouched, not "neither backend can lower this" (no longer true).
     `examples/named_loop_async.velo` carries the
     `named_loop_continue_crosses_domain_from_nested` shape permanently
     into the `examples_lower_natively` / `codegen_parity_asan` ctest gates
     (the #60 slice 3 lesson: a gate-widening slice's regression net needs
     a standing example, not only a one-time manual ASan pass), matching
     `select_multi_byref_loop.velo`'s own precedent for "only
     `codegen_parity_asan` can see this class."
   - ASan: `tools/parity-asan.sh` run by hand over all six admitted shapes
     (the five `@case`s plus the standing example) against `build-asan` —
     clean on every one, both before and after the `state_drift` fix (the
     leak/UAF class this step exists to catch is orthogonal to the
     under-count class the fix closed).
   - Teeth: `tools/teeth_run.sh -t test_lang_codegen -a 'loop_ctx_resolve'
     -r './build/tests/unit/test_lang_codegen' src/velo/lang/codegen_async.c`
     — `loop_ctx_resolve` exists nowhere at HEAD, so its absence after the
     revert proves the revert landed; reverting codegen_async.c alone (the
     gate stays admitting, unreverted) makes
     `test_codegen_named_loop_async_admits` fail with a real DIVERGENCE
     (native printed `20 21 22` past the point `break outer` should have
     exited the loop entirely), not a compile error — the old non-chaining
     `loop_ctx_t` silently re-targets the innermost loop for a name it does
     not recognise, exactly the miscompile the fence-lift probe (below)
     first surfaced by hand.
   - **Fence-lift finding, ahead of any pin.** Per the CLAUDE.md discipline,
     the fence (`native_stmt_ok`'s blanket decline) was lifted in a
     `tools/scratch_copy.sh` throwaway BEFORE this design was finalised: the
     UNCHANGED (non-chaining) emitter compiled a two-level `continue outer`
     cleanly — no error at all — while silently emitting `goto` to the
     INNER loop's own `_cont` label instead of the outer's. A clean compile
     with the wrong answer is the segfault-class risk this discipline
     exists to catch before it ships; it is what motivated the chain design
     over any smaller patch.
   - Full ladder green: `tools/verify.sh` (unstamped, full tidy) —
     147/147 ctest, 169/169 examples-native (up from 168 — the new standing
     example), zero tidy findings.
   - The SYNC decline (gate, `codegen.c`/`native_stmt_ok`'s fallback for a
     non-async-eff task) is untouched by this slice — slice 4 lands it, and
     the boundary between the two is now pinned explicitly rather than
     merely true by omission (see `test_codegen_named_loop_declines`'s
     updated comment above).

4. **Sync native (`codegen.c`).** The plain (no park/yield) path has no
   loop-context struct today and relies on literal C `break`/`continue`,
   which cannot express a multi-level named jump — C has no labeled
   break. Options: (i) grow a `loop_ctx_t`-shaped structure here too and
   *always* emit goto+label once any label is in play in a function
   (simplest, uniform, matches the async idiom already established), or
   (ii) keep bare `break;`/`continue;` for the unlabeled/innermost case
   and only synthesize goto+label for an actually-named jump. Recommend
   (i) for implementation simplicity and to avoid a second, parallel
   control-flow idiom living beside the async one — the emitter is
   already split by TU (`codegen.c`/`codegen_async.c`/`codegen_gate.c`),
   so a shared helper between the two is worth checking for at
   implementation time rather than duplicating `loop_ctx_t`.

   **AS LANDED (2026-09-05), slice 5 (gate widening) MERGED into this
   commit** — the census below found the emitter small enough that
   splitting gate-admission into a separate slice would have meant
   shipping (in slice 4) emitter code the gate still declined, exactly
   the shape the gate-widening discipline exists to forbid:

   - **Recommendation (i) was NOT taken — landed as (ii), and the reason
     is a property this section's own census did not have yet: unlike
     async, sync's break/continue ALREADY had a working, correct,
     byte-stable mechanism for the overwhelming majority of every loop in
     the corpus (a real C `for`/`while` and the literal keyword), and (i)
     would have thrown that away for every loop in a function the moment
     ANY loop in it acquired a label — including a label used only
     same-level, which is the common case (docs/named-loops.md's own
     slice-1 pin: "a trivial single-level named break didn't silently
     change behavior"). (ii) keeps every unlabeled or same-level-named
     break/continue emitting the IDENTICAL `break;`/`continue;` it always
     did (verified: `named_loop_sync_same_level`'s C output has no
     `velo__loop` label or `goto` anywhere in it, and 170/170 pre-existing
     examples stayed byte-identical), and synthesizes a `goto` to a
     lazily-computed label ONLY for a jump that resolves to an outer
     loop — the minority shape, and the only one that actually needs it.
   - **`loop_ctx_t` itself was NOT reused — a small, separate
     `sync_loop_ctx` chain was grown instead, exactly as this section
     flagged as worth checking.** The two backends' EMISSION MODELS
     differ, not just their data: async has no real C loop under it at
     all (a manual goto-machine), so EVERY break/continue there, named or
     not, already lowers to a goto — `loop_ctx_t`'s `brk`/`cont` are
     always-live label strings, and it carries `domain_depth` (a Domain
     join is possible at every crossing) and `is_coop` (DEC-63-5's
     decline needs it). Sync keeps its real C loop, so its chain carries
     only `label`/`label_len` (for resolution), `defer_floor` (for the
     unwind), and two LAZILY-POPULATED label strings (`brk_label`/
     `cont_label`, NULL unless something actually needs them) — `sync_
     loop_ctx` has no `domain_depth`/`is_coop` field at all, because a
     task that reaches this backend's break/continue case can contain
     NEITHER: `with Domain()` and a `flag`-marked (`coop`) FOR/WHILE both
     unconditionally force `task_is_async_eff` (`node_has_async_impl`),
     so either construct routes the WHOLE task through codegen_async.c
     instead — verified by census (traced `node_has_async_impl`'s
     unconditional `VELO_AST_WITH` / coop-flag arms), not assumed, and
     confirmed empirically (`named_loop_sync_with_file`'s crossing needed
     zero Domain-shaped code — it is pure defer unwind, see below). A
     shared struct would have carried two fields permanently at their
     "nothing to do" value on the sync side — dead weight the census's own
     "argue the minimal shared helper vs a parallel copy" instruction
     asked for a decision on, decided here in favour of the parallel copy.
   - **What WAS shared, per the one-copy rule**: the two AST-shape
     predicates that decide whether a label is needed at all have no `cg`
     or emission-model dependency, so `subtree_has_named_continue_to`
     (previously a CONTINUE-only static function private to
     codegen_async.c) was generalized in place to `subtree_has_named_
     ctrl_to(node, kind, label, label_len)`, moved to codegen_gate_park.c
     (already the established home for cross-TU AST-shape predicates —
     `block_has_own_loop_ctrl`/`_continue` live there for the identical
     reason) and declared non-static in codegen_internal.h; async's own
     `subtree_targets_this_continue` (its need_cont computation) now calls
     it instead of a hand-kept twin. A SECOND predicate,
     `subtree_has_named_ctrl_beneath_nested_loop`, was added beside it —
     genuinely NEW logic, since async never needed the distinction: it
     answers "does a named break/continue reach this loop's label only
     from BENEATH a further nested loop" (as opposed to directly, at this
     loop's own top level), which is exactly the boundary between "needs a
     label" (a nested crossing) and "stays a literal keyword" (a same-level
     one) that (ii) needs and async's always-goto model never had to ask.
   - **The multi-level unwind is DEFERS ONLY, and smaller than even
     async's** — confirming this section's own "argue" prompt on the
     census's point 2. Sync has: no Domain to join (impossible, per the
     `node_has_async_impl` finding above); no `coop` loop to skip a
     tick-charge on (same finding); and — the one further simplification
     even async's C backend didn't get — no per-level OPERAND-STACK
     residue to walk EITHER, since a sync loop's iteration state is a
     plain C local (`i___I___k`, a generator's `velo__gsi%u`), never
     pushed onto anything, so there is nothing to clean up level by level
     even in principle. The entire multi-level emission is ONE
     `lower_eu_defer_bodies_down_to` call against the RESOLVED TARGET's
     own recorded floor (mirroring the VM/async S2/S3 finding: the armed
     defer set is a flat, monotonic array the loop nesting never
     partitions) followed by ONE `goto`. **The `goto` does the rest for
     free**: C already treats a jump straight out of N nested loops as
     never re-running any of their own re-iteration machinery — exactly
     DEC-63-3's "every intervening level is break-shaped," with no
     per-level loop written for it at all. Verified against a for-GENERATOR
     loop as an INTERVENING level too (`named_loop_sync_gen_intervening`):
     its lazy-pull instance lives in its own C block, so a `goto` past that
     block's closing brace ends the instance's lifetime exactly as
     abandoning it should, with zero generator-specific code in the
     emitter.
   - **Label placement, the one piece of real engineering sync needed
     that async didn't**: a `brk_label` sits right AFTER the target loop's
     own closing brace(s) (an ordinary loop exit reaches the same point,
     so `goto` and fall-through agree); a `cont_label` sits right BEFORE
     the target loop's own closing brace, so falling through to it (by
     `goto` or, for the loop's OWN unnamed continues, never — those stay
     literal) re-triggers that C construct's own re-iteration protocol —
     a `for`'s update-then-test, a `while`'s test, a lazy-generator's
     `step()` call — with no separate code path needed for "continuing" vs
     "an ordinary iteration ending". `lower_native_for` has TWO physical
     loop shapes (a plain indexed/range `for`, and a lazy-generator
     `while`), each closing its own C construct at a different point in
     the emitted text, so it reads `cg->sync_loop_chain->cont_label`
     itself (rather than the caller trying to guess which of two textual
     positions to splice into) — the one function that actually knows
     where "just before this loop's own closing brace" is, for either
     shape.
   - **The label is EMITTED lazily, computed BEFORE the loop's body is
     walked**: `subtree_has_named_ctrl_beneath_nested_loop` runs once per
     labeled loop, over its own (not-yet-lowered) AST body, before either
     label string is minted — exactly the async precedent's own `need_
     cont` timing, and for the identical reason: an unreferenced C label is
     a `-Werror=unused-label` fault the C compiler enforces for free, so
     getting the "was this actually used" question right BEFORE emission
     is not optional polish.
   - **`cg_async_gate_active()` (S3's sync/async choke-point flag) was
     REMOVED, not merely stopped mattering.** Its one real consumer was
     `native_stmt_ok`'s BREAK/CONTINUE arm — the exact decline slice 4
     lifts — and grepping confirmed no other reader existed anywhere in
     the tree. Leaving a global-with-push/pop mechanism in place with zero
     consumers is the same "coverage that asserts nothing" smell
     CLAUDE.md's `cases_registered` gate exists to catch for tests; the
     push/pop call sites (`task_inst_is_native_impl`), the global, and the
     three functions (`cg_async_gate_push`/`_pop`/`_active`) were deleted
     together with the decline they existed to arm, in the SAME commit —
     the hoisting of `task_is_async_eff` one call site up (which the flag
     rode on) stays, since the top-level-park loop right after it still
     needs that answer for an unrelated reason.
   - **FENCE-LIFT FINDING, replanted from S3's own shape**: per the
     mandatory discipline, the fence was lifted in a `tools/scratch_copy.sh`
     throwaway and probed against real programs before any code was
     trusted. Two runs, not one: first with the FULL new emitter (every
     probed shape — plain multi-level, an `if`, a `match` arm, LIFO
     defers across two levels, the continue asymmetry, two intervening
     levels, a same-level trivial case staying literal, a for-generator as
     both TARGET and an intervening level, and a `with <file>` block —
     matched the VM via `tools/parity.sh` and came back ASan-clean); then,
     as a NEGATIVE CONTROL built specifically for this report, with the
     gate fence lifted alone against the entirely PRE-slice-4 emitter (a
     `git checkout` of every touched file but the gate arm). The result is
     the identical shape to S3's own fence-lift finding: **a clean
     compile with the WRONG answer, not a compile error** —
     `named_loop_break_multilevel`'s twin diverged
     (`native='0 0\n1 0\n2 0\n...'` vs `vm='0 0\n...'`, `tools/parity.sh`
     exit 5), because the OLD sync emitter has no concept of a target
     other than "the innermost loop" and a bare fence lift teaches it
     nothing about that — it just silently breaks the wrong loop. This is
     exactly the segfault-class risk (here: a miscompile-class risk) the
     discipline exists to catch before shipping, replanted rather than
     merely cited.
   - **A sync task can never contain a `with Domain()`, confirmed by
     census AND by trying it**: `native_domain_ok`'s own comment already
     states a `with Domain()` parks the owner on the join, and
     `node_has_async_impl` unconditionally counts `VELO_AST_WITH` as an
     async-forcing construct with no body inspection — so a program that
     tries is simply never gated as sync at all (it lowers via
     codegen_async.c, already handled by slice 3). A sync task CAN cross a
     `with <file> as f:` block, because that is no longer its own AST kind
     by codegen time at all (parser desugar to a BLOCK + a synthetic
     `defer: close(name)`) — `named_loop_sync_with_file` pins exactly this,
     under a FALLIBLE task (`open() !`) to also confirm the label/goto
     machinery does not interact badly with the error-union latch.
   - **What is left declining after slice 4, confirmed permanent and
     NOT this slice's job to close**: DEC-63-5's coop-crossing decline
     (`native_coop_for_ok`/`native_coop_while_ok`) stays — and, per the
     `node_has_async_impl` finding, is now KNOWN to be exclusively an
     ASYNC-side concern, since a `coop` loop can never reach the sync
     gate/emitter at all; `native_gen_body_ok_r`'s unconditional
     "a named break/continue is not yet lowered for a generator body"
     decline stays (its own comment was updated to record that slice 4 is
     exactly the moment its safety-net justification from slice 3
     disappeared, and that this decline is now the ONLY thing standing
     between a named crossing and `emit_gen_branch`'s unconditional,
     `node->text`-blind goto — generator loops remain out of #63's scope
     entirely, by design, not by oversight); and the pre-existing
     match-arm-inside-a-yield-bearing-generator-loop decline
     (`native_gen_body_ok_r`'s own separate arm) is unaffected and
     unrelated. **A named target is now declined by NEITHER backend for
     every OTHER admissible shape** — the boundary this whole slice ladder
     existed to close.
   - Pins: 9 new `@case`s in `tests/lang_cases/codegen/`
     (`named_loop_sync_same_level`, `_break_multilevel`,
     `_continue_multilevel`, `_depth3_continue`, `_match_arm`,
     `_defer_lifo`, `_with_file`, `_gen_continue_target`,
     `_gen_intervening`), each diffed against the VM via a new
     `test_codegen_named_loop_sync_admits` (`assert_codegen`, 2860/2860
     cases registered). The depth-3 case is deliberately a CONTINUE, not a
     break, mirroring the VM's own S2 review correction: a break exits the
     whole task via `return` immediately afterwards, so leaked/mis-skipped
     per-level state is unobservable, while a continue re-enters the nest
     and would accumulate a miss instead of hiding it. Slice 1's own
     `test_codegen_named_loop_declines` — three programs asserting a SYNC
     named target still declines — is RETIRED (mirroring the VM's own
     retirement of `test_vm_named_loop_decline` in slice 2): its
     `declines[]` expectations are no longer a fact about the compiler, so
     leaving it in place would pin a message that no longer fires. Full
     unit ladder green: 868/868 — MEASURED unchanged from HEAD (one
     `RUN_TEST` retired, one added: net zero on the count), but the
     retired test's 3 unit-level "does this decline" assertions are
     replaced by 9 richer VM-diffed `assert_codegen` shapes, so the ladder
     is stronger at the same size, not merely reshuffled.
   - A standing example, `examples/named_loop_sync.velo` (the sync
     sibling of slice 3's `examples/named_loop_async.velo`), carries the
     `named_loop_sync_defer_lifo` + `named_loop_sync_with_file` shapes
     together (a continue crossing two loop levels AND a `with <file>`
     block, with a defer at each loop level) permanently into the
     `examples_lower_natively` / `codegen_parity_asan` ctest gates —
     170/170 examples-native (up from 169), matching #60 slice 3's own
     "a gate-widening slice's regression net needs a standing example"
     lesson.
   - ASan: `tools/parity-asan.sh` run by hand over all nine new shapes plus
     the standing example against `build-asan` — clean on every one.
   - Teeth: `tools/teeth_run.sh -t test_lang_codegen -r
     './build/tests/unit/test_lang_codegen' src/velo/lang/codegen.c
     src/velo/lang/codegen_gate.c src/velo/lang/codegen_async.c
     src/velo/lang/codegen_internal.h` — reverting the whole slice (emitter,
     gate, and the shared-predicate refactor together) makes exactly
     `test_codegen_named_loop_sync_admits` fail ("the C backend cannot
     natively compile this program") and no other test in the 868-test
     binary, proving the new pins are load-bearing rather than vacuously
     true.
   - Full ladder green: `tools/verify.sh` (unstamped, full tidy) —
     147/147 ctest, 170/170 examples-native, zero tidy findings.

5. ~~**Gate widening, LAST, in the same commit as slice 4's emitter arm**~~
   **MERGED INTO SLICE 4 above, as landed** (per the CLAUDE.md discipline:
   never ship emitter code the gate still declines — with an emitter this
   small, splitting admission into its own slice would have meant exactly
   that for the whole slice-4 window). The native decline from slice 1 is
   lifted unconditionally for `VELO_AST_BREAK`/`CONTINUE` (both backends
   lower every admissible named target now, so the arm needs no
   sync/async distinction at all); DEC-63-5's coop decline and the
   pre-existing generator/match-arm decline are untouched, and are now
   confirmed PERMANENT (see slice 4's own bullet on this) rather than
   merely true by omission.

6. **Codegen-parity + ASan pins**, one lang case per row of the §2
   whitelist table plus its continue-to-name twin (§5): loop-only,
   loop+if, loop+match-arm (both the generator-declines-forever case and
   the ordinary-loop-threads case), loop+with-file, loop+with-Domain
   (single AND nested, since Domain nesting already exists per #60),
   loop+select, loop+generator (expect decline preserved, pinned as a
   decline not a crash), loop+coop (expect native decline, VM-only
   correctness pinned instead). Each must diff native against the VM
   (`tools/parity.sh`) and run under `tools/parity-asan.sh` per the
   "every gate-widening slice gets the ASan pass" rule (#60 slice 3's
   lesson — an emitted-C leak/UAF prints the right answer and passes an
   unsanitized parity run).

7. **`velofmt.velo`** — teach the formatter the new label syntax and the
   `break`/`continue` operand (§3.2); pin round-trip/idempotence on a
   labeled-loop fixture.

8. **Docs** — `docs/lang/README.md`'s loop section, and `docs/lang/
   naming.md` gets its R15 entry (DEC-63-1's outcome) plus the freeze's
   usual "raised here rather than shipped silently" framing.

**AS LANDED (2026-09-05) — slices 6, 7, 8 closed together.**

- **Slice 6 (codegen-parity + ASan) was already satisfied by slices 3–4's
  own pins**, censused rather than re-derived. The §2 whitelist rows are all
  covered: loop-only (`named_loop_sync_same_level` + its review-nit
  `_continue` twin), match-arm (`named_loop_sync_match_arm`,
  `named_loop_select_arm`), with-file (`named_loop_sync_with_file`),
  with-Domain single + nested (`named_loop_domain_join`,
  `named_loop_continue_crosses_domain_from_nested`), select
  (`named_loop_select_arm`), generator decline
  (`named_loop_sync_gen_continue_target`, `_gen_intervening`), coop-crossing
  decline (`named_loop_coop_crossing_declines`). ASan: both
  `examples/named_loop_sync.velo` and `examples/named_loop_async.velo` are in
  the `codegen_parity_asan` gate's `examples/` glob and pass. No new slice-6
  cases were needed; the one gap closed was the review-nit same-level
  *continue* twin, landed in the slice-4 commit.
- **Slice 7 (velofmt) needed no code change.** The formatter already prints
  the `as` clause and the `break`/`continue` operand correctly (design-time
  census, now confirmed): the `velofmt_roundtrip` gate walks
  `examples/*.velo` + `tests/lang_cases/*.velo` + `apps-velo/*.velo`, so the
  shipped labeled examples and the labeled `@case`s ARE the fixture sweep the
  slice asked for — identity over that corpus implies idempotence over it
  (the tool's own contract). Verified directly: both labeled examples
  round-trip byte-identically through velofmt.
- **Slice 8 (docs).** `docs/lang/naming.md` R15 shipped with slice 1.
  Added a `## Labeled loops` section to `docs/lang/README.md` (the reference
  had no dedicated loops section — labels are documented as their own
  feature): the `as`-clause spelling, the not-a-value/no-binding scoping, the
  break/continue-unwind semantics (multi-level defers, the continue
  asymmetry), the duplicate-label compile error, and the two native declines
  (coop-crossing, generator target). #63 is complete.

---

## 9. Precedent scan (one line each)

- **Java**: `outer: for (...) { break outer; continue outer; }` — a bare
  colon-prefixed statement label, legal before *any* statement (not just
  loops); velo would deliberately narrow this to loop headers only (no
  general labeled statements/blocks), since only loops need a multi-level
  target here.
- **Rust**: `'outer: loop { break 'outer; }` — labels are lifetime-shaped
  (leading `'`) specifically so they occupy a *separate* namespace from
  ordinary identifiers and can never collide with a variable or a `let`;
  velo has no such sigil available without inventing one, which is why
  DEC-63-1's real fight is disambiguating a *shared* `IDENT` namespace
  instead of avoiding the question with a sigil.
- **Zig**: `blk: while (...) { break :blk; }` — labels colon-suffix the
  introducing keyword's line like Java, but a *referencing* break must
  write `:blk` (colon-prefixed) rather than a bare name, distinguishing a
  labeled exit from Zig's separate `break :blk value` (a labeled block
  that yields a value) — not a distinction velo's loops need, since velo
  loops are statements, not value-producing blocks.
- **Kotlin**: `outer@ for (...) { break@outer }` — an `@`-suffixed label
  at the loop and an `@`-joined reference at the break/continue site,
  chosen specifically so a label reads unambiguously against Kotlin's own
  annotation `@`-prefix conventions elsewhere; velo already uses leading
  `@` for its meta/decorator layer (compile-time evaluation), so an
  `@`-suffixed *loop* label would sit oddly close to that surface without
  actually being part of it — a mark against inventing a Kotlin-style
  sigil here, distinct from DEC-63-1(c)'s decorator-form question (which
  is about *using* the existing `@` mechanism, not inventing a new
  sigil).
- **What velo can borrow honestly**: none of the four offers a
  collision-free spelling velo can adopt verbatim, because velo's `:` is
  already doing more grammatical work (block introduction, type
  annotation) than any of these languages' colon/sigil choices had to
  contend with — R3's "borrowed names keep their borrowed spelling"
  principle is a naming rule for *identifiers*, not a license to import a
  sigil into velo's punctuation grammar wholesale. DEC-63-1(a)'s
  recommendation borrows Java's *shape* (colon-prefixed label before the
  loop) while accepting that velo, uniquely among these four, must add a
  disambiguating lookahead to make it work — which the parser already has
  the tools for (§3, `peek_at`).

---

## 10. Summary of open decisions for the maintainer

**STATUS: ALL RULED 2026-09-04 (see the header). DEC-63-1 was ruled (b), not
the (a) recommended in this table; DEC-63-2/3/5/6 as recommended.**

| # | Question | Recommendation |
|---|---|---|
| DEC-63-1 | Label-introduction syntax | (a) colon-prefixed `outer: for/while` — see §3 for full tradeoffs vs (b) `as outer`, (c) `@label[outer]` |
| DEC-63-1(op) | break/continue operand | `break outer` / `continue outer` — bare trailing IDENT, mirrors `d.cancel()` |
| DEC-63-2 | What may be crossed | Whitelist = whatever already threads an unnamed break/continue today (if/Domain/select); Domain/select joins generalize unchanged; defer-escape rule generalizes to "target must be inside the defer's own loop" |
| DEC-63-3 | continue-to-name semantics | Break-semantics for every intervening level, continue-semantics only for the named target — not symmetric with break-to-name |
| DEC-63-5 | coop tick-budget crossing | Decline natively for v1 (new gap, not a generalization); VM may not need the decline — check at implementation time |
| DEC-63-6 | Label scoping/duplicates | Visible to the whole lexical reach below it; a duplicate label among enclosing loops is a compile error, not shadowing; an unresolvable label name is a compile error |
| R15 (naming.md) | Record whichever DEC-63-1 outcome ships | Write it into `docs/lang/naming.md` alongside R14 once ruled — no new keyword either way, so R10 is untouched |

**Nothing in this document authorizes implementation.** Per the round's
charter, the next step is the maintainer's ruling on DEC-63-1 (and the
lighter DEC-63-2/3/5/6 confirmations); slice 1 of §8 starts only after
that.
