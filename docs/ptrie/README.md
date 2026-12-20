<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# ptrie — path-compressed bitmap trie

`velo_ptrie_t` is an ordered map from a 64-bit key to an opaque word value
(or a set of 64-bit keys, `velo_ptrie_create_with(0, NULL, NULL)`),
built for **read-mostly data shared across tasks**. It is the second concurrency
model in Velo, alongside share-nothing messaging.

- **Reads are lock-free.** A reader acquire-loads an atomically published root
  and walks an immutable snapshot — never blocking, from any thread.
- **Many writers, copy-on-write.** A write rebuilds only the affected
  root-to-leaf path in fresh nodes and publishes the new root with one CAS; a
  write that loses the CAS rebases onto the new root (see "Many writers").
- **QSBR reclamation.** Displaced nodes are retired and freed once every
  scheduler has passed a quiescent state (a slice boundary). A writer on a
  scheduler retires into that scheduler's GC limbo (apart from its
  task-header limbo), and the scheduler's one GC task (`ptrie_gc.h`), started
  by the first such retire, reclaims it: it parks while the limbo is empty, a
  retire on its scheduler wakes it, each pass frees a bounded number of nodes
  and reports the scheduler quiescent between batches, and while nodes wait
  on another scheduler's grace period it retries on a timer backing off from
  1 ms to 32 ms, then parks until the next retire. Past the
  limbo's high-water mark (`VELO_QSBR_PENDING_HIGH`) a write first frees a
  bounded batch itself, so a writer cannot outrun reclamation. The
  scheduler's teardown frees what in its limbo is past its grace period and
  ORPHANS the rest (`velo_qsbr_domain_destroy_deferred`): another scheduler
  may still be reading those nodes, so they are freed by a later teardown
  (or `velo_qsbr_orphans_reclaim`) once every online scheduler has passed a
  quiescent state, and a scheduler may be torn down while others still use a
  trie it wrote. A GC pass frees orphans too, so in a process whose tries
  go quiet (every GC task parked) they wait for the next retire or
  teardown. `ptrie_writer.h` routes writes from
  any thread to the owner scheduler so callers never serialise themselves.

Layout: a 64-way (WIDTH=6; 32-way at WIDTH=5, a build option, "WIDTH 5 vs 6"
below) bitmap trie in the HAMT style — each node stores a branch bitmap plus
only the child pointers that exist, addressed by popcount. Single-child
chains collapse into a packed prefix (path compression), and a key alone in
its subtree is held INLINE in its parent ("Inline entries" below). See
[node-layout.md](node-layout.md) for the full W = 1…10 header-packing design
space and the historical branching-factor benchmarks behind the first, WIDTH=5,
choice.
The node-access seam (`src/velo/lib/ptrie_node.inc`) is the only code that
reads, builds, allocates or releases a node or a collision bucket:
`pt_block_destroy` is the one release, the QSBR retire callback included
(pinned by `test_ptrie_node_release`, which counts the seam's allocator).

## The node pool

Every node comes from, and goes back to, one process-wide pool
(`src/velo/lib/ptrie_pool.c`, private to `velo_lib`; the seam's
`PT_NODE_ALLOC` / `PT_NODE_RELEASE`). A retired node may outlive its trie in
a scheduler's limbo, so the pool is not per trie
([shared-collections-runtime.md](../shared-collections-runtime.md) §7.3,
DEC-68-12).

- **Size classes** are 8-byte granules up to 1048 bytes, the largest node
  (a WIDTH 6 node of 64 two-word entries behind one word: every node fits,
  a static assert in the seam); a larger block (a bucket of many colliding
  keys) is plain `malloc`.
- **Per-scheduler magazines.** A magazine is an array of up to 64 block
  pointers. A thread that owns a scheduler (`velo_scheduler_self_owned`)
  allocates from, and frees into, that scheduler's two magazines per class
  with no atomic operation. Any other thread uses one shared magazine set
  under a spinlock.
- **The depot.** Full magazines move between the sets through a locked
  per-class stack, bounded at 1 MiB of blocks per class; a magazine past
  that goes back to the region heap (below). A block may be freed on any
  thread.
- **Decay.** A growing trie frees each node into the class it leaves and
  allocates from the next one up, so the classes it has left would only fill
  their depots. The clock is the count of depot pushes (one per 64 cached
  frees; an allocation only reads it, so a pool miss writes nothing shared).
  Every 64th push (`PT_POOL_DECAY_EVERY`) runs a pass, outside every pool
  lock, that hands back to the heap the full magazines of each class no
  allocation has pulled from in the last 256 pushes (`PT_POOL_DECAY_AGE`).
  The walk over the 131 classes takes about 0.5 us (the desktop, loaded),
  once per 4096 cached frees at most; the blocks a pass frees were paid for
  by the pushes that cached them. A pass runs inside a free, so on a
  bare-thread writer it runs under the trie's own-domain lock (inside
  `velo_ptrie_reclaim`), never under the shared set's. Decay lowers the
  PEAK: the freed blocks merge and serve other sizes, and where they lower a
  heap shard's top or empty a chunk the heap gives the memory back to the
  system. A pool that sees no frees never decays.
- **Bounds (the worst case).** The depots hold at most 131 classes x
  1 MiB = 131 MiB (one class per 8 bytes up to 1048; nodes, buckets and
  release records share them) at either width, whatever the decay does; each
  scheduler's set, and the shared one, adds at most two magazines of 64
  blocks per class, 8.4 MiB. So a process with S schedulers caches at most
  131 + 8.4 x (S + 1) MiB of free blocks (about 173 MiB at S = 4, 410 MiB
  at S = 32). A destroyed scheduler's set keeps its blocks until a
  scheduler takes its id again (lowest first), so S is the most schedulers
  ever live at once.
- **The attempt chunk.** Every node one write builds is recorded in its
  chunk. A write that fails part-way hands those nodes straight back to the
  pool (they were never published, so they never reach QSBR); a published
  write forgets them.
- **AddressSanitizer** poisons a cached block whole, header included: the
  pool never writes a cached block (its magazine holds the pointer), so a
  read through a freed node is reported. LeakSanitizer sees the heap's
  chunks as root regions, not as allocations: what values hang off a node
  is found, but a leaked NODE is not reported (the region heap below); the
  counting allocator of `test_ptrie_node_release` pins node leaks.

Pins: `test_ptrie_pool` (reuse through both kinds of set, classes, the cache
bound, cross-thread frees on bare threads and between two owned schedulers'
sets through the depot, oversize blocks, whole-block poisoning under ASan,
a trie's nodes cycling through the pool, a class only freed into
decaying after the age, a hot class keeping its depot, the 1 MiB cap)
and `test_ptrie_node_release` (allocations == releases,
and a failed write's chunk released through the seam, every allocation in
turn).

Measured 2026-11-07 on the 32-thread desktop, `bench_ptrie 1000000 1000000`
Release (random u64 keys, WIDTH 5), best of 5, malloc (master) against the pool; the
box was loaded (load average 24.8 before, 21.8 after). `sched` runs the bench
on a thread that owns a scheduler (the per-scheduler magazines and its
limbo), `bare` on a plain thread (the shared set):

| ns/op (1M keys)        | malloc bare | pool bare | malloc sched | pool sched |
|------------------------|------------:|----------:|-------------:|-----------:|
| insert (with GC)       | 261         | 244       | 266          | 226        |
| insert (compute only)  | 662         | 531       | 661          | 558        |
| replace (steady, w/ GC)| 510         | 469       | 506          | 456        |
| find hit               | 176         | 173       | 146          | 171        |
| live memory (B/key)    | 56          | 60        | 56           | 61         |

Writes are 7-20% faster; reads do not allocate (their spread is the load).
Peak RSS is about 4-5 bytes/key higher: the pool keeps its bounded cache.
The census's node bytes are unchanged (the pool does not change a node's
size).

## The region heap

The blocks the pool does not cache come from, and go back to, the region heap
(`src/velo/lib/ptrie_heap.c`, private to `velo_lib`; gitea #1112, the first
step of the offset study #1018), not `malloc`. Child links stay 64-bit
pointers, so a find does exactly what it did.

- **Header-free.** An allocated block carries nothing: the pool passes the
  size back on free. malloc's chunk header (8 bytes plus rounding, 7-20% of
  node bytes) is the saving. Blocks are whole 8-byte granules, at least two.
- **Chunks.** 64 MiB, aligned to their size (a block's chunk is its address
  with the low bits cleared), reserved one at a time when a shard needs one
  and committed in 2 MiB steps as its top grows (`velo/core/addrspace.h`: mmap
  `PROT_NONE` + `mprotect` on POSIX, `VirtualAlloc` reserve/commit on
  Windows). A chunk starts with a header (its index, its owner, granules in
  use, bytes committed) and a free bitmap; the header granules are never a
  block, so no block spans two chunks. At most 65536 chunks (4 TiB).
- **Coalescing.** A free block keeps its size and its list links in its
  first and last words; the bitmap marks the first and last granule of each
  free block, so a freeing block finds its free neighbours and merges with
  them. Free blocks sit on per-size lists (one per granule count up to
  1048 bytes, then one per power of two); an allocation takes the first
  non-empty list at or above its size and splits, else cuts from the top.
- **One shard per scheduler.** A thread that owns a scheduler allocates
  from, and frees into, its scheduler's shard (its chunks and lists) with no
  lock. Threads that own no scheduler share one shard under a spinlock. A
  block freed by any other thread than its chunk's owner is pushed onto the
  owner's remote list with one CAS (blocks travel between schedulers through
  the depots, so this is common) and merged at the owner's next heap call. A
  destroyed scheduler's shard waits, chunks, lists and remote list included,
  for the next scheduler with its id (lowest first, as the magazine sets
  do), which merges the list at its first heap call; meanwhile the bytes
  waiting show in `velo_ptrie_heap_stats`'s `remote_bytes`. Only the owner
  merges a remote list: blocks freed to an id no scheduler takes again, or
  to the shared shard while no thread without a scheduler calls in, stay
  there and are not given back to the system.
- **Memory back to the system.** When a shard's top falls two steps below
  what is committed, everything more than a step above it is decommitted;
  when a chunk other than the current one holds no block, it is decommitted
  but for its first page and becomes a spare that any shard takes before a
  new chunk is reserved. The pool's decay feeds both: the magazines it frees
  merge in the heap. Free runs in the middle of a chunk stay committed.
- **The up-front reservation** (off by default; user ruling 2026-11-09):
  `velo --ptrie-reserve-gb N`, or `velo_ptrie_reserve_node_space(bytes)` from
  C, reserves N GiB of address space at start, and chunks are cut from it
  until it is used up. Every program, a compiled app included, takes the
  same from `VELO_PTRIE_RESERVE_GB=N` (0 to 4096): the heap reads it once,
  at its first chunk, unless a reservation was asked for explicitly before
  (the flag, which the `velo` tool also derives from the variable, or a C
  call); a malformed value or a refused range warns once on stderr and the
  heap grows chunk by chunk. The `velo` tool reads the variable as its
  option first, as it does every option's, with the same digits-only parse
  (`velo_parse_decimal`, `velo/decimal.h`; a leading `+` or blank is
  malformed in both, so the tool leaves the option unset and an app warns
  and reserves nothing); an out-of-range number, or a negative one, is a
  usage error in the tool, and a value it cannot parse at all
  is left to the heap's warning. A partly committed chunk is two kernel
  mappings or more, so Linux's default `vm.max_map_count` (65530) stops
  commits near 32k chunks (about 2 TiB of node space); a refused commit
  fails the allocation cleanly.
