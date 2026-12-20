<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# ptrie node-layout / branching-factor design space

Reference material for any future attempt to re-tune the trie node layout
(shrinking nodes for cache, or widening for shallower trees). Velo's `ptrie` is
**64-way (W = 6) by default**, 32-way (W = 5) as a build option; the
[README](README.md#width-5-vs-6) measures W=5 vs W=6 on Velo's *own*
benchmark. This note preserves the broader **W = 1…10** design-space
analysis and historical numbers from the prototype archive
(`cloudc/CTRIE.txt`, `cloudc/TRIE_LOG.txt`), so the trade-off isn't lost.

> The tables below are *archived prototype data* from a different codebase, not
> Velo's current numbers. Treat the layout table as a packing reference and the
> timings as a historical baseline — re-measure against Velo's `bench_ptrie`
> before acting on them.

## Header packing per branching factor (W)

`W` is the bits consumed per level; a node has `2^W` possible branches, selected
by a popcount-indexed bitmap. The header packs a path-compression prefix
(`prefix` + `prefix_length`) alongside the bitmap into a fixed struct. As W
grows the bitmap widens, the prefix narrows, and the node grows past 16 bytes.

| W | prefix bits | prefix_length bits | bitmap | max_level | max_branches | node bytes | free header bits |
|---:|---:|---:|---|---:|---:|---:|---:|
| 1 | 63 | 6 | 2-bit | 64 | 2 | 16 | 57 |
| 2 | 62 | 5 | 4-bit | 32 | 4 | 16 | 57 |
| 3 | 61 | 5 | 8-bit | 22 | 8 | 16 | 54 |
| 4 | 60 | 4 | 16-bit | 16 | 16 | 16 | 48 |
| **5** | **59** | **4** | **`uint32`** | **13** | **32** | **16** | **33** |
| 6 | 58 | 4 | `uint64` | 11 | 64 | 16 | 2 |
| 7 | 57 | 4 | `uint64[2]` | 10 | 128 | 24 | 3 |
| 8 | 56 | 3 | `uint64[4]` | 8 | 256 | 40 | 5 |
| 9 | 55 | 3 | `uint64[8]` | 8 | 512 | 72 | 6 |
| 10 | 54 | 3 | `uint64[16]` | 7 | 1024 | 136 | 7 |

Reading the table:

- **W = 1…6 all fit in a 16-byte header.** W = 6 is the last width that does,
  with 2 bits to spare: 64 bitmap + 58 prefix + 4 length = 126 of 128 bits. W = 5
  keeps the bitmap small enough to share the second word with `prefix_length`
  with room left over (33 bits), which is what Velo first picked: 32-way
  fan-out (~13 levels for a 64-bit key) at the minimum 16-byte node. Velo's
  default is now W = 6 (64-way, ~11 levels), measured faster on reads and
  smaller per key in the same 16 bytes (README).
- **The in-tree node uses this packing at both widths**
  (`src/velo/lib/ptrie_node.inc`): the bitmap word, then the prefix and its
  length in one word, so a W = 6 node is 16 bytes; the README's W = 6
  measurements are of that layout. Its two spare W = 6 bits are taken: the
  top bit marks a deepest node's variant (a set's header-only node, a keyed
  node's bucket mask) or an internal node's one-word inline entries, and
  bit 62 marks a node holding INLINE entries (README, "Inline entries": a
  key alone in its subtree held in its parent, CHAMP-style). W = 5's
  prefix fills its word (59 + 4 + the variant bit), so its inline mark is
  bit 32 of the bitmap word, above the 32 branches.
- **No bit is left for a transient mark.** A multi-write commit updates the
  nodes it built itself in place (README, "Attempts"); it finds them through
  the attempt's fresh-address index, not a header bit, because any further
  W = 6 bit would sit inside the prefix field and cost every read a mask.
- **A bulk build stays behind the seam.** The bulk operations' merge walk and
  rebuild (README, "Bulk operations") make every node once, at its final
  size, through the seam's builders (`pt_node_create_n`, an internal node
  of any branches; `pt_leaf_create_plain`, a plain deepest node), so a layout
  change still edits `ptrie_node.inc` alone.
- **W ≥ 7 needs a multi-word bitmap** and the node balloons (24/40/72/136
  bytes), trading cache footprint for marginal depth reduction.
- **`max_level`** is the worst-case key depth = `ceil(64 / W)`; **`max_branches`**
  = `2^W` is the per-node fan-out.

Sample struct (W = 5, Velo's choice):

```c
typedef struct {
    uint64_t prefix : 59;
    unsigned prefix_length : 4;
    uint32_t bitmap;
} node_header_t;
```

## Historical benchmark baseline (cloudc prototype)

From `cloudc/TRIE_LOG.txt` — sequential vs random insert/find and GC-round
counts across W, in the prototype's units (relative, not Velo's). Two
implementation passes are recorded; the later "PC Mode 0/1" pass is shown.

| W | seq insert | rnd insert | seq find | rnd find | seq gc rounds | rnd gc rounds |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 18.640 | 36.072 | 10.805 | 20.848 | 8 | 12 |
| 2 | 13.558 | 26.909 | 4.414 | 16.428 | 5 | 7 |
| 3 | 15.311 | 26.233 | 3.851 | 14.511 | 6 | 8 |
| 4 | 13.688 | 27.170 | 3.038 | 11.581 | 8 | 12 |
| 5 | 13.188 | 28.722 | 2.462 | 11.518 | 14 | 21 |
| 6 | 13.652 | 31.448 | 2.154 | 10.286 | 20 | 29 |
| 7 | 16.890 | 42.162 | 2.279 | 9.751 | 30 | 54 |

Average children per node (occupancy climbs with W, but so does node size):

| W | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|
| avg.children | 1.50 | 1.62 | 1.69 | 1.73 | 1.75 | 1.85 | 1.88 |

What it shows: **find latency keeps falling as W grows** (shallower trees), but
**insert cost and GC-round count rise sharply past W = 5** — the random-insert
column worsens from W = 6 on, and GC rounds roughly double each step (more,
larger nodes to retire). W = 5 sits at the knee: near-best find, still-cheap
insert, modest GC pressure. Velo's own measurements (the README) differ: with
the 16-byte W = 6 header, W = 6 is faster on hits, misses and replace with
reclamation and uses less memory per key; only a pure insert burst with no
reclamation is slower, the prototype's insert finding.

## Lineage — the original HAMT seed

`cloudc/old_ctrie/ctrie.h` (2020) is the seed Velo's ptrie grew from: a 16-way
(4-bit-nibble) bitmap trie with popcount-indexed sparse child arrays, but keyed
on a **hash** of a generic key (with `hash`/`equal` callbacks) and **collision
buckets** (plus a `CTRIE_MULTIMAP` switch for multiple values per key).

Velo's ptrie went a different way: keyed *directly* on `uint64_t` — the key *is*
the path, no hashing, no buckets — with a separate `hashmap.c` for hashed keys.
The one idea here Velo doesn't have is a **persistent, lock-free-read hashmap**:
the ptrie's copy-on-write + QSBR treatment applied to *hashed* keys with
collision buckets (a Clojure-style `PersistentHashMap`). If a many-reader hash
map ever needs the lock-free-read story `hashmap.c` lacks, this HAMT-with-buckets
shape is the starting point. (The original code is buggy and incomplete — a
seed, not a reference implementation.)
