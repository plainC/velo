<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Hash flooding: keyed hashing with levels and a probe-length guard (gitea #1942)

## Current state (2026-12-04)

H1 to H5 built (the epic is complete; the user's page is
[security-hashing.md](security-hashing.md)). One keyed-hash seam, `velo/hashkey.h` (velo_lib, runtime),
which every str / bytes and int-like hash goes through: the VM's dicts and
sets (dict.c's scalar and composite rules), the emitted C's keyed helpers
(cgkeyed.h `velo_cgkeyed_int_hash`, cgobj.h's str-key rules), `hash()` and a
derived `__hash__` (int_ops.h `velo_lang_hash_bytes` / `_i64`), the shared
and served collections. A hand-written `__hash__` is post-mixed into the
table hash on both backends at the keyed levels (`velo_cgkeyed_struct_hash`;
at FAST, which has no key to hide it under, it is the dunder's own value;
`x.__hash__()` stays its own value). The default level is PROCESS: SipHash-1-3 over str / bytes
(out of line, hashkey.c), a keyed add-then-multiply step and the splitmix64
finaliser over an int (inline); CONTAINER hashes ints by SipHash-1-3 too
and gives every keyed index its own PLACEMENT KEY (section 5): an element
caches its process-keyed hash, and its home slot is SipHash-1-3 of that
hash under the index's key, so a copy, a merge or a crossing (each builds
its own index) re-places under its own key from the cached hashes, running
no dunder and unable to fault. `VELO_HASH=fast|process|container` picks the
level at startup, `velo --hash=` over it, and `velo --emit-exe --hash=`
bakes an emitted program's default, which `VELO_HASH` overrides (H5). The
key is drawn once from the OS without blocking (getrandom `GRND_NONBLOCK`,
then `/dev/urandom`, possibly weak before the kernel pool is first seeded,
as CPython's; then velo_os_random_u64: arc4random / rand_s)
by `velo_hash_init`, which a load-time constructor runs in every process
linking the seam (an `--emit-lib` embedding too); the `velo` binary's and an
emitted program's main call it again, a no-op. On a compiler with no
load-time constructor (none of today's targets), an embedding that never
calls `velo_hash_init` hashes at FAST (main's ruling 2026-12-04).
`VELO_HASH_SEED=<n>` fixes the key; ctest, run_tests.py, the codegen
harness and the parity scripts set it to 0, so a golden printing `hash()` is
stable. Program output does not depend on the key (insertion order): the
codegen parity corpus and the system suite gave identical output under seeds
1 and 2, and the codegen and system suites pass at PROCESS and CONTAINER.
THE PROBE GUARD (H3, DEC-HASH-7 (a), section 6): an insert that steps over
more occupied slots than ordinary keys ever do (64 + 16 per bit of the
index capacity) re-keys its body's placement. H5 (section 4): the
options, the page, the flood proof (`system_hash_flood`, nightly) and bench
rows 39-41.

User rulings 2026-12-04, DEC-HASH-1..5 all (a): the default level is
PROCESS; SipHash-1-3 for str / bytes; `velo --hash=` / `--hash-seed=` and an
emitted app's build-time default overridable by the environment; the
probe-length guard takes a collision-resistant path, never a fault;
`VELO_HASH_SEED` / `--hash-seed` fixes the key and the test harness sets it.

DEC-HASH-6 (user 2026-12-04, (c)): the int-like hash at PROCESS is the
keyed add-then-multiply step plus the splitmix64 finaliser,
`mix64((v + k0) * (k1 | 1))`; CONTAINER hashes an int by SipHash-1-3 over
its 8 bytes; str / bytes take SipHash-1-3 at both. Measured (Release
runtime, emitted C at -O2, 2M int inserts and 6M lookups, user time,
min / mean of 9 interleaved runs on a loaded box): SipHash for ints cost
1.9x native (0.28 / 0.32 s FAST vs 0.53 / 0.61 s) and 6% on the VM; the
add-multiply step costs nothing measurable. The weakness accepted: the step
is not a PRF. A difference between two keys reaches the finaliser as
`(v1 - v2) * (k1 | 1)` mod 2^64, so an additive structure in the input
survives the key, and a difference's trailing zero bits survive the
multiply. No practical flood is known against it while the key is secret,
and H3's probe-length guard backstops it at every level; a paranoid
program takes CONTAINER (Rust's default hashes ints by SipHash too, Python
not at all).

Names: R202 (docs/lang/naming-rulings-2.md): `--hash=fast|process|container`,
`--hash-seed=<n>`, `VELO_HASH_SEED`, `VELO_HASH`, the C API `velo_hash_*` /
`velo_hash_state`.

## 1. The threat

Keys hash with unkeyed functions (FNV-1a over bytes, the splitmix64
finaliser over an int) into open-addressing tables with linear probing
(cgkeyed.h, THE ONE PROBE). Anyone who chooses a request's keys (a JSON
object, a query string, a form) can pick keys whose hashes share a home
slot, so each insert walks every earlier one: O(n^2) on one scheduler
thread. Iteration is insertion order, so no hash order ever reaches
output: a key the attacker cannot learn is a key they cannot target.

## 2. The levels

| level | str / bytes | int-like, composite | key |
|---|---|---|---|
| FAST | FNV-1a (basis 1469598103934665603, as shipped) | splitmix64 | none (the same values in every run) |
| PROCESS (default) | SipHash-1-3 | keyed mixing | one per process, from the OS |
| CONTAINER | SipHash-1-3 | keyed mixing | one per container |

FAST is for embedded builds, benchmarks and reproducible runs and is
documented as unprotected. A fixed seed (`VELO_HASH_SEED=<n>`, like
PYTHONHASHSEED) gives a keyed level the same key in every run: tests and a
user who prints `hash(x)` get stable values.

## 3. The seam (H1)

`velo_hash_bytes(p, n)` and `velo_hash_i64(v)` are the hashes every str /
bytes and int-like key computes; both backends call them through the shared
helpers, so the two cannot drift. A composite key folds its positions' seam
hashes (`velo_cgkeyed_combine`). A struct key's hash is its `__hash__`: a
derived one calls the seam, but a hand-written one (`return self.id`) is
post-mixed through the int-like hash into the table hash on both backends
(`velo_cgkeyed_struct_hash`: codegen_struct_keyed.c, the VM's keyed ops), so
`return self.id` is keyed like any int (at the keyed levels; FAST uses the
`__hash__` result as it is). The int-like hash reads the state's (i0, i1) words
(identity at FAST, the key at PROCESS), so it does not branch on the level. The state is a plain global read without a lock:
written only before any scheduler thread starts, and the headers are
compiled into emitted C by the user's compiler, which rules out `_Atomic`
(velo/bitops.h's rule). A key must never change after the first hash (every
keyed body caches its elements' hashes and a copy carries them); nothing
enforces it: `--hash` is applied after `velo_hash_init`, which is
safe only because parsing the command line hashes nothing.

Out of scope: the copy helpers' pointer-identity maps (`velo_cgptrmap`,
`velo_cgseen_*`: the keys are addresses, not input), the string intern
seal (a debug-build integrity check, which calls `velo_hash_fnv1a`
directly), velo/collections/hashmap.h (an FNV-32 map with no user outside
its tests), world_fs.c's `row_hash` (a path table in velo_core, below the
seam) and the compiler's own FNV-32 tables (typecheck, loader, names: tool
code keyed by source text). The served and shared collections already fold
a per-container seed into the FNV hash; a full 64-bit FNV collision
survives that, so they rely on H2 keying the leaf hash itself, after which
their seeds are redundant with the process key.

## 4. Next slices

- H2: built (Current state; DEC-HASH-6 for the int mix).
- H3: built (section 6). The hand-written `__hash__` struct-key flood
  (`return self.id`) is pinned on both backends by H5's `system_hash_flood`.
- H4: built (section 5).
- H5: built. `--hash=` / `--hash-seed=` (cli_options.spec; their variables
  are read by velo_hash_init alone, not the CLI parser, so an inherited
  `VELO_HASH` never reaches an `--emit-exe` build unseen) are applied after
  the command line is parsed, before anything hashes
  (`velo_hash_set_level` keeps the key, or draws one when the state was FAST
  with no seed). `--emit-exe --hash=` writes `VELO_CG_MAIN_HASH_LEVEL` into
  the unit, and the driver calls `velo_hash_set_build_level`, which yields to
  a `VELO_HASH` that names a level. `velo --test` hands its level and seed
  to the native runner through VELO_HASH / VELO_HASH_SEED, and a daemon's
  child re-reads the request's variables and draws its own key (a cached
  program process still shares one key among its runs). The flood proof is
  `system_hash_flood`: 200k splitmix64 preimages sharing one FAST home slot,
  as int and `return self.id` struct keys, VM and native, at all three
  levels, each run's CPU under a budget. With the guard removed the FAST rows
  take 42-82 s and fail; the keyed rows pass either way. The unit case
  `test_chosen_keys_need_the_guard_only_at_fast` pins each defence alone.
  Bench rows 39-41 cover each level.

## 5. The placement key (H4)

An index is KEYED or not, a bit of its slack header word
(`VELO_CGKEYED_KEYED_BIT`, cgkeyed.h). An unkeyed index keeps the 3-word
header (version, slack, offset: an 8-slot index is 88 bytes) and places
cached hash `h` at `h & mask`, today's placement. Until the process holds
a keyed index the probe does not read that word at all: `velo_hash_keyed_seen`
(hashkey.h), set once by `velo_cgkeyed__index_alloc` when it makes the
first keyed index (at CONTAINER, or the guard's first re-key), is tested
first, so FAST and PROCESS pay one load of a hot global and no header read
until an attack fires the guard (user 2026-12-04, 2026-12-18). The flag only
goes from false to true, with relaxed atomics: it is set before the keyed
index is stored into its body, and a body reaches another thread only by a
synchronising handoff (a crossing copy re-places it under its own index in
any case). A Debug build and the codegen-parity flags define
`VELO_CGKEYED_CHECK`, under which `__home` asserts that no index is keyed
while the flag is clear. A keyed index carries three more words
before those (guard length, two key words: 112 bytes at 8 slots):
`velo_cgkeyed__index_alloc` makes one at CONTAINER, with a fresh key every
time (`velo_hash_container_key`: SipHash-1-3 under the process key of a
process-wide counter and the index's address, no OS call), or for the probe
guard; growth carries keyedness, key and guard length. `velo_cgkeyed__home`
(read by the probe, the placement, `__slot_of` and the backward-shift
remove) answers `h` unkeyed, else `velo_hash_siphash13_i64(key, h) & mask`. Iteration
reads the element arrays in insertion order and never the index, so no key
reaches program output (the two-seed corpus diff and both levels' suites
pin it).

Why a full 64-bit collision of the cached hash is not an attacker's tool,
the one thing a placement key cannot undo:

- An int-like key at PROCESS hashes by `mix64((v + k0) * (k1 | 1))`: the
  add, the multiply by an odd number and the splitmix64 finaliser are each
  a bijection of 2^64, so for a fixed key no two ints share a hash. At
  CONTAINER an int hashes by SipHash-1-3 over its 8 bytes, a keyed
  PRF: as for str below.
- A str / bytes key hashes by SipHash-1-3 under the secret process key:
  the attacker cannot evaluate it, so a collision with a chosen target
  costs about 2^64 queries of an oracle they do not have (and placement
  never exposes a hash).
- A composite key folds its positions' hashes by
  `(acc ^ h) * 0x100000001b3`, a bijection in `h` for a fixed `acc`: two
  tuples differing in one position never collide, and a collision across
  several positions needs the unknown position hashes.
- What does collide is the program's own: a hand-written `__hash__` that
  returns one value for many keys (post-mixing a constant gives a
  constant). That stays O(n) per insert and never faults (DEC-HASH-4 (a));
  it is the program's choice, not an input's.

## 6. The probe guard (H3)

User ruling DEC-HASH-7 (a), 2026-12-04: past a threshold an insert takes a
collision-resistant path, the placement key of section 5, never a fault.
`velo_cgkeyed__place` returns the occupied slots an insert stepped over;
past `velo_cgkeyed__guard_limit(cap)` (64 + 16 per bit of the capacity:
112 at 8 slots, 464 at 2^25) `velo_cgkeyed__guard` gives the body a
fresh KEYED index of the same capacity (`velo_hash_container_key`) and
re-places its elements from their cached hashes: no callback; an OOM leaves
the body unkeyed and the insert succeeded, so it never faults. The limit
grows with log n because random keys at 3/4 load build runs that do too
(measured: longest probe 53 at 3k elements, 94 at 98k, 169 at 786k), and a
re-keyed body pays a SipHash per probe start: ordinary keys practically
never fire it (well under 1 in 10^4 bodies, and then harmlessly; pinned: a
million random ints at PROCESS stay unkeyed). An attacker's
cluster still costs each insert at most the limit. At FAST the guard is
best effort, not a defence: the process key is zero, so the key it picks
(`velo_hash_container_key`) is predictable to anyone who can predict heap
addresses, and FNV-1a lets an input build EQUAL hashes, which no key
separates, or hashes that each take their own home slot yet form one long
run, which no insert's probe sees but a lookup of a missing key walks; FAST
stays documented as unprotected. Both backends run it (THE ONE
PROBE). A run of EQUAL cached hashes, which only a program's own constant
`__hash__` makes (section 5), survives every key: the guard then re-keys
again only once the body has doubled since its last re-key (header slot
-6 of the keyed header), so its work stays O(n) over the body's life, and each insert into
such a body stays O(n), the program's choice, documented, never a fault.
Lookups are not guarded: an index clusters only through inserts.
