<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections: the runtime (§7)

Part of the shared-collections design (gitea #68). Section numbers run
across the set: §1-§3 [surface](shared-collections-surface.md), §4
[transactions](shared-collections-transactions.md), §5-§6 [keys, values and
the handle](shared-collections-values.md), §7
[runtime](shared-collections-runtime.md), §8 [limbo
runaway](shared-collections-limbo.md); the Current state, the §9 slice plan
and the §10 decisions (DEC-68-*) are in the [core
doc](shared-collections-design.md).

## 7. The runtime

### 7.1 Commit

- **Single operation**: a one-key transaction. Build the path in the attempt
  chunk, then CAS the root. On failure, rebase (re-find the key from the new
  root and rebuild its path). For an augmented assignment the rebase
  RE-READS the leaf from the new root and recomputes the value (reusing the
  value computed against the old root is the lost update the S1 sum pin
  catches); a missing key there faults as `d[k]` does. It never re-runs user
  code, because a single op has no body.
- **Block**: §4.1. The trie keeps the count and no version, and a
  read-set entry is (key, leaf identity) or (key, absent) (§4.1,
  DEC-68-18). For a hashed key, absent is checked by key equality inside
  the bucket, not by bucket identity (bucket identity would re-run the block
  on any colliding insert). An ungated rebase validates leaf identities by
  pointer, which is ABA-free only because the attempt has NOT reported
  quiescence since its snapshot: every leaf it read is still protected.
  The commit builds every write on one root in one TRANSIENT build: a node
  the build created is updated in place by a later write, so a block (or a
  bulk op) copies each shared upper node once (#1064; `docs/ptrie/README.md`,
  "Attempts").
- **Bulk op** (#1064, C only so far): `velo_ptrie_insert_many`,
  `_update_from` (dict update and set union, one name, ruling 5),
  `_intersect_from`, `_difference_from`, each ONE commit on dst with src
  read from one snapshot; the op picks its build (the attempt build, the
  merge walk or a rebuild; `docs/ptrie/README.md`, "Bulk operations").
  User rulings 2026-11-09: (1) a bulk op becomes gate-eligible after ONE
  lost CAS, with no size-cap split; (2) a non-mutating op with a shared
  operand (`s | t`) returns a plain Set, copied out; (3) inside a block,
  `|=`, `update` and `-=` buffer as blind writes and `&=` is refused in v1;
  (4) the W=6 single-op insert gap (#1064) is accepted; (5) above. The velo
  surface is a later slice, after the naming review.
- **The fallback: a commit gate in the root word, no writer task
  (DEC-68-17).** The GATE is a bit in the published root word (the root
  pointer is aligned, so a low bit is free; a reader masks it and is
  otherwise unaffected). Every commit, single ops (`d[k] = v`, `del`, `pop`,
  `+=`) included, CASes from an UNGATED root, so while the bit is set every
  other CAS fails by construction: no separate flag, no Dekker-style
  ordering argument, no committer that "passed the check" late.
  - **Eligibility and handoff.** A client becomes gate-eligible after one
    re-run of its body, and an attempt abandoned behind a held gate counts
    as that re-run, so a plain committer cannot be abandoned without bound
    behind back-to-back holders. Eligible clients take a TICKET (a
    fetch-add on a per-trie ticket word) and acquire the gate in ticket
    order, by CAS of the ungated root to the same root with the bit set. A
    later ticket spins until its turn.
  - **The holder** RE-RUNS the body against the root it gated (it reported
    quiescence while it spun, so it keeps no earlier read set), which
    nothing else can replace, so its validation is trivially true, and
    commits by CAS from the gated root to the new, ungated one: one CAS,
    first try.
  - **Every exit clears it.** Commit clears it (the new root is ungated).
    ABORT (`!`, `fail`, a fault) clears it by CAS back to the ungated root;
    that release is an obligation of the ABORT edge in the exit plan
    (§4.3), never a backend's own step. S3 pins it: a gated body that
    faults, then a second committer that must still commit, on both
    backends.
  - **Spinners.** A committer whose CAS fails on a gated root abandons its
    attempt (resets its chunk), reports quiescence (it now holds no node),
    then spins: a short CPU-pause spin, then an OS-level backoff
    (`sched_yield`, never a velo yield, which would make the block a resume
    point). The OS backoff covers a holder whose THREAD is descheduled
    mid-body when schedulers outnumber free cores. It then RE-RUNS its body
    from the fresh root, never rebases: once it has reported quiescence,
    QSBR may free a leaf its read set names and the allocator may hand the
    same address out as a new leaf for that key, so a pointer-equal
    validation would pass on a changed value (ABA, a lost update).
  - **Why it cannot deadlock.** The holder never parks or yields while
    holding the gate, so no task on its own scheduler can be waiting on it,
    and every exit releases it. Nothing parks, so the block is not a resume
    point, and no registration or task needs termination wiring.
  - **Quiescence.** Besides the spinners above, a client also reports
    quiescence after an UNGATED validation failure, before its re-run,
    because a starved client would otherwise stall reclaim for everyone
    (the spike's rule, #917; with the writer's own reclaim, §7.4, four
    non-yielding writers' limbo stays about one batch deep on average:
    `test_nonyielding_transactions_keep_limbo_bounded`).
- **As built (R1d-1, single ops).** `velo_ptrie_insert`, `velo_ptrie_update`
  (the augmented op: its callback is called again on each rebase, against the
  re-read key) and `velo_ptrie_remove` (user ruling 2026-11-07: 1 removed, 0
  absent, the caller faults a miss) all go through one commit: descend the
  published root (the one descent, `pt_descend`), decide, rebuild in the
  attempt chunk, CAS. A remove folds the node it empties and an internal
  node it leaves one child, so the shape stays that of a fresh build. Pinned
  by `test_ptrie_remove`, `test_ptrie_update` and `test_ptrie_multiwriter`
  (eight writers: an exact update sum, each key removed exactly once), the
  last a `tsan_cores` row. The callback is `bool fn(old, present, ctx,
  &out)`: returning false declines the write inside the same commit, which
  a conditional write (insert-if-absent) needs and a `-> value` shape cannot
  say (a refinement of the approved shape, for the user to confirm). A
  writer without an owned scheduler is no QSBR participant, so it holds the
  trie's own-domain lock for its whole write.
- **As built (R1d-2, attempts).** `velo_ptrie_attempt_create` / `_begin` /
  `_find` / `_insert` / `_remove` / `_commit` / `_abort` / `_destroy`. The
  read set records (key, present + value word) or (key, absent); a read the
  attempt's own write answers records nothing. Commit builds every buffered
  write on the snapshot in the attempt chunk (a node an earlier write built
  and a later one displaced is released at once), CASes, and on a lost CAS
  validates the read set against the new root: valid, it rebases (no
  quiescence was reported, so comparing words is ABA-free); invalid, or
  behind a held gate, it abandons, reports quiescence and answers
  `VELO_PTRIE_CONFLICT`, and the next begin is gate-eligible (ticket order,
  the gate CASed into the ungated root's low bit). The holder commits by one
  CAS from its gated root; abort and every failing exit release it. A
  single op meets a held gate by waiting (spin, then OS yield). A thread
  holds at most one trie (a gate, or the own-domain lock an attempt on a
  thread without an owned scheduler holds from begin to its end): while it
  does, its writes to any ptrie and its other begins are refused, which
  rules out waiting on itself and two holders waiting on each other (the
  language's one-collection rule, DEC-68-10, matches). Pinned by `test_ptrie_attempt` (the deterministic phantom, a changed
  value, a disjoint rebase, own writes, remove, the gate holder's abort,
  read-only and set attempts, many writes, a bare-thread attempt, one hold
  per thread, a single op waiting out the gate; also at WIDTH 6) and the
  eight-writer transfer (sum conserved), check-then-insert (each key
  claimed once) and attempts-mixed-with-single-ops rows of
  `test_ptrie_multiwriter`. Teeth: the absent-key
  validation neutered fails the phantom; an abort that keeps the gate fails
  the holder case.
- **Measured vs designed.** The spike's H gated a single WRITER task, which
  the client parked on. Its fairness (261k/s for the long clients) is the
  bar this gate must meet, but the gate itself is unmeasured: S3's fairness
  row is owed against it.

### 7.2 Memory layout (the issue's three asks, then the #29 track)

1. **No 64-bit list indices.** `shared List`'s index is the path; the leaf
   holds only the value word. Dense indices fill nodes, so the deepest level
   is a FULL node: bitmap-free (L1, item c).
2. **No NULL value slots in sets.** A set's deepest node is header-only: the
   bitmap IS the membership, with no `children[]`. Today's
   `velo_ptrie_node_t` stores a value word per child at the deepest level
   (`src/velo/lib/ptrie_node.inc`).
3. **A key the path holds is not stored again.** Path-held keys store
   nothing; hashed keys store the key in the leaf or bucket (§5.1).

**As built (R1c).** Asks 1 and 3 hold: the trie stores no index, and a key
only when it is inline (§7.2 L1); `test_ptrie_value_model` pins it exactly
(headers, one word per edge, one value word per key, plus a key word per
inline key and a datamap word per node holding any). Ask 2 is `velo_ptrie_create_with(0)` (user ruling 2026-11-07,
option (a)): a set is a trie of no value, not a separate API family; its
deepest nodes are header-only, marked by the top bit of `pt_meta` and
decoded only in the seam. A set is exactly one word per key below the map (a dense int set:
0.77 B/key at WIDTH 5); `velo_ptrie_contains` answers presence for both.

**Track L1 = gitea #29, level compression** (from #29's body as the user
summarised it, 2026-11-07; only (f) is implemented):
- (a) lift a subtree with few children into its parent (level compression);
- (b) drop the stored prefix when it is all zero;
- (c) bitmap-free nodes for the all-children, all-but-one and two-children
  cases;
- (d) dynamic width;
- (e) **the W=6 packing correction.** `node-layout.md` records W=6 as a
  24-byte node, but a 64-bit bitmap + a 58-bit prefix + a 4-bit
  prefix_length is 126 bits, which fits 16 bytes. W=6 therefore compacts one
  word less than the table says. The prefix needs at most 58 bits because
  the root level is partial: the two high bits of the 66-bit virtual key are
  always zero and are not stored. The README's W=6 numbers (+25% memory,
  +16% insert) also came from a build without native popcount (the user,
  2026-11-07; the README does not record its build), so its recommendation
  is unproven in both directions;
- (f) a NODE-ACCESS SEAM: decode the header AND look up a child by index in
  ONE place, so the packing and the node layout can change without touching
  every walker. **LANDED**: `src/velo/lib/ptrie_node.inc` (the `pt_node_*`
  calls: prefix, prefix length, branch levels, child count, has/get/set
  child by branch index, node sizes, the builders and `pt_node_destroy`) is
  the only code that reads or writes a node field; it poisons the field
  names after its accessors, and ctest `ptrie_node_seam` proves the poison
  is live;
- (g) **a layout bit for level-compressed nodes** (the user, 2026-11-07). The
  packed W=6 header uses 126 of its 128 bits. One spare bit, set to 1, marks
  a LEVEL-COMPRESSED node with an entirely different layout, aimed at the
  most common shape in a sparse trie; the user has seen it compact a sparse
  trie by 10-20%, with no effect on a dense one. The bit is decoded once, at
  (f)'s node-access seam (which also does the child lookup the other layout
  changes), so no walker tests it. Both W=6 spare bits are now taken (bit
  63 the variant, bit 62 inline entries), so at W=6 (g) needs another mark;
  W=5 still has free bits (bitmap word bits 33-63). It is how (a)'s
  level-compressed node is marked. Where it should pay for the shared collections (the
  user's expectation, to be confirmed): int-keyed lists and small sets are
  the sparse workloads, while str-keyed dicts on hashed keys are likely
  denser. A dense `shared List` fills its leaf nodes, which item (c) already
  serves, so the census should separate dense from sparse int keys. **#29's
  cluster census confirms the shapes on Velo's own key sets** before the
  bit's layout is fixed.

**#29's cluster census has run** (`docs/ptrie/README.md`, "Cluster
census"): Velo's tries are dense (int sequences, lists) or very sparse
(hashed and random keys, 80-94% 1-2 child nodes), and the sparse trie's
common cluster is a parent with its keys' 1-child leaf nodes. Folding those
leaves into the parent saves 37-45% of node bytes (LANDED 2026-11-08 as
INLINE ENTRIES, CHAMP-style: 1M random keys 36.0 -> 21.4 node B/key, a hit
-48%; `docs/ptrie/README.md`, "Inline entries"); a one-word header for 1-2
child nodes 13-24%; an all-zero prefix (b) is almost never stored, and
level compression of prefix-free children (a) finds nothing.

L1 runs beside the language slices. It is a prerequisite for re-reading
every "re-measure after #29" verdict in §1, not for S1. Sequencing: L1's
item (f) lands before R1, so R1's leaf changes (items 1-3 above) are written
against the one node-access seam and not re-done when the layout changes.

### 7.3 The pool

One process-wide pool with per-scheduler size-class lists and a global batch
stack: the spike's `mag`, which held 148 MB at 1e6 keys (preload 146 MB) and
ran 10.4 Mtx/s against malloc's 2.89. A per-attempt bump chunk lost (6.2 GB
RSS: long-lived nodes pin chunks), so bump stays only for the attempt's
unpublished nodes. Process-wide, not per trie, because a retired node may
outlive its trie in limbo (DEC-68-12).

**As built (R1b).** The pool is `src/velo/lib/ptrie_pool.c`: 8-byte size
classes, two magazines (arrays of 64 block pointers) per class per
scheduler (a thread without an owned scheduler shares one locked set), and a
locked per-class depot bounded at 1 MiB. The attempt chunk is the attempt's ALLOCATION LOG over the
pool, not a separate bump region: resetting it hands its nodes straight
back to the writer's own magazines (LIFO, so a rebuild reuses the same hot
blocks), which keeps "unpublished nodes never reach QSBR" without a copy of
the published nodes out of a bump region at commit. Measurements:
`docs/ptrie/README.md`, "The node pool".

