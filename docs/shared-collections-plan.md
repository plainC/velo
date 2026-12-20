<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The dream trie: settled model and slice order (gitea #68, #29)

**Mandate (user, 2026-11-08):** "let's try to get the dream trie right.
Transaction model should be correct. Performance is also important. Whatever
you can make work under these, let's do it." The orchestrator rules the open
#68 questions under that mandate, in that priority order: a ruling that
would make the transaction model incorrect is never taken for speed. The
rulings below are recorded as DEC-68-21..29 in
`docs/shared-collections-design.md` §10. This page holds the reasoning and
the order. The user can overrule any of them.

## The model in one paragraph

A **shared value** (`shared T`, DEC-68-24) is one copy-on-write trie with
one root. Everything stored structurally under that root, its fields and
the unqualified collections inside it, is read as ONE snapshot and committed
by ONE CAS. A `shared` value inside another is a reference to a second root
and commits on its own. A `with s.transaction():` block reads one
snapshot of ONE root, buffers its writes, validates its whole read set (with
absent keys, DEC-68-18) at commit, and re-runs when it loses. The commit
gate (DEC-68-17) bounds starvation. **Serializable per root; nothing is
atomic across roots.** Commutative updates the body never reads are merged
at commit instead of validated, so hot counters stop conflicting.

## Rulings

**DEC-68-24: `shared` is a type qualifier. SETTLED (user 2026-11-08)**;
supersedes the `SharedDict` / `SharedSet` / `SharedList` names before
0.1.3 ships them. `shared T` is the shared form of any shareable type:
`m: shared Dict[str, int]`, `s: shared Set[int]`, `a: shared Address` (a
plain `struct Address`, qualified where it is USED; a struct is shareable
when all its fields are). Inside a shared value an unqualified collection
is STRUCTURAL (same root, commits with it: DEC-68-22 (b), DEC-68-23); a
`shared` one is BY REFERENCE (its own root and CAS: DEC-68-22 (a)), at
any depth: `shared Dict[str, Dict[str, int]]` is one tree, `shared
Dict[str, shared Dict[str, int]]` nests roots. `shared` is a contextual
keyword in type position only (it is an ordinary identifier elsewhere,
e.g. in cuda.velo and http.velo); vetted against docs/lang/naming.md in
the rename slice, with its row there. Recommendations, open until the
slice: (1) construction is target-typed (`m: shared Dict[str, int] =
{}`, a plain value flowing into a shared slot is a COPY into the trie),
with an explicit `shared Dict[str, int]()` where no annotation fixes the
target; (2) `shared T` is a DISTINCT type, never assignable to `T` (other
ops, reference semantics) and no implicit conversion back; (3) `shared
int` (a shared scalar cell) later, not in the rename. Order: the rename
lands after S3d and before 0.1.3 is tagged; the dream docs follow.
*As built (N1):* (2) and (3) as recommended, and naming.md R104. (1) in
part: `{}` in a shared slot and `shared Dict[K, V]()` construct, and the
COPY is the explicit `shared Dict[K, V](d)` (S1's copy, renamed); an
implicit copy of a non-empty literal or a plain value flowing into a shared
slot is refused for now (a distinct type), and so is a Set copy.

**DEC-68-30: a parking callee's handles are its caller's. SETTLED (user
2026-11-12).** A
sync-called parking callee (native's hidden spawn) whose result may hold a
Chan or a shared handle BORROWS its caller's channel pool, so a handle it
mints belongs to the caller from birth, as on the VM, and it may return
one, minted or passed through, bare or in a List, Dict or tuple
(`task_borrows_caller_chans`). Sound because the caller is blocked for the
call, the hidden child is pinned to its scheduler, and a give-up keeps the
pool's owner alive and reports to it; a spawned task still may not return
one. Cost: a channel the callee mints as a temporary lives in the caller's
pool until the caller ends, as on the VM. Rejected: moving handles between
pools at the return, refcounting the handle, keeping the shape VM-only.

**DEC-68-29: one qualifier, a protocol per type. SETTLED (user
2026-11-08).** `shared T` means "several tasks may reach this at once, by
a protocol safe for T"; the TYPE picks the protocol, from one table:
collections and structs (DEC-68-24) are the copy-on-write trie with
one-root transactions and QSBR reclaim; `shared Tensor[...]` /
`shared Array[...]` are an IMMUTABLE buffer under an atomic refcount,
freed at the last release (no grace period: no uncounted pointer exists),
zero-copy across spawn / send / await and as a borrowed `const` pointer to
C, with no transactions; `shared int` and the other scalars are an ATOMIC
cell (acquire load, release store, `x += e` one fetch_add, one CAS method
named in its slice), a block on one refused. A shared tensor is read-only
to every holder (a writer beside readers is a race): mutate a plain copy;
publishing `s: shared Tensor[...] = t` MOVES t's buffer when t is dead
after (else copies); views retain the buffer. A `shared int` FIELD of a
struct is its own atomic cell (by reference); an unqualified scalar field
is in the struct's trie. N1 builds the qualifier TABLE-DRIVEN (admitted
T, per-type protocol) so the tensor and atomic arms are rows; those arms
are #395's (0.2.0), replacing #396's "invisible" stance for tensors.

**DEC-68-21 (shared struct): SETTLED, as recommended.** `a: shared
Address`. A struct of N fields is a single-node trie keyed by field index:
at W6, up to 64 fields fit one node. Reads are one consistent snapshot of
every field. A write copies the node and CASes the root, and a multi-field
update is a block. Per-field atomics are rejected: they give up the
consistent view. A hot scalar field is handled by DEC-68-25's merge, not by
an atomic. *Correctness:* one root, so a block is serializable over the
whole struct. *Performance:* a read is one acquire-load plus one node, the
same as today's shared Dict.

**DEC-68-22 (nesting): SETTLED, both forms, spelled by DEC-68-24.** By
reference (`shared Dict[...]` inside) ships FIRST: it reuses S2b's value ops
(retain on store, release after a grace period), and writers to different
inner roots never contend. STRUCTURAL (unqualified `Dict[...]` inside a
shared value) ships with S6 (struct values), because it needs the per-field
key paths. *Performance:* choosing between them is the user's contention
knob, visible in the type.

**DEC-68-23 (unit of atomicity): SETTLED.** One block means one root. The
checker REFUSES a block that writes, or reads, any second root. That
includes reading another root "just to look": a read outside the block's
snapshot breaks serializability (a read-only anomaly). The program reads it
BEFORE the block, and the value is then an input, not part of the
transaction. Multi-root commits (gates plus two CASes, or MCAS) are NOT
planned. Cross-root workflows are split by the program into one block per
root. That is a saga: correct per step, not atomic as a whole, and the docs
say so. *Why not MCAS:* every reader's root load would pay a descriptor
check, the hot path this design keeps at one acquire-load. TPC-C's remote
Payment (15%) and remote stock (1%) are measured as split blocks, and the
consistency conditions they touch are checked at quiescence.

**DEC-68-25 (commutative merge): NEW, SETTLED.** Inside a block, `x += e`,
`x -= e`, `x |= e` and `x &= e` on a shared int or int-like cell whose
value the body never READS is recorded as a DELTA. At commit it is applied
to the NEWEST value instead of being validated, so two blocks bumping the
same counter never conflict. *Correctness:* these ops commute (velo ints
wrap, so `+` is commutative modulo 2^64, and the bit ops commute), and the
body's outcome does not depend on the cell, so every interleaving is
equivalent to a serial order. A body that READS the cell, a branch on it,
a check `>= 0` or a print, makes the op an ordinary read-write that is
validated. The checker decides this statically from the TXN-PURE
analysis (a read of the cell anywhere in the body, before or after the op,
or a plain write to it, disqualifies). The key's PRESENCE is still read
and validated: an absent
key faults in `d[k] += 1`, so the body does depend on presence. Only the
VALUE goes unvalidated. *Scope
v1:* int cells (struct fields, Dict values). Floats are excluded, because
their `+` is not associative. *Performance:* it removes the YTD, ledger,
counter and http_stats hotspots, the case where the S0 run showed writes
collapsing. It amends DEC-68-6's in-block `+=` (validated today).

**DEC-68-26 (ordered composite keys): NEW, SETTLED.** `Tuple[int-like, ...]`
keys are admitted on Dict, Set and the shared forms. Their elements are laid
on the PATH in order (big-endian, sign-flipped), so the trie is ordered
lexicographically and a range `[lo, hi)` is a subtree walk. A tuple with a
str element hashes that element, which keeps one-root atomicity but loses
order there. The range read's name, `irange(lo, hi, reverse=False)`
(Python sortedcontainers, R3), is vetted in the slice against naming.md.
*Correctness:* a range read inside a block records the RANGE in the read
set (phantom protection, DEC-68-18's absent-key rule widened to a range).
*Performance:* range scans become O(k + log n) with no sort.

**DEC-68-27 (methods in a block): NEW, SETTLED, later.** A method of a
shared struct, called on the block's own root inside that block, takes part
in the block when its body passes TXN-PURE with `self` as the root.
Otherwise it is refused, as today. Small and correct, but not needed first.

**DEC-68-28 (hot counters that are READ, e.g. TPC-C `next_o_id`): SETTLED
for v1, the gate.** A read-modify-write the body uses (the order id is used)
cannot be merged. It is validated, and under contention the DEC-68-17 gate
serializes it (row-lock-like). Assigning at commit (an "allocate an id"
op) is not designed and not planned. The gate's fairness and hold-time row
(S3c's owed bench) decides whether that needs revisiting.

**Not adopted:** exposing a commit position (`with s.transaction() as tx:`,
`tx.seq`), a cross-root read inside a block, and multi-root commits.
Correctness tests use a per-key version check instead, which needs no new
surface.

## Slice order

Each slice is gated by the #68 protocol: a full review, both backends,
parity, ASan parity, tsan_cores, and exact invariants with teeth.

1. **S3d** (#1050, running): hash a key once per attempt operation.
2. **N1 rename** (DEC-68-24), LANDED: `SharedDict`/`SharedSet` become
   `shared Dict` / `shared Set`. This adds the `shared` type qualifier,
   target-typed construction and the naming.md row (R104). Before 0.1.3 is
   tagged.
3. **S2c** struct keys: needs its four dunder rulings. The orchestrator
   rules them under this mandate when the lane brings them.
4. **SS1 shared struct** (DEC-68-21): single-node trie, scalar and
   by-reference collection fields, blocks over fields.
5. **M1 commutative merge** (DEC-68-25): the delta record in an attempt,
   the checker's never-read test, and pins (two blocks bumping one counter
   never re-run; a body that reads it does).
6. **S4 iteration**, plus **K1 ordered tuple keys** (DEC-68-26), plus range
   reads with range validation.
7. **S6 struct values + structural fields** (DEC-68-22 structural).
8. **S5 shared List**.
9. **Benchmarks**, as each slice lands: SmallBank (bench/shared_coll), then
   TPC-C-lite (New-Order + Payment + Order-Status) with its consistency
   conditions as exact invariants, local and split-remote.

**Performance track, in parallel:** the census estimates (bugs lane),
then level compression versus inline key suffixes on the measured
breakdown; #1064 (the W6 insert burst: batch path copies / transients); an
idle re-time of FOLD 1; and the gate fairness row.
