<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Immutability on value flow (gitea #802, #808, #809) — design round

## Current state (2026-11-21): M1 (`.copy()`, #808), M2 (`.deepcopy()`, #809), M3 (`mut self`), M4 (the `frozen` fact, D1-D3/D3f/D7), M5 (`interior_frozen`, D5/D6, DEC-802-9), hole 15 (#849, D9), M6 (the borrowing return, D8) and D10 (a yield reaches its consumer frozen, #1338) and D11 (a Dict key / Set element is frozen by its type, #1405) LANDED

**An Array's row range is a view (#1721):** `a[lo:hi]` of an Array
(velo_ast_tensor_slice_is_rows, the backends' own predicate) answers as its
base in expr_frozen and share_walk, and is a link of the place chain
(tc_chain_link), so a `mut` argument, a store, a `mut` binding, a
borrowing return, a defer and a `parallel for` write through it are judged
as through `a`. A List's or str's slice stays a fresh copy.

**D11 landed (#1405, user ruling 2026-11-21, DEC-1405 (b)): a Dict key or
Set element is FROZEN BY ITS TYPE** (a key changed in place would leave its
hash bucket). An insertion (an index store, `add`, `setdefault`, a literal,
a comprehension, `set(xs)`, `update`) must be frozen or fresh: every binding
the key may share is frozen by an owner of this task (an immutable local, a
key read out; not a parameter, whose caller may hold the object in a `mut`
binding, nor a local whose value holds what a `mut` binding can change: the
`key_changeable` flow fact), or none (a constructor, a fresh call, `.copy()`, `.deepcopy()`);
otherwise it is refused with a copy fix-it. Every
read-out is frozen: iteration, `keys()`, `items()`, a Set's `pop()`,
`popitem()`, a callee returning from below a keyed argument (the checker
marks the read-out node, tc_key_readout). A Set's elements and a Dict's keys
are no mutable member (no interior fact, no D6/D7 for a Set element). A
read-out that may also be a Dict's value (`items()`, `popitem()`, a `k, v`
comprehension, a callee handed the Dict) is frozen as a restriction ("may
share"), and trusted as a key only when the value cannot be of the key's
type. OPEN (conservative): such a value is frozen too (`mut v = kv[1];
v.append(x)` over `items()` of a struct-keyed Dict); a Dict update from
pairs asks both slots; `key_changeable` is one bit per binding, judged at
the binding's own type, so a fresh key held beside an unrelated `mut`
member (`p = P(K(1), tags)` with `mut tags`, then `s.add(p.k)`) is refused
(insert `p.k.copy()`). Census: no corpus program newly refused.

**D10 landed (#1338, user ruling 2026-11-20, option (a)): what a generator's
immutable local owns reaches its consumer FROZEN**, at compile time: a
generator whose `yield` may share an object one of its immutable locals owns
carries a summary bit, and every element of a call of it is frozen (the
collected `mut xs = gen()` too, stricter than needed). A generator owning
nothing it yields (`enumerate`, a fresh temporary, a `mut` local) is
unaffected. A generic generator reads one answer stamped on its generic
original from a conservative walk of its body (#1371), so the loader's
check and the re-check agree. A defaulted parameter a
generator yields is owned only for a call that leaves a defaulted argument
out (#1372, #1512); a caller passing its own `mut` argument keeps its
objects. OS-6b's field-proof clear at `yield` stays (a mutation
below `self` through a protocol slot is still not judged, D4). Census: no corpus program newly refused. Details: section
6.

**M6 landed (lane-m6): DEC-802-4 (b), the borrowing return, RULED as
recommended.** Every task, method and lambda has a SUMMARY: which of its
parameters (`self` included) or captures its `return` / `yield` / `fail` /
propagated `!` may hand back, at the result's own object or below it, and
whether that is the root's own object or one below it (the `reach` flow
fact, Pass 1.5 fixpoint). A call's result is frozen, interior-frozen and
shared exactly as the arguments it may return are. A generic, a generic
struct's method and a call through an unknown function value answer by
TYPE; an unknown function value may also return a capture (frozen). Holes
CLOSED: 8, 12, 11's yield; the sharing side of 8 and 12. Census: 1 corpus
program newly refused (a real hole, migrated with `mut` at the origin).
Details: section 6.

**Hole 15 closed (#849): door D9, cross-call aliasing.** A call binding
two `mut` positions (a `mut self` receiver counts) where one's type can
hold the other's (or a member of it) marks the held argument's roots
shared (a function-typed member may capture any argument); a call
through a function value, or one that binds an argument whose type
reaches a sink (a function value that may store a `mut` argument into a
capture), marks every `mut` argument. A `mut` argument reached as a member of an
interior-frozen value is reported as HOLDING the frozen one. Census: no
corpus program newly refused. Details: section 6.

**M5 landed (lane-m5): `interior_frozen` + D5/D6 + DEC-802-9 (b), RULED as
recommended.** A value whose own object is free but which HOLDS a frozen
member (`[ys]`, `Box(ys)`, a shallow copy, a `mut` local a frozen value was
stored into: D6) is interior-frozen; a mutation below its own object (D5),
passing it to a `mut` parameter (D3) or storing it into the caller's object
(D7) is refused, and an element taken out of it is frozen. Interior is
TYPE-DIRECTED (interior_typed: a scalar below a frozen value never counts).
DEC-802-9 (b): `shared` / `members_shared` marks; a frozen store into an
object another binding shares is refused. Holes CLOSED: 5, 6, 7, 14. OPEN:
8, 12, 11's yield (M6) and the D4 residue as designed (a `mut self` call
on an interior-frozen receiver itself is not judged by what the method
mutates below `self`). Hole 15 is closed (above). Details and census:
section 6.

**M4 landed (lane-m4): the `frozen` fact, D1-D3/D3f/D7.** Lazy +
owner-rooted (DEC-802-2/-3), DEC-802-8 (a) (`(mut T) -> R`, checker-only).
ONE predicate `tc_expr_frozen(e, depth)`; every call result fresh (until M6).
Holes CLOSED: 1, 2, 3, 9, 10, 11 (match), 13, 4 through a `mut` alias. One
clone serves a generic over a function type whatever its `mut` positions
(`apply(show, ys)` then `apply(grow, ys)` is refused). Details: section 6.

**M3 landed (lane-m3).** `def m(self)` binds an immutable `self`; D4d
(check_mutation_root's `self` arm), D4 (check_receiver_mutation). **Ruled
(user, 2026-10-24; DEC-802-2..9 as recommended):** immutability on VALUE
FLOW, `mut` at the ORIGIN first, a copy second (DEC-802-1).

**#832 landed.** One minted copy generator, keyed by type and
mode, behind `.deepcopy()` and the container crossings (2.4). **#843 S2
(part):** struct fields holding a nested container, struct tuple slots of a
minted shape, per-instantiation generic copies (#840), cached candidates,
struct fields holding nested containers of structs. **S3:** one per-value
copy (`cg_copy_value_push`) behind the struct workers, closure records and
tuple copies; sum / function / Array slots in a minted shape. **S4:** tuple
fields and tuple slots holding structs, sums, function values and generics;
generic element structs at every container level. The rows still open are
listed in 2.4.

**#1071:** a store inside a defer body taints its holder (D6) for the
body's later statements; the re-walk is branch-aware (arms joined, jumps to
their loop's edges, loops to a fixpoint, rebinds modelled). Details:
section 6, M4's Doors. **#1084:** a block's defers are re-walked LIFO,
each seeing the stores the later-armed ones made. **#1085:** `extend`
and a Set's `update` / in-place `|=` `^=` follow D6 (and D7, DEC-802-9) as a
store of each element.

**D4 residue closed (#1368):** a method's summary records whether its body
mutates below `self`: a store or container mutator through `self.f...`, a
`mut` argument rooted at `self`, or a call of a method that does (the quiet
Pass 1.5 fixpoint settles it). A `mut self` call of such a method on a
binding holding a frozen member (an interior-frozen holder: `mut b =
Box(ys)`) is refused (`b.grow()` appending to `self.xs`; pinned in
yield_frozen_mut_below_rejected / _transitive_rejected, with a scalar-only
`mut self` method still accepted: yield_frozen_mut_self_own_ok). Every
non-generic `mut self` method joins Pass 1.5, so the refusal does not depend
on declaration order (yield_frozen_mut_below_order_rejected). **#1513:**
a protocol slot answers for every satisfier's method of its name; a
GENERIC struct's method (or a clone's) answers from one conservative walk
of the original method's body, memoized on it like D10's generic answer
(tc_generic_mut_below: a store, a `del` or a mutator through a member or
an alias of one, where an alias is anything that may name or hold one: a
container literal, a destructuring, a call on `self` or a member (a
borrowing return, `self.at().a = 5`) other than a builtin container
member's `.deepcopy()` or a `.copy()` of one whose elements are scalars
or strs (a `.copy()` is shallow); a member's method counts as mutating unless the member
is a builtin container or str and the method a reading one; a `mut self`
method of the owner that does; an argument rooted at `self` other than to
a reading builtin; a macro or a lambda), so the loader's check and a
re-check of the clones agree. A mutation through a local or a call result
that may name a `self` member (`mut r = self.x; r.a = 5`,
`self.at().a = 5`) counts, by its reach (tc_sym_mutates_below_self,
tc_expr_mutates_below_self). Pinned: yield_frozen_mut_below_{generic,
alias,protocol,generic_literal,generic_destructure,generic_tuple_assign,
generic_del,generic_member_method,generic_borrowing_return,
borrowing_return,generic_copy,generic_copy_store,container_self,
alias_arg}_rejected and _generic_ok. Over-refusals: a recursive
generic `mut self` method answers yes, a protocol slot ORs over every
structural satisfier in the program, the stdlib's included, and a generic
method's local built by a builtin from a member counts as an alias
unless the builtin builds a fresh container of inert members.
**#1671:** `sorted(m, ...)`, `set(m)`, `m.copy()`, `m.keys()` and
`m.values()` of a member `m` whose elements (keys and values) are scalars
or strs are fresh, in a generic method's walk (by the member's
annotation) as in the checker (copy_shares_nothing, by type), from one
table of fresh-spine builtins (tc_fresh_spine_operand); a bare `sorted` or
`set` counts only when no parameter, local or reachable declaration of
that name shadows it. Pinned: yield_frozen_mut_below_fresh_builtin_ok
(generic and non-generic), _fresh_{sorted,values}_struct_rejected,
_fresh_sorted_struct_nongeneric_rejected,
_sorted_{param,local}_rejected, _set_task{,_nongeneric}_rejected.
**#1679:** every builtin name either generic walk trusts (a reading builtin
here, a builtin whose result holds only its arguments in D10's walk) counts
only when that same shadowing answer (walk_shadowed) says nothing shadows
it: a task named `len` with a `mut` parameter, or a generator named
`range`, is a user callee. A type annotation spelling the name (`n: int`)
shadows nothing, and the prelude's own declaration (`enumerate`,
`reversed`) is the builtin. Pinned: yield_frozen_mut_below_len_task_rejected,
yield_frozen_generic_range_task_rejected, yield_frozen_shadow_builtins_ok
and its codegen twin. Door D4's
argument arm asks the same reach: a `self` member alias handed to a `mut`
parameter (`helper(r)`) mutates below `self`
(yield_frozen_mut_below_alias_arg_rejected), and so does `l[0].other()`
with `l = [self]` and `other` mutating below its own `self`
(_container_self_rejected).
OPEN over-refusals (the bit is per method, not per field): a method
mutating one member is refused on a holder where only another member is
frozen, and `helper(self)` sets the bit for any `mut` parameter, even one
the helper uses only on its own scalars.

## 1. The rule

### 1.1 Today: immutability is per binding

`check_mutation_root` (typecheck_annot.c) walks a mutated place's
ATTR/INDEX chain to its root IDENT and refuses when the binding is not
`mut`. It gates the in-place mutations (the container mutators `append`,
`pop`, `add`, `remove`; `xs[i] = v`; `obj.f = v`; the augmented forms).
Nothing follows the VALUE. Probed (rows 1-11 on both backends,
`tools/parity.sh`: PARITY ok; rows 12-14 by the review, on the VM), each of
these mutates an immutable binding's value:

| # | door | probe |
|---|---|---|
| 1 | `mut a = ys` | p.velo:16 |
| 2 | `b = zs` into a `mut` name | p.velo:21 (#802 itself) |
| 3 | `ys` passed to a `mut` parameter | p.velo:25; also `take(lst[0])` |
| 4 | `c.bump()`, `bump` writes `self.n`, `c` immutable | p.velo:28; `for c in cs: c.bump()` |
| 5 | element insert `zs.append(ys)` then `zs[0].append(5)` | doors.velo:19 |
| 6 | constructor `mut b = Box(ys)` then `b.xs.append(5)` | doors.velo:23 |
| 7 | field store `mb.xs = ys` then `mb.xs.append(5)` | doors.velo:28 |
| 8 | borrowing return `mut a = ident(ys)` (CLOSED by D8, M6) | doors.velo:31 |
| 9 | for variable `for row in yss: mut r = row` | doors.velo:36 |
| 10 | tuple position / dict value / conditional (`mut a = t[0]`, `d["k"]`, `ys if c else [2]`) | doors.velo:41-49 |
| 11 | match capture, generator yield (`yield x` of a parameter's element; the yield CLOSED by D8, M6) | gen.velo |
| 12 | a lambda returning its capture: `g = lambda: ys; mut h = g(); h.append(8)` (CLOSED by D8, M6) | review probe |
| 13 | a call through a function value: `f = grow; f(ys)` with `task grow(mut xs: List[int])` (a function type records no parameter mutability) | review probe |
| 14 | a builtin that hands back a borrow: `q.append(ys); mut e = q.pop(); e.append(6)` | review probe |
| 15 | an alias a callee forms between `mut` arguments: `put(grid, row)` storing `b` into `a`, then `row.append(ys); grid[0][0].append(5)` (CLOSED by D9, #849) | M5 review probe |

Not doors (probed): `spawn take(ys)` with `mut xs` (the child's copy-on-write
copy; E1 COPY), `send`/`recv` (E7 COPY), `await` (E5 COPY), a `const`
(folds to a fresh literal per use). A lambda that MUTATES a captured
immutable is refused today (`cannot mutate 'ys'`, lam.velo); one that
RETURNS it is row 12. (E1..E8 are the crossing table's edges,
include/velo/lang/crossing.h; E1 = a spawn argument.)

### 1.2 Which values can be mutated at all

A value is MUTABLE-TYPED when one of the four mutations can reach it through
its static type: `List`, `Dict`, `Set`, `Array`/`Tensor`, a struct (every
field is assignable), a sum (its variants are structs), a protocol **with at
least one `mut self` slot** (a protocol with only `self` slots exposes no
mutation — true only once M3 lands: today a `self` method may still append
to a field, README "Protocols"), a tuple with a mutable-typed position, an error union whose ok
half is one, a type variable (asked again per clone). NOT mutable-typed:
scalars, `str`, `bytes`, `char`, enums, `range`, `None`, `Chan`, futures,
`File`, `Socket`, `@extern` handles (`TlsConn`, `TlsContext`, ...: mutated
only by foreign calls), function values. Only a mutable-typed value is ever
frozen; the census probe found the protocol and handle exclusions necessary
(without them `http.route`'s stateless `Handler` and every `TlsConn` local
were false refusals).

### 1.3 Frozen and interior-frozen

- A value is **frozen** when it is reachable from an immutable binding
  through a field/element chain: an immutable local or parameter, the `self`
  of a non-`mut self` method, a `for` variable, a match capture, and every
  `x.f`, `x[i]`, `d.get(k, _)`, tensor view (`reshape`/`transpose`/`slice`,
  an Array's row range `a[lo:hi]`) below one. A conditional is frozen when either arm is.
- A fresh value (a literal, a constructor, `await`, `recv`, a List/str slice,
  a comprehension, `.copy()`, `.deepcopy()`) is NOT frozen: it is free to
  become `mut`. A top-level match capture of a fresh CALL subject owns it
  like an immutable local (frozen; #1399, DEC-1399 a): a capture cannot be
  declared `mut`, so changing it takes a `.copy()`, or binding the call to a
  `mut` local before the `match` (a capture that rebinds a `mut` local stays
  that `mut` binding, not frozen). A CALL result is fresh only when the
  callee does not hand back a borrow: user tasks/methods/lambdas are
  DEC-802-4; the builtins are the table below.
- An immutable PARAMETER is frozen under both readings (it is neither a
  fresh value nor a view into a `mut` root the task owns): the caller's
  value is the caller's.
- A fresh spine can still hold frozen MEMBERS: `ys.copy()` of a frozen
  `List[List[int]]`, `[ys]`, `Box(ys)`, `xs[:]`, `d.values()`, a
  comprehension over a frozen iterable. That value is **interior-frozen**,
  and so is a `mut` local after a frozen value was stored into it
  (`zs.append(ys)`, `zs[i] = ys`, `m.f = ys`, `d[k] = ys`, `s.add(ys)`). A
  value whose type has no mutable-typed member is never interior-frozen
  (`ys.copy()` of a `List[int]` is simply fresh), which is the line between
  "`.copy()` suffices" and "use `.deepcopy()`".

**Builtins that hand back a borrow** (`tc_expr_frozen` reads this table by
call kind; a builtin not in it returns a fresh value). "depth" is how the
result relates to its receiver r:

| builtin | result |
|---|---|
| `d.get(k, default)` | an element of r OR the default: frozen if r is frozen or interior-frozen (r's members are at depth 1), or if the default is frozen (the conditional rule) |
| `xs.pop()` | an element of r: frozen if r is frozen or interior-frozen (r's members are at depth 1) |
| `t.reshape[...]()`, `t.transpose()`, `t.slice[...]()`, an Array's row range `t[lo:hi]` | a view of r's block: frozen iff r is (#1721: a row range is also a link of the place chain, so a store or a `parallel for` write through it is one through r) |
| `d.values()`, `d.keys()`, `xs[a:b]`, `sorted(xs)`-like list builders | a fresh spine of r's members: interior-frozen iff r is frozen or interior-frozen and the member type is mutable-typed |
| a `for` over any of these, or over a call | the loop variable inherits the result's answer at depth 1 |

The census probe treated `pop()` and every user call as fresh, so it
UNDER-counts rows 8, 12 and 14 (section 3). Every builtin that takes a
fallback value (today only `get`) answers for the fallback too.

**Binding- vs owner-rooted (DEC-802-3).** Literally, "reachable from an
immutable binding" makes EVERY immutable alias frozen, including one of a
mutably-owned value: `tmp: Item = items[0]` inside a task whose `items` is
`mut` (the swap idiom in `15_sync_calls...forwarded_mut_sort_declines`), or
`for row in grid` over a `mut grid`. OWNER-rooted asks who OWNS the value
instead: an immutable binding of a fresh value owns it (frozen); an
immutable binding of a chain into a mutable root is a read-only VIEW that
stays unfrozen (it still cannot be mutated through directly: today's rule);
a `for`/match binding inherits its iterable's/subject's root. Census delta:
corpus 288 -> 274 eager sites, the `copy`/`deepcopy`-remedy class 15 -> 4
edits, D7 (the swap) disappears. Recommended: owner-rooted, it is what
"value flow" means and it never refuses a program that mutates only what it
owns.

### 1.4 The doors

| door | refused when | remedy the message offers |
|---|---|---|
| D1 `mut x = e` / D2 `x = e` into a `mut` x | e frozen (see DEC-802-2 for WHEN) | `mut` at e's origin; `e.copy()` (or `.deepcopy()` if e's type has mutable-typed members) |
| D3 argument to a `mut` parameter (task, method, protocol slot; keyword args too) | the argument frozen, or interior-frozen with mutable-typed members | as D1; for an interior-frozen one, `.deepcopy()` |
| D3f an argument to a call through a FUNCTION VALUE (`f = grow; f(ys)`) | today's function types carry no parameter mutability, so the checker cannot see the `mut`: DEC-802-8 | as D3 |
| D4 receiver of a `mut self` method | receiver frozen (or interior-frozen and reached at depth >= 1) | as D1 |
| D4d a method whose body mutates `self` | its receiver is not `mut self` | declare `def m(mut self)` |
| D5 in-place mutation at depth >= 1 of an interior-frozen `mut` local (`a[0].append(1)`, `a.f.g = 1`, `a[0].bump()`) | always | `mut` at the original's origin, or `.deepcopy()` |
| D6 store of a frozen value into a place rooted at a `mut` LOCAL (`xs.extend(src)` and a Set's `update` / in-place `|=` `^=` store each element of `src`) | not refused: the local becomes interior-frozen; refused when another binding shares the stored-into object (`mut ws = zs; ws.append(ys); zs[0].append(5)`, or `mut l = b.xs; l.append(ys)`): DEC-802-9 (b), M5 | `mut` at the stored value's origin, or store a `.copy()` / `.deepcopy()` |
| D7 store of a frozen value into a place rooted at a PARAMETER or `self` | always (the caller's object cannot carry the fact) | `mut` at the origin, or `.copy()`/`.deepcopy()` |
| D9 a call through which the callee may alias `mut` arguments: two `mut` positions (a `mut self` receiver counts) where one's type can hold the other's or a member of it; a call through a function value with a `mut` position, or binding an argument whose type reaches one | not refused: the held argument's roots (every `mut` argument's, for a function value) are marked shared, so DEC-802-9 (b) refuses a later frozen store into them | as DEC-802-9 (b) |
| D8 `return e` / `yield e` / `fail e` (an error struct is mutable-typed; the caller's match binding receives it), e frozen or interior-frozen through a parameter, `self` or a lambda's CAPTURE | not refused (DEC-802-4 (b), M6): the CALL's result is frozen / interior-frozen / shared as the arguments it may return are, so D1-D7 refuse at the caller | as D1 |
| D11 a Dict key or Set element inserted (index store, `add`, `setdefault`, literal, comprehension, `set(xs)`, `update`) | a binding the key may share is not frozen (#1405); every read-out of a key is frozen, so D1-D7 refuse there | drop the `mut` at the origin, or insert a `.copy()` / `.deepcopy()` |
| D10 an element of a call of a GENERATOR whose `yield` may share an object one of its immutable locals owns (`for q in gen()`, a comprehension over it, the collected `List[T]`) | not refused: the elements are frozen to the consumer (#1338), so D1-D7 refuse there | mutate it in the generator before the yield, or a `.copy()` / `.deepcopy()` |

Not doors: a spawn argument (E1 COPIES; a `mut` parameter of a spawned task
gets its own copy), an `await` result, a select capture, a channel element
(all COPY), a `parallel for` result (immutable). The pfor outer-write rule
(`reject_parallel_outer_write`) runs before all of these, unchanged.

### 1.5 `mut self`

`def m(self)` binds an immutable `self` (today: implicitly mutable,
typecheck_decl.c `bool mutable = ... (i == 0 || p->flag)`; the change is
that one term). Inside it every mutation through `self` is refused by the
ordinary rule, as is calling a `mut self` method through `self` and passing
`self` or a field of it to a `mut` parameter. At a call, the receiver of a
`mut self` method is mutated (check_mutation_root on the receiver), so an
immutable receiver is refused with today's message and a frozen one with
the new one. Protocols already carry receiver mutability in the slot
signature (README "Protocols": a `mut self` method satisfies only a `mut
self` slot), so a protocol-typed receiver reads the SLOT, not every
satisfier. An enum's `self` stays never-`mut` (DEC-68-1); `__setitem__`
already demands a `mut` receiver; the read-only dunders already refuse
`mut self` (gitea #402). Follow-up simplification (not a slice): the
dunder walk's transitive "calls a method that mutates its receiver" arm
and the C backend's receiver proof can read the declared flag.

### 1.6 The diagnostics

`mut` first, the copy second, naming the ORIGIN (the root binding, its
declaration line), never the alias:

- local origin: `cannot bind 'ys' to mutable 'a': 'ys' is immutable and
  'a' would mutate it; declare it 'mut ys' (line 14) to mutate it in place,
  or bind 'ys.copy()' to mutate an independent copy`
- parameter origin: `... declare the parameter 'mut ys: List[int]' ...`
- `self` origin: `... declare the method 'def bump(mut self)' ...`
- `for`/match origin: the message names the iterable's / subject's root
  (`'row' is an element of immutable 'grid' (line 3)`), whose declaration
  is the one to make `mut`.
- nested (the value's type has mutable-typed members): `.deepcopy()` in
  place of `.copy()`.
- D5: `cannot mutate 'a[0]': 'a' is a shallow copy of immutable 'ys' (line
  9) and still shares its elements; declare 'mut ys' to mutate them in
  place, or bind 'ys.deepcopy()'`.

All `VELO_ERROR_LANG_TYPE`, from the one checker, so both backends refuse
identically (codegen-parity and `test_lang_parity` unchanged).

### 1.7 How the checker knows (the flow facts)

Two rows in `TC_FLOW_FACTS` plus a companion (column meanings:
typecheck_flow.h):

```
X(bool,     frozen,          either, yes, define, freezes, either, keep)
X(bool,     interior_frozen, either, yes, define, freezes, either, keep)
X(const velo_ast_node_t *, frozen_origin, with, no, define, freezes, with, keep)
```

- `join either`: frozen on ANY path is frozen past the join (the S5 lesson,
  docs/checker-flow-design.md / gitea #761: an immutability fact joins
  toward "more restricted", order-independently).
- `weakens yes`: a loop body that stores a frozen value into a local
  re-checks from the head, so a mutation EARLIER in the body (on the next
  iteration) is refused too (the S2 fixpoint drives this).
- `rebind freezes` (NEW token), specified like `owns`: the rebind macros see
  only `tc_rebind_t`, never the right-hand side, so `tc_rebind_t` gains
  `frozen`, `interior_frozen` and `origin` fields that the SITE computes
  with `tc_expr_frozen` before calling `flow_rebind`. `fixed`/`inferred`
  copy all three (the companion included, so the message never names a
  stale origin); `define` resets them and the setter sets them afterwards
  (the `sym_set_owns_handle` pattern); a bare `write` (the pre-arm event
  for every write, `+=` included, typecheck_stmt.c ~686) leaves them
  untouched, so `a += [ys]` cannot clear `interior_frozen`.
- `defer_exit either` (NEW token, the OR twin of `both`): a defer body runs
  at scope exit, after the code that follows it, so the state past the
  defer must be "frozen if either the entry or the body says so"; `keep`
  would let a body that rebinds the name to a fresh value unfreeze the code
  that runs BEFORE the body.
- A store into a `mut` local (D6) ORs `interior_frozen` in through a setter
  (`sym_set_interior_frozen`), not a rebind.
- The table header (typecheck_flow.h) lists the C types the table expands
  (`type_t`, `bool`, `uint32_t`, `int`); the companion adds a node pointer,
  so the header and its FACTS list are updated in the same slice.

`tc_expr_frozen(tc, e, depth)` is the ONE predicate (pattern:
`velo_async_needs_regions`), its doxygen listing every reader: the D1/D2
binding sites (check_assign_target), the D3 argument binder (the shared
`velo_ast_bind_call` result, so keyword and default arguments are covered),
check_mutation_root (D4/D5, with the mutated object's depth: an
element/field assignment mutates `target->a`, a container mutator or a
receiver mutates the argument itself — the two call shapes pass different
depths, so they must not share an inline copy), the D7 store sites, and
D8. Under owner-rooted (DEC-802-3) an immutable binding's `frozen` is its
right-hand side's answer (a fresh value: true); under binding-rooted it is
`!mutable` for a mutable-typed binding and no new fact is needed for depth
0.

## 2. `.copy()` and `.deepcopy()`

### 2.1 Spelling

`xs.copy()` and `xs.deepcopy()`: methods, because R11 puts container ops on
methods; Python's own spellings (`list.copy`, `copy.deepcopy`), which R3
keeps ("borrowed names keep their borrowed spelling": `deepcopy`, one
word). Reached through the method rewrite (`node->flag`), as `append`/`pop`
are, never a free function a user can call by name. No corpus or stdlib
declaration is named `copy` or `deepcopy` (grep: `copysign`, `copy_row`,
`copy_strs` only); a struct method of either name becomes a checker error
naming the builtin (DEC-802-5).

| type | `.copy()` | `.deepcopy()` |
|---|---|---|
| `List[T]` / `Dict[K, V]` / `Set[T]` | new spine, members shared | everything mutable-typed re-minted |
| struct, sum, protocol value | new record, fields shared (a sum/protocol keeps its tag: the VM's cell, native's `velo_cgproto` {tag, obj}) | deep |
| tuple | refused (`a tuple is immutable; .copy() would return the same value`) | deep (a `Tuple[List[int], int]` position) |
| `Array` / `Tensor` | a new block (the elements are dtype scalars, so shallow = deep; a view is materialized) | the same |
| `str`, `bytes`, scalars, enums, handles | refused (immutable / not copyable) | refused |

### 2.2 Shallow: reuse the slice and the container dups

- VM: a `List` copy is the existing full-range SLICE
  (`velo_lang_list_copy_into`); `Dict`/`Set`/struct need a spine-only copy
  each (no existing helper is shallow; the deep copier must not be bent into
  one). Small, one per kind, beside the deep arms in vm.c.
- Native: a `List` copy is the emitted `xs[:]` lowering; a scalar/str-element
  container is `container_dup_fn` (shallow and deep coincide there); a
  pointer-element container needs a slot-copy dup (the scalar dups with a
  pointer element width); a struct is a field memcpy of the record
  (`velo_lang_struct_layout_memcpyable` is the VM-side model).

### 2.3 Deep: reuse the crossing copier

- VM: `lang_value_deepcopy` / `lang_cell_deepcopy` (vm.c ~2434), with a
  fresh `cow_map_t` (the seen map: shared substructure stays shared, a
  cycle resolves to its copy), into the CURRENT task's pools (not a crossing
  region: the copy lives where the task's other locals live).
- Native: the per-shape crossing copies `arg_copy_kind_t` names
  (codegen_internal.h: `velo_cguser_copy_<T>`, `<pfx><S>__rec` with the
  `velo_cgseen_*` map, `velo_cgproto_copy`, `velo_cgarray_copy`,
  `velo_cgclosure_copy_<m>`, `velo_cgtupN_*_copy`), allocated in the task's
  own arena. `byref_copy_kind` already picks the helper from the type; the
  slice adds an emitter arm, not a copier.

**What `.deepcopy()` does with each member (DEC-802-6)** — the crossing
table's MEMBER column (`velo_lang_crossing_member`, crossing.c
`member_copied`) already answers "what does a deep copy do to a nested
value" per edge. A deep copy inside one task behaves like E1 (spawn
argument): compound COPY; `str`/`bytes`/`range`/`None` SHARE (immutable);
scalars/enums/chars by value; `Chan` and futures SHARE (a conduit cell; the
same task keeps owning it, so the E5-E7 "dies with its minting task"
refusal does not apply); function values COPY by capture layout (gitea #567
S4); an `@extern` handle has no cell of its own: it rides the STRUCT row
(COPY), whose copy is the pointer by value (crossing.c ~79-87,
`velo_lang_type_is_extern_handle`; the foreign library owns the object); `File`/`Socket` REFUSED (single
owner). Recommendation: add an edge row `VELO_LANG_CROSS_DEEPCOPY` whose
member column returns E1's cells, so the copier, the checker and native read
one table; the checker refuses `.deepcopy()` of a type that reaches a
File/Socket through `tc_type_cross_refused`'s reach walk (typecheck_annot.c)
on that edge (the #713 reach walk), and behind a protocol value the VM's
run-time refusal stays (the documented DEC-741 (a) residue, crossing.c
~131).

**Array aliasing (DEC-802-7).** `lang_value_deepcopy`'s ARRAY arm is
WAS not map-threaded (two fields aliasing one array became two arrays, natively
too); inside one task with `mut` that is observable (`p.a[0] = 1`, then read
`p.b[0]`). LANDED in M2: the seen map is threaded through the ARRAY arm on
BOTH backends, so the spawn-argument / result / capture crossings now also
deliver two fields aliasing one Array as one Array.

### 2.4 One copy generator (gitea #832, as built)

Native had four copiers, each with its own "which shapes can I copy"
predicate: #764's `velo_cgnc_` (nested tuple container positions, captures),
#817's `velo_cgdc_` (`.deepcopy()`), the per-struct `__rec` workers, and the
container dups (runtime `velo_cg{list,dict}_*_dup`, the emitted
`<pfx><S>__rec` containers of structs). Every new shape needed a widening in
several of them (#790, #819, #820). Now:

- **One generator** (codegen_copy.c): `velo_cgdc_<token>(arena, src, seen)`
  per C-distinct container shape, keyed by the TYPE and a MODE. The body is
  the flat runtime dup recorded in the seen map, then each by-reference slot
  replaced through the SAME map: an inner minted container, a container of
  structs (`<pfx><S>__rec`), a tuple (its shape's `_copy__rec` + `_new`), a
  Dict's str value. `velo_cgnc_` is gone (tuple positions and captures name
  the generator's helper); the List / Dict `<pfx><S>__rec` bodies are the
  generator's loop shape (a struct Set keeps its hashed rebuild).
- **Modes.** DEEP (`.deepcopy()`, the task's own arena: an immutable str
  Dict value or all-leaf tuple stays shared) and CROSSING (spawn / await /
  channel / capture region: every by-reference slot re-minted). SHALLOW
  (`.copy()`) is the flat dup and mints nothing. The token names the BODY, so
  `Dict[str, List[int]]` is one helper in both modes, `Dict[str, str]` two.
- **One admission** (`cg_container_copy_kind`, codegen_cross.c): the flat
  mechanism first (`container_crosses_boundary_ok` + `byref_copy_kind`),
  then `cg_copy_minted_ok`. Every copying container cell (E1, E2, E5, E7 in
  CROSSING mode, `.deepcopy()` in DEEP) and the await-result fulfill read
  it; a capture reads the same order. A shape a flat dup copies keeps that
  dup, so a program whose copies were native before emits the same C up to
  the copy helpers' names and bodies.
- **Widened by it:** `Dict[K, str]` crossings (#819); bare containers of
  containers at spawn / await / channel / capture; containers of containers
  of structs (`List[List[S]]`, `Dict[str, List[S]]`) for `.deepcopy()` and
  the crossings (#820); containers of tuples (`List[Tuple[int, str]]`
  crossings, `List[Tuple[List[int], int]]` everywhere; #820's tuple element,
  #790's `List[Tuple]` spawn argument). Aliases stay aliases (DEC-802-7).
- **Struct fields and tuple slots (#843).** A struct FIELD whose type is a
  minted shape reaching no struct / sum / function / Array
  (`cg_copy_minted_field_ok`, a pure type walk so the struct admission
  cannot recurse into itself) is boundary-copyable: the struct's
  map-threaded worker defines the CROSSING helper ahead of its body and
  threads its own map, so two fields holding one inner container keep it
  one. A minted shape's tuple slot may hold a non-generic boundary-copyable
  struct (`cp_tuple_struct`); the shape reaching it makes the struct a graph
  node (`cp_shape_reaches_struct`), so the tuple's `_copy__rec` copies it
  through its `__rec` on the shape's map. The struct's copy is forward-
  declared beside the tuple typedefs, so no emit reordering was needed.
- **Per-instantiation copies.** `struct_copy_emitted_insts` is the one
  answer to "which instantiations get a copy fn": a multi generic not
  copyable as a whole still emits the instantiations that are (an enclosing
  struct names its field's instantiation alone; #840 was the undeclared
  `__rec` this left).
- **Cached candidates.** `cg_copy_shapes_build` records the program-level
  sites once, after the spawn graph and unbound (each `.deepcopy()`
  receiver, capture, task / method decl, channel-typed node, types kept
  UNRESOLVED); every query resolves them under its own binding, so the list
  answers exactly what the per-query walk did (corpus: identical C). The
  graph-node test asks it once per struct query; emission on the largest
  programs is ~13% faster than #832 S1.
- **One per-value copy (#843 S3).** `cg_copy_value_push` (codegen_copy.c)
  is the one table every copy body reads per value: a struct worker's
  fields (every arm, the worker's own map through `velo_cgseen_get` /
  `_put` like a minted helper), a closure record's captures and a tuple
  shape's `_copy` / `_copy__rec` positions (the inline seen-map wrap is
  gone). `cg_copy_value_define` defines a minted helper a value names
  ahead of the body. The struct copy's SHAPE (flat vs map-threaded worker,
  struct_is_graph_node) and the tuple's position filter (which positions a
  shape deep-copies) stay with their emitters.
- **Sum / function / Array slots (#843 S3).** A minted shape's slot may be
  a sum / protocol (the cell re-minted around `velo_cgproto_copy__rec`,
  `cgproto_elem_type_crosses_boundary_ok`), a function value
  (`velo_cgclosure_copy_<m>__rec`, `fn_sig_crosses_boundary_ok`) or an
  Array (`velo_cgarray_copy__rec`), all on the shape's map: `List[List[
  Shape]]`, `Dict[str, List[F]]`, `List[List[Array[F32, 2]]]` at
  `.deepcopy()`, the crossings, captures and inside a struct FIELD (the
  field walk asks the inner container of sums / functions / Arrays on the
  struct admission's own stack, as it asks a container of structs; the
  shape-only token never re-enters the admission).
  `program_copy_minted_reaches_cgproto` latches `velo_cgproto_copy__rec`.
  A `.deepcopy()` receiver mints only when no flat dup copies it (the
  admission's order), so a flat receiver no longer emits an unused helper.
- **Runtime leaves, by design.** `velo_cg{list,dict_si,dict_ii}_proto_dup`
  (one per element KIND, emitted once a sum crosses), `<pfx>_fn_dup_<m>`
  (one per signature, in the forward block every tuple / struct copy
  precedes) and the cgarray.h dups are the generator's flat dups, as
  `velo_cglist_i64_dup` is: a minted helper names them, it does not replace
  them. A struct Set keeps its hashed rebuild (the copy must re-hash under
  the copied keys, not slot-replace).
- **Tuple slots (#843).** A tuple FIELD (`cg_copy_tuple_field_ok`, under the
  instantiation's bind, on the admission's cycle-guard stack) and a minted
  shape's tuple slot (`cp_tuple_copies`) may hold a struct, a generic
  struct, a sum / protocol or a function value; the shape's `_copy__rec`
  copies each on the holder's map, so the holder (`struct_has_container_field`)
  and a struct position (`cp_tuple_reaches_struct`) are graph nodes. A tuple
  shape's buffered name now covers every position (`tup_pos_token_buf`:
  `p_<Name>` for a sum, the instantiation suffix for a generic), so a List /
  Dict / result of a tuple with a function position lowers too. A shape's
  `_copy` exists whether or not it crosses, so a sum position anywhere latches
  `program_needs_proto_copy`; a sum with no copy stays raw and
  `tuple_ref_positions_cross_ok` refuses its crossing.
- **Generic elements (#843).** `List[G[int]]`, `Dict[str, G[int]]` and every
  nesting of them are minted per instantiation (`CP_SLOT_GSTRUCT`): the
  helper calls `velo_cguser_copy_G[___G___int]__rec` directly, so no
  `<pfx><S>__rec` exists for a generic (that family is named by the decl).
  A shape reaching the struct makes it a graph node.
- **Still not admitted:** a tuple position holding a container of structs
  (`Tuple[List[P], int]`), two aliasable positions in a BARE tuple crossing
  (`_copy` runs no shared map), a Set of a generic struct, an Array tuple
  position (a checker refusal), and a generic's tuple field whose positions
  agree under an instantiation (`Tuple[T, str]` at `T = str`,
  `tuple_turns_uniform`): the value is a uniform tuple, which that field's
  by-value shape cannot hold; a tuple the checker calls uniform over mixed
  instantiations (`Tuple[G[str], G[int]]`); a generic instantiation no value
  observes (`W(1, [])` for `g: List[G[List[T]]]`) or a second instantiation
  behind one C name (`G[List[P]]` beside `G[List[int]]`; the mangling erases a
  container's element, only the first is minted, `struct_inst_minted`), a
  polymorphic recursion (`r: List[R[Box[T]]]`; the cycle guard keys on the
  instantiation, so the unminted next level declines). Copies
  are minted per observed instantiation; one per distinct shape is the
  widening.
- **One substitution (#843).** A bind's target is always `tsubst_deep`'s
  fully substituted type (`struct_inst_subst`), and a shape, a field's
  instantiation and a copied value's type are read the same way: an argument
  naming a variable would resolve against the wrong bind (`L[T]`'s T under
  L's own) or define the variable by itself. An argument still open after it
  gets no bind, so its asker declines.
- **Struct fields reaching structs (#843).** A field whose minted shape
  holds a container of structs (`List[List[S]]`, `Dict[str, List[S]]`,
  a struct reaching itself through `List[List[T]]`) is admitted by the
  path-threaded `cg_copy_minted_field_ok`: the inner container of structs
  asks its struct on the struct admission's own cycle-guard stack
  (`container_crosses_boundary_path_ok`), so a self-reaching struct
  terminates. `cg_copy_minted_field_reaches_struct` makes the inner struct a
  ref target (its `__rec` exists) and emits its `<pfx><S>__rec`.

## 3. Census

**Artifacts (durable, committed beside this doc): `docs/mutability-census/`**
— `probe.patch` (the throwaway probe as a diff against 3ad0b0eb; apply it
to a SCRATCH COPY, never the tree), `classify.py` (the counting, run from
the repo root over the probe's raw logs), `sites-binding.tsv` /
`sites-owner.tsv` (every site, deduplicated and attributed: bucket, module,
line, door, origin kind, origin read later, origin, declaration),
`verdicts-new-refusals-binding-eager.tsv` (the 403 newly refused programs
and their door), and the probe programs (`*.velo.txt`: p is the brief's;
doors, doors2, gen, lam are this round's). The raw logs and the scratch
copy lived under `/var/tmp/velo-scratch/` and are EPHEMERAL. Section 3's
tables reproduce from the committed files alone, from the repo root:
`python3 -I docs/mutability-census/classify.py
docs/mutability-census/sites-owner.tsv` (or `sites-binding.tsv`).

**Method.** A THROWAWAY post-pass (`tc_mutprobe`, appended to
typecheck_dunder.c in a scratch copy, run after `tc_check_dunder_readonly`;
never built into the tree: kept only as `probe.patch`) walks every task and method body in source order with a
name -> {declared `mut`, frozen, interior-frozen, origin kind} table,
reading the recording check's stamped types, `resolved_decl` and call kinds,
and reusing the dunder walk (`ro_enter`) for "does this method mutate its
receiver". `VELO_MUTPROBE=fail` refuses at the first door (verdict census);
`=report` logs every site; `VELO_MUTPROBE_OWNER=1` switches to owner-rooted.
`tools/checker_verdict_census.sh` (caged, -j4, through `ladder_wait.sh`) ran
it over the 6763-program corpus; each of the 34 stdlib modules was checked
alone too. The probe is approximate where noted (function-scoped names, a
call result treated as fresh); it is a census, not the implementation.
Sites inside the stdlib's procedural-macro code (autograd/elementwise
helpers that the macro check reports against the user's file) are
attributed to the stdlib by declaration name and line range.

**Verdicts (binding-rooted, eager = the literal ruling).** base: 4932
accepted / 1831 rejected; probe: 4529 / 2234. 484 changed rows: 403 newly
refused programs (81 were rejected anyway, by a later pass) — of which 2
rows were the probe binary being relinked mid-run (`Permission denied`,
noise). The 403 cluster on four STDLIB sites: `http.serve_resource`'s
`mut r: Resource = template` (130 programs), procedural-macro code
re-binding an `ast` parameter (`mut count_expr: Expr = n`,
`mut ext: List[Expr] = t.extents`; 121 programs), `datasets`' `cols =
fields` into a `mut` name (29), `httpclient.request_bytes`' `pgood`/`tgood`
captures (10), then `mut self` methods (random, json, cuda, sqlparse) and
the corpus's own sites.

**Sites by door** (unique sites; corpus = examples, apps-velo, modules,
tests; programs = split `@case`s / files):

| door | corpus binding | corpus owner | stdlib binding | stdlib owner |
|---|---|---|---|---|
| D1 eager (`1`/`1n`: flat/nested) | 19 / 18 | 17 / 16 | 1 / 6 | 1 / 6 |
| D2 eager (`2`/`2n`) | 4 / 6 | 1 / 3 | 1 / 3 | 1 / 0 |
| D1/D2 lazy (alias then mutated in place; D1 + D2) | 26 + 1 | 23 + 0 | 1 + 0 | 1 + 0 |
| D3 `mut` parameter | 17 | 17 | 0 | 0 |
| D4 receiver (sites) | 180 (33 programs) | 177 | 16 (json, one `w` param x2) | 16 |
| D4d needs `mut self` (methods) | 42 (38 programs) | 42 | 52 (json 31, sqlparse 15, random 3, cuda 3) | 52 |
| D5 inner mutation of a shallow copy | 1 | 1 | 0 | 0 |
| D7 store into a parameter's object | 1 (the swap idiom) | 0 | 0 | 0 |
| D8 return/yield through a param/`self` | 55 | 55 | 20 | 20 |

Totals (D8 excluded, DEC-802-4): eager binding: corpus 288 sites / 100
programs, stdlib 79 sites / 10 modules; eager owner: 274 / 91 and 76 / 9;
lazy binding: 268 / 88 and 69 / 5; **lazy owner (recommended): 260 / 83 and
69 / 5**.

**Natural migration** (eager binding sites, classified by the origin's
kind: a local -> `mut` at the origin; a parameter -> `mut` on the
parameter; `self` -> `mut self`; a `for`/match binding -> a copy, since
there is no declaration to make `mut`; nested -> `.deepcopy()`), counted as
EDITS (one per declaration to change):

| remedy | corpus edits (programs) | stdlib edits |
|---|---|---|
| `mut` at a local origin | 57 (43) | 2 |
| `mut` on a parameter | 42 (35) | 7 |
| `mut self` on a method | 42 (38) | 52 |
| `.copy()` | 7 (6) | 0 |
| `.deepcopy()` | 8 (5) | 3 |

The copy remedies under each of the four variants (corpus edits; stdlib
has none under any lazy variant): eager binding `.copy()` 7 /
`.deepcopy()` 8; eager owner 1 / 3; lazy binding and lazy owner: the lazy
rows are refused at the mutation, whose natural remedy the probe did not
classify — of the 27 / 23 lazy D1/D2 sites all but D5's one are `mut` at a
local or parameter origin by their eager row. Total lazy edit units: 137
(binding) / 130 (owner) corpus, 55 stdlib.

Under the recommended rule the stdlib needs 55 edits: `mut self` on 52
methods (sqlparse has two `_advance`, one per struct), `mut w` on json's `_write_value`/`_write_member`, `mut template` on
`http.serve_resource`; every other stdlib site is a `mut` name that is only
RE-BOUND (accepted by the lazy rule). Programs that would need `.deepcopy()`:
1 under the lazy rule (`10_macros proto_selfsat_cycle_crosses`, where `mut
a = A(empty); a.kids.append(p)` really does append to the immutable `empty`:
its natural fix is `mut empty`), at most 5 under the eager binding-rooted
rule (2 eager owner-rooted). `.copy()` is the natural fix for 1 eager-owner
edit (7 eager-binding).
Most corpus sites are tests that PIN aliasing on purpose (the
tuple-position crossing and sync-call receiver cases): their fix is `mut`
on the origin, and their expected output stays.

**D8, unmeasured as refusals.** 75 `return`/`yield` sites hand back a value
reached through an immutable parameter or `self`: `path.parent(p)`,
`path.with_suffix(p)`, `argparse` `rest(self)`, `sqlparse._cur(self)`,
ten autograd/six elementwise macro helpers returning their `ast` argument,
50+5 in the corpus. Refusing the RETURN (DEC-802-4 option c) would refuse
all 75; the recommended inferred fact refuses only a caller that binds such
a result `mut` while passing a frozen argument, which the probe (call
results = fresh) did not count. For the same reason the census UNDER-counts
rows 12-14 of 1.1 (a lambda returning a capture, a call through a function
value, `pop()`): it counted none of them.

## 4. Decisions

- **DEC-802-1 (RULED 2026-10-24):** shallow `.copy()` with the D5
  interior rule, plus deep `.deepcopy()`.
- **DEC-802-2: refuse at the binding (eager) or at the first mutation
  through the alias (lazy)?** The ruling's text refuses the flow INTO a
  `mut` binding. But `mut` is not required to RE-BIND a name (README:
  rebinding is always allowed), and the corpus/stdlib routinely declare a
  re-bound-only name `mut` (`mut count_expr: Expr = n` then `count_expr =
  Ident(...)`). Eager refuses those (stdlib: 10 sites, 160 corpus programs
  fail only through them); lazy refuses the same programs that can actually mutate a
  frozen value, at the mutation, naming the origin. Lazy = `frozen` on a
  `mut` binding is allowed and checked by check_mutation_root. Recommend:
  **lazy**. (If eager is kept, the stdlib edits grow to 10 more, plus a
  "superfluous `mut`" migration.)
- **DEC-802-3: binding- or owner-rooted (1.3)?** Recommend **owner**: it
  admits the swap idiom and `for`/match views of a `mut` container, and
  removes the copy-only remedy class almost entirely.
- **DEC-802-4: the return/yield/fail door.** (a) Accept: a call result is
  fresh (documented hole: `mut a = ident(ys)`, a generator yielding a
  parameter's elements, a lambda returning its capture). (b) Infer a
  per-task/method/lambda `returns_borrow` fact WITH A DEPTH (the
  return-type inference fixpoint already visits every return): which
  parameter or CAPTURE the result may borrow, and whether the result itself
  (depth 0: `return xs`) or only its members (depth 1: `mut z = []`,
  `z.append(p)`, `return z`) are shared; `return`, `yield` and `fail` (an
  error struct reaches the caller's match binding) all feed it. A call's
  result is then frozen / interior-frozen iff the matching argument (or
  the captured binding) is frozen. (c) Refuse returning a borrow (75
  sites, including every AST-transforming macro helper). Recommend **(b)**,
  its own slice after M4; until then (a) with the hole documented.
- **DEC-802-5: which types get which copy (2.1)?** Recommend the table in
  2.1: containers, structs, sums/protocols both; tuples `.deepcopy()` only;
  Array both (identical); a user method named `copy`/`deepcopy` refused.
  Why refused rather than shadowing (as a user `append` shadows through the
  method rewrite): every diagnostic of this design PROPOSES `.copy()` /
  `.deepcopy()`, so the name must mean the builtin on every type the
  message can name; a user method that did something else would make the
  checker's advice wrong. Zero declarations are affected.
- **DEC-802-6: `.deepcopy()`'s member behaviour (2.3)?** Recommend the new
  `VELO_LANG_CROSS_DEEPCOPY` row with E1's member cells; File/Socket a
  compile-time refusal; Chan/future/`@extern` handles shared.
- **DEC-802-7: Array identity in `.deepcopy()` (2.3)?** Recommend threading
  the seen map through the ARRAY arm, both backends, in M2.
- **DEC-802-8: calls through a function value (D3f).** A function type
  `(List[int]) -> None` records no parameter mutability, so `f = grow;
  f(ys)` mutates `ys` unseen (1.1 row 13). (a) The function type carries
  per-parameter mutability: `(mut List[int]) -> None` is a different type,
  a task with a `mut` parameter is only assignable to it, and a call
  through it is an ordinary D3. (b) Refuse binding a task/method with a
  `mut` parameter to a function value. (c) Treat EVERY mutable-typed
  argument of a call through a function value as D3 (over-refuses read-only
  callees). Recommend **(a)**: it is the protocol-slot rule (receiver
  mutability is part of the signature) applied to parameters; part of M4.
  Precisions for (a): VARIANCE — a task whose parameter is NOT `mut` is
  accepted where `(mut List[int]) -> None` is expected (contravariant: a
  callee that promises not to mutate is safe where mutation is allowed),
  never the reverse; unlike protocol satisfiers, which stay disjoint.
  LAMBDAS — a lambda's parameter inferred from an expected `(mut T) -> R`
  is itself `mut`, so `f: (mut List[int]) -> None = lambda xs:
  xs.append(1)` is accepted. IDENTITY — if `mut` joins function-type
  identity, M4 checks that the shared `velo_lang_type_t` interner and
  native's closure naming (`velo_cgclosure_copy_<m>`) do not fork two names
  for one ABI (an erased flag, like a refinement's, is the safe default).
- **DEC-802-9: `mut` locals that alias each other under D6.** The
  `interior_frozen` setter marks the store's ROOT binding only; another
  `mut` binding of the same object (`mut ws = zs`, `mut l = b.xs`) stays
  unmarked, and `zs[0].append(5)` then mutates the stored frozen value.
  (a) Track an alias set per `mut` binding (bound from a chain of another
  `mut` binding) and taint the whole set, joined `either`. (b) Refuse a D6
  store whose root is itself an alias of another `mut` binding (or of a
  chain into one), proposing `.copy()`/`.deepcopy()` of the stored value.
  Recommend **(b)** for M5 (local, no alias sets; the census found 1 D5
  site, so the refusal surface is tiny), with a probe count of (b)'s
  refusals in M5's own census before it lands. **RULED (b)** (2026-10-24,
  with DEC-802-2..9), built in M5: a binding marks every binding its value
  reaches `shared` (its own object) or `members_shared` (an object below
  it), and so does a store of a value that reaches one (and a lambda's
  capture); a store of a frozen value into such an object is refused. The
  marks are local per name and conservative (they never clear except on
  the marked name's own rebinding).

## 5. Slice plan

| slice | what | model | needs |
|---|---|---|---|
| M1 (#808) — **LANDED** (2026-10-24) | `.copy()`: checker arm (method rewrite, the 2.1 table, a struct method named `copy` refused), VM spine copies, native lowering (slice / dup / record memcpy), codegen-parity pins per type incl. "the copy is independent at depth 0 and shares at depth 1", docs, and the name's adjudication line in docs/lang/naming.md (R3 borrowed spelling, R11 method) | Sonnet | - |
| M2 (#809) — **LANDED** (2026-10-29) | `.deepcopy()`: the DEEPCOPY crossing row, reach-walk refusal, VM `lang_value_deepcopy` entry with a fresh seen map into the task's pools, native `byref_copy_kind` emitter arm in the task arena, Array seen-map threading (DEC-802-7); pins: aliases preserved (`[a, a]` stays one object), a cycle, File refused, Chan shared, a closure copied; parity-asan on every new shape; the `deepcopy` adjudication line in naming.md | Opus | - |
| M3 (LANDED, gitea #802) | `mut self`: `def m(self)` binds an immutable `self`; D4/D4d; migrate the 52 stdlib methods + 42 corpus methods and the D4 call sites (`mut` at the origin); README "Immutable by default" and "Protocols" rewritten (the "a `self` method may still append ..." sentence becomes false) | Opus | - |
| M4 — **LANDED** (2026-10-29) | the `frozen` fact + `tc_expr_frozen` (with the borrowing-builtin table of 1.3) + D1/D2/D3/D3f/D7 (lazy, owner-rooted per DEC-802-2/-3; DEC-802-8 (a)) + the diagnostics of 1.6; migrations: stdlib `mut template` (http) and `mut w` (json `serialize`), 44 corpus programs (`mut` at the origin; one `.copy()`, a `Handler` that mutates its request); census 0 changed / 28 added (the pins) | Opus | M1, M3 |
| M5 — **LANDED** (2026-10-29) | `interior_frozen` + D5 + D6 (stores taint a `mut` local) + DEC-802-9 (b) + the `.deepcopy()` proposal; holes 5, 6, 7, 14 | Opus | M2, M4 |
| M6 — **LANDED** (2026-10-29) | DEC-802-4 (b): `returns_borrow` inference and its caller rule; holes 8, 12, 11's yield | Opus | M4 |

Each slice re-runs the probe-free verdict census (`checker_verdict_census.sh`
base vs head) and lists every changed row in its commit; M3-M6 each add
typecheck rows for every door (accepted and refused), and parity pins for
the copies. No backend changes for M3-M6: the rule is the checker's, both
backends read nothing new (DEC-802-8 (a): no ABI change; the flag stays in
the checker's sig_t, never the shared type descriptor -- M4's IDENTITY
check; the one backend line is the protocol-slot mirror above).

## 6. Landing notes

**D10 landed (#1338, user ruling 2026-11-20, option (a)): what a
generator's immutable local owns reaches its consumer frozen.**
- The fact: `tc_borrow_t.yields_owned`, set by tc_note_return at a `yield e`
  (tc_t.cur_generator, the generator being checked) when e's share walk
  reaches a binding frozen or interior-frozen with an owned origin
  (tc_origin_owned: neither a parameter, the caller's object that D8 already
  answers for, nor a call's capture); an inner generator's yield origin
  counts, so `yield from` propagates. It only grows and sets borrow_changed,
  so the Pass 1.5 fixpoint settles it before the body pass; saturation
  counts every generator as owning.
- Mixed origins: a frozen fact keeps one origin, so wherever two meet
  (frozen_or, the flow join of `frozen` / `interior`, a second D6 store,
  the interior walkers' several operands through ohit_take) an OWNED one
  (tc_origin_owned: not a parameter, not a call's capture) wins over the
  first. `r = x if c else p`, a branch join, `for r in [x, p]` and `mut l =
  [x]; l.append(p)` are owned whichever operand comes first.
- Mixed depths: a binding frozen through a parameter that may instead
  HOLD an owned value (`mut r = xs if c else [p]`) keeps the owned member's
  origin (tc_bind_frozen).
- The read: `tc_callrec.gen`, the callee decl when it is a NON-generic
  generator (set by the task, method and dunder record sites; NULL for a
  function value, which a generator cannot be). gen_owns reads the
  summary's bit. call_borrow_compute answers frozen at depth >= 1 with the
  decl as origin, ahead of the summary's answer; call_borrows answers true,
  so interior_typed and members_fresh read it too.
- The message: ORIGIN_YIELD names the generator and its line, and offers
  mutating it before the yield; for a generator of another module it drops
  the line and that fix (the line would read as the consumer's file).
- A GENERIC generator (a generic task, a generic struct's generator method
  or `__iter__`, and every clone of one; #1371) is covered by ONE answer
  per generic original, read by every clone and every check of the tree.
  Its clones are checked after their callers and a backend's re-check sees
  only clones whose bodies carry the checker's dunder rewrites and macro
  expansions, so no summary off a checked body can serve. Instead
  tc_generic_gen_owns (typecheck_frozen_generic.c) walks the ORIGINAL's
  body, without types; a clone reaches its original through `mono_from`
  (set by the mono pass on a task clone, a struct clone and its methods),
  so the loader's check and the re-check walk the same body and agree by
  construction (pinned by yield_frozen_generic_rewrite_ok, whose clone body
  the checker rewrites, under assert_check_is_idempotent). The answer is
  memoized on the original (`gen_owns_stamp`). The walk is conservative,
  and walks every expression (a condition, a guard, a lambda's body, a
  scalar binding's value) for its stores. A yield is owned when it may
  share: an immutable local's object (an index or attribute read counts
  as building one: a `__getitem__` or `@property`); a global or a name the
  walk does not bind; a call result (but `.copy()`, `.deepcopy()` and
  the builtins whose result holds only their arguments, when nothing
  shadows the name: #1679's walk_shadowed); an element of an iteration that may run an
  `__iter__` (anything but a literal, a comprehension, such a builtin's
  result, a name bound only to those or annotated with a builtin container,
  or `self.<field>` of a builtin-container field); a lambda or an await.
  A store through a field, an element or a call (`a.append(c)`, a task's
  `mut` argument) passes the stored value to the target's root name. A
  meta statement or expression (a macro invocation, `@for`, `@quote`) makes
  the generator owned outright; `@if` / `@elif` arms are walked. A
  parameter, a pattern capture of one, a `mut` local built from those and
  a fresh value are not owned; a scalar-annotated name holds nothing; a
  defaulted parameter is DEFAULT, as for a non-generic generator (pinned:
  yield_frozen_generic_default_rejected / _default_passed_ok). The call
  record (tc_callrec_open's `gen_generic`, `gen_owner`) names the
  original, so a message names `wrap`, not its clone. Pinned:
  yield_frozen_generic_{rejected,copy_rejected,forward_rejected,
  method_rejected,meta_if_rejected,macro_rejected,append_rejected,
  iter_attr_rejected,iter_index_rejected,index_rejected,property_rejected,
  scalar_let_rejected,condition_rejected,lambda_rejected,guard_rejected,
  ok}; a front-end minted struct (a mock) keeps no D10 answer; the stricter answer than a
  non-generic summary's is the price of agreement (`fwd[T]` re-yielding a
  covered generator is owned whatever the callee yields).
- A parameter's DEFAULT value is fresh per call, so the generator owns it
  when the caller omits the argument: tc_origin_owned counts a PARAM with a
  default (`o->b != NULL`) as owned, but tc_origin_rank ranks it 1 below a
  local's 2 (every place two origins meet keeps the higher rank, so a yield
  sharing both is recorded as the local's). A yield that reaches only
  defaulted parameters sets `yields_default`, not `yields_owned`; gen_owns
  then freezes a call that leaves ANY defaulted argument of the generator
  out (call_omits_default reads the call's record: a slot is its parameter
  index, `self` 0), so `gen(ps)` over a defaulted `xs: List[P] = [...]`
  hands out the caller's own objects and `gen()` its default's. Pinned in
  yield_frozen_default_param_passed_ok, _omitted_rejected and
  _and_local_rejected. RESIDUE: a frozen fact keeps one origin, so which
  defaulted parameter a yield shares is not told apart; with several
  defaulted parameters, omitting any one freezes the call (exact per-slot
  freezing needs the origin set, not one origin).
- The boundary, by design (#1381): a generator yielding the elements or
  members of an ARGUMENT (`for v in d.values(): yield v`, like `each(xs)`)
  hands out the caller's own objects. A `mut` caller dict is the caller's to
  mutate through them; an immutable one stays frozen through the call (door
  D8). Pinned in yield_frozen_dict_values_ok and
  yield_frozen_dict_values_frozen_rejected.
- Coarse, soundly: a yield that shares only an owned local's MEMBERS
  (`yield p.copy()`) counts only when the element type can hold a mutable
  member (a scalar-only struct's copy is fresh: pinned in yield_frozen_ok),
  and then freezes the whole element, not just its members (`yield
  xs.copy()` of a `List[P]` refuses an `append` to the element; D8's
  interior answer would be the exact one, a second summary bit).
- Not covered, soundly: a protocol slot (its implementors may mix
  generator and plain methods, so the call collects eagerly), a function
  value (a generator cannot be one: the checker refuses it; a lambda that
  calls one is refused through its own summary), and a task returning a
  generator call's collected list (`return gen()`: the generator has
  finished, so the list it hands out is fresh).
- D4 residue (#1368): `mut b = Box(P(0)); b.x = q; b.poke()`, with `poke(mut
  self)` doing `self.x.a = None`, is now refused (a per-method `mut_below`
  summary bit, see M4's doors). OS-6b's tc_unprove_fields at `yield` is kept
  for the shapes the summary does not judge (a protocol slot).
- Census: the per-file corpus sweep (950 files) and a per-case sweep of
  every `@case` holding a `yield` (510): no corpus program newly refused
  (the first, call-wide cut refused 2 corpus sites and `enumerate` over a
  `mut` list; ruled out). Pins: tests/lang_cases/typecheck/yield_frozen.velo
  (18 refusals: every consumer form, a forward delegation chain, the
  mixed-origin and mixed-depth shapes; the mixed-depth message outside a
  generator still naming the parameter; accepted cases with `enumerate`, a
  fresh temporary, a scalar-only struct's `.copy()`, a `mut` local, a
  parameter's elements, and the generic residue), codegen
  `yield_frozen_twins` (parity and parity-asan clean) and
  `yield_frozen_generic_struct_vm` (a generic struct's generator method
  and `__iter__`, through the VM's re-check of the monomorphized program).

**M6 landed (lane-m6): the borrowing return (DEC-802-4 (b), door D8).**
- The fact: `tc_reach_t` (typecheck_internal.h), four bit masks over ROOT
  SLOTS (a parameter's position, `self` = 0; slot 31 = a value from outside
  the callable): the value's own object may be the root's own
  (`own_exact`) or below it (`own_deep`), or an object below the value's may
  (`below_exact` / `below_deep`). One TC_FLOW_FACTS row `reach` (OR join,
  weakens, rebind `site`, defer exit OR, widen to every bit) plus `fn_src`
  (the lambda or task a function-typed local is known to hold; equal-or-NULL
  join). A parameter reaches its own slot; a binding takes its value's reach
  (reach_of: share_walk with a composing visitor); a store ORs the stored
  value's reach into the store's roots, one level down.
- The summary: `return e` / `fail e` / a propagated `e!` fold reach_of(e)
  into the callable's return reach, `yield e` one level down
  (tc_note_return); check_task / check_method commit it per callable
  (tc_borrow_leave). Pass 1.5 now also checks every non-generic task and
  method whose result may borrow (a freezable or fallible return), annotated
  or not, and loops until no summary grows (bounded; past the bound every
  summary saturates). A summary is kept only for a result type that can
  hold an object. A lambda's summary is taken at its creation
  (tc_lambda_borrow): its parameters' reach, plus its captures' reach and
  frozen answers as of then; a call of it also walks its body for the
  captured bindings as they are at the call (a capture reaching more since,
  a store into the result reaching the captured binding). Its frozen answers
  need no such re-read: a captured binding is marked shared at the lambda,
  so no frozen value can be stored into it afterwards; and a frozen store
  into a call's stand-in for an object from outside its callee (a capture
  whose name was rebound since, an unknown function value's result) is
  refused, since no binding names that object any more.
- A store ORs the stored value's reach into its roots and, when one of them
  shares its object with another binding (`mut a = box`, `mut row =
  box[0]`), into every binding of the callable that shares one.
- tc_expr_frozen's answer for a call is memoized per (call, depth) within
  one query, and share_walk's per (call, d, k), so a chain or nest of
  borrowing calls costs one visit per position (borrow_return_chain_ok:
  40-deep chains).
- The caller: every call's binder records its callee and arguments
  (tc_callrec_open / _arg: check_task_sig_call, the method binder with the
  receiver as slot 0, check_func_value_call; the quiet pass's unrewritten
  operator / `__getitem__` dunders through tc_callrec_dunder, so the
  provisional summaries see what the rewritten call returns). tc_expr_frozen
  (call_borrow_frozen), share_walk (call_share_walk, memoized per call
  position so a nest of calls is walked once per position) and the interior
  walks read it. A protocol slot reads the join of every satisfying struct's
  method summary (every root for a generic satisfier or a clone); a generic
  task, a generic struct's method and a function value whose callable is
  not known answer by TYPE (typed_bits: may_alias / type_can_hold of the
  result and argument types), the latter also "may return a capture"
  (frozen, the message names the call). A call inside a lambda body to
  another known lambda answers by type too (its capture answers would be
  read in the wrong slots).
- Precision that the census needed: a chain of a known type that holds no
  object (a str field, a Chan) reaches nothing (chain_unfreezable), and a
  name rebound to a value reaching its own old one (`body = f(body)`)
  shares only what the old value shared.
- Pins: typecheck.velo `hole8_*` (task, forward reference, member, wrapped,
  stored, a store through an alias, loop branch, match arm, mutual
  recursion, generic, method, the `mut self` sharing side, protocol slot,
  `*args`, `fail`, `!`, an operator dunder before its struct), `hole12_*`
  (capture, a store into a returned capture, a capture grown after the
  lambda, a capture whose name was rebound, alone and aliased, lambda
  parameter, unknown function value),
  `hole11_yield_rejected`, `borrow_return_ok`, `borrow_return_chain_ok`
  (test_tc_borrow_return); parity `borrow_return_twins` (35_deep_copy).
  Teeth: a plant per arm (return, yield, fail, `!`, the lambda summary, the
  call's share walk, the store's reach, the alias store, the protocol slot,
  the type-directed answer, the Pass 1.5 extension, the quiet dunder
  record, the call's frozen answer, `fn_src`, the capture walk, the memo)
  reds test_tc_borrow_return.
- Census (base 7591c03d, 7149 programs): 1 verdict changed,
  `01_scalars_containers#set_join_with_bare_set_native` (an unannotated
  task returning its `Set` parameter on one path; the caller mutated the
  result), migrated with `mut` at the origin. Final: 0 changed, 27 added
  (the pins) plus the parity twin.
- OPEN: share_walk still drops a chain past TC_FROZEN_MAX_DEPTH hops
  below a value (pre-existing; a borrowing call adds one level). A call
  through a function-typed PARAMETER is always "may return a
  capture" (no effect on the function type), so `apply(f, xs)` returning
  `f(xs)` hands callers a frozen result; a generic's precise per-clone
  summary is not read by its callers (they are checked first).

**Hole 15 closed (#849, door D9).** In the caller, at the binder.
- tc_call_alias_begin / _add / _end (typecheck_frozen.c): each call's
  binder (check_task_sig_call, check_call_struct_method with its `mut
  self` receiver, check_func_value_call) records its arguments on a stack
  in tc_t (a call nested in an argument pushes above its caller's); the
  end marks, with share_walk + share_root, the roots of every `mut`
  argument another `mut` argument's type can hold (type_can_hold: a member
  type of the holder that may be the held value's object or one of its
  members; a protocol, sum, type variable or untyped slot may be any
  object; a function-typed member may capture any object; a protocol /
  type variable holder may hold anything). The holder takes no mark of its
  own: a frozen value reaches the held object through it only at a member
  type the held type has, so the pair holds the other way too (the walks
  are exact up to their bounds: a recursive struct is cut once per
  INSTANCE on a path, and an out-of-memory frame fails the check); a
  closure member is never a store path (D7 refuses a store through a
  capture).
- A SINK (type_is_sink) is a function value with a `mut` position, an
  opaque `Func`, one taking a function value (a closure the callee makes
  over a `mut` argument), one returning a sink, or a protocol one of whose
  slots has a `mut` parameter, takes a function value or returns a sink,
  or one of whose satisfying structs reaches a sink (a `match` recovers
  the satisfier, fields and all). A call through
  a function value, or one binding an argument whose type reaches a sink,
  marks every `mut` argument (the lambda may store it into a capture,
  already marked by tc_note_captures); a call through an opaque `Func`
  treats every argument as `mut`. A spawn binds none (E1 copies); an
  omitted argument binds its fresh default. The walks are bounded
  (ALIAS_MAX_DEPTH, ALIAS_MAX_STEPS per question) and answer "may alias"
  past the bound.
- The "holds" wording: tc_frozen_t.holds is set when the answer comes from
  interior_frozen at depth >= 1, and deep_frozen carries it, so D3 / D7 say
  `it holds immutable 'ys'` for `grow(zs[0])` with `zs` holding `ys`.
- Pins: typecheck.velo `hole15_*` (task, keyword arguments, a generic at
  its instance, a nested generic struct, a nested value's `.deepcopy()`
  advice, the holder's members, a `mut self` receiver in a loop, a
  protocol slot's receiver, a closure the callee stores (task and `mut
  self`), a function value in a match arm, handed to a task, returned by
  one, taking a closure, a protocol satisfier's function-typed field,
  reached through a slot or recovered by a `match`),
  `holds_member_arg_rejected`, `hole15_ok` (with a protocol none of whose
  slots can take a closure); parity `cross_call_alias_twins`
  (35_deep_copy). Teeth: a plant per arm (the end, the receiver, the
  function-value call, the sink, the protocol sink, a protocol's
  satisfier, the task site, the held mark, the holds bit) reds
  test_tc_cross_call_alias.
- Census (base 0d943818, 7130 programs): 0 verdicts changed by D9. Two
  corpus cases M5 refuses that landed beside it (39_copy_generator
  `copygen_capture_crossings`, `copygen_reply_crossings`) migrated with
  `mut` at the origin. Final: 2 changed (those two, now accepted), 19
  added.
- A borrowing return forms an alias the caller's roots record: a call's
  result reaches the arguments it may return (M6).

**M5 landed (lane-m5).** DEC-802-9 RULED (b), as recommended.
- Rows (typecheck_flow.h): `interior_frozen` + `interior_origin` (OR join
  with the origin, `interior` token; weakens; rebind `site`; defer exit OR)
  and `shared` / `members_shared` (OR, weaken, `site`): DEC-802-9's marks.
- Interior is TYPE-DIRECTED (interior_typed, typecheck_frozen.c): a fresh
  spine asks each item at its member type, so a scalar below a frozen value
  never counts (`Box(ys.copy())` of a `List[int]` is fresh); a chain asks
  its binding one level down. A value whose type has no mutable member is
  never interior-frozen. Set at every binding site (tc_bind_frozen,
  tc_expr_frozen_member for `for`/comprehension/match binders) and by D6.
- tc_expr_frozen: a member (depth >= 1) of an interior-frozen name is
  frozen, so `zs.pop()`, `zs[0]`, a `for` variable over it are frozen
  (hole 14 closes through M4's D1). `xs + ys` / `[ys] * n` and every
  comprehension now share their operands' / iterable's / captured members
  at depth >= 1 (they were fresh at every depth).
- D5 (tc_check_frozen_mutation): a mutation at depth >= 1 of an
  interior-frozen `mut` binding, a `mut self` call on a member of one.
  D3 and D7 refuse a value holding a frozen member at a type that has one.
- D6 (tc_check_store_frozen): a frozen value (or one holding one) stored
  into a place rooted at a `mut` local ORs `interior_frozen` into the root
  (sym_set_interior_frozen); every store of a value reaching a binding
  marks that binding and the store's roots shared.
- DEC-802-9 (b): the store is refused instead when another binding shares
  the stored-into object (`shared`: `mut ws = zs`, `mut l = b.xs`, a lambda
  capture, a local stored into another container; `members_shared` for a
  store below the root: `for row in grid`, `zs.copy()`, `[zs]`). Message:
  *cannot store 'ys' into 'ws', whose object another binding shares: ...;
  declare `mut ys`, or store a `.copy()`*.
- Holes (1.1) CLOSED: 5, 6, 7, 14. OPEN: 8, 12, 11's yield (closed by M6), and a
  residue of the D4 rule as designed: a `mut self` method called on an
  interior-frozen receiver itself is not judged by what its body mutates
  below `self` (`mut b = Box(ys); b.grow()` with `grow` appending to
  `self.xs`); closed by #1368 (a per-method "mutates below self" summary).
  M6 closes the SHARING side of 8 and 12 too: a borrowing return (`mut l =
  b.xs_ref(); l.append(ys); b.xs[0].append(5)`, `mut h = g()` of a lambda
  returning a capture) marks no binding shared, since a call result is fresh.
- Hole 15 (OPEN at M5, closed by #849 above): DEC-802-9 (b) sees only the
  aliases this body forms. A
  callee storing one `mut` argument into another (`put(grid, row)` with
  `a.append(b)`; a `mut self` method `g.add(row)`; a function value whose
  lambda stores its `mut` parameter into a capture) leaves the caller's
  roots unmarked, so `row.append(ys); grid[0][0].append(5)` is accepted.
  Fix: at a call binding two or more mutable-typed `mut` positions (the
  receiver counts) where one position's type can hold another's, and at
  any call through a function value with a `mut` position, mark each such
  argument's roots shared (share_walk with share_root).
- Census (base 55db6ce6, 7041 programs; head 7069): 159 verdicts changed
  before migration. 143 through `http.route`, which stored its immutable
  `h: Handler` into the caller's router (D7 of a held member): now `mut h:
  Handler`. 16 corpus cases, each a real hole, migrated with `mut` at the
  origin (10 in 15_sync_calls, 01 `capture_nested_container_crossing_native`,
  02 `struct_memcpy_crossings`, 10_macros `proto_selfsat_cycle_crosses`,
  meta `derive_iter_bfs_cycle` (the DEC-802-9 refusal), 34
  `copy_block_contexts`) and one `.deepcopy()`
  (`native_http_serve_handler_byref_field_writes_declines`, whose shallow
  copy shared the server's `headers`). Final: 0 changed, 28 added (27
  typecheck pins + the parity twin case).

**M4 landed (lane-m4).** Lazy + owner-rooted (DEC-802-2/-3), DEC-802-8 (a).
- Rows (typecheck_flow.h): `frozen` (OR join, origin in `frozen_origin`;
  weakens; defer exit OR; rebind `site`, a bare write keeps it) and
  `borrowed` (holds a `mut` parameter's / `mut self`'s object; OR).
  Deviation from 1.7: one_sided `keep`; `borrowed` is new (D7).
- ONE predicate `tc_expr_frozen(e, depth)` (typecheck_frozen.c): a
  binding's fact through `x.f`/`x[i]`/`get`/a tensor view/a conditional
  (chain depth saturates); a fresh spine (literal, constructor, slice,
  `.copy()`, `values()`) only below depth 0; every call result fresh (M6).
  Builtins asked by NAME (both checker entries agree).
- Binding sites: LET/ASSIGN (tc_bind_frozen: an immutable binding OWNS a
  fresh value, keeps a view's answer; a minted `unpack___I___n` of a
  literal lets each target ask about its own member, of a call hands each
  target ownership; members_fresh / mixed_member),
  parameters, a `for`/comprehension variable, a match capture (both asked
  BEFORE the define: they may shadow the root). A binding records the fact
  when its type is FREEZABLE (also a protocol with no `mut self` slot: a
  `match` recovers a mutable satisfier; D3/D7 gate on it too, D1 on
  tc_type_mutable). A select capture / `parallel for` result is not frozen.
- Doors: D1/D2/D4 at the mutation (tc_check_frozen_mutation; a non-name
  root: tc_check_frozen_object); a defer body is re-walked against its
  block's exit state (tc_check_defer_frozen: stores, mutators, `mut self`
  calls, D3 to a task or a method, D3f, D7; not a lambda inside it). A
  store the body makes taints its holder (D6) for the body's later
  statements, branch-aware (#1071, user ruling (a)): each `if` / `elif` /
  `else`, `match` and `select` arm is walked from the state before the
  branch and the arms' ends are OR-joined (a branch no arm need take joins
  its entry too), so a store in one arm is never seen by a sibling arm; an
  arm that ends in `break` / `continue` joins its loop's exit / next pass
  (a labelled one, the named loop's) instead of the code after the branch; a `for` / `while` body is walked
  again from the join of its entry, its end and its `continue`s until the
  state stops growing (TC_LOOP_PASS_CAP passes); a `name = e` in the body
  rebinds the name's facts as the lexical rebind does. A block's defers
  are re-walked LIFO, the order they run in (#1084): each runs under its
  exit state joined with the state the later-armed defers left; an
  errdefer is carried too (an over-approximation, as the fall-through join
  already is), and a later defer's rebind cannot clear what the earlier
  one's exits already hold. D3
  tc_check_mut_arg (task call, not a spawn or default; method / protocol
  slot; function value = D3f); D7 tc_check_store_frozen (field/element
  stores, `append`, `add`, `insert`; `extend` and a Set's `update` / in-place
  `|=` `^=` store each element of their List or Set, one level into its chain, so its source's members are shared, not
  its own object, #1085).
- DEC-802-8 (a): `(mut T) -> R` parses (FUNC_TYPE `aux` bits; the `ast`
  module's Type has no field: a counted round-trip tolerance, OPEN: curate
  it); `sig_t.mut_params`: contravariant in assignable, invariant in
  type_invariant_eq, OR in type_join; the `ty` flow join keeps the side
  whose positions contain the other's, poisons otherwise and on any NESTED
  difference (nested_mut_differs). Checker-only (no ABI, erased from the
  descriptor); a protocol slot's `mut` parameters match exactly
  (struct_satisfies_protocol + codegen twin struct_provides_slot).
- Messages: the origin (local, parameter + its annotation, `self`, lambda
  parameter), `mut` there first, then `.copy()` (`.deepcopy()` below the
  alias's own object or when the type nests a mutable value).
- Holes (1.1) CLOSED: 1, 2, 3, 9, 10, 11 (match), 13, and 4 through a `mut`
  alias (5, 6, 7, 14: M5). A restriction:
  one clone serves a generic over a function type whatever its `mut`
  positions, so `apply(show, ys)` then `apply(grow, ys)` is refused in the
  front end (check_clone_mut_positions; the other order is accepted).
- Census (base 0b0c7485, 6949 programs): the first cut changed 193
  verdicts (142 via `http.serve_resource`, now `mut template`; 9 via json
  `serialize`, `mut w`; 44 corpus cases: `mut` at the origin, one
  `.copy()`). Final: 0 changed, 49 added (48 typecheck pins + a parity
  case). VM identity: the migrated programs print and exit alike.
