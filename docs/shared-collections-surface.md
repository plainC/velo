<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections: the spikes, the surface and reads (§1-§3)

Part of the shared-collections design (gitea #68). Section numbers run
across the set: §1-§3 [surface](shared-collections-surface.md), §4
[transactions](shared-collections-transactions.md), §5-§6 [keys, values and
the handle](shared-collections-values.md), §7
[runtime](shared-collections-runtime.md), §8 [limbo
runaway](shared-collections-limbo.md); the Current state, the §9 slice plan
and the §10 decisions (DEC-68-*) are in the [core
doc](shared-collections-design.md).

## 1. What the spikes settled, form by form

Sources: `ptrie-spike-results.md` (884 cells, branch `ptrie-spike`
8dc070e0) and `ptrie2-results.md` (959 cells, branch `ptrie2` 1a9d599d),
both 2026-10-31 on the 9950X desktop, both summarised on gitea #675. Neither
branch survives (§8.1). The issue's rule: a form that does not beat a
similar task + message implementation is DROPPED. The user's ruling of
2026-11-07 qualifies it: a loss on WRITES measured on today's layout reads
"re-measure after #29", not "drop", because #29's level compression is
expected to change the write cost.

Contenders named below: `A`, a Ptrie with acked writes (read-your-write);
`a`, fire-and-forget writes; `L`, the best owner task (a lock-free queue in
front of a serial hashmap); `K`, a transaction committed by root CAS with
rebase; `W`, one by a single writer; `H`, the hybrid (K for one re-run, then
W); `O`, an owner task doing the whole transaction by one message.

| Form | Verdict | Row that decides it |
|---|---|---|
| Read-mostly dict, int-like keys | **SHIP (S1)** | 99/1, S=16, spin: A 150 vs L 5.76 Mops/s at 1e3 keys (26x), 60.5 vs 2.82 at 1e6 (21x); 90/10: 17.8 vs 5.77 (3.1x), 11.6 vs 2.8 (4.1x) |
| Read-mostly set, int-like elements | **SHIP (S1)** | the same trie with no value word; the reads are the dict's |
| Read-mostly dict/set, str keys | **SHIP (S2)** | str keys, 99/1, S=8: A 95.4 vs L 3.04 (1e3), 29.6 vs 2.59 (1e6) |
| Struct keys (`__eq__` + `__hash__`) | **SHIP (S2)**, row owed | not measured; hashed like str, so the str row is the proxy; S2's acceptance row is the real one |
| Mixed 50/50 single ops | **re-measure after #29** | 50/50, S=16, spin: 3.88 vs 5.64 (0.69x, 1e3), 2.57 vs 2.8 (0.92x, 1e6); park mode wins 1.1-1.7x at S>=8; str keys 50/50 S=32: 2.11 vs 2.97 |
| Write-only single ops | **re-measure after #29** | 0/100: 0.37x (1e3), 0.49x (1e6) |
| Fire-and-forget writes (`a`) | **DROP** | not a write-cost loss but a fairness one: up to 3332x op skew between client schedulers at S=32, and no read-your-write. The language has no `put_nowait` |
| Transaction, commit by root CAS + rebase (K) | **SHIP (S3), as part of H**; against the owner, **re-measure after #29** | beats W in every cell (ties aside at low S on 8r8w); 1e3 1r1w S=8: 8.92 vs 5.02 Mtx/s; rebase: 10.3 vs 5.54 Mtx/s at 1e6. Against the PARKING owner `Op` (the runtime's normal wait) K wins almost every cell; against the POLLING owner `Of` (a best case, a client spinning on a flag) it loses at S>=8 on most write-bearing shapes (1e3 1r1w: 8.92 vs 17.2 at S=8, 3.66 vs 8.64 at S=32). Reads (16r0w) win against both. The `Of` losses are write losses: they read "re-measure after #29" and S3's acceptance row reports both owners |
| Transaction, single writer only (W) | **DROP**; H's fallback here is a commit gate instead (DEC-68-17) | no cell where it wins alone |
| Hybrid H (K for one re-run, then W behind a gate) | **SHIP (S3) the policy**, with a commit gate in W's place (§7.1, DEC-68-17) | fairness: two 64r1w clients get 14 tx/s under K and 261k/s under H (S=8), at the cost of short-transaction throughput, 10.4 to 5.4 Mtx/s |
| Hard `retries` cap with abort | **DROP** | a cap of 4 aborts 41-82% at S=32 on hot shapes and barely changes throughput: it trades aborts only; H is the alternative |
| Hot-key 8r8w transactions | **re-measure after #29** (and after R0) | 1e6, hot 16, S=8: K 0.831 vs O 5.93 Mtx/s. Contention, not only layout, so #29 may not close it; the row stays an open verdict |
| Iteration, inserts in a transaction, heap values | **row owed before the slice ships** | not measured: the txn spike used a replace-only key set, so the rebase never met a shape change |
| `shared List` (dense int keys) | **SHIP (S5)**, row owed | sequential int keys read about 5x faster than scrambled at 1e6 (`a`, 99/1, S=8: 197 vs 57.4 Mops/s); `append` contends on the tail path (no length word: the index is the snapshot's last key + 1); the S5 spike row (`docs/ptrie/README.md` "Dense tries", loaded box): 99/1 S=32 137 vs owner 32 Mops/s, 0/100 2.5 vs 29 |

Three caveats bias the verdicts, and S0 removes them before any acceptance
row is read:
- The owner control used the serial **string** hashmap with 11-byte keys, so
  a scalar-keyed owner table would do better. O and L are conservative
  controls.
- The parked-owner numbers predate the 1 ns timer slack
  (`docs/scheduling.md`; a 10 us nap took about 60 us). Every `park` column
  of the control is re-measured.
- With eight tasks per scheduler, the owner drains a batch per wake (the
  "owner batch" column is the mean batch size, not a throughput); `L` then
  reached 3.27 Mops/s at 50/50, S=8, spin, against A's 3.71. An acceptance
  row compares against the BEST control, batching owner included.
- Spike 1's `A` wrote through the in-tree single writer (`ptrie_writer.c`), not
  by client CAS. S1's single-op CAS commit was measured only inside spike 2's
  transactions, so S1's acceptance row is its first real measurement.

S0's harness (`bench/shared_coll/`) controls for the first and third: its
owner holds a `Dict[int, int]` and its batching owner is measured beside it.
The first run (§9, S0 as built; LOADED, an idle run owed) keeps every SHIP
verdict above at S=8 against the batching owner and reproduces the hot-key
write loss (enum keys, 50/50: 0.4x).

## 2. The surface

### 2.1 Types and construction

```python
counts: shared Dict[int, int] = {}
seen: shared Set[str] = {}
log: shared List[int] = []          # S5
```

`shared` is a TYPE QUALIFIER (DEC-68-24, as built by N1): one word, and the
type it qualifies picks the protocol (DEC-68-29, a table row per admitted
type; `Dict`, `Set` and `List` today). An empty `[]` in a `shared List` slot
is a new empty one. `shared T` is a distinct type, assignable
neither to nor from `T`. An empty `{}` in a shared slot is a new empty one
(target-typed); where no annotation fixes the type, `shared Dict[int,
int]()` constructs one explicitly, and `shared Dict[K, V](d)` copies Dict
`d`'s entries in (replacing DEC-68-1's `SharedDict.of(d)`), as `shared
List[T](xs)` copies List `xs`'s elements in, in order, in one commit
(#1196). A non-empty literal or a plain `Dict` value in a shared slot is
refused for now; copy it with the explicit form. A shared collection is a
HANDLE. Copying the binding copies the handle, and every holder sees the
same collection, as with `Chan`. The collection is destroyed when its last
handle goes.

### 2.2 Operations (each one is atomic by itself)

| Spelling | Meaning | Ships |
|---|---|---|
| `d[k]` | value copied out; a missing key faults with `Dict`'s "key not found" fault (`faultmsg.h`) | S1 |
| `d.get(k, dflt)` | as `Dict` (the one-argument form follows `Dict` when the optional type lands) | S1 |
| `k in d`, `len(d)` | snapshot membership; O(1) count kept in the root record (`len` refused inside a block, §4.2 rule 7) | S1 |
| `d[k] = v`, `del d[k]` (DEC-68-19) | one acked commit each (read-your-write) | S1 |
| `d.setdefault(k, v)` (user ruling 2026-11-12, gitea #1056) | ONE get-or-insert commit: `velo_ptrie_update`'s callback stores `v` only when it sees the key absent, and the call returns the value in place after the commit (of racing inserters exactly one wins). INSIDE a block: a snapshot read, then a buffered write on a miss. With `+=` it is the counter idiom: `d.setdefault(w, 0)` then `d[w] += 1`, no pre-seeding | #1056 |
| `d[k] += 1` (any augmented assignment) | OUTSIDE a block: ONE atomic read-modify-write against the live root, a one-statement transaction (DEC-68-6). INSIDE a block: a snapshot read plus a buffered write (§2.3, §4.1) | S1 (outside), S3 (inside) |
| `s.add(x)`, `s.remove(x)`, `x in s`, `len(s)` | set forms, as `Set` spells them (`len` refused inside a block, §4.2 rule 7) | S1 |
| `for k in d`, `d.keys()`, `d.values()` (`d.items()` when `Dict.items()` lands) | §3.2 | S4 |
| `xs.append(v)`, `xs.extend(ys)`, `xs[i]`, `xs[i] = v`, `xs[i] += v`, `xs.pop()`, `len(xs)` | dense list (`extend`: a plain List's elements as ONE commit at consecutive indices, `velo_ptrie_append_many`; deferred like its appends in a block) (the index is the path, `len` the last index + 1 of one snapshot); a negative index counts back from that snapshot's end; each miss is `List`'s own fault; NO middle insert or delete (it re-keys O(n); no spike row supports it), so `insert`, `remove` and `del xs[i]` are refused by name; `xs.copy()`, slicing, `in` and iteration read ONE snapshot each (a copy and an iteration go through `velo_lang_shared_walk`, O(n); `v in xs` searches it in place and stops at the first match, `velo_lang_shared_list_has`; `xs[a:b]` (no step) reads just its window, `velo_lang_shared_list_range` over `velo_ptrie_walk_slice`; both of those take the snapshot AFTER their needle or bounds are evaluated, so a bound that writes the same List sees its own write, while a written `xs.copy()[...]` still copies first (gitea #1220); a loop runs over the snapshot taken when it starts, so appends during it are not iterated, unlike a plain List; refused in the List's own block, B10; #1196); `xs[i] op= v` on int / float elements is one atomic update (`velo_ptrie_update_at`; in a block a validated read plus a buffered write, #1196); in a block, DEC-68-31 | S5 |
| `with d.transaction():` | §4 | S3 |

An operation that `Dict` has and this table does not name (for example
`pop`, `clear`) is refused by name in v1. Each one is a later widening with
its own row (`update` landed with the bulk ops, `setdefault` with #1056).

### 2.3 A read-modify-write is never two operations

`d[k] = d[k] + 1` outside a block is two commits and loses updates under
contention, exactly as two messages to an owner would. The checker accepts
it, because it is well-typed and some programs want last-writer-wins, but
a compile-time warning names it: "two operations on a shared collection;
use `+=` or a transaction". `d[k] += 1` is the atomic form (DEC-68-6).
The warning is not raised inside a block, where `d[k] = d[k] + 1` reads the
snapshot and is correct.
The same warning is raised when the value reaches the read through a local
(`v = d[k]`, then `d[k] = v + 1`): a per-task-body dataflow check
(typecheck_rmw.c), by name and in source order, for shared and served
collections alike. A read outside a block still taints a write inside it (the
block's write is blind). A tuple target is the same dataflow (the parser desugars it); the arms of an
`if`, a `match` and a loop body are alternatives whose taints are joined
(`if c: v = d[k] else: v = 0` keeps the taint, a rebind before the store in
the same arm clears it), and a loop body is walked twice, which finds a
store that precedes its read in the body.

Inside a block, `d[k] += 1` is NOT the live atomic operation. It reads `k`
from the block's snapshot (or from the block's own write set), records `k`
in the read set when the read came from the snapshot, and buffers the
write, exactly as `d[k] = d[k] + 1` does in
the block. A block therefore never mixes two views: every read it makes,
`+=` included, is of its one snapshot, and commit validation decides
whether that snapshot still holds. If the live atomic form ran inside a
block, the block would read part of its state from the snapshot and part
from the live root, and its commit would validate a view it never acted on.

### 2.4 Names against `docs/lang/naming.md`

| Name | Rule | Status |
|---|---|---|
| `shared` (the type qualifier: `shared Dict[K, V]`, `shared Set[T]`) | R104 (a contextual qualifier word, as R101's effect words) | settled: DEC-68-24, replacing DEC-68-1 (a)'s `SharedDict` / `SharedSet` / `SharedList` |
| `transaction` (the method opening a block) | R3 (snake_case), R11 (methods for container ops) | settled: DEC-68-2 (a) |
| `get`, `add`, `remove` (on a set), `append`, `pop` (on a list), `keys`, `values`, `items` | R3 borrowed, the spellings `Dict`/`Set`/`List` already have | settled |
| `del d[k]` (removal from a `shared Dict`) | `Dict` has NO removal today (no `del` statement, no `pop` method; probed 2026-11-07); `del` is an existing Python statement word, landing on `Dict` first | settled by the user: DEC-68-19 |
| `shared List[T](xs)` (the copy) | R104; Python's `list(xs)` copy spelling, as the Dict copy's | settled: N1's explicit copy-in ruling (2026-11-08), #1196 |
| `shared Dict[K, V](d)` (the copy) | R104; Python's `dict(d)` copy spelling; replaces `SharedDict.of(d)` | settled with DEC-68-24 |
| the missing-key fault | `Dict`'s existing "key not found" fault | settled (no new name) |
| `with ... :` | an existing statement head; no new keyword, so R10 is untouched | settled |
| the @-config for building a value in the pool | R5 (lowercase attribute) | deferred to S6: DEC-68-9 (a) |

## 3. Reads never hold a node across a yield

QSBR frees a displaced node once every scheduler has passed a slice
boundary (`velo_qsbr_quiescent` in `velo_scheduler_slice`). A pointer into
the trie that survives a park or a coop yield is therefore a use-after-free.
The design keeps that from happening by construction, not by a new escape
analysis.

### 3.1 Copy-out (v1, every read)

Every read returns a VALUE that the backend owns, never a view:
- **a scalar, char, enum or bool**: the leaf word, as it is;
- **a str or bytes**: a fresh string minted in the reader's current
  allocation scope by the backend's own mint API (the VM's
  `velo_lang_string_alloc`, native's cgstr mint), copied from the pool's
  bytes inside the read call;
- **a struct** (S6): the existing deep copy, run from the pool's image. A
  `velo_lang_struct_layout_memcpyable` layout is one `memcpy`.

The read call finds the leaf and copies in one runtime call that never
parks, so the node is dead to the reader before the call returns. The
checker needs no rule for this. The result is a fresh object, so the
scoped-pool escape predicate (`velo_lang_scope_value_escapes`) sees an
ordinary allocation, and a loop-iteration rewind reclaims it.

### 3.2 Iteration

A `for` loop's body may park, so the loop cannot hold a snapshot root across
iterations. Outside a block, iteration is a KEY CURSOR: each step looks up the
next key after the last one from the CURRENT root, copies out one entry, and
holds nothing in between. That is weakly consistent: no entry is seen twice, an
entry present throughout is seen, and an entry added or removed mid-loop may or
may not be seen (Java's `ConcurrentHashMap` contract). The order is key order
for path-held keys and hash order for hashed ones, not `Dict`'s insertion order
(DEC-68-7). A hashed key's collision bucket has no order of its own (a struct
key has only `__eq__` and `__hash__`), so the cursor steps a whole BUCKET at a
time: it copies out every entry of one hash in one step, and the guarantees
above hold per hash. Inside a transaction block (no parks, §4) iteration walks
the block's own snapshot, so it is consistent. Row owed before S4: none of the
spikes measured iteration.

### 3.3 Borrowed views (later, S7, only if measured)

Inside a transaction body nothing parks, so a read could return a borrowed
view into the pool for the length of the block (zero copy). Its confinement
would ride the existing machinery: the M4 `frozen` fact makes it immutable,
and M6's `reach` summary refuses it escaping the block. This is an
optimization with no row behind it yet. v1 copies out everywhere, and the
two backends agree trivially.
