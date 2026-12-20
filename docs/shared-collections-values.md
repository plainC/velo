<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections: keys, values and the handle (§5-§6)

Part of the shared-collections design (gitea #68). Section numbers run
across the set: §1-§3 [surface](shared-collections-surface.md), §4
[transactions](shared-collections-transactions.md), §5-§6 [keys, values and
the handle](shared-collections-values.md), §7
[runtime](shared-collections-runtime.md), §8 [limbo
runaway](shared-collections-limbo.md); the Current state, the §9 slice plan
and the §10 decisions (DEC-68-*) are in the [core
doc](shared-collections-design.md).

## 5. What may be shared, and where it lives

### 5.1 Keys

The key rule is the existing set-element / dict-key rule
(`typecheck_types_proto.c`): int, str, bytes, bool, enum, char, or a struct
with both `__eq__` and `__hash__` (else the existing "add
@derive[eq, hash]" diagnostic). Float keys stay refused. One predicate, read
for `Dict` and `shared Dict` alike.

How a key reaches the 64-bit path:
- **path-held keys** (int, bool, enum, char): the key IS the path (an int's
  sign bit flipped, so path order is numeric order). A deepest node stores
  no key; a key alone in its subtree is inline in its parent, full key word.
- **hashed keys** (str, bytes, struct): the path is a 64-bit hash
  (`velo_lang_hash_bytes` for str/bytes; the user's `__hash__` widened by a
  fixed mixer for a struct, so a weak user hash such as a small int does
  not cluster a subtree). The leaf stores the key, and a collision BUCKET
  holds every key that shares a hash (the HAMT-with-buckets shape
  `node-layout.md` "Lineage" names). Equality runs the key's `__eq__`
  (struct) or the byte compare (str). A wider hash path (the issue's "hash
  longer than 64 bit keys") is DEC-68-14. A future option, not part of this
  plan: a 32-bit-key trie variant for hashed keys with a more compact layout
  (gitea #1018, a later study once the 64-bit version is done).

**As built (R1e-1, single ops).** `velo_ptrie_create_keyed(value_bytes, ops,
value_ops, ctx)` (`value_ops` since S2b) (user rulings 2026-11-07: option (a), and a context argument):
`velo_ptrie_key_ops_t` gives `hash` and `eq` over a 64-bit key word, plus an
optional `retain` / `release` pair for a key word that is a reference (S2's
str and struct keys); every op takes the trie's `ctx` first (a per-trie hash
seed is then possible). Every existing call takes the key word unchanged.
Inside the seam: a keyed trie's deepest node stores an entry per branch (key
word, then value word unless a set); a branch whose path two keys share
points at a BUCKET of their entries, marked by a bucket-mask word that leads
the entries only while the node has a bucket (the header's variant bit, read
with the trie's model: header-only in a plain set, mask-present in a keyed
trie; W=6's last spare bit went to inline entries, §7.2). A bucket left one key
folds back inline. A block's pointer carries a 2-bit size tag, so
`pt_block_destroy` stays the one release (QSBR included) without the model.
The descent finds a key in its bucket by `eq`, so §7.1's rule (absent
checked by key equality, not bucket identity) falls out of the one descent,
which R1e-2's attempt validation uses. Key references: `retain` before the
publish that stores a new key (dropped at once if the CAS loses; retaining
after the publish lets a remove on another thread drop the caller's
reference first), `release` retired into the writer's limbo after the
publish that removes it (in a pool record holding the release, `ctx` and the
key word, since a QSBR callback takes one pointer), and at destroy. Bytes:
no collision costs exactly one key word per key over a plain map (a keyed
set costs a plain map); `docs/ptrie/README.md` "Keyed tries" has the table.

**As built (R1e-2, attempts).** An attempt's read and write sets index key
words through the trie's model (hash and `eq`), one entry per key, so a
read or write through an equal word lands on the same entry. Validation
re-descends with the read's word and finds it in its bucket by `eq`: a
colliding insert of another key rebases, the same key's is a phantom
(`test_ptrie_attempt`, pinned against both). A commit retains the key words
its write set newly stores just before its CAS and gives them back when the
CAS loses (a rebase rebuilds and retains again); the key words it removes
are released after the publish, through release records reserved before
the CAS (any a failed commit reserved serve the next). Eight-writer
transfers, check-then-insert and refcounted removers on shared buckets are
`test_ptrie_multiwriter` rows.

**As built (S2a, str and bytes keys).** `velo_lang_shared_new(pool,
is_set, keys)` takes how keys are held (`velo_lang_shared_keys_t`, from the
key's static kind through `velo_lang_shared_keys_of`, one copy for both
backends): `WORD` keeps S1's plain trie, `STR` makes a keyed trie whose key
word is a `const velo_cgstr *`. That word is the two backends' own str slot
(the VM's operand stack already holds a string's embedded body, native's
`velo_cgstr *`), so neither backend converts a key. The trie STORES a pointer
to a copy it owns, never the caller's string: one malloc'd block holding
the `velo_cgstr`, a reference count and the bytes, apart from every task's
memory (§5.4). The key ops' `retain` / `release` are that count. A store
mints the copy with one reference, inserts it (the trie retains it only if
the key was new; of two equal keys it keeps the first) and drops its own;
every other operation passes the caller's word as a QUERY, never stored. A
removed key's release runs after a grace period (R1e), so a reader comparing
against it concurrently reads live bytes (`test_lang_shared_coll`'s
str-key race, an ASan pin with teeth on both the count and the grace). The
hash is the language's (`velo_lang_hash_bytes`, what `hash(s)` returns),
xor'd with a per-collection SEED and run through the int mixer
(`velo_lang_hash_i64`), so which keys share a path prefix is unpredictable
without the seed. Keys
whose FNV-1a hashes are fully equal still collide whatever the seed, so a
crafted set of them builds one long bucket: the open hash-flooding residue
(seeding the byte walk itself is the fix if it matters). The
seed is the trie's `ctx` itself, a number cast to a pointer, so a deferred
release has no context that could be freed before it runs. Seeds come from
one OS draw per process (`velo_os_random_u64`) through a per-collection
counter and the mixer. Cost: every store of a str key mallocs and frees its
copy even when the key is present (an existing key keeps its first copy;
checking presence first would race a remove). An attempt hashes a key once
per operation (S3d, #1050): its read and write records and its index slots
keep the key's path, which the index, the descent and the commit's
re-descent all use. A keyed inline entry pushed down by a write is still
re-hashed (user ruling): that key is the trie's, not the attempt's.

### 5.2 Values

v1 values: int, float, bool, enum, char, str, bytes. S6 adds structs whose
members are themselves shareable values, memcpyable layouts first. Refused:
Chan, Socket, File, futures, function values (each carries an owner a
shared collection cannot have), containers as values (DEC-68-8: every read
would copy the whole list), and shared handles nested inside a value.

**As built (S2b, str and bytes values).** `velo_lang_shared_new` takes how
values are held too (`velo_lang_shared_values_t`, `velo_lang_shared_values_of`):
a str or bytes value is the same refcounted copy as a str key (§5.1), and the
trie references it through value references
(the create calls' optional `velo_ptrie_value_ops_t`, user ruling
2026-11-07; `docs/ptrie/README.md` "Value references"),
which drop a replaced or removed value a grace period after the write. A
read answers the collection's copy, valid until the reader's next quiescent
state, and each backend copies it out before the push (§3.1): the VM's
SHARED_GET / SHARED_GET_OR into the run's string pool (`vm_shared_copy_out`,
read off the opcode's static value kind), native's `velo_cgshared_get` /
`_get_or` into the arena (`velo_cgstr_dup`, the value class emitted beside
the call). So a value read is a value: a replace, a `del` or a park after it
changes nothing it holds. A store copies the value (and a str key) and drops
its own reference after the insert. Augmented assignment stays numeric.

### 5.3 The handle crosses by SHARE

The crossing table (`velo/lang/crossing.h`) gets a row
`VELO_LANG_CROSS_ROW_SHARED_COLL`. v1 copies Chan's cells: SHARE on E1 (spawn
argument), E2 (sync-call-to-async argument) and E8 (`parallel for`) and at
DEEPCOPY (`.deepcopy()` of a struct holding a handle shares it, as it does a
Chan member: DEC-68-15); REFUSE on E3 (a receiver is always a struct) and on
E4-E7 (the results and a channel element), as Chan does (`crossing.c`). The
MEMBER cells copy Chan's too (`member_copied`: a nested handle shares on E1 and
DEEPCOPY and is refused on E5-E7, `conduit_refused`), so a struct holding a
handle behaves like one holding a Chan. Each SHARE cell takes a reference that
both backends lower (the VM's spawn envelope, native's argument region); a later
widening to a result or a channel element is one cell plus that lowering, with
`chan_elem_boundary_ok` widened alongside. `tc_cross_refuse_why` gains the
REFUSE cells' text. Spawn placement (`typecheck_place.c`,
`velo_lang_spawn_placement`) must treat a shared-collection parameter as
REMOTE-SAFE, as it treats a Chan parameter today (`place_type`'s Chan arm):
reads and commits work from any scheduler. Both of its type switches need an arm
for the new kind: `place_type`'s `default:` pins as ARG_UNKNOWN, and
`type_carries_handle`'s `default:` answers true, which would pin a
`Chan[shared Dict[..]]` or a struct sent over a Chan as ARG_CHAN_HANDLE. Without
that rule every user stays on one core, and the feature buys nothing over
`Dict`. `--why-pinned` names it if it ever pins.

### 5.4 Arenas, regions and the pool

- **The trie never points into a task's memory.** A value written into it
  is copied from wherever it lives (arena, per-argument region, borrow frame)
  into the trie POOL inside the write call, so a task's rewind or exit can
  never dangle a trie node.
- **A read lands in the reader's scope** (§3.1), so the existing
  scoped-pool and frame rules apply unchanged.
- **The handle** (as built, S1) is OWNED BY THE MINTING TASK'S CHANNEL POOL
  (`velo_chan_pool_hold`) and freed in `velo_chan_pool_free`, exactly as a
  `Chan` minted at the same point: not refcounted. The pool is already freed
  on every terminate path (the cancel set and the finalizer set reach it), so
  the handle needs no wiring of its own; a borrow frame (#967) keeps it alive
  as it keeps the pool, and a sync-called parking callee whose result may
  hold one mints into its CALLER's pool (DEC-68-30), so it may return it.
  Displaced nodes sit in limbo; the pool frees them at reclaim. THE CHECKER
  INHERITS Chan's escape rules (a handle crosses only to a task that joins
  before its minter's pool frees, never as a spawned task's result).
- **The @-config** ("allocate directly into the trie") saves one copy, only
  for a value large enough to matter (v1 copies a word or a string), so
  DEC-68-9 defers the spelling until S6's structs have a row.

## 6. The VM side: no boxing

The VM's uniform value has no tag (#72 S5). Lists, dicts, sets and struct
fields are 8-byte slots through one codec (`slot.h`). A str embeds
`velo_cgstr`, and a struct body is native's member layout (#560). The two
backends therefore already agree on the BYTES of every v1 value, and the
shared collection is ONE runtime library both call:

- `include/velo/lang/shared_coll.h` (new, runtime: `velo_lang_rt`, on
  `velo_lib`'s ptrie; it needs its `tools/check_spdx.areas` row). Its API
  takes slot WORDS plus a per-type ops record `{hash, eq, copy_in, copy_out,
  free, ctx}`, in the pattern of `velo_cgkeyed_ops` (`cgkeyed.h`, whose
  runtime codec it uses; it must not include the tool headers `slot.h` or
  `value.h`). Native emits the record as a `static const`. The VM builds it
  from the interned layout, with a `ctx` per calling scheduler (its sub-VM
  for a struct's dunders), so the VM's record is not static. A scalar key
  or value uses NULL ops (the word is the value). As built (S2a): the key
  class is an enum (`velo_lang_shared_keys_t`) fixed at
  `velo_lang_shared_new`, str keys one static ops table with the seed as
  ctx (§5.1); the per-type record above stays the open design for S2c's
  struct keys, whose dunders need a per-call context.
- The VM's opcodes are thin calls (`SHARED_GET` / `SHARED_SET` / ... in
  `include/velo/lang/vm_ops_containers.spec`). They read the static kind the
  checker recorded, never a value tag, and add nothing to the boxed surface (the
  `value_tag_reads` gate stays at its count).
- Native lowers the same operations to calls on the same functions. Parity
  cannot drift on the collection's semantics, because there is one copy of
  them. What parity still pins is the lowering: copy-out into the right
  scope, augmented assignment as one call, the block's abort and commit
  edges.