- **AddressSanitizer.** The heap stays on under ASan (the code that ships is
  the code tested): every chunk is committed whole and registered as a
  LeakSanitizer root region, so values hanging off nodes are seen; a block
  freed to the heap is zeroed and poisoned (a block the pool caches keeps
  its words, as a cached malloc block did), a free block's interior stays poisoned. A
  leaked NODE is not an LSan report: `test_ptrie_node_release`'s counting
  allocator pins node leaks. `-DVELO_PTRIE_HEAP=OFF` builds the pool over
  `malloc` instead (the A/B baseline, and a build where LSan sees every node).

Pins: `test_ptrie_heap` (no overlap under mixed sizes, the smallest block,
full merging shown by the commit falling back, a chunk emptying into a spare
and a spare reused before a new chunk, a chunk ending one granule short
(the granule on no list, the chunk still emptying), a dead scheduler's remote frees merged
by its id's successor, four schedulers freeing each other's blocks at once,
a 200k-key trie and four schedulers' tries through the pool, the
reservation), and `test_ptrie_heap_chunk2m`, the same at 2 MiB chunks (every
case crosses chunk ends). Planting a remote free as a local one (skipping the
owner check) segfaults the four-scheduler case. `bench_ptrie_writers_runs`
gates the multi-scheduler bench's exit status.

Measured 2026-11-10 on the 32-thread desktop against a
`-DVELO_PTRIE_HEAP=OFF` build of the same tree (malloc under the pool),
Release. Peak RSS (VmHWM, the pool accounting build, median of 3; RSS does
not need an idle box):

| workload, 1M keys | malloc MB | heap |
|---|--:|--:|
| C plain map, bare thread | 29.0 | -6.8% |
| C keyed str | 58.2 | -1.0% |
| C JSON DOM | 73.2 | -4.3% |
| C small sets | 29.9 | -12.4% |
| C 7-key tries | 54.4 | -5.2% |
| velo `shared Dict[int, int]` | 33.7 | -4.9% |
| velo `shared Dict[str, int]` | 197.4 | -0.6% |
| velo 7-key `shared Dict`s | 58.1 | -7.3% |
| velo `shared Set`s | 26.5 | -9.5% |
| velo SmallBank | 14.7 | -2.2% |

At 100k keys -0.9..-6.6%, at 10k -1.3..+0.8% (one 0.1 MB step). Timings on
an idle box (load1 < 1; `tools/ptrie_width_bench.sh -r 9`, best of 9):
finds equal within the spread (plain hit 14.4 / 26.7 / 49.1 ns at
10k / 100k / 1M against 15.3 / 26.7 / 51.6; `-x dict` 26.0 / 43.7 / 131.0
against 26.3 / 43.7 / 136.3), inserts 0-9% faster. `bench_ptrie_writers S
200000 200000`, S schedulers each building, rewriting and destroying a trie
of its own, median of 5, heap against malloc:

| S | build | replace | destroy |
|--:|--:|--:|--:|
| 1 | +4% | +2% | +6% |
| 2 | +26% | -2% | +28% |
| 4 | +5% | +36% | +96% |
| 8 | +9% | -1% | +162% |
| 16 | +26% | +14% | +147% |

One shared trie (CAS-bound): within the run-to-run spread at every S. A
single-lock heap, measured in the study, lost 52-92% here at 8-16
schedulers; that is why the heap is sharded. A 1M-key trie built and
destroyed on one scheduler peaks at 43.3 MB (malloc 44.7) and leaves
28.7 MB resident (malloc 29.8).

