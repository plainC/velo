<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Hash flooding: how dicts and sets resist chosen keys

A `Dict` or `Set` finds a key through its hash. Suppose an attacker chooses
the keys a program stores: the fields of a JSON object, a query string, form
names, ids in a request. If they can predict the hash, they can pick many keys
that land on one slot. Then every insert walks past all the earlier ones, and
one request costs O(n^2) CPU on one scheduler thread. Velo's dicts and sets
defend against this in two ways, on both backends (the VM and the emitted C
share the one implementation):

- **A secret key.** str and bytes keys are hashed by SipHash-1-3, and int-like
  keys (int, bool, enum, char) by a keyed mix. The key is drawn at random from
  the operating system when the process starts, so the attacker cannot compute
  which keys collide. A struct key's hand-written `__hash__` (even
  `return self.id`) is mixed through the keyed int hash before it picks a
  slot (at `process` and `container`; at `fast` it is used as written). A derived `__hash__` and a tuple key hash their fields with the keyed
  hashes.
- **A probe-length guard.** When an insert steps over far more occupied slots
  than random keys ever produce (64 plus 16 per bit of the table's size),
  the container gives itself a private placement key and re-places its
  elements. This takes no callback and never faults. It works at every
  level, so a weakness in the hash or a program's constant `__hash__` costs
  O(n) extra work at most, never O(n^2).

Iteration is always insertion order, so no hash ever reaches a program's
output. The one exception is `hash(x)` itself, which prints a different
number in every run unless the key is fixed (below).

## Levels

| level | str / bytes | int-like | key |
|---|---|---|---|
| `fast` | FNV-1a | splitmix64 | none: the same hashes in every run |
| `process` (default) | SipHash-1-3 | keyed add-multiply, then splitmix64 | one random key per process |
| `container` | SipHash-1-3 | SipHash-1-3 | the process key, plus a placement key for every dict and set |

- **`fast`** is for benchmarks, embedded builds and runs that must hash the
  same way every time. It is **not protected**: anyone who knows the
  (public) hash functions can choose colliding keys. The probe guard still
  keeps inserts near O(n), but lookups of chosen keys in a table built from
  ordinary keys are not covered. A struct key's hand-written `__hash__` is
  used as written here, so even ordinary keys can be walked: contiguous ids
  (`return self.id` over 0, 1, 2, ...) each take their own slot, forming one
  run that no insert has to probe, and a lookup of a missing id whose slot is
  the start of that run walks all of it, O(n) per lookup. Lookup keys are
  input too: never use `fast` where they, or the keys stored, come from
  input you do not control.
- **`process`** is the default and the right choice for a server. Its int
  hash is a fast keyed mix rather than a full pseudo-random function. That
  is enough while the key stays secret, and the guard backstops it.
- **`container`** hashes ints by SipHash too, and every dict and set places
  its elements under its own key. A copy, a merge or a value crossing between
  tasks re-places its elements under the copy's key. Even a program that
  leaks the layout of one container gives nothing away about another. It
  costs about 2x on int-keyed native code (docs/hash-flooding-design.md,
  DEC-HASH-6).

## Choosing the level

| where | how |
|---|---|
| a `velo` run | `velo --hash=fast\|process\|container prog.velo`, or `VELO_HASH=...` in the environment (the option wins) |
| an emitted program | `velo --emit-exe --hash=container prog.velo` sets the program's default; `VELO_HASH` overrides it when the program runs |
| a library embedded with `--emit-lib` | the host process's `VELO_HASH`, read when the library loads |
| a CMake app (`velo_add_executable`, cmake/VeloEmitExe.cmake) | `VELO_HASH` when it runs; the helper bakes no level |
| `velo --attach` | the client's `--hash`, `--hash-seed`, `VELO_HASH` and `VELO_HASH_SEED`, read in the daemon's child, which draws its own key (the runs one cached program process serves share it; see Limits) |

A malformed `VELO_HASH` is reported on standard error and ignored. A
malformed `--hash` stops `velo` before the run. `--hash-seed` is never
baked into a built program (a program's seed is its own `VELO_HASH_SEED`),
and `--emit-c` output takes no level: its host's `main` decides.

## Fixing the key

`--hash-seed=<n>` (or `VELO_HASH_SEED=<n>`), with `<n>` a decimal integer in
[0, 2^64), derives the key from the seed instead of the OS, as Python's
`PYTHONHASHSEED` does. `hash(x)` then prints the same value in every run, and
a test can compare it. A fixed seed removes the protection against an
attacker who knows the seed: use it for tests, never for a server. The test
harnesses in this repository set `VELO_HASH_SEED=0`.

## Limits

- The key is drawn once at startup and never changes. Every container caches
  its elements' hashes, so changing the key afterwards would lose them.
  `--hash` and `--hash-seed` are applied before anything hashes.
- Early in boot, before the kernel's random pool is seeded, the key read
  from `/dev/urandom` may be weak (CPython makes the same trade).
- Runs a daemon serves from one cached program process (`velo --attach`
  of a plain program, docs/daemon-design.md) share that process's key, so
  they are one process to this defence. The cache matches a run's options
  and `VELO_` variables exactly, so those runs share their level and seed
  as well.
- Pointer-keyed maps inside the runtime (identity maps, the copy helpers)
  hash addresses, not input, and are out of scope.
- The proof has two parts. The `system_hash_flood` case
  (tests/system/systest/hash_flood.py, nightly) inserts and looks up 200k
  ints chosen to share one home slot under `fast`, as int keys and as
  `return self.id` struct keys, on the VM and natively, at all three levels,
  each run within a CPU budget. With the guard removed, the `fast` runs take
  42-82 s against budgets of 30 s (VM) and 10 s (native). The keyed runs take
  about 2 s whether or not the guard is there. The unit case
  `test_chosen_keys_need_the_guard_only_at_fast`
  (tests/unit/test_lang_keyed_counts_native.c) pins each defence alone: the
  guard re-keys such a set at `fast` and never fires at `process` or
  `container`. Bench rows 39-41 (bench/bench_lang_eval.c) give the cost of
  each level.

Design and history: [hash-flooding-design.md](hash-flooding-design.md).