### 7.4 QSBR

Retire into the RETIRING scheduler's domain (one per participant). Today
each trie owns one domain (`ptrie.c`), and only its single writer retires
into it; with many writers that changes to a domain per scheduler.
Reclaim is bounded and quiesces between batches (R0, §8). R0 supplies the
backpressure MECHANISM (a bounded batch and a high-water-mark query in
`qsbr.c`); G0 owns the POLICY: a scheduler whose limbo passes the mark
reclaims a bounded batch before its next commit.

**The GC task (gitea #1017, slice G0).** Today `velo_ptrie_gc_task_t`
(`ptrie_gc.c`) yields every slice forever: it never parks, nothing wakes
it on a retire, its pass has no budget, and it slows no writer. G0 makes it
a real task, ONE PER SCHEDULER (one per domain, matching R0's per-scheduler
domains and `velo_qsbr_reclaim`'s single owner):
- it PARKS while its domain's limbo is empty, and a retire on its OWN
  scheduler wakes it, so no wake crosses a thread;
- each pass is bounded (R0's batch) and reports quiescence between batches;
- it owns the commit-time POLICY: a commit on a scheduler whose limbo is past
  the high-water mark first reclaims a bounded batch itself (R0's
  mechanism), so nothing parks inside a transaction body;
- it parks on a wake FUTURE, the existing per-task future registration, so
  it adds no fourth registration: TERMINATE cancels it through
  `velo_task_apply_signal`'s future cancel, and `velo_scheduler_future_fini`
  releases it at teardown;
- it SHUTS DOWN deliberately: a trie's last handle hands its limbo off to
  the scheduler's domain, and the scheduler's teardown drains it.

**G1 (gitea #1029, landed).** The first trie retire on a scheduler starts
its GC task (`velo_ptrie_gc_wake`), so a shared Dict program needs no call
of its own. Trie nodes retire into a domain of their own
(`velo_scheduler_gc_domain`), apart from the task-header limbo, so churn no
longer fires the slice-boundary reclaim's depth valve. While nodes wait on
another scheduler, the task yields after a pass that freed some, else
retries on a timer from 1 ms doubling to 32 ms, then parks until the next
retire: a participant that never quiesces cannot hold a lone engine from its
idle exit. Its wake park is left out of the deadlock census. The trade:
nodes that clear only after that park wait for the scheduler's next trie
retire or its teardown (bounded by the high-water mark), since the
slice-boundary reclaim no longer reads the GC domain.

**The writer's own reclaim (gitea #1049, landed).** A loop that never
yields reaches no slice boundary and gives the GC task no slice, so its
scheduler reports no quiescent state and no node it displaced ever cleared
its grace period: every one waited in the limbo (a probe: 723 B/key for
1e6 keys built in order, 1162 scattered, against 20 / 72 with yields). A commit on a
scheduler it owns now leaves the writer holding no node (reads copy out,
the commit is published), so once per `VELO_QSBR_RECLAIM_BATCH` retires
the writer reports its scheduler quiescent and frees up to two batches
itself (`velo_qsbr_reclaim_quiescent`), single ops
and attempts alike. A lone writer's limbo then stays near one batch, and
the non-yielding build costs what the yielding one does. The price is the
contract `ptrie.h` states: no caller on an owned scheduler holds a
QSBR-protected pointer across a write, as at a yield.

**The reader's report (gitea #1053, landed).** A READER that never yields
held every grace period open the same way (the S0 GC rows without yields
ended at 993-1065 MiB natively, 635-925 MiB on the VM; with the report, 18
and 29 MiB). A single-op read outside a transaction block (`d[k]`, `get`,
`in`, `setdefault`) on a scheduler the reader owns now reports it
quiescent at the START of the read, once per 64 reads: every earlier read
copied its word out, and a block's attempt (which holds nodes) never
reports. The read path pays a thread-local counter and a branch; a
combiner is unaffected (its waiters report every 64 spins, its tenure ends
in a commit). `shared_coll.h` states the contract.