## Benchmark harness

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel --target bench_ptrie
./build-rel/bench/bench_ptrie [N keys] [M churn ops]   # defaults: 500k, 1M
```

`bench/bench_ptrie.c` measures insert/replace/find throughput, live bytes/key
(peak RSS, measured before any no-GC spike), reclamation cost, and isolated
malloc/free traffic. Numbers below are from one development machine (random u64
keys, N=M=1,000,000); treat them as ratios, not absolutes — re-run locally.
A third argument `keyed` runs the same rows on a keyed trie of str keys
`"key<i>"` under the str hash (a `shared Dict[str, _]`'s node layout, no key
references, but under the unseeded str hash: a `shared Dict`'s seeded path
builds a random-key trie); `dict` runs them on that seeded path, the str
hash mixed with a fixed seed as `shared_str_hash` does. The `walk` row is
`velo_ptrie_walk` over the built trie, best of three, in ns per entry.
`tools/ptrie_width_bench.sh -x keyed` passes it through (`-x` takes
`keyed`, `dict` or `sched`).

`bench/bench_bulk.c` measures the bulk operations against single ops and
every build way each could take ("Bulk operations" below).

`bench/bench_ptrie_shapes.c` compares the keyed (hashed str) trie with an
unhashed radix trie, a sorted array, a B+-tree and hash+sort on words,
URLs, symbols, IPv4 strings and ints: exact, ordered, prefix and range
access and bytes/key. Its numbers on four boxes, and what they mean for
unhashed and ordered keys, are in [shapes-bench.md](shapes-bench.md).

What a velo program gets from the trie (`shared Dict` / `shared Set` against
an owner-task `Dict`, on the VM and natively) is measured by velo programs
instead: `bench/shared_coll/` (its README; results in
[shared-collections-design.md](../shared-collections-design.md) §9).

## The value model

What a trie stores per key, exactly (`test_ptrie_value_model`, at both
widths, counts live nodes and bytes through the seam's allocator):

- **No index; a key only when it is inline.** The path through the trie IS
  the key, so a map stores a 16-byte header per node, one word per edge (a
  child pointer) and one value word per key. A key alone in its subtree is
  held inline in its parent instead of in a node of its own: its key word
  beside its value word, behind one datamap word per parent that holds any.
  A list (dense int keys, the design's `shared List`) stores no index and no
  key: the index is the path, and its keys share full deepest nodes.
- **A set stores no value.** `velo_ptrie_create_with(0, NULL, NULL)` makes
  a trie whose deepest-level nodes are HEADER-ONLY: the bitmap is the membership and the
  node holds no child words. The mark is the top bit of the header's packed
  word (`PT_META_VARIANT`), decoded only in the node-access seam, so no
  walker tests it. A
  set takes the map's calls (`insert` ignores its value, `find` answers 1),
  and `velo_ptrie_contains` answers presence in either form. A re-insert of
  a key that already holds its value (always, in a set) writes nothing.

Measured node bytes per key (exact, deterministic):

| Keys (N)              | W | map B/key | set B/key |
|-----------------------|---|----------:|----------:|
| sequential (100,000)  | 5 | 8.77      | 0.77      |
| random u64 (100,000)  | 5 | 23.98     | 15.98     |
| high-bit (1,000)      | 5 | 17.04     | 9.04      |
| sequential (100,000)  | 6 | 8.38      | 0.38      |
| random u64 (100,000)  | 6 | 26.11     | 18.11     |
| high-bit (1,000)      | 6 | 24.11     | 16.11     |

The set is exactly one word per key below the map in every row: a dense set
(a bitmap set over an int range) costs under one byte per key. Every random
and high-bit key is inline (the test asserts the count); before inline
entries the random rows were 38.00 / 39.58 and the high-bit rows 32.78 /
38.11 B/key for the map.

## Keyed tries (hashed keys)

`velo_ptrie_create_keyed(value_bytes, ops, value_ops, ctx)` makes a trie
whose keys are any KEY WORD the `velo_ptrie_key_ops_t` record can hash and compare (a
pointer to a string or a struct, or an int under a hash of its own): the
path is `ops->hash(ctx, key)` (64 bits), and every call (`insert`, `find`,
`lookup`, `contains`, `update`, `remove`) takes the key word in place of
the 64-bit key, unchanged. Every op takes the trie's `ctx` first (a hash seed, an
interning table).

- **The key is stored.** A keyed trie's deepest node holds an ENTRY per
  branch: the key word, then the value word (none in a set). A key alone in
  its subtree is inline in its parent, where a plain trie stores its key word
  too, so it costs a keyed trie nothing extra; an insert that meets it
  re-hashes the stored key to push both keys down (an inline entry stores no
  path). With no collision a keyed trie costs the plain trie of its paths
  plus one key word per key held in a deepest node (none when every key is
  inline, as in the 100,000-key rows below).
- **Collision buckets.** Keys whose hashes are fully equal share a BUCKET, a
  block of their entries the branch's entry points at; `ops->eq` tells them
  apart. A bucket mask word leads a deepest node's entries only while it has
  a bucket (the header's variant bit says so), and a bucket left one key
  folds back to an inline entry. A bucket is immutable, copied on write and
  retired like a node. Each block carries a 2-bit tag in its pointer's low
  bits (internal or plain node, keyed leaf of 1- or 2-word entries, bucket),
  so the one release sizes every kind without the trie's model.
- **Key references.** With `retain` and `release` (both or neither) the
  trie holds its own reference to each key word it stores: `retain` before
  the publish that stores a new key (released at once if the CAS loses),
  `release` a QSBR grace period after the publish that removes it (a
  concurrent reader may still be comparing against it), and at destroy for
  every live key. A QSBR callback takes one pointer, so a deferred release
  rides in a small pool record (the release, `ctx` and the key word),
  allocated before the publish; `ctx` must therefore outlive the trie's
  pending reclamation. Of two equal key words the trie keeps the one it
  stored first.
- Attempts (below) take a keyed trie: their read and write sets hold one
  entry per KEY (key words hashed and compared by `ops`), a read is
  validated by key equality inside its bucket (another key's insert into the
  same bucket rebases, the same key's is a phantom), and a commit takes and
  drops key references as a single op does. Every key word passed to an
  attempt stays valid until its commit or abort returns.

Measured node bytes per key, random hashes (exact, `test_ptrie_keyed`, both
widths), against a plain map of the same paths:

| Keys (N)                         | W | plain map | keyed map | keyed set |
|----------------------------------|---|----------:|----------:|----------:|
| no collision (100,000)           | 5 | 23.98     | 23.98     | 15.98     |
| every path shared by 2 (20,000)  | 5 | 24.46/path| 47.18     | 35.18     |
| no collision (100,000)           | 6 | 26.11     | 26.11     | 18.11     |
| every path shared by 2 (20,000)  | 6 | 21.57/path| 46.09     | 34.09     |

At no collision every key is inline, so the keyed map costs exactly the
plain map (47.58 B/key before inline entries at WIDTH 6, the keyed set
39.58). At a forced 100% collision rate no keyed key is inline (the plain
map of the same paths is), and each path
pays its bucket (an 8-byte header and two entries), a second entry word,
and a mask word per deepest node, spread over the two keys that share it.

Pins: `test_ptrie_keyed` (both widths; every op on a map and a set under a
constant hash, four buckets and no collision, through EQUAL but distinct key
words; storage exactly; fold-back to a fresh build of the survivors; the key
references balancing; a random op sequence against a model),
`test_ptrie_attempt` (both widths; under a constant hash: a colliding
DIFFERENT key's insert rebases, the SAME key's through an equal word
conflicts, a present read likewise, own writes through equal words, key
references across a conflict and a commit), `test_ptrie_multiwriter` (eight
writers on one bucket: an exact update sum; eight removers racing in 64
shared buckets with refcounted keys: every key removed once, every reference
dropped exactly once, by single ops and by attempts; transfers and
check-then-insert attempts in shared buckets; under TSan by `tsan_cores`).

## Value references

Both create calls take an optional `const velo_ptrie_value_ops_t
*value_ops` (`velo_ptrie_create_with(value_bytes, value_ops, ctx)`,
`velo_ptrie_create_keyed(value_bytes, ops, value_ops, ctx)`; NULL, or a
record of two NULLs, is plain caller-owned words). With `retain` and
`release` (both or neither; a map only) the trie holds its own reference to
every VALUE word it stores, each op taking the trie's one `ctx` first, shared
with the key ops. The rules are the key
references': `retain` before the publish that stores a value (dropped at
once if the CAS loses), `release` a QSBR grace period after the publish that
replaces the key's value or removes the key (a reader that found the old
word is still copying it), and at destroy for every live value. A write of
the word a key already holds stores nothing and takes no reference. The
caller keeps the reference it passed in. Single ops (the update callback
sees the old value BORROWED and its result is retained as an insert's value
is) and attempts (each commit takes
the references its write set stores and drops the ones it displaces, a lost
CAS giving them back) follow it alike; the deferred release rides the same
pool record a key's does. `test_ptrie_value_refs` pins the balance on plain
and keyed tries and readers dereferencing values two writers replace (one by
single ops, one by attempts) under ASan.

## Many writers

Any number of threads may write one trie. A write descends the published
root once (`pt_descend`, the one descent every read and write uses),
rebuilds the path in its attempt chunk, and CASes the root. A lost CAS
REBASES onto the winner's root ("Lost CASes" below): when the winner's path
shares a node with the lost one, the decision and the build below that node
stand and only the nodes above it are copied again; otherwise the write is
decided and built again, so `velo_ptrie_update`'s callback re-reads the key
and no increment is lost. Nothing reports quiescence between the
read and the CAS, which is what keeps every node the write read alive.

- `velo_ptrie_update(trie, key, fn, ctx)`: an atomic read-modify-write; `fn`
  may run at most once per lost race and must be pure.
- `velo_ptrie_remove(trie, key)`: 1 removed, 0 absent. The node a key leaves
  empty, and an internal node it leaves with one child, fold away (the kept
  child takes a prefix that spells its parent's prefix and branch), and a
  key it leaves alone in its subtree moves inline into the parent, so a
  trie keeps the exact shape (nodes and bytes) of a fresh build of its keys.
- A writer on a scheduler it owns retires into that scheduler's limbo; it is
  an online QSBR participant, so nothing it reads is freed under it. Writers
  without an owned scheduler share the trie's own limbo and hold the trie's
  lock for their whole write (serialized with each other and with
  `velo_ptrie_reclaim`), so an update callback must not call into the trie.
  Every reader and writer of a trie written on a scheduler thread must be a
  QSBR participant.
- `velo_ptrie_count` is exact for one snapshot ("The element count"
  below).

Pins: `test_ptrie_remove` (both widths: present/absent, the last key, and
the fresh-build shape after removals, map and set, three key shapes),
`test_ptrie_model` (both widths: seeded random insert, update, remove and
reads on plain and keyed maps and sets against a model, the live blocks
and bytes checked against a fresh build of the model's keys every 97 ops),
`test_ptrie_multiwriter` (eight writers, each owning a scheduler, with
readers beside them: an exact update sum, every key removed exactly once
with inserts racing; run under TSan by `tsan_cores`).

### The element count

The root word points at a ROOT RECORD, not at the root node (gitea #1175,
DEC-1175-1 (c)): one 64-byte block (pool-aligned, not line-aligned)
holding the root node, the snapshot's key count, a commit version (commits
since the trie was created) and five spare words for further per-snapshot
fields (#1176-#1181), each an O(1) delta per commit. A record is immutable once published. Every commit
(single op, combined batch, attempt, bulk op) makes a new one, its count
the replaced record's plus the commit's delta, aims it again at the
winner's record on a lost CAS, publishes it with the root CAS and retires
the replaced record into the same limbo as the nodes it displaced. A trie
never written has no record (count 0); an emptied one keeps a record of
count 0. So a reader's one acquire-load of the root word gives it the root
node and the count of the same snapshot: `velo_ptrie_count`, and shared
`Dict` / `Set` `len()` on both backends, never lags or overshoots the
snapshot (there is no counter beside the root). A shared List's `len()` is
its last index + 1, of one snapshot, as before. Records come from the node
pool but outside the node seam (`PT_ROOT_REC_ALLOC` / `_RELEASE`, which a
test may count).

The cost is one more dependent load on every read and write (the record,
then the root node) and one more block each commit allocates, publishes,
retires and frees. Measured 2026-11-28 on the 32-thread desktop, Release,
interleaved A/B against master (b9c5dce08), each run pinned (`taskset`, and
`--pin` for the writers bench) and caged, best of 5 (median in
parentheses). PROVISIONAL: the box was loaded by other work, load1 8-22
across the runs; re-measure idle (`tools/idle_bench.sh`).

| row | master | record | change |
|---|---|---|---|
| one writer, 1M fresh inserts | 182 ns/op | 214 ns/op | -17% (-9%) |
| one writer, 1M removes | 194 ns/op | 237 ns/op | -22% (-13%) |
| 8 readers, 1M keys, finds | 143 M/s | 142 M/s | -1% (+5%) |
| 8 readers beside 1 writer: finds | 85.2 M/s | 80.3 M/s | -6% (-4%) |
| ... the writer's replaces | 2.38 M/s | 2.12 M/s | -11% (-11%) |
| `heavy int` 1M uniform, 4 writers | 6.41 M commits/s | 6.03 M | -6% (-7%) |
| uniform, 8 writers | 4.13 M | 3.73 M | -10% (-6%) |
| uniform, 16 writers (both dies) | 3.44 M | 3.01 M | -13% (-3%) |
| hot, 8 writers | 3.16 M | 2.97 M | -6% (-7%) |

The single-writer rows pay the record's allocation, retire and free (spread
over the pool, the limbo and the commit in a profile, no one hot spot); the
contended rows pay the extra miss a lost CAS takes on the winner's record
before its root node. The contended rows are `bench_ptrie_writers heavy
int 1000000 S uniform|hot 3 3`; the single-writer and reader rows a scratch
harness on owned schedulers (insert then remove 1M random keys; 8 readers
finding hits for 3 s, alone and beside one replacing writer). The
2026-11-15 idle run of the same design read -56% at 8 uniform writers; this
run does not reproduce it.

Pins: `test_ptrie_lost_cas` (a key inserted and removed by another writer
right after the insert publishes: the count read then is the published
snapshot's, 32, where a counter adjusted after the publish read 31; the
counts after every forced lost CAS; a remove that loses to a rival removing
its key frees its record), `test_ptrie_combine` (a lost batch's count; a
lost batch left with nothing to write frees its record), `test_ptrie_node_release` (records counted with the nodes: none
leaks, a failed record allocation fails the write cleanly),
`test_ptrie_multiwriter` (insert and remove of one key by two writers: no
count below the base), and `cores_shared_len.velo` in `tsan_cores` (len()
under racing single and batch commits, VM and native, 8 cores). Teeth: a
commit that does not re-aim its count on a lost CAS fails all of these, the
cores row with final lengths off 256.

### Commit statistics

`velo_ptrie_commit_stats(&st)` copies the calling thread's counts since its
last `velo_ptrie_commit_stats_reset()`, over every trie it wrote: published
commits by how many root CASes each lost first (0, 1, 2, 3, 4-7, 8-15,
16-31, 32+), lost CASes, the most one commit lost, the node blocks and
bytes its retries built, single-op retries that rebased or rebuilt their
whole path ("Lost CASes" below), looks
at a gated root (per look) and gate takes, and attempt conflicts.
They are thread-local: a commit pays one thread-local increment and the
rest is counted on the slow paths (a lost CAS, the gate), so a
multi-writer figure is the sum of each writer's, read when it is done.

`bench_ptrie_writers` prints them. `S N M shared` (random keys) and
`S N M hot` (one run of consecutive integers, so the writers share their
paths down to the bottom levels) print each phase's sum. `heavy int|str P
S uniform|hot [SECS [REPS]]` is the heavy-contention row: one trie
prefilled with P keys (int, or keyed str keys of 16-64 bytes under the str
hash), its depth histogram, then REPS runs of a 1 s warm-up and SECS
seconds of 70% replace / 20% insert (a spare range of P/4 keys) / 10%
remove, uniform or over 4096 hot keys per range; per run commits/s, the
statistics, per-op latency p50/p99/p99.9 (per-thread histograms merged
after the run) and fairness (the fewest and most ops of one writer), then
the medians and the peak RSS. Pins: `test_ptrie_lost_cas` (both widths)
forces a lost CAS through the `PT_BEFORE_PUBLISH` seam of `ptrie_commit.inc`, a rival
write published between an op's build and its CAS, and checks the counts
(every retry bucket; an attempt's commit, conflict and gate take), both
writes, and random rivals against a model on plain, set and colliding
keyed tries. The single-op commit lives in `ptrie_commit.inc`, a one-TU
fragment of ptrie.c; the attempt API (create to commit) lives in
`ptrie_attempt.inc`, a second fragment.

### Lost CASes

A single op whose root CAS loses REBASES onto the winner's root
(`pt_rebase`, `ptrie_commit.inc`). Its build records, per path step, what
replaces the step's node and how many displaced and chunk entries it had
made so far (`pt_level_t`). After the loss it descends the new root along
its key and looks for the first node the new path shares with the lost
one, at the same level, by pointer. Copy-on-write makes a shared node an
unchanged subtree: the decision (so an update's callback is not run
again) and the build below it stand, and only the steps above it are
copied again from the new path (`pt_build_up`), then the CAS is retried.
No shared node (the winner wrote this key or a sibling in the same bottom
node, or split a prefix on the path) decides and builds afresh. Either
way the lost build's blocks become the chunk's SPARES, taken before the
pool by an allocation of the same size. The writer reports no quiescence
between reading the lost path and its CAS (or holds the own-domain lock),
so no node of that path is freed and reused while pointers are compared.
Attempts and bulk ops keep their whole rebuild (a multi-key rebase needs
a three-way structural merge). `-DVELO_PTRIE_CAS_REBASE=OFF` builds the
whole-rebuild loop instead (the A/B baseline); a K-bucket build always
uses it.

Measured 2026-11-10 on the 32-thread desktop, idle (load1 < 1 for 2 min
before the window; a 5 s load log through it tracked the bench's own
threads), Release, both arms interleaved per row. `bench_ptrie_writers
heavy`: 10 s x 5 runs after a 1 s warm-up, medians; 70/20/10
replace/insert/remove; the table is 13 of the 24 rows measured. Prefill depth (nodes per key): 1M keys 4: 79%,
5: 21%; 10M keys 4: 9%, 5: 87%, 6: 3%.

| keys | mix | S | commits/s ON | OFF | lost/commit ON / OFF | B/retry ON / OFF | p99.9 ns ON / OFF | ops/writer min-max ON | OFF |
|---|---|---|---|---|---|---|---|---|---|
| 1M int | uniform | 8 | 4.09M | 3.05M | 5.2 / 6.1 | 187 / 1477 | 27k / 28k | 4.5-5.7M | 3.7-4.0M |
| 1M int | uniform | 16 | 1.68M | 1.41M | 11.6 / 12.0 | 186 / 1480 | 62k / 100k | 0.88-1.26M | 0.74-1.01M |
| 1M int | uniform | 30 | 1.25M | 0.96M | 23.0 / 22.9 | 186 / 1477 | 205k / 590k | 0.31-1.68M | 0.16-1.65M |
| 1M int | hot | 8 | 2.39M | 1.92M | 6.7 / 6.8 | 1810 / 2451 | 35k / 65k | 2.6-3.3M | 1.8-3.0M |
| 1M int | hot | 30 | 1.03M | 0.69M | 23.2 / 26.1 | 1834 / 2451 | 262k / 451k | 0.26-1.08M | 0.15-1.19M |
| 1M str | uniform | 30 | 1.25M | 0.84M | 23.0 / 23.7 | 186 / 1480 | 209k / 1.47M | 0.30-1.76M | 0.17-1.23M |
| 1M str | hot | 30 | 1.25M | 0.84M | 23.0 / 23.8 | 186 / 1459 | 209k / 1.47M | 0.30-1.77M | 0.17-1.28M |
| 10M int | uniform | 8 | 4.73M | 3.03M | 3.5 / 5.3 | 204 / 1876 | 40k / 42k | 5.7-6.3M | 3.9-4.2M |
| 10M int | uniform | 30 | 1.26M | 0.94M | 22.3 / 23.0 | 186 / 1874 | 188k / 385k | 0.43-1.84M | 0.26-1.93M |
| 10M int | hot | 30 | 1.01M | 0.70M | 22.2 / 25.2 | 2333 / 2938 | 287k / 426k | 0.25-1.17M | 0.16-1.03M |
| 10M str | uniform | 8 | 4.87M | 2.73M | 2.4 / 4.9 | 219 / 1875 | 41k / 43k | 6.1-6.3M | 3.6-3.9M |
| 10M str | uniform | 30 | 1.26M | 0.83M | 22.1 / 23.5 | 186 / 1873 | 188k / 934k | 0.38-1.96M | 0.27-1.10M |
| 10M str | hot | 30 | 1.24M | 0.83M | 22.9 / 23.9 | 186 / 1873 | 201k / 1.21M | 0.30-1.63M | 0.19-1.00M |

Every one of the 24 configurations (1M and 10M, int and str, uniform and
hot, S = 8, 16, 30) has ON above OFF: +17% (10M int hot, 8 writers: 2.02M
against 1.73M) to +79% commits/s. A
uniform retry re-copies one root node (~186 B) instead of the path; a
hot int retry (4096 consecutive keys, so the writers share their paths
down to the bottom levels) splices lower and saves less (21-26%). At 16-30
writers retries per commit barely move: the root cache line, not the
build, bounds throughput, and commits/s FALLS from 8 to 30 writers in
both arms; at 8 writers ON loses fewer (10M str 2.4 against 4.9). The worst single commit lost 89-1191 CASes ON against
299-7233 OFF; no row engaged the gate (single ops never take it), and
fairness stays poor at 30 writers (the slowest writer 4-6x behind the
fastest ON, 4-10x OFF). Peak RSS is lower ON in 18 of 24 rows (limbo
drains faster with fewer retries): 1M int uniform at 30 writers 230 MB
against 409 MB.

`S N M shared|hot` phase rows (200k keys per writer, median of 5), build
phase Mops/s ON/OFF at S = 1, 2, 4, 8, 16: random 6.4/6.1, 6.4/5.1,
6.4/4.2, 4.9/2.9, 2.2/1.4; hot 8.5/9.7, 5.6/6.6, 5.7/3.8, 4.7/2.8,
2.7/1.3. ON is slower in the hot S = 1-2 rows, which run ~40 ms and swing
±15% run to run. Single writer after the change below
(`tools/ptrie_width_bench.sh -r 9`, best of 9, master / ON / OFF, ns per
op): 1M insert 368.1 / 368.9 /
368.8, insert_gc 168.9 / 172.0 / 167.1, replace_gc 207.1 / 209.9 /
208.7, find_hit 48.1 / 49.5 / 49.5; 100k and 10k within their spreads.
Recording the build costs nothing once the record is written from
registers (`pt_level_note` takes the sub by value); taking its address
cost 2-4% on inserts. The heavy and phase tables above ran before that
change (the ON arm took the address); one heavy row re-run after it (1M
int uniform, 30 writers, 3 runs) gave 1.26M against 0.97M commits/s,
B/retry 185 / 1477, as before.

Pins: `test_ptrie_lost_cas` (both widths): a rival in the other root half
rebases and re-copies exactly one block; a rival in the same bottom node
falls back to a rebuild; an update's callback runs once on a splice and
again when the rival wrote its key; random rivals against a model (both
ways counted). Teeth: a splice that skips the pointer check (and drops
`pt_rebase`'s depth assert, which a Debug build otherwise trips) fails
every case, the rival's write lost (the single-threaded `test_ptrie_model`
cannot see a lost CAS).

### Commit combining

On by default (`-DVELO_PTRIE_COMBINE=OFF` builds without it: every op
retries alone; gitea #1134, #1139). `ptrie_combine.inc`, a one-TU fragment
of ptrie.c. The trade-off, measured idle (below): 1-2% fewer commits/s at
6-8 writers; +32% to +170% from 10 uniform writers on; on a hot key set
+10% from 6 writers, except hot S = 10, which is bimodal with its median 4%
under off (gitea #1143); p99.9 1.4-6x better from 16.

- **Fast path unchanged.** A single op descends, builds and CASes the root
  as above, then folds its lost CASes into its writer's sense (a few
  thread-local instructions). Only an op on an ENGAGED trie, or one that
  lost `PT_COMBINE_AFTER` (64) CASes, publishes instead; an op on a trie
  that is not engaged reads one word (the lanes' pointer, whose low bit is
  the engaged flag).
- **Engagement follows measured contention** (gitea #1139). Each writer
  keeps a thread-local EWMA of the root CASes its direct commits lost
  (weight 1/32, each sample clamped to 16); a writer whose mean reached
  `PT_COMBINE_ENGAGE_LOST` (6) after at least `PT_SENSE_WARM` (64) measured
  commits engages the trie at its next lost CAS, and from then on every
  single op publishes. An engaged trie's ops lose no CASes to measure, so
  it measures itself differently: at the end of each combiner tenure a
  CENSUS sums the lanes' counts of ops published and not yet answered (a
  combiner counts as one for its whole tenure: the writers with an op in
  flight), and the tenure votes to stay when that is at least
  `PT_COMBINE_KEEP_WRITERS` (9) or its batches averaged two ops or more.
  The votes' EWMA (weight 1/8) under one half disengages the trie, and
  every writer's sense starts again (the trie's epoch). An engagement that
  ended within 256 censuses is a strike: each doubles the commits a writer
  measures before it may engage the trie again (up to 2^10, so a trie that
  flapped may take up to 65536 commits per writer, about 0.6 s at 16
  writers, to engage when its contention then rises). The aim: 6-8
  writers on one die, whose rebase alone is cheap, stay alone; 10 or more,
  or a hot key set whose batches hold several ops, combine. Limits: a
  writer keeps one sense, keyed by the trie's address, so one alternating
  between two tries engages neither (only the 64-loss rule applies), and a
  writer that first reads the epoch after a disengagement keeps what it
  measured before it.
- **Lanes, by key.** A trie's keys are split into 8 lanes by the root
  node's branch they take (`pt_combine_lane`), made at the first publish (a
  lazily allocated block; a trie never contended has none). A published op
  is a one-cache-line record (key, op) on its writer's stack, pushed on its
  lane's Treiber stack; the combiner only reads it until it stores the
  result, its last touch.
- **Who combines.** The first waiter that finds its lane's combiner flag
  free takes it and applies everything published on the lane, up to 16
  batches per tenure: its own op is in the first, since it pushed before it
  looked. Waiters on other lanes run their own combiners at the same time.
- **The batch** is the attempts' TRANSIENT build (`pt_attempt_build_write`,
  shared with `pt_attempt_build`): ops are decided in arrival order on the
  build's current root, so a later op on a key sees an earlier one's write
  (last writer wins) and each op gets its own result (written, nothing to
  write); upper nodes are copied once per batch. One root CAS publishes the
  batch: one new root, one atomic version for readers.
- **Lanes in parallel.** Batches of different lanes touch disjoint root
  branches, so a batch whose CAS lost MERGES (`pt_combine_merge`): when
  every root branch its descents read is unchanged in the winner's root
  (copy-on-write: the same word), a new root of the winner's branches with
  the batch's in place of them is CASed instead. A changed branch it read
  (an op decided on a key the winner wrote) builds the batch again, so
  every decision rests on the root it publishes on; after 8 lost CASes the
  batch is built under the commit gate. No node is freed under a merge: the
  combiner reports no quiescence between reading the old root and its CAS.
- **Die-aware.** Every lane's combiner comes from the trie's HOME L3 domain
  (`velo_cpu_l3_current`, a CPU-to-domain map read once from sysfs, or
  Windows' processor information): a waiter on another domain takes a
  lane only after 1024 spins with no home-domain combiner, and the home
  stays. The home MOVES with the publishers: each combining thread tallies
  one of its tenures in 8 by its ops' publisher domains, and when the share
  from away (an EWMA, weight 1/8 per vote) passes 160/256 the home moves to
  the domain most of that tenure's ops came from (never to one past the 32
  it tells apart). So the trie's written nodes and its
  root stay in the L3 most writers share; ops from the other die cost two
  cache-line transfers (the record and its result). A home that followed
  the first foreign takeover instead left hot 10 writers, split unevenly
  across the dies, bimodal: 1.77M or 2.65M commits/s by run. With
  the vote, hot 10 runs at 2.65M every run, and compact, hot 6 and uniform
  10 are within 0.7% (idle A/B 2026-11-13, gitea #1143).
- **Waiting.** A waiter spins on its record with a CPU pause, reports its
  scheduler quiescent every 64 looks (every look once it naps; it holds no
  node; without it the combiners' grace periods stretch and their node
  blocks recycle cold), yields its OS thread after 256, and once it has
  yielded for 2 ms, naps 20 us between looks (`velo_thread_wait_nap`), as
  the commit gate's and the own-domain lock's waiters do (the gate's next
  ticket only yields, so the handoff stays a yield away). A wait that only
  yields starves the thread it waits for once more threads wait than there
  are cores; one counted in time naps only then, since a yield costs a
  microsecond on an idle box and a whole slice on a crowded one. A batch
  whose ops reshaped the root (a collapse, a split) never merges.
- **Not yet:** a velo task waits as above, on its scheduler thread: the
  ptrie API is synchronous, so a task cannot park mid-call (a parked waiter
  needs a resumable write, a park point in both backends), and a waiter is
  never cancelled. Attempts and bulk ops keep their own paths (a combiner
  respects their gate). A K-bucket build never merges.
- **Unchanged:** QSBR (a batch retires what it displaced once, into its
  combiner's limbo), the node pool and heap shard (the combiner's), keyed
  tries and value references (each op's key and value references are taken
  before the publish and dropped after a grace, as an attempt's are; an
  update callback may run on the combiner's thread, and a ptrie write
  from it is refused). A bare-thread writer holds the trie's domain lock
  for its whole write, waiting included: it publishes when its lane is
  combining or it lost to scheduler writers, and as a lane's combiner it
  retires every op's displaced nodes into the trie's own domain, which only
  `velo_ptrie_reclaim` drains.

Counters (`velo_ptrie_commit_stats`): ops published, ops another thread
applied (waits), yields, combiner tenures, batches and their ops, the
longest tenure, merged and rebuilt batch CASes, engagements and
disengagements, censuses and the writers they counted, and a batch-size
histogram (1, 2-3, 4-7, 8-15, 16-31, 32+). `bench_ptrie_writers heavy`
prints the published share, the mean batch, batches/s, yields/s, the
longest tenure, the merged share, engagements/s, disengagements/s and the
mean census.

Pins: `test_ptrie_combine` (both widths): published ops pushed by the test
and one combiner run, every op's result and the trie against a model in
arrival order (same-key runs, updates, removes), the published snapshot
untouched while a batch builds (`PT_COMBINE_BETWEEN`), a lost batch CAS
merging when the rival wrote another root branch and building again when
it wrote one the batch read or the batch reshaped the root
(`PT_COMBINE_BEFORE_CAS`), a callback's write refused, and engagement
(`PT_BEFORE_PUBLISH` makes each direct op lose a chosen number of CASes):
3 per op never engages, 10 per op engages after the warm-up, a lone
writer's tenures disengage it and the next engagement waits twice as
long, and batches of two or more, or a census of enough writers, keep it
engaged. The suites again with every op forced through a combiner
(`*_combining`: test_ptrie, model, keyed, remove, update, attempt,
value_refs, node_release, multiwriter; model, keyed, remove, attempt and
test_ptrie at WIDTH 5 too), `test_ptrie_multiwriter_engage` (any
measured loss engages the trie and lone tenures disengage it, so it flips
throughout) and `_combining30` (forced, 30
writers); the opt-out arm runs in every build, whatever its option
(`test_ptrie_lost_cas_alone`, `test_ptrie_multiwriter_alone`, compiled with
`VELO_PTRIE_COMBINE_OFF`: the lost-CAS suite's contended run checks that
the arm the target asked for is the one that ran); `tsan_cores` runs `_engage` and the forced 8-writer
`test_ptrie_multiwriter_combining`, `_combining12` (forced, 12 writers,
every case, a sixteenth of the ops) and `_combining30` (`tsan_cores` runs
in the nightly, and in a lane's full ladder whose diff wakes it). Under
TSan `_combining30` reached the gate's 600 s clock in a landing-width
ctest once after the node pool's lock fix (gitea #1173). It has not
reproduced since: alone, pinned to 1, 2 or 4 CPUs, beside other TSan
rows at load 60-110, or beside the whole TSan unit suite at `-j12` (load
25-59, 1-6 s a run). Measured with an instrumented copy of the suite
under TSan at load 57, no writer waited longer than 136 ms between two
of its single ops (10 ms in an -O2 build with all 32 threads on 2
CPUs). The node pool's
spin lock pauses, then yields its thread, then sleeps 20 us between tries:
with a bare test-and-set, 30 schedulers freeing their limbos at teardown
at once under TSan stalled for minutes (the holder starved by its spinning
waiters), and with yields alone a teardown still took up to 8 s under a
parallel ctest; a Release build at 4-32 CPUs never stalled (each teardown
under 30 ms). The suite's own waits (its barriers, the wait for the
readers to leave) yield and then sleep too: 30 yield-spinning writers
starved the readers under TSan. Teeth: a combiner
that drops the last published op, one that publishes mid-batch (a torn
batch) and a merge that checks only the branches the batch changed each
fail `test_ptrie_combine`; so do an engagement that never happens, a
census that never disengages or ignores the writers, no strike backoff,
an engaged trie whose ops do not publish, and a push that is not counted.

Measured 2026-11-11 on the 32-thread desktop (load1 below 2, not an idle
window; Release; `bench_ptrie_writers heavy int 1000000 S uniform 2 1`,
one 2 s run each), commits/s off / on: S = 4 6.69M / 6.65M, 8 4.23M /
4.51M, 10 2.46M / 3.20M, 12 2.30M / 2.99M, 16 1.75M / 2.99M, 24 1.48M /
3.05M, 30 1.26M / 3.28M; p99.9 at 30 writers 94 us against 213 us, ops per
writer min/max 0.87 against 0.15. From 10 writers on the curve no longer
falls; the drop from 8 to 10 writers (the second die) stays. What did not
work, for the record: one combiner for the whole trie (a serial build,
1.3-1.7M at 30 writers), a combiner per die alternating on the gate (the
trie's nodes crossed the die every batch), and waiters that never reported
quiescence (cold blocks: 0.9M).

Measured idle 2026-11-12 (load1 below 1 for 2 min before each block,
Release, heavy 70/20/10 mix, medians of 10 s runs; off = the
`-DVELO_PTRIE_COMBINE=OFF` build; notes/adapt-ab and adapt-ab2 in the
scratch volume), adaptive engagement. Uniform S <= 12, hot S = 6 and 8 and
the 8-writer placements ran the shipped strike cap 2^10 (adapt-ab2); the
rest ran cap 2^6 (adapt-ab), where the cap is idle (0 engagements/s from
12 writers, and hot from 6, on):

- 1M int keys, uniform, commits/s off / on: S = 1-4 equal, 6 5.93M /
  5.80M (-2%), 8 4.15M / 4.08M (-1.6%), 10 2.45M / 3.25M, 12 2.28M /
  3.21M, 16 1.73M / 3.21M, 30 1.26M / 3.38M (+169%); from 10 writers on
  the curve is flat (3.19-3.38M).
- Hot keys: S = 2-4 equal, 6 +12%, 8 +36%, 16 +86%, 30 +148%. Hot S = 10
  and 12 are bimodal (some runs at 2.6M, others at 1.76M with twice the
  waiter yields: the combiner's placement, gitea #1143): the S = 10 median
  is 4% under off, S = 12 +27%.
- The 24 heavy rows (1M and 10M keys, int and str, uniform and hot, S = 8,
  16, 30): none worse than off by more than 3% (the S = 8 rows -1% to
  -3%); S = 16 +45% to +93%, S = 30 +123% to +171%. Die placement at 8
  writers -0.6% to -1.7%.
- p99.9 from 16 writers 39-104 us against 61-369 us; equal at 8 writers or
  fewer, except hot S = 6 (31 us against 26 us, where it combines).
- Single writer, a trie per scheduler: within noise. SmallBank (attempts,
  not single ops): 1 core +1.2%, 8 cores -3.4% with the runs' ranges
  overlapping.
- The 1-2% at 6-8 writers is there with no engagement at all (rows that
  never engage lose as much), so it is the ON build's standing cost, not
  the switching.

## Attempts (multi-key transactions)

`velo_ptrie_attempt_t` is the runtime half of `with d.transaction():`
([shared-collections-transactions.md](../shared-collections-transactions.md)
§4.1, [shared-collections-runtime.md](../shared-collections-runtime.md) §7.1):

```c
velo_ptrie_attempt_t *a = velo_ptrie_attempt_create(trie);
do {
    velo_ptrie_attempt_begin(a);
    uintptr_t v = velo_ptrie_attempt_find(a, k, 0);   /* read, recorded */
    velo_ptrie_attempt_insert(a, k, v + 1);            /* buffered */
} while (velo_ptrie_attempt_commit(a) == VELO_PTRIE_CONFLICT);
velo_ptrie_attempt_destroy(a);
```

- Every read is validated at commit, an ABSENT key included (a key read
  absent and inserted by someone else since is a phantom: the commit
  conflicts).
- `_insert` and `_discard` are BLIND writes: they read nothing, so another
  writer's change of that key does not conflict. `_remove` reads the key
  (it answers whether it was present), so it is validated like `_find`.
- A commit whose CAS loses rebases onto the new root when nothing it read
  changed; otherwise it answers `VELO_PTRIE_CONFLICT` and the body re-runs.
- The re-run takes the trie's COMMIT GATE (the root word's low bit) in
  ticket order: every other commit waits until it commits or aborts, so it
  cannot lose again. Readers mask the bit.
- A commit is ONE build of every buffered write on one root, then one CAS.
  The build is TRANSIENT: a write whose path reaches a node an earlier write
  of the same build created (still unpublished, so no reader can hold it)
  stores its new child in place and copies nothing above it. The attempt's
  fresh-address index says which nodes those are, so nodes carry no mark and
  the read path is unchanged; a single op builds one write and never takes
  this path. Many writes on shared paths thus copy each upper node once.
- `begin` and `commit` may report the calling scheduler quiescent: hold no
  QSBR-protected pointer across them, and do not park, yield or write the
  same trie by a single op between them.
- LOCK ORDER: the own-domain lock, then the gate. A bare-thread writer holds
  its trie's own-domain lock for its whole write, waits included, so a
  thread holding a gate or a lock (a gated or bare-thread attempt, a
  combiner, a bare-thread write's update callback) never waits for an
  own-domain lock: there `velo_ptrie_reclaim` and `velo_ptrie_pending`
  take one only when it is free (or already its attempt's), and otherwise
  answer 0 (`pt_call_lock`; pinned by
  `test_gate_holder_never_waits_for_the_domain_lock` and
  `test_bare_update_callback_never_waits_for_a_lock`).

## Bulk operations

`velo_ptrie_insert_many`, `velo_ptrie_update_from` (a dict update, a set
union), `velo_ptrie_intersect_from` and `velo_ptrie_difference_from` (#1064)
change many keys of one trie in ONE commit: one build, one root CAS, so a
reader sees all of the op or none of it. The operand (`src`) is read from one
snapshot; the op is atomic on `dst` only.

- **Gate rule.** A bulk op is STRICT: a lost CAS never rebases a big build,
  it conflicts, and the re-run takes the commit gate (as an attempt's re-run
  does). Steady single-op traffic therefore cannot starve it
  (`test_bulk_ops_complete_under_single_op_traffic` pins it); the cost is
  that a gated op holds every other writer of `dst` for its build. No size
  cap splits an op (that would give up its atomicity).
- **The build way, chosen inside the call** (`pt_bulk_way`), never by the
  caller:
  - the ATTEMPT build (blind writes, TRANSIENT, "Attempts") when the operand
    is under 1/8 of `dst`, and always on a keyed or value-referencing trie;
  - otherwise a union takes the MERGE WALK: it walks `dst` with the sorted
    operand keys, keeps every subtree no key reaches (shared, not copied)
    and builds each node a key reaches once, at its final size (a subtree
    whose prefix the keys leave, and every deepest node reached, is rebuilt
    whole);
  - and an intersection or difference a REBUILD: both key streams merged
    and the result built bottom-up, each node once (`pt_bulk_node`).
  The node builders behind both structural ways are seam calls
  (`pt_node_create_n`, `pt_leaf_create_plain` in `ptrie_node.inc`).
- **Memory.** A REBUILD displaces every node of `dst` into limbo in one
  commit, so until a grace period passes the trie costs about twice its
  size; a difference takes it only when its operand is at least 1/8 of
  `dst`, an intersection always (on a plain trie). The merge walk
  displaces only the nodes it reaches. An attempt build holds its write set
  and chunk log, which grow with the operand.
- **Speed** (`bench_bulk`, Release, loaded box, load1 about 5, 2026-11-09;
  re-measure idle): 1k keys into a 1M-key trie, 237 ns per key against 226
  for single inserts (sell a small op as the atomic form, not the fast one);
  100k keys into 10k, 148 against 171; two 1M-key sets at 50% overlap, ms
  per op against element by element: union 75 (merge walk) vs 144-213,
  intersection 71-73 vs 193, difference 73-76 vs 150-160 (two runs).
- A bare-thread (own-domain) caller holds `dst`'s lock for the whole build.

## Walks

`velo_ptrie_walk(trie, fn, ctx)` visits every entry of ONE snapshot: it
loads the published root once and runs the bulk ops' own enumerator
(`pt_each_root`, which decodes inline entries, collision buckets and
K-bucket leaves), so a write published after the load is not seen and none
is seen in part. Order is the path's: ascending keys on a plain trie,
ascending hashes on a keyed one (a collision bucket's keys together, in no
set order). The key and value words are borrowed, as a `find`'s are: valid
until the thread next reports quiescence. That is also the callback's rule:
it must not park, yield, report quiescence or go offline, write any ptrie, or
begin or commit an attempt (each may let a grace period end under the walk).
It returns 0, 1 when the callback stopped it, negative for NULL arguments.
Consumers: copying a shared collection out into a plain one, a shared
`.copy()`, and the source side of a bulk op between two str-keyed tries
(their seeds differ, so `update_from` refuses them: walk the source and
`insert_many`). A walk of an attempt's view (its snapshot plus its buffered
writes) is not built: it would merge the write index into the snapshot walk
and mark the attempt `strict`, since a walk reads every key.
`bench_ptrie 1000000 1000000`, Release, loaded box (load1 about 12.6,
2026-11-09; re-measure idle): 13.6 ns per entry on random u64 keys, 11.9 on
the `dict` shape, against 115 and 207 for a hit `find`.

## Dense tries (append and pop)

A DENSE trie holds the keys 0..n-1 and is written only by
`velo_ptrie_append(trie, value, &index)` and `velo_ptrie_pop(trie, &value)`
(gitea #68 S5, `shared List`). No length word is stored: a plain trie's last
key is its rightmost descent (`pt_last`), so `velo_ptrie_last` + 1 is the
length of that ONE snapshot, and an append's index is decided against the
root it CASes: a lost CAS decides it again (it never rebases a stale key),
so no two appends take one index and none leaves a hole. A pop removes the
last key the same way and hands the caller its own reference to the value
on a trie with value ops. Combined, a batch's appends and pops apply in
arrival order on the build so far (consecutive indices), and a batch holding
one marks every root branch read, so a lost batch CAS builds again instead
of merging (a merge could keep a rival's append beside the batch's pop and
leave a hole). A keyed trie refuses them all.

`velo_ptrie_append_many(trie, values, n)` (a `shared List`'s `extend`, gitea
#1196) appends a run in ONE commit: it is an attempt holding only deferred
appends, so it reads nothing, a lost CAS rebases and numbers the run again
from the new root's last key, and no other append lands inside the run.
`velo_ptrie_update_at(trie, index, fn, ctx)` (a `shared List`'s `xs[i] += v`)
is `velo_ptrie_update` at an index decided as `velo_ptrie_store_at` decides
it: `fn` runs only on a present element, and an index out of range writes
nothing.

The spike rows (`bench/bench_ptrie_append.c`, two builds: combining on and
off; Release, IDLE box, load1 0.5 at the start, 2026-11-15). Mops/s, the
median of the idle trials with their range, against a mutex-guarded array
and a polling owner thread (one request slot per client, a spinning best
case):

| reads/appends | S | shared, combining | shared, no combining | mutex | owner |
|---|---|---|---|---|---|
| 0/100 | 8 | 3.5 [3.3-3.6] | 2.1 [2.1-2.1] | 12.5 [9.7-15.4] | 33.4 [32.5-34.3] |
| 0/100 | 32 | 3.8 [3.8-3.8] | 0.8 [0.8-0.8] | 8.0 [8.0-8.0] | 34.0 [33.8-34.3] |
| 50/50 | 32 | 7.6 [7.6-7.7] | 1.5 [1.5-1.6] | 9.9 [9.9-9.9] | 44.5 [43.2-45.8] |
| 90/10 | 16 | 38.5 [37.7-39.3] | 11.7 [11.6-11.8] | 17.5 [16.7-18.2] | 40.4 [39.0-41.8] |
| 99/1 | 32 | 312 [302-322] | 86.3 [86.2-86.4] | 27.2 [27.1-27.3] | 54.9 [52.4-57.4] |

Every append contends on the tail path, so append-heavy use loses to both
controls (a list built by many writers belongs to an owner task or a
channel); read-mostly use wins (5.7x the owner at 99/1, S=32, and level with
it at 90/10, S=16). Combining keeps append throughput flat from S=8 while
the uncombined build falls to a fifth of it by S=32 (batches of 7-9 appends
from S=16), and stays on. The same rows on a LOADED box (load1 14-30,
2026-11-13) ran 20-56% lower, the shared trie at 99/1 the most.
One uncontended append costs about 310 ns (two descents and the build).

## Is Phase 4 (arena allocator / copying compaction) warranted?

(The section predates the node pool above, which multi-writer shared
collections needed; it still answers copying compaction.)

**No, not for the trie's target workloads.** The data:

- **Memory is already tight: ~55 live bytes/key.** Compaction for footprint
  would buy almost nothing — this removes the main reason to build a copying
  collector.
- **Allocation is not the write bottleneck.** malloc+free of a ~5-node path is
  ~70 ns; a replace is ~1300 ns. The allocator proper is <10% of write cost.
  Reclamation (freeing *scattered* nodes — cache-miss bound) is ~30% of writes,
  so an arena with bulk reset would mainly speed up **write-heavy churn**, which
  is not the design target.
- **Reads never allocate.** Their cost is cache misses per level, addressed by
  WIDTH (below), not by the allocator.

Revisit only if a sustained write-heavy use case appears.

## WIDTH 5 vs 6

WIDTH is the bits consumed per level: **6 by default** (64-way nodes), 5
(32-way) with the `VELO_PTRIE_WIDTH=5` CMake option (`cmake -B build
-DVELO_PTRIE_WIDTH=5`). WIDTH=6 gives shallower tries (~3.3 vs ~4.0 levels at
1M keys) at the cost of a 64-bit node bitmap. The node header is **16 bytes
at both widths** (`src/velo/lib/ptrie_node.inc`): a bitmap word, then the
prefix and its 4-bit length packed in one word (59 + 4 bits at WIDTH=5; 58 +
4 at WIDTH=6), whose top bit marks a set's header-only node (see "The value
model"). At WIDTH=6 every header bit is now in use (the inline mark is bit
62, the last spare); WIDTH=5 marks inline entries with the bitmap word's
bit 32 and keeps bits 33-63 free. An
earlier layout gave WIDTH=6 a 24-byte header; the numbers below are the
16-byte one's, measured before inline entries ("Inline entries" has the
re-run).

Both widths are tested in the default build: each width-sensitive ptrie
test runs at the configured width and again at WIDTH 5 as a `*_w5` ctest case
(`test_ptrie_w5`, `test_ptrie_value_model_w5`, `test_ptrie_remove_w5`,
`test_ptrie_attempt_w5`, `test_ptrie_keyed_w5`; `tests/unit/CMakeLists.txt`;
a `VELO_PTRIE_WIDTH=5` tree runs them at its own width).
The width is private to `ptrie.c`: the public API, the emitted C and the
language are the same at both.

### The idle measurement (the default's basis)

Measured 2026-11-08 03:45 on the idle 32-thread desktop (load average 0.07
before, 0.96 after) with `tools/ptrie_width_bench.sh -r 9` at a6388a18
(random u64 keys, N = M = 1,000,000; Release; each cell is the best of 9
runs, the spread max - min in parentheses; ns/op, memory as peak-RSS bytes
per key). `popcnt` is `-DVELO_ARCH_POPCNT=ON`.

| Metric (1M keys)        | W=5          | W=5 popcnt   | W=6          | W=6 popcnt   | W=6 vs W=5 |
|-------------------------|-------------:|-------------:|-------------:|-------------:|-----------:|
| find hit                | 135.9 (+13.4) | 117.2 (+3.5) | 105.4 (+1.5) | 95.0 (+11.6) | −22%       |
| find miss               | 53.2 (+3.6)  | 52.3 (+3.2)  | 32.3 (+1.0)  | 31.5 (+4.3)  | **−39%**   |
| insert (compute only)   | 304.5 (+23.7) | 298.0 (+8.7) | 394.2 (+8.3) | 380.0 (+9.9) | **+29%**   |
| insert (with GC)        | 189.6 (+19.0) | 187.6 (+19.9) | 175.4 (+15.3) | 172.8 (+16.8) | −7%     |
| replace (steady, w/ GC) | 334.0 (+14.3) | 328.6 (+20.0) | 307.7 (+20.2) | 301.4 (+23.9) | −8%     |
| live memory             | 60 B/key     | 60 B/key     | 57 B/key     | 57 B/key     | −5%        |

(W=6 vs W=5 compares the two builds without `popcnt`; with it the column
reads −19%, −40%, +28%, −8%, −8%, −5%.) Native popcount makes a hit 10-14%
faster at either width and the WIDTH=6 insert burst ~4%; nothing else
moves beyond its spread.

**Why 6 is the default** (user ruling 2026-11-08): it wins every row but
one. Reads are the shared collections' reason to exist (§1 of
[shared-collections-surface.md](../shared-collections-surface.md): read-mostly
use is where the trie beats message passing), and a WIDTH=6 hit is ~22%
faster, a miss ~39%; steady replace and insert with reclamation are 7-8%
faster; 1M random keys take 5% less memory (peak RSS). Smaller sparse tries
are 9-41% larger at WIDTH=6 (the value model's random u64 100,000 and
high-bit 1,000 rows; 4-16% before inline entries, which favour WIDTH=5's
smaller nodes). On the cluster census's key shapes
(below) WIDTH=6 stores fewer node bytes per key for every shape but hashed
str keys under the unseeded str hash (40.3 vs 35.8 B/key; a SharedDict's
seeded path builds a random-key trie), the keyed-trie path width question of
DEC-68-20 (gitea #1018), closed by inline entries (26.9 B/key).

**The one regression is a pure insert burst with no reclamation: +29%**
(394 vs 305 ns/op), from copying 64-way nodes on the path. Insert with
reclamation, the shape a running program sees, is faster. The write-path
work of gitea #29 (track L1: level compression, the one-word header of the
census below) is where it is to be won back (inline entries, the landed
leaf folding, did not: "Inline entries").

### The earlier loaded run

Measured 2026-11-07 on the 32-thread desktop with `tools/ptrie_width_bench.sh
-r 7` (random u64 keys, N = M = 1,000,000; Release; each cell is the best of 7
runs, the spread max - min in parentheses; ns/op, memory as peak-RSS bytes per
key). **The box was not idle**: load average 13.8 before and 19.5 after (other
lanes were running), so the spreads are wide; treat the best-of-7 as the
signal. The idle run above superseded it. `popcnt` is
`-DVELO_ARCH_POPCNT=ON`.

| Metric (1M keys)        | W=5          | W=5 popcnt    | W=6          | W=6 popcnt   | W=6 vs W=5 |
|-------------------------|-------------:|--------------:|-------------:|-------------:|-----------:|
| find hit                | 164 (+167)   | 167 (+1014)   | 135 (+173)   | 127 (+78)    | −18%       |
| find miss               | 67 (+50)     | 62 (+217)     | 34 (+56)     | 36 (+20)     | **−50%**   |
| insert (compute only)   | 426 (+82)    | 383 (+193)    | 447 (+257)   | 425 (+79)    | +5%        |
| insert (with GC)        | 243 (+149)   | 258 (+182)    | 220 (+154)   | 214 (+174)   | −9%        |
| replace (steady, w/ GC) | 521 (+188)   | 520 (+418)    | 431 (+213)   | 454 (+105)   | −17%       |
| live memory             | 56 B/key     | 56 B/key      | 50 B/key     | 49 B/key     | **−11%**   |

(W=6 vs W=5 compares the two builds without `popcnt`.) Under that load the
insert regression read +5% and the memory gain −11%; quote the idle run.

## Inline entries

A branch of an internal node whose subtree would hold exactly one key
(no bucket) holds that key INLINE, CHAMP-style: its full key word, then
its value word (the key word alone in a set), where a pointer to a
one-entry node would be. A node with any inline branch leads its slots
with a DATAMAP word (bit i: branch i is inline), then its inline entries,
then its child pointers, each in branch order; the INLINE mark is a header
bit. A hit compares the key in the parent, one cache miss fewer, and a key
costs no node of its own. Every one-key subtree below the root is inline,
so a removal still leaves a fresh build's exact shape; the root's one key
is a one-node chain. An insert that meets another key's inline entry
pushes both down into a node branching where their paths differ (both
inline again), or into one deepest node at the last level (a bucket when
the hashes are equal); a keyed entry stores no path, so the push-down
re-hashes the stored key (`ops.hash`, one extra call per such insert). The
largest node, 64 inline two-word entries behind the datamap, is 1048 bytes:
the pool's largest class ("The node pool").

Node bytes per key at WIDTH 6 (`bench_ptrie_census`, deterministic,
re-run at the landed commit: identical to the spike):

| workload (N)        | before | inline | change |
|---------------------|-------:|-------:|-------:|
| seq ints 1M         |    8.4 |    8.4 |    0%  |
| random ints 1k      |   38.9 |   25.2 |  -35%  |
| random ints 1M      |   36.0 |   21.4 |  -41%  |
| str keys 1k         |   42.1 |   28.9 |  -31%  |
| str keys 1M         |   40.3 |   26.9 |  -33%  |
| json dom 1M         |   32.2 |   22.6 |  -30%  |
| int lists 1M        |    8.4 |    8.4 |    0%  |
| small sets 1M       |   39.3 |   25.8 |  -34%  |

str rows: the unseeded str hash; a SharedDict's seeded path builds a
random ints' trie ("Level compression after inline entries").

Timing, **the spike's numbers** (the #29 fold spike, the same layout
behind a build flag; idle desktop 2026-11-08 14:05 UTC, load average 0.04
before; `tools/ptrie_width_bench.sh -r 9`, Release, W6, best of 9, ns/op,
memory as peak-RSS bytes per key). The landed commit was not re-timed:
the box was not idle when it landed.

| row (W6)                 | before | inline | change |
|--------------------------|-------:|-------:|-------:|
| 1M rand find hit         |  105.3 |   54.6 | -48%   |
| 1M rand find miss        |   32.2 |   24.1 | -25%   |
| 1M rand insert (no GC)   |  390.9 |  379.3 | -3%    |
| 1M rand insert (with GC) |  173.3 |  165.8 | -4%    |
| 1M rand replace (w/ GC)  |  305.5 |  213.3 | -30%   |
| 1M rand bytes/key        |     57 |     37 | -35%   |
| 1M keyed str find hit    |  221.8 |  155.9 | -30%   |
| 1M keyed str insert      |  277.4 |  248.3 | -10%   |
| 1M keyed str replace     |  496.9 |  382.8 | -23%   |
| 1M keyed str bytes/key   |     74 |     35 | -53%   |

The keyed str rows are bench_ptrie's `keyed` mode, under the unseeded str
hash. At 100k keys a hit is -21% and the insert burst +6%, within its spread
(the spike's REPORT).

A keyed map now costs what a plain map does, which closed DEC-68-20 (a
shorter keyed path). The pure insert burst is not won back (-3%): its
cost is copying the full 64-way upper nodes on every write, which inline
entries do not touch. An extension-block variant (inline entries in a
shared side block) measured between the two on every read and behind
inline entries on writes, and was dropped.

Pins: `test_ptrie_value_model` (exact bytes with the inline count, the
1048-byte node), `test_ptrie_keyed` (push-down into a bucket, fold-back),
`test_ptrie_remove` (twin keys, root chain and inline transitions),
`test_ptrie_node_release` (every allocation failing in turn, every write
kind), `test_ptrie_value_refs` (held values in inline entries).

## Cluster census

`bench/bench_ptrie_census.c` loads tries from Velo's key shapes, walks them
with the trie's own node walk through the node-access seam, and reports which
node shapes they build and what each candidate encoding of
[shared-collections-runtime.md](../shared-collections-runtime.md) §7.2 (track
L1) would save. It is a study: it changes no layout. Its numbers are node
bytes (header + child words, no allocator rounding), so they run below the
bench's peak-RSS bytes per key. Its (o) line per workload puts the
allocator back: each node as a glibc malloc chunk (an 8-byte header,
16-byte rounding, a 32-byte minimum), which a header-free region heap would
save. Separately, in raw node bytes like the rest, it sizes 32-bit child
offsets behind today's 16-byte header and behind a 12-byte one (gitea
#1018).

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel --target bench_ptrie_census
./build-rel/bench/bench_ptrie_census [N]          # default N = 1000000
# WIDTH 5: a second tree configured with -DVELO_PTRIE_WIDTH=5
```

