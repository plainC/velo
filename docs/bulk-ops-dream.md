<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Bulk updates and set algebra in the dream dialect (gitea #1064, #68)

The velo-level API for bulk updates and set algebra on `Dict` and `Set`,
plain and `shared`, written as velo SHOULD read. **Not compilable.** Six
realistic uses are each given a listing; every divergence from today's velo
is tagged `B1..B15` and scored at the end as (a) exists today, (b) planned
(a slice or a DEC names it), or (c) new, a decision for the user. The method
is `docs/smallbank-dream.md`'s. Written 2026-11-09 against master 7e371920
plus lane BULK's C ops (9842c93e, not yet on master); every "today" claim
was probed on the VM at that tree, and the (a) rows marked "parity" also
natively with `tools/parity.sh`.

Tags: B1 non-mutating operators, B2 augmented operators, B3 `update`, B4
sources, B5 subset tests, B6 ordering operators on Sets, B7 `*others`, B8 a
bulk op on a shared value, B9 plain results, B10 bulk ops in a block, B11
`merge=`, B12 shared `copy()`, B13 a bulk op on a structural field, B14
shared `^=`, B15 `^` and the named twins.

## Ground truth

**The C ops (lane BULK, #1064 S2).** `include/velo/collections/ptrie.h`:
`velo_ptrie_insert_many(trie, keys, values, n)`, `velo_ptrie_update_from(dst,
src)` (a dict update and a set union, one name), `velo_ptrie_intersect_from`
and `velo_ptrie_difference_from`. Each is ONE commit on `dst` (one build,
one root CAS: a reader sees all of it or none); `src` is read from one
snapshot per run; the op is atomic on `dst` only. The op picks its build
itself (`docs/ptrie/README.md`, "Bulk operations").

**The user's rulings on #1064 (2026-11-09).** (1) A bulk op is gate-eligible
after ONE lost CAS; no size cap splits it. (2) A non-mutating op with a
shared operand returns a plain, copied-out Set. (3) Inside `with
d.transaction():`, `|=`, `update` and `-=` buffer as blind writes; `&=` is
refused in v1. (4) The W6 single-op gap is accepted. (5) One C name,
`velo_ptrie_update_from`, for dict update and set union.

**Today's surface (probed).**

| Form | Plain `Set[T]` / `Dict[K, V]` | `shared Set[T]` / `shared Dict[K, V]` |
|---|---|---|
| `x in s`, `len(s)`, `s.add(x)`, `s.remove(x)` | yes (parity) | yes; `len` refused inside a block |
| `d[k]`, `d[k] = v`, `del d[k]`, `d.get(k, dflt)` | yes | yes (parity) |
| `for k in d`, `d.keys()`, `d.values()` (each a `List`) | yes | refused: "iterating ... is not supported yet" (#68 S4) |
| `d.items()`, `d.pop`, `d.setdefault`, `s.discard`, `s.clear` | "has no method" | refused by name |
| `s.copy()`, `d.copy()` (R91) | yes | "has no method 'copy'" |
| `a == b` | yes | refused: "'==' is not defined for shared Dict" |
| `set(xs)` from a `List[T]` | yes (parity); `set(s)` of a Set: "takes a list" | – |
| `{k: f(k) for k in ...}`, `{f(x) for x in ...}` | yes (parity) | – |
| `shared Dict[K, V](d)` copy-in | – | yes (parity); `shared Set[T](s)`: "takes no arguments" |
| `a \| b`, `a & b`, `a ^ b` on Set or Dict | "'bitwise operator' requires integer operands" | same |
| `a - b` on Set | "arithmetic requires numbers" | same |
| `a \|= b`, `a &= b`, `a ^= b` | **do not lex**: "expected an expression but got ASSIGN", on an `int` too (`lexer.c` has `+= -= *= /= //= %= **=` only) | same |
| `union`, `intersection`, `difference`, `symmetric_difference`, `update`, `issubset`, `issuperset`, `isdisjoint` | "has no method" | refused by name |
| `a <= b` on Set | "ordering comparison requires two numbers ..." | – |
| a block over one shared root: `with d.transaction():` with a `for` over a plain Dict inside | – | yes (parity) |
| generator expressions `(e for x in xs)` | do not parse; a `-> yields T` call is a `List[T]` everywhere but a direct `for` | – |
| `Tuple` dict keys | refused (DEC-68-26's K1 admits int-like tuples) | refused |

## U1. Merging configuration layers (plain Dict)

```python
"""Effective configuration: defaults, then the file, then the flags."""

const REQUIRED: Set[str] = {"host", "port"}

error struct ConfigError:
    why: str

task effective(defaults: Dict[str, str], file: Dict[str, str],
               flags: List[Tuple[str, str]],
               profile: str) -> Dict[str, str] ! ConfigError:
    """Each later layer wins, key by key."""
    mut cfg = defaults | file                       # B1: a NEW Dict, right wins
    cfg.update(flags)                               # B3, B4: pairs, in order
    cfg |= {"profile": profile}                     # B2: in place, as update
    missing = REQUIRED - set(cfg.keys())            # B1: a Set difference
    if len(missing) > 0:
        fail ConfigError(f"{len(missing)} required keys missing")
    return cfg
```

`|` on two Dicts is Python 3.9's merge: a new Dict, the right operand's
value wins a shared key, insertion order is the left's keys then the right's
new ones. `|=` and `update` are the same in place; `update` also takes a
`List[Tuple[K, V]]` (B4), applied in order, so a later pair wins. Plain
collections are not shared, so no other task can see `cfg` half-updated; the
ops are loops, on both backends.

## U2. Set algebra on tags and permissions (plain and shared Set)

```python
"""Role-based access: a user holds the union of the roles' grants."""

struct Role:
    name: str
    grants: Set[str]
    denies: Set[str]

task permissions(roles: List[Role], revoked: shared Set[str]) -> Set[str]:
    """What the roles grant, less what they deny or was revoked."""
    mut allowed: Set[str] = set()
    mut denied: Set[str] = set()
    for r in roles:
        allowed |= r.grants                         # B2
        denied |= r.denies
    return allowed - denied - revoked               # B1, B9: `revoked` read
                                                    # from ONE snapshot; the
                                                    # result is a plain Set

task may(user: Set[str], needed: Set[str]) -> bool:
    """Every needed permission is held."""
    return needed.issubset(user)                    # B5

task conflicts(a: Role, b: Role) -> Set[str]:
    """What one role grants and the other denies."""
    if a.grants.isdisjoint(b.denies) and b.grants.isdisjoint(a.denies):
        return set()
    return (a.grants & b.denies) | (b.grants & a.denies)

task diff(before: Set[str], after: Set[str]) -> Set[str]:
    """Permissions that changed either way."""
    return before ^ after                           # B1, B15

task revoke(revoked: shared Set[str], batch: Set[str]) -> None:
    """A batch of revocations: every checker sees all of it or none."""
    revoked |= batch                                # B8: ONE commit

task restore(revoked: shared Set[str], batch: List[str]) -> None:
    """The reverse, from a list."""
    revoked -= set(batch)                           # B8: ONE commit, blind
```

`revoked |= batch` is atomic because it is one statement on a shared value,
the rule §2.2 of `docs/shared-collections-surface.md` already states for every
single op ("each one is atomic by itself"). `revoked = revoked | batch` does
not compile: `revoked | batch` is a plain `Set[str]` (ruling 2) and `shared
Set[str]` is a distinct type (R104), so the non-atomic read-then-publish
cannot be written by accident. The refusal names the fix (B9).

## U3. Bulk-loading a shared index from a file

```python
"""A word -> first line index, loaded once, read by many tasks."""

task words(path: str) -> yields Tuple[str, int] ! IoError:
    """(word, line number) for every word of the file."""
    with open(path) ! as f:
        mut n = 0
        for line in lines(f):
            n += 1
            for w in line.split(" "):
                yield (w, n)

task load(index: shared Dict[str, int], path: str) -> int ! IoError:
    """Every word's first line, published in one commit."""
    mut first: Dict[str, int] = {}
    for w, n in words(path)!:                       # lazy: one pull per word
        if w not in first:
            first[w] = n
    index |= first                                  # B8: ONE commit
    return len(first)

task load_pairs(index: shared Dict[str, int], path: str) -> None ! IoError:
    """The same without the dedup: the last line wins."""
    index.update(words(path)!)                      # B4, B8: the generator is
                                                    # DRAINED before the op

task lookup(index: shared Dict[str, int], w: str) -> int:
    """A reader: sees the old index or the whole new one, never half."""
    return index.get(w, -1)
```

The source of a bulk op is an ordinary expression, evaluated completely
before the op starts: a `-> yields` call that is not the iterable of a `for`
is its whole `List[T]` (README, "Generator tasks"), so `index.update(words(p)!)`
collects every pair, and only then builds and commits. A lost CAS re-runs
the BUILD behind the gate (ruling 1), never the source: the generator runs
once, and an `IoError` mid-file commits nothing. The load costs the
generator's list plus the build; `bench_bulk`'s 100k-into-10k row is the
nearest measurement.

## U4. SmallBank batch posting

On `docs/smallbank-dream.md`'s `shared Bank` (SS1, DEC-68-21), with one
more structural field, `posted: Set[int]`, the ids of applied batches:

```python
struct Posting:
    c: int
    v: int                                          # cents, either sign

struct Batch:
    id: int
    postings: List[Posting]

task post(bank: shared Bank, b: Batch) -> bool:
    """Applies a batch exactly once; a replay is a no-op."""
    with bank.transaction():
        fresh = b.id not in bank.posted             # a point read: validated
        if fresh:
            bank.posted.add(b.id)
            for p in b.postings:
                bank.checking[p.c] += p.v           # DEC-68-25: a delta
                bank.net += p.v                     # DEC-68-25: a delta
    return fresh

task mark_posted(bank: shared Bank, ids: Set[int]) -> bool:
    """Records a day's batch ids at once; False if any was already posted."""
    with bank.transaction():
        # `bank.posted.isdisjoint(ids)` is refused in a block (B10: v1
        # refuses it for simplicity, though against a plain `ids` it needs
        # only point reads), so the check is spelled out
        mut seen = 0
        for i in ids:
            if i in bank.posted:
                seen += 1
        if seen == 0:
            bank.posted |= ids                      # B10: buffered, blind
    return seen == 0

task expire(bank: shared Bank, old: Set[int]) -> None:
    """Forget ids older than the replay window."""
    bank.posted -= old                              # B8, B13: one commit on
                                                    # the bank's root
```

Inside a block, `bank.posted |= ids` and `-=` are BLIND writes: they add
nothing to the read set, so they cannot make the block re-run, exactly as a
plain `d[k] = v` in a block cannot. `bank.posted &= keep` would have to read
every key of `posted` to know what to drop, and a block validates reads key
by key, not ranges (range validation is DEC-68-26's K1), so ruling 3 refuses
it; for the same reason this doc refuses the non-mutating forms whose
operand is the block's own root (`isdisjoint` in `mark_posted`, `|`, `==`,
...), as §4.2 rule 7 (`docs/shared-collections-transactions.md`) already
refuses `len`; `mark_posted` spells its check as point reads instead, each
validated.

## U5. TPC-C stock: a load and a Stock-Level count

On `docs/tpcc-lite-dream.md`'s `shared Warehouse` (its `stock: Dict[int,
Stock]` is a structural field, DEC-68-22):

```python
task load_stock(w: shared Warehouse, mut r: random.Random,
               items: int) -> None:
    """The initial stock rows, one commit on the warehouse's root."""
    w.stock |= {i: Stock(r.randint(10, 100)) for i in range(1, items + 1)}
                                                    # B13: a bulk op on a field

task restock(w: shared Warehouse, arrivals: Dict[int, int]) -> None:
    """A delivery: many items' quantities up, one commit."""
    with w.transaction():
        for i in arrivals:
            w.stock[i].quantity += arrivals[i]      # tpcc T4 + DEC-68-25

task stock_level(w: shared Warehouse, d: int, threshold: int) -> int:
    """TPC-C 2.8: distinct items of the district's last 20 orders whose
    stock is below the threshold."""
    with w.transaction():                           # read-only: no CAS
        o = w.districts[d].next_o_id
        recent = {w.order_lines[k].item for k in    # tpcc T9: a range read
                  w.order_lines.irange((d, o - 20, 0), (d, o, 0))}
        low = {i for i in recent if w.stock[i].quantity < threshold}
    return len(low)
```

`restock` is NOT a bulk op and should not become one: each item's update
reads nothing the body uses, so DEC-68-25 makes it a set of deltas that
never conflict, which no `update(..., merge=)` can beat (U6). The load is
one: an `update_from` on the field's subtree. The C ops take a whole trie;
a structural field is a subtree of the warehouse's root, so B13 needs a
"bulk op at a path" in the runtime (with S6, DEC-68-22 structural).

## U6. A reducer counting words into a shared Dict

```python
task count(lines: List[str]) -> Dict[str, int]:
    """One worker's counts, in a plain Dict: no sharing, no commits."""
    mut local: Dict[str, int] = {}
    for line in lines:
        for w in line.split(" "):
            local[w] = local.get(w, 0) + 1
    return local

task add(a: int, b: int) -> int:
    """The merge of two counts."""
    return a + b

task reduce(counts: shared Dict[str, int], local: Dict[str, int]) -> None:
    """Folds one worker's counts in, one commit."""
    counts.update(local, merge=add)                 # B11: (c)

task reduce_v1(counts: shared Dict[str, int], local: Dict[str, int]) -> None:
    """The same with v1's surface: a block, one commit."""
    with counts.transaction():
        for w in local:
            counts[w] = counts.get(w, 0) + local[w]
```

`reduce_v1` runs today (probed, parity). It reads every word it writes, so
two reducers sharing a word conflict and one re-runs behind the gate. The
merge form says the same thing in one line, and when `merge` is `int`'s
`+` (a task whose body is `return a + b`; the recognition rule is owed) it is DEC-68-25's commutative case: a delta per key, applied to the
newest value at commit, so reducers never conflict. One gap remains even
then: DEC-68-25 keeps the key's PRESENCE validated (`d[k] += 1` faults on an
absent key), so a delta that may create its key needs the merge form's
"absent: store the source's value" rule.

## The design questions, answered

**1. Mutating vs non-mutating; operators vs methods; types.** Python's split,
kept (R3). Non-mutating: `a | b`, `a & b`, `a - b`, `a ^ b` on two Sets of
one element type, and `|` on two Dicts of one `K, V`, each a NEW plain
value; the named twins `union`, `intersection`, `difference`,
`symmetric_difference` (Set) return the same. Mutating: `a |= b`, `a &= b`,
`a -= b`, `a ^= b` and `update` (Set and Dict), returning nothing. A plain
receiver needs `mut`, as `add` does; a shared one does not (a handle, as
`d[k] = v` needs none today). Operators take the receiver's own kind (a Set,
plain or shared; for Dict `|=` a Dict); methods also take a `List` (B4).
The result type is always plain: `shared T op x` and `x op shared T` copy
the shared operand out from one snapshot (ruling 2) and compute a plain
value, so no op mints a shared value implicitly and nothing boxes.

**2. Atomicity, and how it shows.** One statement on a shared value is one
commit: that is §2.2's rule for every op, and `d |= o` follows it with no
new marker. What the type system adds: `d = d | o` on a shared `d` is a
TYPE ERROR (plain into shared, R104), so the one non-atomic spelling cannot
compile; its message names `d |= o`. Several bulk statements that must
commit together go in the existing `with d.transaction():`; two in sequence
outside a block are two commits, each atomic, and need no §2.3-style
warning (neither is a read-modify-write of the other).

**3. Sources.** Admitted statically: for a Set, a `Set[T]`, a `shared
Set[T]` or (methods only) a `List[T]`; for a Dict, a `Dict[K, V]`, a `shared
Dict[K, V]` or (methods only) a `List[Tuple[K, V]]`. A generator call and a
comprehension ARE such values (a `-> yields T` call outside a `for` is a
`List[T]`), so they need no rule of their own. Anything else (a `range`, a
`str`, a `Dict` into a Set) is refused, naming the comprehension, as R105
rules for `extend`. The source is evaluated completely BEFORE the op begins:
a lazy producer is drained first, and a re-run never re-evaluates the source
expression (a shared source's snapshot is re-taken). A shared source is read from one snapshot per run; the op is atomic
on the destination only, never across the two roots (DEC-68-23).

**4. Conflicts.** The right operand wins, everywhere: Python's rule and the
C op's (`update_from` stores src's value). A merge function,
`d.update(o, merge=f)` with `f: (V, V) -> V` called as `f(old, new)` on a
shared key, is (c) B11: recommended for v2, not v1. It must be pure (TXN-PURE,
no park, no shared op) because a re-run calls it again; with `f` an int `+`,
`-`, `|` or `&` it lowers onto DEC-68-25's delta and never conflicts. It
needs a C merge-walk variant (none exists: `update_from` stores src's value; the spike's `merge_from(op)`
chose a set op and did not land).

**5. `^`, subset tests, `isdisjoint`, `fromkeys`.** In v1: `^` and
`symmetric_difference` non-mutating (plain result, a shared operand copied
out); `issubset`, `issuperset`, `isdisjoint` as methods (a shared receiver
reads one snapshot). Out of v1: `^=` on a shared Set (no C op, it reads
each source key's membership, no use case), the ordering operators `<= <
>= >` on Sets (a partial order behind a spelling that reads total; (c) B6),
and `Dict.fromkeys` (`{k: v for k in ks}` says it, and R107 already chose a
comprehension over a minted type-scoped name).

**6. Inside a transaction block.** Buffered, blind (no read-set entry):
`s |= t`, `s.update(xs)`, `s -= t`, `d |= o`, `d.update(o)`. Refused: `s &=
t` (ruling 3), `s ^= t` (out of v1), and every NON-mutating op or subset
test whose operand is the block's own root (a whole-root read: §4.2 rule 7's
reason for `len`). A shared source from a second root is refused as any
second-root read is (DEC-68-23); read it before the block (B12). Plain
operands are free inside a block. Messages (proposed):
- `` `&=` on shared Set 's' inside its transaction block is not supported
  yet: it reads every key of 's'; intersect before the block (`s &= t` alone
  is one commit), or remove the keys you name with `-=` ``
- `` `s | t` reads every key of shared Set 's' inside its transaction block,
  which is not supported yet (as `len`); compute it before the block ``
- `` `d = d | o` assigns a plain Dict to shared Dict 'd'; `d |= o` updates
  it in one commit `` (outside or inside a block)

**7. Performance, as the docs should state it.** A bulk op on a shared value
is ONE commit, not a cheaper op: 1k keys into a 1M-key trie cost about what
1k single inserts cost (237 against 226 ns per key, loaded box); it is sold
as the atomic form. Large ops win: two 1M-key sets at 50% overlap, union 75
ms by the merge walk against 144-213 element by element, intersection and
difference about 71-76 against 150-193 (`docs/ptrie/README.md`; idle
re-measure owed). Costs the user sees: an `&=` or a large `-=` rebuilds and
displaces ALL of the destination (about twice its memory until a grace
period passes); a gated op holds every other writer of the root for its
build (ruling 1); a non-mutating op on a shared operand copies it out, O(n).
Plain: `a | b` is O(len a + len b), `a |= b` O(len b), `&` O(min), as
Python's.

**8. Plain collections.** Yes, the same surface, for symmetry and because
most uses (U1, U2) are plain. Each lowers to a loop over the existing
insert/remove/lookup on both backends (VM natives, cg helpers natively),
pinned by codegen-parity cases. The shared forms add only the commit.

## The recommended v1 surface

"Atomic": one commit on the shared destination. "In a block": inside `with
d.transaction():` on the shared operand's own root (plain operands are
always allowed).

| Spelling | Plain | Shared | Atomic | In a block |
|---|---|---|---|---|
| `a \| b`, `a & b`, `a - b`, `a ^ b` (Set) | new `Set[T]` | either side shared: new plain `Set[T]`, the shared one read from one snapshot | n/a (reads one snapshot) | refused (whole-root read) |
| `a \| b` (Dict, right wins) | new `Dict[K, V]` | as Set | n/a | refused |
| `union`, `intersection`, `difference`, `symmetric_difference` (one argument: Set or List) | as the operator | as the operator | n/a | refused |
| `s \|= t`, `s.update(xs)` (Set or List) | in place | yes | yes (update_from / insert_many) | buffered, blind |
| `d \|= o`, `d.update(o)` (Dict, or List of pairs in order) | in place | yes | yes | buffered, blind |
| `s -= t` | in place | yes | yes (difference_from) | buffered, blind |
| `s &= t` | in place | yes | yes (intersect_from) | refused (ruling 3) |
| `s ^= t` | in place | refused in v1 | – | refused |
| `issubset`, `issuperset`, `isdisjoint` | `bool` | `bool`, one snapshot | n/a | refused |
| `s.copy()`, `d.copy()` (B12) | exists (R91) | plain copy, one snapshot | n/a | refused |
| `<= < >= >` on Sets, `fromkeys`, `merge=`, `*others`, `intersection_update` and kin | not in v1 | not in v1 | – | – |

## The comparison, scored

### (a) Exists today

| Tag | What | The real spelling |
|---|---|---|
| U3, U6 | a block with a `for` over a plain Dict, one commit | `with counts.transaction(): for w in local: counts[w] = counts.get(w, 0) + local[w]` (probed, parity) |
| U3 | a lazy generator consumed by a `for` | `for w, n in words(path)!:` |
| U1 | a Set from a list, a Dict or Set comprehension | `set(cfg.keys())`, `{k: v for ...}` (parity) |
| U2 | a shared value is distinct from plain, so `d = d \| o` cannot type | R104 (probed: "cannot assign Dict[int, int] to 'd' of type shared Dict[int, int]; copy one in with ...") |
| U4 | blind writes in a block never re-run it | DEC-68-18 validates reads only |
| B12, plain half | `copy()` on Set and Dict | R91 |
| C ops | one commit per bulk op, the gate rule, the build choice | lane BULK 9842c93e (C only, landing) |

### (b) Planned

| Tag | What | Where |
|---|---|---|
| B1, B2, B3, B8, B10 | the operators, `update`, the shared forms, the block rules | #1064 S3 ("update / \|= / &= / -= / \| / & / -", after the naming review); rulings 2, 3, 5 |
| B2, lexer | `\|=`, `&=` (and `^=`) do not lex, on `int` either | DEC-68-25 names `\|= &=` on ints, but no slice names the lexer work; owed by whichever of #1064 S3 and M1 lands first |
| U4, U5 | `shared Bank` / `shared Warehouse`, structural fields | SS1 (DEC-68-21), S6 (DEC-68-22) |
| U4, U5, U6 | deltas for `+=` the body never reads | M1 (DEC-68-25) |
| U5 | `irange` range reads with range validation | K1 (DEC-68-26) |
| shared iteration | `for k in d` on shared | #68 S4 |

### (c) New: each a user decision

| Tag | Proposal (recommendation) | Cost, and the rule it is vetted against |
|---|---|---|
| B1 Dict | `\|` and `\|=` on Dict beside `update` (yes) | Python 3.9 (R3); the #1064 S3 list names `\|` without saying Dict |
| B4 | sources: Set/Dict operators take their own kind; methods also take a `List[T]` / `List[Tuple[K, V]]`; no other iterable (yes) | R105's ruling for `extend` (one meaning on both backends), widened by one kind because a Set source is the common case |
| B5 | `issubset`, `issuperset`, `isdisjoint` methods in v1 (yes) | R3 borrowed, R11 methods |
| B6 | the ordering operators `<= < >= >` on Sets (no: methods only) | Python has them; velo's `<` means a total order everywhere else (`sort.sorted` over `__lt__`) |
| B7 | `*others` (variadic) on `union` / `update` (no, one argument in v1) | R3 borrows the name, not necessarily the arity; chaining covers it |
| B9 | a non-mutating op with a shared operand anywhere (Dict too, not only Set) returns plain (yes) | generalizes ruling 2; costs an O(n) copy-out |
| B10 | refuse inside a block every non-mutating op and subset test on the block's root, not only `&=` (yes, for simplicity) | the reason ruling 3 and §4.2 rule 7 give for the whole-root reads (`issubset`, `\|`, `-`, `^`, `==`, `copy`); `isdisjoint`, `issuperset` and `&` against a PLAIN operand need only point reads, a cheap v2 relaxation; the rest lifted after K1 |
| B11 | `d.update(o, merge=f)`, `f(old, new)` pure (yes, v2) | R6 (`merge`, a lowercase short word); toolz `merge_with`, Rust's entry API; lowers onto DEC-68-25 for int `+ - \| &`; needs a C merge build |
| B12 | `copy()` on a shared collection returns a plain one, one snapshot (yes, v1) | R91's existing name on a new receiver; the way to read a second root before a block (DEC-68-23) and the inverse of `shared Dict[K, V](d)` |
| B13 | a bulk op on a structural field (`w.stock \|= ...`) commits on the struct's root (yes, with S6) | new runtime: a bulk op at a path, under one root |
| B15 | Set `^` / `^=` (plain), `symmetric_difference`, and the named twins `union` / `intersection` / `difference` in v1 (yes) | R3 borrowed, R11 methods; beyond the #1064 S3 list |
| B14 | `^=` on a shared Set (no, not in v1) | no C op; one attempt with a read per source key would do it |
| lexer | add `<<=` and `>>=` with `\|= &= ^=` (yes) | Python has all five; adding three of five is a new inconsistency |

## Proposed naming.md row

- **R109 — set and dict bulk operations (gitea #1064 S3, proposed
  2026-11-09).** The operators `|`, `&`, `-`, `^` and their augmented forms
  `|=`, `&=`, `-=`, `^=` on `Set` (and `|`, `|=` on `Dict`), and the methods
  `update`, `union`, `intersection`, `difference`, `symmetric_difference`,
  `issubset`, `issuperset`, `isdisjoint`, are R3's borrowed case (Python's
  `set` and `dict` spellings, unchanged) on R11's container-methods side.
  Python's `intersection_update` / `difference_update` /
  `symmetric_difference_update` are not taken (the augmented operators say
  them), nor `dict.fromkeys` (a comprehension, as R107 chose), nor the
  `**kwargs` form of `update` (a typed Dict's keys are not identifiers). An
  operator's operand is the receiver's own kind; a method's may also be a
  `List` of the element type (of `Tuple[K, V]` for a Dict), and nothing else,
  as R105 rules for `extend`. A non-mutating form returns a PLAIN value, a
  `shared` operand included (copied out from one snapshot). On a `shared`
  receiver each mutating form is one commit; the C side's one name for
  update and union (`velo_ptrie_update_from`) is not user-visible. A struct
  method named after one of these is NOT refused (unlike R91's `copy`): the
  names are type-scoped to `Set` / `Dict`. User-struct operator dunders
  (`__or__`, `__and__`, `__xor__`, `__ior__`) are not part of this row;
  R8 fixes their spelling if they come. Enforcement: checker.

## Runtime notes for the slice

- **Two `shared Set[str]` cannot meet in `velo_ptrie_update_from` as
  built.** A keyed trie's hash seed is per collection (`shared_seed()`,
  `shared_coll.c`), and the C ops require both tries keyed "with the same
  `eq` function and context", so the call refuses them as incompatible. A
  shared-to-shared op on str or bytes keys walks the source snapshot into
  `insert_many` (or the seed moves to the root, a C decision).
- **A plain source has no trie.** `s |= plain` and `d.update(plain)` lower
  onto `insert_many` (an array of key and value words, each str or bytes word
  first owned as the single insert owns it, `shared_str_own`). `s -= plain` and `s
  &= plain` have no C entry that takes keys (`difference_from` /
  `intersect_from` take a trie): the slice adds a `remove_many` or builds a
  transient source trie.
- **Inside a block** the buffered forms are the attempt's existing blind
  write path per key; no bulk C op runs inside an attempt.
- **Native** lowers the plain forms to cg loops and the shared ones to one
  runtime call each, with codegen-parity and ASan parity cases per form, a
  block case per buffered form, and a refusal case per refused one.

## Bottom line

Python's set and dict spellings carry the whole design unchanged (R3), and
the static types do the explaining: a non-mutating op returns plain, so the
only way to change a shared value is a mutating form, and a mutating form is
one statement, so it is one commit. What is new for the user is small and
listed in (c): Dict `|`, the source rule, the block refusals widened from
`&=` to every whole-root read, a shared `copy()`, and (v2) a `merge=`
whose int case is DEC-68-25's delta. Two pieces of plumbing are owed before
any of it: the augmented bit-operator tokens, which DEC-68-25 also assumes,
and a C path for a plain or differently seeded source.
