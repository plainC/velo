<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Dunder-Gap Census (X2)

**What this is.** The census of the dunder protocol surface — which
operations the compiler dispatches through user-definable dunders, which
it refuses, and which gaps are worth closing — under the user's dictum
for this epic: *"what is possible to the compiler is allowed to the user
as well, as far as it makes sense."* Probed at **HEAD `afd5769`
(2026-08-18)**, 15 probes total, each a small program run as
`velo --quiet <p.velo>` (the messages below are quoted verbatim, so a
closed gap rots this doc visibly). Scope: USER-DEFINABLE METHOD dunders
— the reflection family (`__name__`/`__doc__`/`__flags__`, task-side
reads; `@typename` answers the struct-side question) is dunder-spelled
surface but not methods, and is out of scope here.

## The live dispatch set (19 dunders — `__floordiv__`/`__pow__` DG2, `__mod__` DG4, `__neg__`/`__setitem__` DN3, `__next__` PT-S3a)

**`g_dunders` (typecheck_decl.c) is the single authority** (gitea #435): one
row per dunder with its name, the construct that dispatches it, the binary
operator token that rewrites to it, and two flags. `method_is_dunder` (any
row), `method_is_readonly_dunder` (`DUNDER_READONLY`: every row but
`__setitem__` and `__next__`), `method_has_dunder_contract` (`DUNDER_ANNOTATED`: every row
below except `__neg__`/`__setitem__`), `dunder_of_binop`
(`arith_dunder_of`'s source) and `dunder_is_dispatched` (an `assert` in
`build_dunder_call`: every dispatched name must be a row) are all derived
from it. The table was once a hand-kept list that drifted (naming census
I14: three phantom spellings, two live ones missing; #435: `__neg__` and
`__setitem__` missing). Adding a dunder is a row there plus its rewrite.

Readers: `check_method` sets `cur_dunder` from `method_is_dunder`, so the
`set_priority()` and `runtime="complex"` `@extern` guards cover all 19
(`__neg__`/`__setitem__` since #435 — both run in the consumer's task).
`method_ret_inferable` and the generic-struct "no return annotation" error
read `method_has_dunder_contract` instead: those two have no contract check
and unannotated ones were always accepted, so they are excluded
explicitly. `tc_check_dunder_readonly` reads `method_is_readonly_dunder`.
`vmdebug.c` tests the `__x__` spelling, not the table.

| Dunder | Dispatched by |
|---|---|
| `__str__` | `str(x)`, `print`, f-string holes (else the opaque `#<Name>`) |
| `__eq__` | `==` / `!=` on two of the struct (`!=` is the negation — no `__ne__` by design) |
| `__hash__` | set elements / dict keys (paired with `__eq__`, one source) |
| `__iter__` | `for x in obj` (plus `@derive[iter]` synthesis) |
| `__len__` | `len(x)` |
| `__lt__`, `__le__` | `<` `>` `<=` `>=` — a struct defining them is ORDERED; `>` is `b.__lt__(a)` (operand swap — no `__gt__`/`__ge__` by design) |
| `__add__`, `__sub__`, `__mul__`, `__truediv__`, `__floordiv__`, `__pow__`, `__mod__` | `+` `-` `*` `/` `//` `**` `%` binop rewrite (`a + b` → `a.__add__(b)`; DG2 added `//`/`**`, DG4 `%`) — and `+=`/`-=` desugar through `__add__`/`__sub__` (DG1) |
| `__getitem__` | `obj[i]` |
| `__contains__` | `x in obj` |
| `__neg__` | unary `-x` (DN3) |
| `__setitem__` | `obj[i] = v` (DN3; needs a `mut` receiver; may mutate `self`) |
| `__next__` | `for x in obj` over a parking iterator (gitea #24, R205): `mut self`, may park; `-> T` never ends, `-> T \| None` ends on None; the checker desugars the loop into a `while` (docs/periodic-tasks-design.md section 4.4) |

Every row except `__setitem__` (the write half of the index protocol) and
`__next__` (which advances its receiver) is **read-only through its parameters**
(gitea #402, `method_is_readonly_dunder`; `tc_check_dunder_readonly` in
`typecheck_dunder.c`): a `mut` parameter, a mutation through `self`, a
field of it passed to a `mut` parameter, or a call to a method that mutates
its receiver is a compile error. `__setitem__` (DN3) and `__next__` are
the two excluded dunders. Rule and
messages: docs/lang/README.md, "Dunders are read-only".

## The gaps, probed (each is a clean checker rejection — nothing boxes)

| Gap | Probe | Rejection at afd5769 |
|---|---|---|
| ~~`__mod__`~~ **CLOSED (DG4, 2026-08-19)** | `a % b` dispatches; bitwise ops sharing the switch case never do (op-guarded, pinned) | the explicit one-copy call in the shared case — the `/` shape the source flags |
| `min`/`max` over everything `<` orders (str half CLOSED — DG3a; **CHAR half CLOSED — DN2, 2026-08-23**) | `__lt__` struct: `min(a, b)` still rejects | `min() cannot take P` — DG3b's fence, pinned: the VM's native cannot call back into a user `__lt__` (design step, POSTPONED as DN4 2026-08-23). **The CHAR half was NOT "mechanical", and that is the lesson**: widening the checker immediately produced a VM/native DIVERGE, because `as_double_kind` had no `VELO_LT_CHAR` arm — every char widened to 0.0, every compare tied, and `nat_minmax` returned argument 0 for BOTH min and max while the C backend folded correctly. A gap in a widen-by-static-kind switch is silent by construction. DN4's shape is informed by the same code: `nat_minmax` folds through `as_double_kind`, a plain widen with NO callback seam, so admitting an `__lt__` struct needs a second fold path or a rewrite to a method call |
| ~~unary `__neg__`~~ **CLOSED (DN3)** | `-n` on a struct | `unary '-' requires a number, got N` |
| ~~`__setitem__`~~ **CLOSED (DN3)** | `mut g: Grid = Grid(1); g[0] = 5` with `__getitem__` defined (`mut` required — without it the immutability rule fires first) | `index assignment requires a list or dict, got Grid` |
| ~~`__pow__` / `__floordiv__`~~ **CLOSED (DG2)** | `b ** 3`, `f // 2` | now dispatch `__pow__`/`__floordiv__`; per-operator lookup pinned both ways |
| ~~**Augmented assignment through the EXISTING dunders**~~ **CLOSED (DG1)** | `mut a: V = V(1); a += b` | desugars to `a = a.__add__(b)`; IDENT targets only (field/element fence pinned) |
| `__int__` / `__float__` conversions (and `__abs__` — `abs(a)` rejects identically) | `int(d)` on a struct | `int() cannot take Deg` |
| sorting (not a dunder gap) | `sorted(xs)`, `xs.sort()` | `unknown function 'sorted'` / `List[int] has no method 'sort'` — the CONSUMER of ordering is missing entirely |

## Ranked proposal ("as far as it makes sense")

**Tier A — clear wins (cost measured against the actual dispatch code,
review-corrected):**

1. **Augmented assignment through the EXISTING dunders** — `a += b`
   rewriting to the `__add__` dispatch the compiler already performs for
   `a = a + b`. Four checker emit sites say "requires numbers"; the
   dispatch machinery needs nothing new. The dictum's purest case.
2. **`__floordiv__` / `__pow__`** — mechanically the CHEAPEST table
   additions: `//` and `**` REACH the `default:` arm where
   `arith_dunder_of` is consulted, so each is a table row + a
   `g_dunders` row. Two riders: `//` on ints is a runtime FAULT
   on zero (division by zero aborts — it is NOT fallible, no `!` shape
   exists to inherit; say fault, not fallible), and the existing pin
   `error_operator_dunder_floordiv` (tests/lang_cases/typecheck/)
   asserts `//` never dispatches — the slice MOVES that pin to the
   accepting group, never deletes it.
3. **`min`/`max` over anything the checker already ORDERS** — ordered
   structs (`__lt__`) AND `str` (`"a" < "b"` is defined
   byte-lexicographically while `min("a","b")` rejects — cheaper, same
   gap). Same-type variadic only, mirroring the mixed-numeric rejection.
4. **`__mod__`** — NOT the smallest slice (the first draft got this
   wrong): `%` shares a switch case with `& | ^ << >>` and never reaches
   the `default:` dispatch arm, so it needs a second explicit dispatch
   call site — exactly the shape the source flags as the drift hazard.
   Do it by FACTORING the dispatch into the one spelling both sites
   call, never by copying it. The sites: `arith_dunder_of`,
   the `g_dunders` row, and (optionally) a contract check in
   `check_method`.

**Tier B — sensible, needs one design decision each:**

5. **`__neg__`** — the first UNARY dunder (new rewrite position, small).
6. **`__setitem__`** — coherent with velo's mutation model (a method may
   mutate through `self`; the receiver must be `mut`), pairs with
   `__getitem__`.

**Tier C — bigger than a dunder:**

7. **Sorting** — the missing CONSUMER of ordering: no `sorted`, no
   `.sort()` even for `List[int]`. A natives/stdlib slice that, once it
   exists, should accept ordered structs via `__lt__`.
8. **`__int__` / `__float__` / `__abs__`** — explicit-conversion dunders
   fit the static model (no implicit coercion anywhere), but the
   builtins' arg-set (`VELO_NAT_ARG_*`) is shared surface; design first.

**Deliberately absent — document, never add:**

- `__bool__` / truthiness — the language has no truthiness (checker
  rule, X1-confirmed); a truthiness dunder would reintroduce it.
- `__ne__`, `__gt__`, `__ge__` — derived from `__eq__`/`__lt__`/`__le__`
  (one source of truth per relation; a separately-definable negation is
  the classic inconsistency footgun).
- `__call__` — closures/value-tasks are the callable story; a callable
  struct would fork the calling convention (the no-engine-drift rule).
- Implicit-coercion dunders of any kind.

## Follow-up rows

- The default-arm rejection (`arithmetic requires numbers, got Vec2 and
  Vec2`) — and `%`'s own (`'%' requires integer operands, got M and M`)
  — carries no dunder hint — a user who defined the WRONG dunder is
  not told which one the operator dispatches (DG1's aug-assign sibling
  was specifically fixed to name it). Pre-existing for `+` too; a
  message-hint slice when convenient.

## Maintenance

Probe before citing (the X1 lesson: unprobed rows rot fast). Each gap
row quotes its rejection message — if a probe stops rejecting, the gap
closed and this doc must move the row. The dunder table's authority is
`g_dunders` (typecheck_decl.c; it carries the binop column); it is
pinned against drift by the naming epic's tests.