Workloads: **seq** int keys 0..N-1 (a dense `shared List`); **random** u64
keys; **str** keys `"key<i>"` hashed by the UNSEEDED str hash
(`velo_lang_hash_bytes`, FNV-1a), and again on a `shared Dict`'s path, the
str hash mixed with the collection's seed by the int hash's mixer
(`shared_str_hash`; "Level compression after inline entries");
**json**, a DOM of N/16 API-response records where every object is a trie on
its hashed member names and every array a trie on its indices (250k small
tries); **lists**, `shared List`s of length 2^b..2^(b+1)-1 (b uniform in
0..16) up to N elements; **small sets**, tries of 1..64 random ints up to N
elements; **keyed str** and **keyed points**, KEYED tries as a `shared Dict`
builds them (the key word points at the key; the path is its language hash,
for a point the `@derive[hash]` fold of two small int fields, mixed with the
seed like `shared_str_hash`). Int keys have the sign bit flipped, as a
path-held key does.

The candidates, each an ALTERNATIVE against today's layout (the rows are not
additive; one leaf node may count under (c) and leaf folding both):
- **(b)** drop an empty or all-zero prefix, leaving bitmap + length + a 2-bit
  kind in one word (impossible at WIDTH 6: the bitmap alone is 64 bits);
- **(c)** a one-word header: no bitmap for a full or nearly full node, or a
  list of the 1-2 present branch indices for a 1-2 child node, when prefix,
  length, kind and indices fit 64 bits;
