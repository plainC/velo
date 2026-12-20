<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Key shapes for the trie epic: the benchmark

The data the trie epic (gitea #1182) asked for before it is designed
(#1464): five ways of holding str-keyed and int-keyed data, compared on
realistic key sets for exact, ordered, prefix and range access and for
memory. Harness: `bench/bench_ptrie_shapes.c` (runner, key sets, the ptrie
shape) and `bench/bench_ptrie_shapes_proto.c` (the four prototypes). Every
answer is checked against a sorted oracle; ctest `bench_ptrie_shapes_runs`
and `bench_ptrie_shapes_teeth` gate its exit status, never a timing.

## What is measured

| Shape | What it is |
|---|---|
| `ptrie-hashed` (P) | Today's keyed ptrie on the shared Dict path: a str hashed onto the 64-bit path with a seed. Ordered queries are a full walk, a filter and a sort, the only way today's API can answer them. |
| `ptrie-plain` (P) | The u64 key set's ptrie: the key IS the path, so a walk comes in key order. |
| `radix` (R) | An UNHASHED byte-wise path-compressed trie (the #1099 shape), a bench-local prototype: one node per branching byte, sorted child-byte lists up to 48 children, then a direct 256 array, the compressed edge bytes inline. |
| `sorted-array` (S) | Binary search over a (key word, value) array. |
| `btree` (B) | A B+-tree of fanout 32 with chained leaves. Chosen over a skiplist: sequential leaf scans, no per-level pointer chase, about 25 B/key; a skiplist's one advantage, a lock-free concurrent variant, does not apply to single-threaded prototypes. |
| `hash+sort` (H) | Open addressing (linear probing, load at most 2/3, hash stored) plus a sorted index of slot numbers (4 B/key), built by the first ordered query and dropped by any write. |

The workloads:
- **insert**, in random order and in key order. The sorted array's random-order insert is O(n²) and runs only up to 20 000 keys.
- **find**: a hit, looked up through a separate copy of the key so every shape compares bytes, and a miss, drawn from the same distribution.
- **iterate**: the full ordered iteration.
- **prefix**: a query that counts and iterates the keys with a given prefix:
  - words: the first 3 letters
  - URLs: `scheme://host/`
  - symbols: the first module and its dot
  - IPv4: `a.b.c.`
- **range**: a query over [lo, hi) of 100 keys from an absent lower bound.
- **bytes/key**: the structure's own requested bytes, with the key text excluded. The `B+text` column adds the str that a key word points at. The radix stores its key bytes itself, so it has no text to add.

Query rows report ns per query. ptrie-hashed runs at most 300 ms of each query kind, and at least 3 queries.

Key sets are generated with seed 0x1464 and use no network and no files.
Present and missing keys come from one draw of 2n distinct keys. The figures in this table are at n = 1e6.

| Key set | Shape of the keys | Average length | Average shared prefix with the previous key |
|---|---|---|---|
| words | English-like: 1-4 syllables, 30% with a suffix | 11.1 | 6.0 |
| urls | `scheme://sub.host.tld/` plus 1-4 path segments, sometimes `?id=`; Zipf-skewed hosts | 53.9 | 29.2 |
| symbols | `pkg.mod.Name_like_this` / `CamelCase` / `snake_case`; skewed modules | 41.6 | 22.0 |
| ipv4 | dotted quads clustered in /16 nets | 13.2 | 10.6 |
| u64 | uniform 64-bit integers, in unsigned order | 8 | 0 |

**Fairness.**
- The prototypes are single-threaded plain C.
- The ptrie pays its publish, QSBR retire and a reclaim pass every 256 writes, as `bench_ptrie`'s "with GC" row does. Its `insert_many` (one commit) is the build without a per-key publish.
- Every shape is called through one function-pointer table, so each pays the same call cost.
- Iterating a pointer shape does not touch the key text. The radix rebuilds every key from its path. That is the honest cost of "the key is the path", and it is part of the radix's iteration figure.

## The boxes

| Box | CPU / OS | Compiler | Run | Load |
|---|---|---|---|---|
| **elite** (reference) | i5-7300U, Linux, AC, EPP performance | gcc, Release | pinned to CPU 1, after an idle wait | 0.18 at start, 0.86 at end |
| mac | Mac mini, arm64, 12 cores, macOS | Apple clang, Release | unpinned, no QoS wrapper | 1.99 at start, 1.45 at end (macOS's own daemons; nothing heavy ran) |
| thinkwin | x64, Windows | MSVC VS 2026, Release (vcpkg build dir) | `start /affinity 4` (CPU 2) | not recorded (no wmic); no lane running |
| super | 32 threads, Linux | gcc, Release | caged, pinned to CPU 2 | 3.30 at start, 1.91 at end: **provisional** |

All four boxes ran 19b84490c (super ran the same code as bb55e0366), and every run exited 0.

Each box's numbers are read against that box only. Absolute speed is never compared across boxes.

## Reference numbers (elite, n = 1e6)

Times are in ns per key (insert, iterate), ns per lookup (find), or µs per query (prefix, range).

| urls | H | P | R | S | B |
|---|---|---|---|---|---|
| insert random | **252** | 935 | 638 | (capped) | 1016 |
| insert sorted | 263 | 937 | 281 | **64** | 234 |
| find hit | **247** | 406 | 693 | 1068 | 1063 |
| find miss | **240** | 293 | 619 | 1072 | 1070 |
| iterate | 7.9 | 617 | 107 | **1.3** | 4.5 |
| prefix (µs) | 115 | 58 926 | 245 | **61** | 66 |
| range (µs) | 6.2 | 66 408 | 12.6 | **3.6** | 3.9 |
| bytes/key | 54.3 | 21.4 | 67.3 | **16.8** | 25.4 |
| bytes/key + text | 109.2 | 76.3 | **67.3** | 71.7 | 80.4 |

| words | H | P | R | S | B |
|---|---|---|---|---|---|
| find hit / miss | **196 / 190** | 275 / 230 | 572 / 516 | 940 / 955 | 949 / 971 |
| iterate | 7.9 | 569 | 93 | **1.3** | 4.5 |
| prefix / range (µs) | 133 / 5.6 | 53 037 / 66 629 | 297 / 11.2 | **70 / 3.3** | 77 / 3.5 |
| bytes/key + text | 66.5 | 33.5 | 47.7 | **28.9** | 37.6 |

| u64 | H | P (plain) | R | S | B |
|---|---|---|---|---|---|
| insert random | **65** | 654 | 178 | (capped) | 271 |
| find hit / miss | **55 / 66** | 170 / 130 | 183 / 106 | 298 / 285 | 346 / 338 |
| iterate | 7.9 | 21 | 100 | **1.3** | 4.5 |
| range (µs) | 2.3 | 9 826 | 10.0 | **0.6** | 1.0 |
| bytes/key | 54.3 | 21.4 | 39.0 | **16.8** | 25.4 |

Bulk builds on elite, in ns per key:

| | urls | u64 |
|---|---|---|
| ptrie `insert_many` (one commit) | 669 (935 per-key) | 239 |
| sorted array (sort) | 597 | 195 |
| hash+sort index build | 669 | 235 |

ipv4 sits between words and urls. The harness prints every key set and size (see Reproducing).

## Rankings across the boxes

The winner of each workload agrees across Linux/gcc (elite, super), macOS/clang/arm64 and Windows/MSVC in **33 of 34** cells at 1e5 (exact ties at the timer floor counted as agreement) and **27 of 34** at 1e6. Every disagreement except the Mac's u64 misses is within 1.15x on the box that disagrees.

The winner and its margin over the runner-up, by box, at 1e6:

| Workload | Winner (every box) | elite | mac | thinkwin | super |
|---|---|---|---|---|---|
| insert random | H, then R | 2.5-3.5x | 1.9-3.4x | 2.3-3.5x | 1.9-3.1x |
| insert sorted | S | 2.9-5.2x | 2.9-6.0x | 2.2-6.1x | 3.2-4.9x |
| find hit | H, then P | 1.4-1.7x (u64 3.1x) | 1.2-1.3x (u64 1.8x) | 1.2-1.6x (u64 2.6x) | 1.2-1.5x (u64 2.3x) |
| iterate | S, then B | 3.5x | 1.2-1.4x | 3.8-4.1x | 1.6-1.7x |
| prefix (words, urls, symbols) | S, then B | 1.07-1.09x | 1.13-1.41x | 1.11-1.21x | 1.15-1.23x |
| range | S, then B | 1.06-1.61x | 1.08-1.24x | 1.02-1.44x | 1.08-1.41x |

Where the winner differs:
- **find miss at 1e6, str keys.** On the four str key sets elite, thinkwin and super put H ahead of P by 1.04-1.27x; the Mac puts P ahead of H by 1.09-1.14x. Misses are where the hashed ptrie is closest to a hash table.
- **find miss at 1e6, u64.** Here the ranking splits:
  - the Mac puts the plain ptrie ahead of H by 1.53x;
  - elite has H ahead, by 1.60x over the runner-up R;
  - thinkwin has H ahead of P by 1.46x;
  - super has R first by 1.01x over P, with H third.
- **ipv4 prefix at 1e6** (a /24, about 5 keys a query). R wins on elite, mac and thinkwin by 1.4-2.3x; super has S ahead of R by 1.06x. This is a small-result prefix query, where one trie descent beats a binary search over pointer keys.
- **Mac ipv4 range** goes to B by 1.01x, and **thinkwin urls range at 1e5** goes to R by 1.01x: both ties.
- **The full orders** (all five places) agree in 13 of 34 cells at 1e6. The middle places differ, sometimes by large margins:
  - On sorted insert the Mac and thinkwin put H and R ahead of B (the Mac's urls H over B by 2.1x); elite and super have B ahead.
  - On str prefix and range, thinkwin puts R ahead of H (urls prefix by 1.7x), where elite and super have H ahead by 2-3x. On MSVC the radix's ordered queries come closer to the arrays than on gcc, which bears on #1099.

The margins differ by box, but their direction does not. Take the hashed ptrie's hit cost over hash+sort on urls: elite 1.65x, mac 1.20x, thinkwin 1.19x, super 1.23x.

The Mac's iteration margins are small (S 1.2-1.4x over B, against 3.5x on elite).

The radix's prefix and range cost relative to the sorted array is 1.3-5.1x. It is smallest on thinkwin and the Mac.

**Bytes/key is identical on every box by construction.** It counts requested bytes, not RSS. One exception: on the Mac's run the ipv4 key set differed (bytes, `prefix_keys` and `range_keys` within 2% at 1e3/1e5). The harness drew two octets inside one `snprintf` call, and C leaves argument order unspecified. Apple clang drew them in the other order from gcc and MSVC, which produced a statistically equal but different key set. The draws are now sequenced, so every compiler draws the gcc/MSVC key set. Read the Mac's ipv4 rows as the same distribution, not the same keys.

## Verdicts for the 0.1.6 issues

**#1099, unhashed variable-length str keys and prefix queries.**
- **What unhashing buys.** It turns today's 16-154 ms-per-query ordered access at 1e6 (a full walk and sort per prefix or range query, every box, every str key set) into 0.4-300 µs: 160x faster at the least, over 60 000x at the most (super's ipv4 prefix). That is the reason to do it.
- **What a byte-wise trie costs on exact lookup.** 1.3-2.5x the hashed ptrie's hit cost, on every box. One node per branching byte makes the descent deeper than the hashed 64-bit path.
- **Against a sorted array or B+-tree** (S and B are each other's runner-up), the radix loses:
  - prefix and range queries by 1.3-5.1x;
  - iteration by 30-100x per key against the sorted array (17-60x against the B+-tree). Rebuilding each key and chasing one node per byte costs that; a pointer shape never touches the key text.
- **Where it wins:**
  - memory once the key text is counted: on URLs it is the smallest shape (67 against 72-109 B/key), because the shared prefixes are stored once;
  - small-result prefix queries (ipv4 /24).
- **For the epic:**
  - Hashed stays the default for str keys.
  - Unhashed is an opt-in per declaration, not a mixed mode.
  - The node must branch on more than one byte per level: an 8-byte key chunk per level, as the KS spike's suffix-in-leaf did, or W6's 6-bit chunks with a terminator. A leaf holds the key's tail, so the depth follows the keys' distinguishing prefix, not their length.
  - Iteration should yield the stored key, not rebuild it.

**#1097, order-preserving scalar keys.**
- The plain ptrie already walks u64 keys in order: iteration costs 21 ns/key on elite, and a hit costs about what the radix's does (170 against 183 ns on elite).
- What it lacks is a seek. A 100-key range costs a walk from the start: 9.8 ms at 1e6 on elite, against 0.6 µs for the sorted array.
- Ordering is free; **a lower-bound descent (O(depth)) for range reads is the missing piece**, and it should ship with the sign-bit flip. The bench uses unsigned keys because signed int64 would iterate negative keys last without the flip.

**#1176, min_key / max_key.**
- **Ordered keys:** a leftmost or rightmost descent costs about one lookup (26-170 ns for a u64 hit, by box), so no stored state is needed.
- **Hashed keys:** today the only answer is a full walk, at 16-154 ms per query at 1e6. That justifies the root record.
- The lazy rescan after removing the min or max is one walk with no sort. Its upper bound is the hashed ptrie's iterate column, which includes a sort: 190-920 ns/key by box, so a rescan is rare but not cheap at 1e6.

**#1113, offset links for write-heavy tries.**
- The data speaks only to where the ptrie's cost lies. On every box and str key set its random insert is 2.3-5.5x hash+sort and 1.05-1.7x the radix.
- `insert_many` saves 8-41% of the per-key insert on str keys (elite urls: 935 down to 669 ns/key). That is the per-key publish and reclaim share.
- The write path is the ptrie's weak side, which supports a write-heavy family. Offsets themselves were not measured.

**#1098, Morton keys.** No multi-dimensional keys were measured. The data does not speak to it beyond #1097's seek, which a Z-order box query needs too.

## Caveats

- **The radix is a first prototype.** An ART-style node set (4/16/48/256 children) with leaf-held suffixes would narrow its lookup gap; it would not close the iteration gap against arrays.
- **ptrie-hashed's prefix and range rows** average only the queries that fit in its 300 ms budget, so its `keys/q` column differs by box.
- **The sorted array's random-order insert** is reported only up to 20 000 keys. Its O(n²) cost is the point.
- **hash+sort's bytes include its 4 B/key index**, and its ordered rows assume a warm index. A write drops the index, and the next ordered query pays the build: 93-1200 ns/key at 1e6, by box and key set.

## Reproducing

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel --target bench_ptrie_shapes
build-rel/bench/bench_ptrie_shapes --box <name> --tsv shapes-<name>.tsv
```

Each TSV row is box, shape, keyset, size, op, value and unit. `--gate` is the ctest size, and `--teeth` plants a wrong value that every shape must catch. `-n`, `-k` and `-s` pick sizes, key sets and shapes.