- **(a) level compression** of a 1-2 child node whose children carry no
  prefix (a 16-byte header indexing its grandchildren by two levels of key;
  the table below's column, measured before inline entries; the census now
  prints the two encodings of "Level compression after inline entries"
  instead);
- **(a) leaf folding**: a parent holds a 1-child leaf node (a key's private
  tail) inline as a (key suffix, value) word pair, tagged in the slot word
  (LANDED as "Inline entries" above, with the full key and a datamap; the
  census now reports the inline keys, and the table below is the layout
  before it).

After the inline-entries line the census prints a byte breakdown and three
more alternatives. The **node bytes** row splits "node B/key" into headers,
datamap words, inline entries, child pointers, deepest-node entries and bucket
masks, each read through the layout accessors and asserted to sum to the node
bytes (bucket blocks are blocks of their own and are listed outside the sum).
**(d)** is the saving if every child pointer word were 4 bytes; **(e)** the
saving if each internal node stored its child offsets at the smallest byte
width that holds its largest signed offset from the node, measured on the
real addresses (so it depends on the allocator, unlike the other rows), with
the width distribution; **(f)** the saving if each node
with inline entries stored only the key bytes its path does not fix, a
whole-byte width per node (reading (branch level + 1) * WIDTH bits of the
64-bit key as fixed, less the root's virtual bits), with the width
distribution. (f) applies to plain tries, whose key is its path; a keyed
trie stores the key and its path is the unstored hash, so it prints n/a (the
`keyed ints` workload, a keyed trie whose key pairs collide, exercises that,
the bucket masks and the buckets). (e)
and (f) count no width tag, and the rows are alternatives against today's
layout, not additive. **(f) padded** pads each node's suffix bytes to a
word, as a node's slots are; **(f) dynamic** also picks each node's width
as the bytes of its largest suffix. **(kb)**, per bound K of 2, 4, 8 and
16, holds the root, or every maximal subtree, of 2..K keys in one bucket
block (an 8-byte header, the entries: the value alone in a plain trie,
whose key is the bucket's position plus its tag, key and value in a keyed
one; then a tag per entry padded to a word): a keyed bucket's tags are the
fewest whole bytes of path below its level that tell its keys apart, a
plain bucket's each key's suffix at the dynamic width; its shares are of
node and bucket bytes together, since a folded subtree's collision
buckets go too.

Measured 2026-11-07, N = 1,000,000 (deterministic; the load does not matter):

| Workload | W | node B/key | children/node | 1-2 child nodes | missing ≤ 2 | (b) | (c) | (a) LC | (a) leaf folding |
|---|---|--:|--:|--:|--:|--:|--:|--:|--:|
| seq ints   | 5 | 8.8  | 32.0 | 0.0%  | 100%  | 2.9% | 2.9%  | 0.0% | 0.0%  |
| random ints| 5 | 40.1 | 1.75 | 87.6% | 0.2%  | 6.7% | 23.4% | 0.0% | 39.9% |
| str keys   | 5 | 35.8 | 1.86 | 89.6% | 0.0%  | 3.5% | 23.2% | 0.0% | 44.7% |
| json dom   | 5 | 32.3 | 1.71 | 80.5% | 0.2%  | 5.7% | 12.8% | 0.0% | 36.8% |
| int lists  | 5 | 8.8  | 31.9 | 0.2%  | 99.4% | 2.9% | 2.9%  | 0.0% | 0.0%  |
| small sets | 5 | 39.7 | 1.73 | 85.4% | 1.3%  | 6.6% | 21.0% | 0.0% | 40.3% |
| seq ints   | 6 | 8.4  | 64.0 | 0.0%  | 100%  | n/a  | 1.5%  | 0.0% | 0.0%  |
| random ints| 6 | 36.0 | 1.86 | 93.7% | 0.1%  | n/a  | 24.3% | 0.0% | 44.4% |
| str keys   | 6 | 40.3 | 1.74 | 82.3% | 0.0%  | n/a  | 22.0% | 0.1% | 39.7% |
| json dom   | 6 | 32.2 | 1.71 | 80.6% | 0.1%  | n/a  | 12.8% | 0.0% | 36.9% |
| int lists  | 6 | 8.4  | 63.5 | 0.2%  | 98.9% | n/a  | 1.5%  | 0.0% | 0.0%  |
| small sets | 6 | 39.3 | 1.74 | 85.0% | 1.3%  | n/a  | 20.8% | 0.0% | 40.7% |

(Percent columns after children/node are shares of nodes; (a)-(c) are the
share of node bytes saved. At N = 1000 the shape is the same: random ints
40.4 B/key, leaf folding 39.6%; str keys 36.6 B/key, level compression 3.1%,
leaf folding 43.7%. The str rows are under the unseeded str hash.)

What it says:
- **Velo's tries are either dense or very sparse, nothing between.** Int
  sequences and lists fill their nodes (32 or 64 children); every hashed or
  random key set is 80-94% 1-2 child nodes.
- **The common sparse cluster is a parent and its keys' private tails.**
  Path compression already folded single-child chains, so 70-86% of a
  sparse trie's nodes were 1-child LEAF nodes (before inline entries), one
  per key (a 16-byte header for one
  value word). Folding them into their parent saves 37-45% of node bytes,
  more than the 10-20% expected; a one-word header for 1-2 child nodes
  ((c)) saves 13-24%.
- **An all-zero prefix is almost never stored** (0.0-0.2% of nodes): (b)'s
  gain is only the empty prefix, and only at WIDTH 5.
- **Level compression of prefix-free few-child children finds nothing**
  (≤ 0.1% at N = 1e6): there are no such chains left after path compression.
- **Dense tries gain little from a bitmap-free full node** (1.5-2.9%): their
  bytes are the values, not the headers.

### Level compression after inline entries

With inline entries the sparse trie's bottom is a node of a few inline
entries under a parent that holds the rest of its keys inline. Level
compression folds such a child into its parent, which then indexes two
levels of key for it. The census prints two encodings, each against
today's layout:
- **L1 expanded child**: a prefix-free internal child whose branches are all
  inline entries, at most 4 of them, is stored in its parent as its
  sub-bitmap (the child's datamap word) and its entries; the parent gains an
  expanded-branch map word. Saves the child's header and the parent's
  pointer. Unbounded, it would copy whole bottom nodes into the upper nodes
  every write rebuilds (a 1M random-key parent passes 5 KB).
- **L2 inline pair**: a child subtree of exactly two keys and no bucket is
  held in its parent as a pair of inline entries (full keys, so no sub-index
  is needed); the parent gains a pair map word. Saves an internal child's
  header, datamap word and the parent's pointer; a deepest child of two keys
  saves less (8 bytes in a plain trie, 24 in a keyed map: its entries move
  into the pair).

Both count the parent's map word, and print the largest parent node each
would build (the pool's largest block is 1048 bytes at WIDTH 6).

Node bytes saved, N = 1,000,000 (deterministic):

| Workload                 | W | node B/key | L1 expanded | L2 pair | largest parent L1 / L2 |
|--------------------------|---|-----------:|------------:|--------:|-----------------------:|
| random ints              | 6 | 21.4       | 9.3%        | 12.2%   | 640 / 560 B            |
| str keys, unseeded FNV   | 6 | 26.9       | 23.7%       | 11.3%   | 1496 / 616 B           |
| str keys, shared Dict path | 6 | 21.4       | 9.3%        | 12.2%   | 664 / 592 B            |
| json dom                 | 6 | 22.6       | 10.1%       | 6.1%    | 160 / 104 B            |
| small sets               | 6 | 25.8       | 19.4%       | 12.7%   | 952 / 448 B            |
| random ints              | 5 | 26.9       | 23.7%       | 18.5%   | 1456 / 760 B           |
| str keys, unseeded FNV   | 5 | 21.0       | 4.6%        | 5.0%    | 784 / 640 B            |
| str keys, shared Dict path | 5 | 26.8       | 23.6%       | 18.5%   | 1496 / 800 B           |
| json dom                 | 5 | 22.7       | 10.1%       | 6.0%    | 160 / 104 B            |
| small sets               | 5 | 26.3       | 19.2%       | 13.9%   | 936 / 448 B            |

Dense tries (seq ints, int lists) and the keyed workload (every key in a
bucket) fold nothing. What it says:
- **The gain follows the bottom node's key count, not the workload.** Where
  the bottom nodes hold two keys (random ints at WIDTH 6) the pair saves
  more; where they hold three or four (str keys at WIDTH 6, random ints at
  WIDTH 5) the expanded child does, and builds parents past the pool's
  largest block.
- **The unseeded str hash's top bits are not uniform; a SharedDict's are.**
  FNV-1a leaves the high bits of similar short strings correlated, and the
  trie consumes the high bits first, so the unseeded rows' bottom nodes are
  fuller or emptier than random keys' (fuller at WIDTH 6: 346k nodes, 26.9
  B/key; emptier at WIDTH 5: 21.0). A `SharedDict`'s str path already passes
  the FNV result and its seed through the int hash's mixer (splitmix64's
  finalizer): its rows build random ints' trie shape at both widths (within
  0.2% of its node count; 21.4 and 26.8 B/key), and an extra finalizer
  after it moves the node count by under 0.4% (a one-off probe, not a
  census row). The unseeded
  rows describe only a trie keyed by the bare `hash(s)`.

## Where peak RSS goes

The pool's ACCOUNTING BUILD (`-DVELO_PTRIE_POOL_STATS` in `CMAKE_C_FLAGS`;
`src/velo/lib/ptrie_pool_stats.inc`, glibc only) counts the bytes the pool
hands out, the class bytes it holds from malloc (handed out plus cached), its
magazines, oversize blocks, and the node bytes `ptrie.c` reports into QSBR
limbo. Every 1024 allocations (every 16 for the first 4096) it reads the
resident set and, once it has grown 256 KiB (4 KiB early on) past the
recorded peak, records those counters with `mallinfo2()`. At exit it appends
that peak snapshot, an exit snapshot, the cached bytes of each class over
64 KiB (the rest summed) and VmHWM to the file `VELO_PTRIE_POOL_STATS` names.
No gate builds this configuration. Linking an emitted program against that build's
runtime archives accounts a velo program the same way. `bench_ptrie_rss
<workload> <N>` (built only in that build) loads one workload with every trie
kept alive: `int`, `str` (keyed, malloc'd keys), `point`, `json`, `small`,
`many<K>`. It prints a snapshot before the load, after it and after a final
reclaim, and the payload bytes it malloc'd itself. Two study knobs, read only
by that build: `VELO_PTRIE_POOL_DEPOT_KB` (the per-class depot cap) and
`VELO_PTRIE_POOL_MAG_BYTES` (a magazine's rounds = that many bytes of blocks,
from 2 to 64).

Measured 2026-11-09 (peak RSS is not a timing; the box was loaded), share of
peak RSS at 1M keys:

| workload | peak RSS | nodes | pool cache | malloc headers | per-collection objects |
|---|--:|--:|--:|--:|--:|
| velo `shared Dict[int, int]`, random keys | 63 MB | 36% | 51% | 5% | ~0 |
| velo SmallBank, 1M keys | 25 MB | 32% | 49% | 3% | ~0 |
| C plain map, bare thread | 37 MB | 56% | 30% | 6% | 0 |
| velo 143k `shared Dict`s of 7 keys | 65 MB | 41% | 0% | 6% | ~53% |
| C JSON DOM (250k tries), bare thread | 165 MB | 14% | 1% | 2% | 81% |

A trie that grows frees each node into the class it leaves and allocates from
the next one up, so those blocks wait in the pool rather than being reused;
every class fills its depot. On many small tries the per-trie objects
dominate: the trie (112 B), its own QSBR domain, and that domain's record
array. The domain is therefore created by the first write attempt from a
thread with no scheduler (a trie only scheduler writers touch has none), and a
`velo_ptrie_reclaim` that empties it frees its record array
(`velo_qsbr_trim`); the next write grows it again, one `realloc` per doubling.
A failure to create the domain fails that write. Peak RSS at 1M keys without
/ with this: C JSON DOM 165 / 73 MB (-56%), C small sets 74 / 30 MB (-60%),
C 143k tries of 7 keys 109 / 54 MB (-50%), velo 143k `shared Dict`s of 7
keys 65 / 58 MB (-10%); big tries unchanged.

## K-bucket leaves (a study build, off)

`-DVELO_PTRIE_KB=K` (a CMake cache option; the code is
`src/velo/lib/ptrie_kbucket.inc` and the seam's bucket reader; 0, the
default, compiles it out: the Release `ptrie.c` object is byte-identical to
the tree without it) packs every plain-trie subtree of 2..K keys that is not
one deepest node into ONE block, at the root too: its value words, then each
key's path suffix below the block's level at one byte width per block,
sorted (the `pt_bucket_t` block with `PT_KB_MARK`; a child word or root word
to it carries bit 1, `PT_KB_CHILD`). Keyed tries are untouched. Every write
that changes such a subtree rebuilds it with one builder (`pt_kb_make`; a
bulk build's `pt_bulk_node` follows the same rule), so the shape stays the
fresh build's: a K+1st key splits the block, a removal under a subtree of
K+1 keys merges it back. TRANSIENT commit builds and every bulk way
(attempt, merge walk, rebuild) handle buckets; little-endian only (the
suffix read is one unaligned 8-byte load).

Why it is off (user ruling 2026-11-09): at K=8 peak RSS falls where many
small tries live, but plain lookups slow down at the sizes most tries have.
Measured against the decayed pool (spike base; RSS on a loaded box, timings
`tools/ptrie_width_bench.sh -r 9` on an idle one):

| K=8 vs off | 10k keys | 100k keys | 1M keys |
|---|--:|--:|--:|
| plain find hit | +25% | +24% | -2% |
| plain find miss | +67% | +38% | +4% |
| plain insert + GC | +6% | +7% | +5% |
| keyed `dict` rows | equal | equal | equal |
| peak RSS, C plain int map | ~0 | -6.6% | -5.9% |
| peak RSS, 143k velo `shared Dict`s of 7 keys | | | -22.6% |
| peak RSS, C JSON DOM / small sets | | | -10.4% / -16.5% |

K=4 holds no 7-key root (under 5% on those shapes); K=16 adds only big
random int tries. It stays as a seam for keyed K-buckets, where a
str-keyed small dict would take the root-bucket win too.

Recipe (the nightly runs it as ctest `ptrie_kb8` and `ptrie_kb8_asan`,
`tools/ptrie_kb_gate.sh`; by hand after a ptrie change):

```sh
cmake -B build-kb8 -DVELO_PTRIE_KB=8 && cmake --build build-kb8 -j8
ctest --test-dir build-kb8 -R '^test_(ptrie|qsbr)'
# and under ASan: the build-asan recipe plus -DVELO_PTRIE_KB=8
```

`test_ptrie_model`'s small-pool rows (single ops, batched commits, every
bulk way, each checked against a reverse-order fresh build) cross K at the
root and below. Four byte-exact layout pins (`test_ptrie_remove`,
`test_ptrie_value_model`, `test_ptrie_keyed`) are ignored at K > 0, and two statistics
expectations differ there (`test_ptrie_combine`'s lost-batch row expects a rebuild, not a merge, and
`test_ptrie_lost_cas`'s width-5 row skips the copied-block count: a K-bucket
build never merges and has no rebase), and `bench_ptrie_census` refuses to run there.
