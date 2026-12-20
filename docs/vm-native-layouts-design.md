<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The VM onto native value layouts — design round (gitea #412)

## Status review (2026-10-23, gitea #412): goals met; recommend CLOSE

Written against master `e0c32141` for the #709 lane. Read-only audit; the gitea
issue was not touched. #412's goal: "converge the VM onto native value layouts
so copy/equal/hash are ONE shared runtime library; start with sets/dicts of
structs." The Current state above stops at S3c-2 (2026-10-14); five things
landed since, so it is stale as a status line.

**Met, by commit**

| Goal | Met by |
|---|---|
| Sets/dicts of structs: one keyed library, O(1) both backends | S1 `67495d28` (`cgkeyed.h`, `velo_cgkeyed_ops`) |
| Scalar-keyed sets/dicts on the same probe; dict VALUES as 8-byte slots | S2a `59538f4e`, S2b `f07c37fc` |
| Lists/tuples store native's `velo_list_i64` body, one slot codec | S3a `b039ec4f`, S3b `cf1cefa9`, S3c-1 `4d48fbc9`, S3c-2 `dee59a51` |
| Strings: the VM string embeds native's `velo_cgstr` (family 3) | #533 S1-S4 (`2e55ff37`, `be1ed6cd`, `8a9061ac`); NOT done under #412 |
| Structs: the VM body is native's typed slots (family 4) | #560 S1-S6 (`e211746b` .. `62095f3b`); design `f1f6526f` |
| ONE derived `__eq__`/`__hash__`/`__str__` per struct for both backends | #560 S5 `d8e22e9f` (`cgstruct.h`; `vm_derived_eq`/`_hash` in `vm.c`) |
| The VM operand stack/locals/consts are 8-byte slots through `slot.h` | #72 S4d-S4f `4a44ff4a` (S4a-S4c `32235349`) |
| Crossing copies keep aliasing (VM cow_map == native seen-map) | #708 `f1eb01d5`, #728 `6468eacf`, #709 (tuples) |

So storage, key equality, hash and the keyed probe are shared for every
family the §6 order names (1-4). Family 5 was only ever "after 4".

**Remaining, honestly**

1. *Copy is still two implementations*, kept in agreement by tests, not
   shared code: the VM's `lang_value_deepcopy` + `cow_map_t` (`vm.c`) walks the
   static type; native emits per-type `velo_cguser_copy_<S>[__rec]`, container
   `__rec` workers, tuple `_copy[__rec]` and `velo_cgclosure_copy_<m>[__rec]`.
   Both use the same slot codec and the same aliasing rule (one copy per
   source pointer), and `27_crossing_alias.velo` + `11_function_values.velo`
   pin it on both backends in absolute rows. A single descriptor-driven copy
   is now FEASIBLE (#560's interned layout descriptors, #412 S3b's per-position
   kinds) but it is a refactor for its own sake: native's per-type emission
   is what makes crossings boxing-free and fast, and the VM walk is not on a
   hot path the way keyed probes were.
2. *Whole-value `==` on the VM* (`value_equal`, `vm.c`) is a static-kind walk;
   only the struct (derived dunder) and keyed (`cgkeyed.h`) cases route to the
   shared code. Scalar/list `==` is shared (`velo_lang_list_scalar_eq` ->
   `velo_cglist_slots_eq`); the residue is tuples and nested containers,
   which are semantically pinned by `test_lang_parity` / codegen parity.
3. Left-over notes from §16: tuples are still the list object (80 B for a
   pair); `@export` could hand a scalar body over by `memcpy`; the dict's
   value cells still mint fresh per store. These are footprint items, not
   convergence of copy/equal/hash.

None of these is a divergence bug (the divergences were fixed and pinned:
#708/#728/#709), and none blocks the north star, which #72 now owns (the VM
`.kind` removal).

**Recommendation: CLOSE #412.**

Closing text: "Converged. Every family in the design (sets/dicts of
structs S1, scalar-keyed S2a, dict values S2b, lists/tuples S3a-S3c, strings
via #533, structs via #560) now runs native's layout on the VM, and equality,
hashing and the keyed probe are ONE shared library (`cgkeyed.h`, `slot.h`,
`cgstruct.h`); the VM stack follows in #72 S4. Crossing copies are two
implementations pinned to the same aliasing behaviour (#708/#728/#709).
Remaining footprint ideas (tuple body, `@export` memcpy, dict value cells) and
an optional descriptor-driven shared deep copy are not tracked here; file them
individually if wanted."

Optional follow-up to FILE (low priority, not a blocker): "descriptor-driven
shared deep copy for crossings (VM `lang_value_deepcopy` and native `__rec`
helpers from one walk)", only if a third copy-parity defect appears.


## Current state (2026-10-14): S1 + S2a + S2b + S3a + S3b + S3c-1 + S3c-2 LANDED; family 2 DONE

**Every DEC-412-1..13 recommendation was accepted (2026-10-10, gitea #412).**
**S1 (§5)**: every VM set/dict and every native STRUCT-keyed one runs ONE
keyed library, `include/velo/lang/cgkeyed.h` (the index on `velo_list_i64`/
`velo_cgdict_ii`, DEC-412-12; the VM's open-addressing probe, DEC-412-3;
`__hash__`/`__eq__` through an explicit `velo_cgkeyed_ops` record over 8-byte
slots; each VM container grows in its own arena, DEC-412-4 (b); `IN` packs the
static kind, DEC-412-8). Native struct-keyed 100k probes 5.4/18.5/5.3 s -> <0.1 s.

**S2a**: native `Set`/`Dict` keyed by int/bool/enum/char ride the shared
probe with ONE int-key rule set (`velo_cgkeyed_int_hash`/`_ops`, DEC-412-S2-2);
emitted text changed only by two renames (DEC-412-S2-3); `FOR_VAL` checks a
packed static kind (DEC-412-S2-1). Corpus: VM byte-identical, 49 emit diffs.

**S2b (§11): dict VALUES are 8-byte slots on the VM** -- native's value
column (`int64_t *values`). `MAKE_DICT` packs count + key kind + VALUE kind
(`VELO_DICT_ARG`, 20/6/6 bits; a literal over 2^20-1 pairs is a VM compile
error, a rejection asymmetry); `dict->value_kind` rides deepcopy. A float is
its IEEE bits (`velo_cg_f64_to_slot`/`_slot_to_f64`, in `cgkeyed.h`: one copy
for both backends); a struct its pointer, 0 = None. **DEC-412-S2b-1 RULED
(a)**: a sum, protocol or error-union value (and ANY/VAR, incl. an `@extern`
handle) rides a `{tag, obj}` cell minted in the dict's own arena (the VM's
cell is a `velo_lang_value_t` copy, the same two words as `velo_cgproto`).

**Family 2 (lists, §12): DEC-412-S3-1..6 RULED as recommended
(2026-10-13).** Every `List`/tuple body becomes native's `velo_list_i64`
with object-stamped kinds and S2b's slot codec; growth stays per-backend
(VM `realloc`; AMENDS DEC-412-4); cut S3a / S3b / S3c (S3c split by the user
2026-10-14 into S3c-1, mechanical, and S3c-2, the flip).

**S3a (§13):** list elements reached only through `velo_lang_list_get`/
`_set`/`_append` (column `elems`, still 16-byte values); every list carries
`elem_kind`, stamped by every producer; a Debug-only check
(`velo_lang_slot_admits`) runs at every store. **S3b (§14):** a heterogeneous
tuple literal is `MAKE_TUPLE`, BORROWING an interned per-position kind
descriptor as `kinds`; `velo_lang_list_slot_kind` is THE reader.

**S3c-1 (§15), no layout change:** the value slot codec is shared
(`include/velo/lang/slot.h`, `velo_lang_slot_load` / `_store` / `_is_cell` /
`_admits`); the non-allocating list core (`velo_cglist_*`) is in `cgkeyed.h`.

**S3c-2 LANDED (§16): the flip.** `struct velo_lang_list` embeds native's
`velo_list_i64 body` (8-byte slots, 80 B object) plus a lazily made
`velo_arena_t *cells`; `velo_lang_list_get`/`_set`/`_append`/`_pop` go
through the codec by `velo_lang_list_slot_kind` (the RUNTIME stamp). A cell
slot owns ONE cell, minted at construction/append and overwritten in place
by every store (a store cannot fail); a slice/copy owns fresh cells. Growth
reallocs to `velo_cglist_next_cap`. **DEC-412-S3c-1 RULED (accepted):** an
unwritten scalar slot loads 0 / 0.0 / False (no producer exposes one).
`l8` 134 -> 72 MB, `ls8` 150 -> 80 MB; VM `in` over an int list is now
exact (it compared via double, a divergence). Corpus (5503) VM output and
`--emit-c` identical. **NEXT: family 3 (strings, §6 item 3; §16 "For
family 3").**

Still open from S1 (need gitea issues): a `__hash__` FAULTING inside a
struct-set literal reports the dunder's line natively and the literal's on
the VM (only `parity.sh`'s fault-line comparison diverges).

## The design round as written (2026-10-10)

Design round only at the time of writing. Every mechanism claim was read at master
`c39115a5` and every number MEASURED there (§3: 32-thread desktop, Debug,
`VELO_TENSOR_ACCEL=ON`, native compiled with `tools/codegen_parity.cflags`,
every run caged). Probes: `/var/tmp/velo-scratch/probe-412/` (not checked
in; the first slice turns them into `bench_*` rows, §5.5). One reviewer
pass found two Blockers (dict VALUES assumed to fit a native slot; an
arena-ownership story that could free live memory): DEC-412-11, DEC-412-4.

**The one-paragraph design.** A VM value family is CONVERGED when the VM's
heap object holds the native-layout body (the `cgobj.h` struct, verbatim)
behind the VM's own object header, and every operation on it — probe, add,
remove, copy, key equality — is ONE function in a shared header that both
the emitted C and `vm.c` call. The VM's `velo_lang_value_t` slot is
unchanged in this round: it still points at the VM object and still writes
its tag, but the tag is derived from the CONTAINER's static element kind at
the container↔stack boundary (the `array.h` "boundary box, once" pattern),
never from the stored element — so no boxing is added, and the later slot
shrink (`docs/vm-debox-design.md` S3+) deletes that boundary without
touching the shared library. `__hash__`/`__eq__` reach the shared code
through an EXPLICIT `{hash, eq, ctx}` argument on both backends, replacing
the VM's thread-local hook. The shared library allocates from a
`velo_arena_t`; on the VM that arena TRAVELS WITH THE OBJECT (DEC-412-4
(B)), so the object's owner owns its growth storage by construction.

**The first slice is sets and dicts KEYED by structs (§5), and it is
small-to-medium** — one slice, ~1.6–2.2k lines of diff including tests,
because both backends already store a struct element as a pointer in an
8-byte slot with a parallel cached-hash array (#391 made the KEY layouts
twins; only the CODE is still two copies). Dict VALUES stay 16-byte VM
values in S1 (DEC-412-11). It deletes `set.c`/`dict.c`'s probe, the
thread-local ops hook and its twelve install/restore spans in `vm.c`, and
the emitted per-struct probe text in `codegen_struct.c`. It proves:
byte-identical VM output over the corpus, #391's 17 parity cases + 16 trace
pins green, `test_lang_keyed_counts` re-pointed plus a NATIVE twin (the
native teeth, §5.4), and `--emit-c` byte-identical outside struct-keyed
programs.

**The measurement that reshapes the issue (§3).** For keyed containers the
native layout is a LINEAR SCAN (`velo_cgset_contains`, `cgobj.h:391`;
`velo_cgdict_ii_find`, `:1843`; the emitted hashed helpers,
`codegen_stmt.c:7582`): at 100k elements native takes 5.3 s where the VM's
open-addressing index (`set.c:122-147`) takes ~0.16 s, and native's
"@derive'd fast path" takes 18.5 s. Converging the VM onto that layout as
it stands would make it ~33x slower, so the shared library takes the VM's
index into the native body and BOTH backends get O(1) keyed containers
(DEC-412-3; where the index fields live is DEC-412-12).

**The size verdict.** The first slice is small-to-medium. The PROGRAM the
issue names ("later more": dict values, lists of scalars, strings, structs)
is NOT small — every family after struct KEYS changes what a VM SLOT holds
(an `int64_t` in a `velo_list_i64` vs a 16-byte tagged value), which is
`vm-debox-design.md`'s S3–S9 ladder (live since the 2026-09-11 pivot) under
a new name. §6 orders them; none is implied by ruling S1.

---

## 1. Problem

The VM and the C backend implement the same value semantics twice. Copy,
equality and hashing live in `vm.c`/`set.c`/`dict.c` for the VM and in
`cgobj.h` plus emitted per-struct helpers for native. What is shared today
is RULES — #391's count rule is stated in `set.h:65`, `dict.h:121`,
`cgobj.h:186`, `codegen_stmt.c:7538` and `lang/ref-10-what-may-cross-the-boundary.md:125`, five places —
never code. Three recent divergences were each two copies disagreeing:

- #391: a user `__hash__` with a `print` ran on the VM but not natively, and
  the fix had to be written twice (`set.c`/`dict.c` 393 lines changed;
  `codegen_stmt.c` +391) with a pin per backend.
- #393: a double-await of a by-ref future returned the same value on the VM
  and aborted natively.
- #398: `set()` with an annotated `Set[K]` built a set with no element-type
  information on the VM only.

gitea #412 (2026-10-10) chose option 3 of the three considered: converge the
VM's representation onto native's so the shared code is LITERALLY the same
functions. This document answers the six design questions the issue asks,
with the first slice scoped and the later families ordered.

---

## 2. Current mechanics (file:line at `c39115a5`)

### 2.1 The VM side

- The value slot: `velo_lang_value_t { kind; union as }` 16 bytes
  (`value.h:121-146`, pinned by the static assert at `:156`). Sets and dicts
  are pool-owned heap objects borrowed by pointer (`:131-132`).
- `struct velo_lang_set` (`set.h:28-50`): `owner` first (the shared
  `velo_lang_obj_header` prefix, `object.h:27-29`), `velo_lang_value_t
  *elems` (16 B each), `size_t *hashes` (parallel, #391), `ptrdiff_t *index`
  + `index_cap` (open addressing, linear probing, no tombstones, built
  lazily, rebuilt by a remove), `elem_kind` (the static element type,
  stamped by `VELO_CONTAINER_KIND(in->arg)` at `vm.c:3910`). `struct
  velo_lang_dict` (`dict.h:66-90`) is the twin with entries `{key, value,
  hash}` (`:32-38`) and a `key_kind` only — there is NO stored value kind.
- The struct probe: `set_find` (`set.c:122-147`) compares the CACHED hash
  first and runs `__eq__` only on an equal one, in insertion order;
  `dict_find_h` (`dict.c:170-195`) is its twin. Growth and a remove's
  rebuild read the cache (`set.c:87-112`, `:282-291`).
- How a user dunder is reached from the lib layer: a THREAD-LOCAL hook
  `tl_key_ops` (`dict.c:25`) of `velo_lang_set_ops_t {hash, eq, ctx}`
  (`dict.h:50-55`), installed by `vm_set_ops_install` (`vm.c:510-518`) around
  every span that may hash a struct — TWELVE spans: `chan_byref_copy`
  `vm.c:2020`, `lang_cow_value` `:2151`, `MAKE_DICT` `:3875`, `MAKE_SET`
  `:3915`, `SET_FROM_LIST` `:3954`, `DICT_GET` `:4710`, `INDEX` `:5459`,
  `SET_INDEX` `:5667`, `CALL_NATIVE` (add/remove/contains) `:5746`,
  `MATCH_HASKEY` `:6117`, `IN` `:6164` and `:6178`. The callbacks
  `vm_set_hash`/`vm_set_eq` (`:7757`, `:7775`) run the method in a FRESH
  SUB-VM through `vm_call_dunder` (`:7683-7755`): a linear scan of the
  program's function table for the method, `vm_state_init`, run to
  completion with `no_park`, `vm_state_fini`.
- Every other read of a set/dict: `value_equal` (`:2285`; the set arm
  `:2331-2345` reuses cached hashes, the dict arm `:2346-2362`), the
  crossing copy `lang_value_deepcopy` (`:1613`; dict `:1741-1776`, set
  `:1777-1801`, both `*_append_hashed`, no dunder), `FOR_ITER` (`:4508`;
  elements pushed straight from `elems[idx]` `:4561`, keys from
  `entries[idx].key` `:4571`), `DICT_VIEW` (`:4685`), the `for k, v` value
  read (`:4682`), the render hook (`native.c:461-479`), `len`
  (`native.c:633-636`), the set natives (`native.c:1054`, `:1075-1083`,
  `:1105`), `keys()`/`values()` (`native.c:2160`, `:2175`). The debugger and
  DAP (`vmdebug.c`, `debuglang.c`) render values through that same
  `render_rec` (`native.c:367`); they read no set or dict field themselves
  (verified: zero `as.set`/`as.dict` reads in either file). `exportvalue.c`
  converts scalars, strings, lists and structs only — no set or dict arm.
- Pools, roots and scopes: `vm_state_t` owns one pool per compound kind
  (`vm.c:234-246`). A generator instance mints into the pools of the
  `vm_state` that pulls it: since #568 S6 a suspended instance is a record
  and its frame runs on the CONSUMER's own `vm_state`
  (generators-design.md §4.6), so there is no separate pull root and no
  `vm_pool_root`/`pool_owner` aliasing. A copy's destination pool set is
  chosen by the owner (`value_pools_t`, `:1490-1500`), and the #228 S2a
  holder owns a full pool set of its own (`:1927-1935`). #228's
  `velo_lang_scope_mark_t` bundles the seven value pools plus futures
  (`scope_mark.h:68-77`), and `SCOPE_MARK`/`SCOPE_REWIND` (`vm.c:6655`,
  `:6666`) rewind them. A set's arrays are `malloc`/`realloc` (`set.c:157`,
  `:162`, `:98`) and freed by the pool rewind (`:302-305`). The VM already
  owns a per-task bump arena for frame locals (`locals_arena`, `vm.c:233`).

### 2.2 The native side

- A `Set[S]` is a `velo_list_i64` (`cgobj.h:182-192`): `int64_t *velo__items`
  (a struct POINTER cast into the slot), `len`, `cap`, and since #391
  `int64_t *velo__hashes` (NULL for every plain list). A `Dict[S, V]` is a
  `velo_cgdict_ii` (`:1826-1835`) with the same parallel hashes; its VALUES
  are `int64_t` slots holding whatever `ct_slot_storable` admits
  (`codegen_ctype.c:313`: ints, bools, bit-reinterpreted floats, pointers,
  cells). The ctypes are `CT_SET_STRUCT` / `CT_DICT_STRUCT`
  (`codegen_internal.h:279`, `:290`).
- Growth: `velo_cglist_i64_append_hashed` (`:297-328`) and
  `velo_cgdict_ii_append_hashed` (`:1888-1923`) allocate a new array from the
  task's `velo_arena_t` through `velo_cgalloc` (`:108-116`) and copy; the old
  array is abandoned in the arena (freed by the task's arena fini or a #228
  scope rewind). The shared OOM sentinels are positional initialisers
  (`velo_cg_oom_list` `:216`, `velo_cg_oom_dict_ii` `:1839`).
- The probe is EMITTED PER STRUCT, not a header function:
  `emit_native_struct_set_helpers_hashed` (`codegen_stmt.c:7550-7682`) writes
  `velo_cgset_<S>_find_h/_contains/_add/_new/_remove` as text, with the
  struct's `__eq__`/`__hash__` C names spliced in; the dict twin is
  `emit_native_struct_dict_helpers_hashed` (`:7845-7985`). Every emitted
  helper and dunder takes the POOL PREFIX — `(arena, [files, chans,
  sockets,] err, ...)` through `pool_prefix_strings` (`:7496`) — and the
  statement emitters reach them through `set_struct_helper_call` /
  `dict_struct_helper_call` + `pool_args_string` (`codegen.c:594`, `:616`,
  `:640`). The selector is `struct_key_dunders_hashed` (`:7525-7535`):
  hand-written dunders take the hashed helpers; a `@derive[eq, hash]` pair
  takes the OLD linear helpers (`:7686`, `:7986`), which call `__eq__` on
  EVERY stored element and never hash.
- The membership scan is linear: `velo_cgset_contains` (`:391-397`),
  `velo_cgdict_ii_find` (`:1843-1850`), and the emitted `_find_h` loop
  (`:7582-7595`) — O(n) per probe. `bench_lang_eval.c:903` already notes
  "the dict is a linear-scan array, so both the build and the lookups are
  O(n) per op".
- The crossing copy carries hashes: `emit_native_container_copy_one`
  (`:8136`; the hashed arm `:8171-8205`).
- Faults and OOM: the emitted helpers take `velo_error_code_t *velo__err`
  explicitly and stop at a latched fault (`:7588-7589`). `velo_cgalloc`
  latches an OOM with its fault KIND through `cgrt.h`'s thread-local
  `tl_velo_cg_err` (`cgrt.h:472`, bound per task by `velo_cgerr_bind`
  `:476`) and, with NO latch bound, `_Exit(1)`s (`velo_cgalloc_die`,
  `cgobj.h:80-96`) — fatal BY DESIGN, so a task with no fault edge never
  prints a zero result as if it were an answer. `cgrt.h` carries three more
  `static VELO_THREAD_LOCAL` latches (`:103`, `:155`, `:162`), which is why
  `exportvalue.c:46` says the compiler side "cannot include" `cgobj.h`.
  Four `src/velo/lang/*.c` files DO include it already — `formatlang.c:19`
  (which calls `velo_cgalloc` three times from inside the `velo` binary,
  where no latch is ever bound: a live instance of the unbound-latch arm),
  `pathlang.c:23`, `debuglang.c:17`, `velolang.c:12` — so its dialect is
  already compiled into `velo`/`velo.exe` on every platform; `vm.c` itself
  includes only `velo/arena.h` (`vm.c:82`).

### 2.3 What is already a twin, and what is not

| | VM | native | twin? |
|---|---|---|---|
| element in a struct set / key in a struct dict | `velo_lang_value_t{STRUCT, ptr}` 16 B | `int64_t` holding the pointer | layout differs by the tag only; the STORED information is identical |
| dict VALUE | `velo_lang_value_t` 16 B, no stored kind | `int64_t` slot, kind known statically at each use | NOT a twin — the VM has nothing to rebuild a value's tag from |
| cached hash | `size_t *hashes` | `int64_t *velo__hashes` | twin |
| probe | hashed index, O(1) | linear scan, O(n) | NOT a twin — same observable order (`set.c:114-121` argues it), different cost |
| dunder reach | thread-local hook + sub-VM | spliced C name + pool prefix | different mechanism, same count rule |
| growth | `realloc` (old freed) | arena new+copy (old abandoned) | different allocator |
| copy | `lang_value_deepcopy` with `*_append_hashed` | emitted copier with `*_append_hashed` | the APPEND is shared; the walk is not |
| equality of two sets | `value_equal` | none — a compile error (README `:5796`) | n/a |

The last row matters for scope: there is no `==` on struct sets or dicts
on either backend, so "equality" in the first slice means the KEY equality
inside the probe, not container equality. The second row is why dict
VALUES are not in the first slice (DEC-412-11).

---

## 3. Measurements

Probe: a struct `K {x: int}` whose `__hash__` returns `x` and `__eq__`
compares `x` (hand-written: `hashed`; `@derive[eq, hash]`: `derived`), a
`Set[int]` baseline (`ints`), a `Dict[K, int]` (`dict_hashed`), and a
CONTROL that constructs the same `K(i)` per iteration but keys a `Set[int]`
by `k.x` (`control`: the struct cost without the dunders). Each program
adds N distinct elements, then looks every one up, and returns 0 iff every
count is right (both backends returned 0 at every N). Wall clock in
seconds and peak RSS (`/usr/bin/time` around the cage: the scope adds a
~0.1 s quantum, so a cell of 0.10 means "under the quantum"; "inner" is
the uncaged binary), Debug build, native at `-O0` (the parity flags); the
1M rows are two runs each, identical to the tenth:

| N | hashed VM | hashed native | derived VM | derived native | ints VM | ints native | dict VM | dict native | control VM |
|---|---|---|---|---|---|---|---|---|---|
| 1 000 | 0.10 / 10.6 MB | 0.10 / 7.7 MB | 0.10 | 0.10 | 0.10 | 0.10 | 0.10 | 0.10 | — |
| 10 000 | 0.10 / 11.6 MB | 0.10 / 7.7 MB | 0.10 | 0.30 | 0.10 | 0.10 | 0.10 | 0.10 | — |
| 100 000 | **0.20** / 31 MB | **5.40** (5.32 inner) / 7.8 MB | 0.20 | **18.51** | 0.10 | 5.40 | 0.20 | 5.40 | — |
| 1 000 000 | 1.30 / 221 MB | (not run: O(n²)) | 1.70 / 221 MB | — | 0.80 / 53 MB | — | 1.30 / 151 MB | — | 0.90 / 135 MB |

What the numbers say:

1. **Native's keyed-container layout is quadratic, and it is the slow
   backend here by ~33x at 100k** (5.32 s inner vs ~0.16 s once the cage
   quantum is removed from the VM's 0.20). The `@derive'd` "fast path" is
   the slowest of all (18.5 s): it runs the synthesized `__eq__` against
   every element and never hashes. `Set[int]` is the same 5.4 s — the
   scalar helpers scan too.
2. **The VM's per-dunder cost is small.** The probe makes 3M dunder calls
   at 1M (a hash per add; a hash plus one `__eq__` per hit lookup). Against
   the control (same `K(i)` construction, no dunders) the dunders cost
   1.30 − 0.90 = 0.40 s, ~0.13 µs per `vm_call_dunder` (a `vm_state_init`/
   `fini` pair and a function-table scan each). The sub-VM is NOT the
   bottleneck a shared probe needs to fix; a shared probe will not make the
   VM faster, and the first slice's perf claim is only "no slower" on the
   VM (§5.5).
3. **The VM's cost is MEMORY, and it is the struct, not the set.** The
   control holds 135 MB against `ints`' 53 MB: 82 MB and 0.10 s are the 1M
   `K(i)` constructions in the add loop (a `velo_lang_struct` is a `calloc`
   + a separate `fields` array of 16-byte values, `struct.h:37`), and the
   remaining 86 MB of `hashed`'s 221 MB are the 1M LOOKUP temporaries
   (`K(i) in s` mints a struct the loop never reclaims) plus the set's own
   16-byte slots, hashes and index. That is the STRUCT family's cost (§6),
   not this slice's.
4. **Corpus exposure is small.** Hand-written `__hash__` appears in 31
   `tests/lang_cases` blocks, 1 stdlib file (`path.velo`, which no struct
   set or dict uses, so the checked-in `cd`/`pwd`/`ls` generated units do
   not move) and 0 examples/apps/modules/bench programs; `@derive[eq,
   hash]` in 31 case blocks and nothing else. The real bound on `--emit-c`
   churn is "every block that lowers a `CT_SET_STRUCT`/`CT_DICT_STRUCT`",
   read off the one-off corpus emit diff (§5.4), and
   `echo_module_generated_fresh` cannot move.

---

## 4. Design

### 4.1 Q1 — Representation: how a VM operand refers to a converged object

**A converged VM object is the VM's header followed by the native body,
inline.** For the first family, with the KEY side converged and dict
VALUES left as VM values (DEC-412-11 (a)):

```c
struct velo_lang_set {
    const void *owner;              /* unchanged: object.h prefix, CoW domain */
    velo_lang_type_kind_t elem_kind;/* unchanged: the static element kind      */
    velo_arena_t arena;             /* DEC-412-4 (B): the body's growth storage */
    velo_list_i64 body;             /* THE NATIVE LAYOUT, verbatim from cgkeyed.h */
};
struct velo_lang_dict {
    const void *owner;
    velo_lang_type_kind_t key_kind;
    velo_arena_t arena;
    velo_list_i64 keys;             /* the SET body: keys + hashes + index     */
    velo_lang_value_t *values;      /* parallel to keys.velo__items, VM-shaped */
};
```

The `velo_lang_value_t` slot is UNCHANGED in this round: `as.set` still
points at the VM object, `kind` is still written `VELO_LANG_SET`. Nothing
new is boxed: a converged element lives in the body as the same 8-byte
pointer native stores (`(int64_t)(uintptr_t)strct`), and the ONLY place a
tag is written for it is where the element leaves the container for the
operand stack — `FOR_ITER` (`vm.c:4561`), `DICT_VIEW` keys, the render
walk, `keys()` — through one boundary helper:

```c
static inline velo_lang_value_t
vm_slot_to_value(int64_t slot, velo_lang_type_kind_t kind); /* kind is the
    container's STATIC elem_kind/key_kind — a static fact stamped at
    construction (bytecode.h:206-211), never read off the stored element */
```

That is `array.h:41-46`'s "boundary box, once" applied to a second
container, and it is exactly what `vm-debox-design.md` §4 names as the
lever that makes the slot shrink incremental (its S3). When S3 introduces
`velo_lang_slot_t` for the operand stack, `vm_slot_to_value` becomes the
identity for a pointer element and is deleted; the shared library is
untouched by that. The two are sequenced, not in conflict: S1's boundary
is the first instance of S3's box/unbox seam.

**When is a tag still needed?** Only where the ELEMENT's type is genuinely
dynamic — a sum or protocol element, which native stores as a pointer to a
`velo_cgproto {tag, obj}` cell (`docs/lowering-gaps-design.md`), and which
the VM would store the same way once that family converges. For the first
family (struct keys) there is no such case: the checker fixes the struct
decl of every element (`Set[K]`'s `K`), and the VM's `velo_lang_struct::decl`
(`struct.h:39`) stays available on the pointer for the sub-VM's method
lookup (`vm_call_dunder` `vm.c:7696`). The VM's value tag is written at the
boundary from static information and read nowhere new: the tag-read gate
(`tools/check_value_tag_reads.sh:98-106`, which scans `dict.c`) will see
FEWER reads after the slice, not more.

**Why dict VALUES stay VM values in S1 (DEC-412-11).** Natively a
`Dict[K, V]` value is an `int64_t` slot whose meaning is fixed by V at each
use site; the VM dict carries `key_kind` only (`dict.h:89`), `MAKE_DICT`'s
`VELO_CONTAINER_ARG` packs count + ONE kind, and `INDEX`/`DICT_GET` carry
the BASE's kind — so the VM has no static value kind to rebuild a value's
tag from, and a sum/None value is a run-time fact that needs a cell or a
NULL-is-None convention the VM does not have yet. Converting values is the
same work as converting LIST elements (family 2, §6) and is done there.

### 4.2 Q2 — The boundary between converged and tagged, and the conversion

The boundary is the CONTAINER↔OPERAND edge, and it is crossed by exactly
three kinds of operation:

| direction | sites (first family) | conversion | cost |
|---|---|---|---|
| operand → container (a store) | `MAKE_SET`/`MAKE_DICT`/`SET_FROM_LIST` keys, `add`, `d[k] = v`'s key, the crossing copy's append | `value → slot`: read `as.strct` (a struct) or `as.i` (an int-like scalar) — a field read, no allocation | zero |
| container → operand (a load) | `FOR_ITER`, `DICT_VIEW` keys, the render walk, `keys()` | `vm_slot_to_value(slot, kind)`: a 16-byte struct construction | one tag write per load — what the VM does today for every value it constructs |
| a user callback | `__hash__`/`__eq__` from inside the shared probe | the callback receives the raw `const void *` element and rebuilds the `self`/`other` locals as today (`vm.c:7723-7727`) | unchanged |

Dict values cross no boundary in S1 (they are VM values on both sides of
the store). It is at the OPCODE boundary, never at a call or crossing
boundary: no value is converted when it is passed to a task, sent on a
channel or awaited — the crossing copy (`lang_value_deepcopy`'s set/dict
arms) becomes a call into the shared copier (§4.5) that walks the key body
on both sides.

The honest cost line: **for the first family the conversion is free in one
direction and a tag write in the other, which the VM pays today anyway.**
Later families that convert SCALARS (a `List[float]` element is a
bit-reinterpreted `int64_t` natively, `velo_cg_f64_to_slot` `cgobj.h:133`)
pay the same, and that is where the slot shrink pays back (§6).

### 4.3 Q3 — Ownership and lifetime

The shared body grows through the shared helpers, which allocate from a
`velo_arena_t *`. The question is which arena the VM hands them, and the
constraint the review surfaced is OWNERSHIP: the arena must belong to
whoever owns the OBJECT, which is not always the running `vm_state_t`. A
generator instance mints into the pools of the `vm_state` that pulls it
(#568 S6: its frame runs on the consumer's own `vm_state`, so the old
pull-root aliasing, `vm_pool_root`, is gone; generators-design.md §4.6); a
`vm_call_dunder` sub-VM (`:7683`) receives
`self`/`other` from the parent's pools and `vm_state_fini`s its own
(`:7749`); holder-minted objects (`:1927-1935`) outlive the sending task.
An arena chosen from "the running VM" would, in each of those, be freed
while the object it grew is still reachable — a wrong free, not a leak.
Three options; the DEC is DEC-412-4.

- **(A) One per-run VALUE ARENA on `vm_state_t`, scope-marked.** Add
  `velo_arena_t value_arena` beside `locals_arena`, bundled into #228's
  scope mark (`scope_mark.h:68-77`) and rewound at `SCOPE_MARK`/
  `SCOPE_REWIND` — native's own mechanism ("a velo_arena_mark_t plus one
  future-pool count", `scope_mark.h:47`). Correct ONLY under the invariant
  "the growth arena is a MEMBER of the owner pool set, selected by the same
  function that selects the pool (the owning `vm_state`'s own arena -- a
  generator frame runs on its consumer's, since #568 S6; the holder's own;
  the copy view's)", never from the running state; and it touches
  `value_pools_t`, the holder and the scope bundle. The value arena is never reset mid-run (only `vm_state_fini`
  finalises it), so #228's "a freed pool makes a stale rewind a no-op"
  rule has no arena analogue and is vacuous here. Growth garbage then
  accumulates until a scope rewind or task end, as natively.
- **(B) A private arena per container object** (the struct in §4.1).
  `velo_arena_init(&set->arena, small)` allocates NOTHING until the first
  append (`arena.c:77-86`) and sizes a chunk to the request when larger
  (`:62`), so an empty set costs the `velo_arena_t` struct and nothing
  else, and a growing one holds its abandoned arrays — about 2x the final
  array size — until the OBJECT dies, when the pool rewind
  `velo_arena_fini`s it (`set.c:302-305` becomes one call). Owner-correct BY
  CONSTRUCTION: the arena travels with the object, so a
  dunder sub-VM and a holder cannot pick the wrong one (a generator frame
  shares its consumer's pools since #568 S6), and #228's bundle,
  the holder and the copy view are untouched.
- **(C) An allocator vtable on the shared helpers** (`{alloc, free, ctx}`;
  malloc/free for the VM, arena for native). Keeps the VM's exact memory
  behaviour. Cost: a second allocation MODEL inside the one shared
  function (native never frees; the VM would), which is the drift this
  issue exists to remove.

**Recommendation: (B) for S1.** It is the only option whose correctness
does not rest on an invariant nobody enforces mechanically, it keeps S1
out of #228's bundle and the generator/holder paths, and its cost is a
`velo_arena_t` per keyed container (a handful of words; no chunk until
growth). (A) is the later-family direction — once a converged LIST body
exists, a per-object arena per list is the wrong shape and the value
arena with the owner invariant is the right one — and S1's per-object
arena migrates to it then (the shared helpers take an arena pointer either
way, so nothing in the shared library changes). Pin (B)'s ownership claim
regardless, under ASan: a generator body growing a root-owned struct set;
a `__hash__` that mutates a struct-set field of `self` (today's CoW
copies `self` into the sub-VM's pools and the copy dies with it — the pin
is that it dies WITH its arena).

**#396 (future RC):** unaffected by the body layout. An RC header belongs
in the object PREFIX, and the converged object's prefix is still the VM's
`owner` word today while native has none — so #396 inherits the task of
making the prefix shared too. Nothing in this slice makes that harder.

**#393 (region take at await):** the VM copies through the holder; native
adopts a region. Both carry a struct set's hashes through the SAME shared
copier after this slice (§4.5), the first time the two crossing copies
share a line of code.

**Debugger / DAP / `print`:** the render hook (`native.c:367`, the set/dict
arms `:461-479`) reads keys through `vm_slot_to_value` and dict values as
today; `vmdebug.c` and `debuglang.c` read no set/dict field and need no
change. `exportvalue.c` has no set/dict arm. `astvalue.c`'s `DICTLIT`
(`:1494`, `:3011`) is an AST node, not a runtime dict.

### 4.4 Q4 — Opcodes, the compiler, and #410 S2

**The first family needs NO new opcode.** Every arm that touches a set or
dict already knows the container's static kind — stamped at construction
through `VELO_CONTAINER_ARG` (`bytecode.h:206-211`, read at `vm.c:3866`,
`:3910`, `:3951`), carried on the object as `elem_kind`/`key_kind`, and read
by the probe (`set_is_struct` `set.c:24`). `INDEX`/`SET_INDEX` carry the
base's kind (`vm_ops_access.spec:32`, `:36`); the set natives read
`native_arg_kinds` (`vm_ops_struct.spec:12`). The convergence happens in
the RUNTIME LIBRARY those arms call, not in the instruction set.

Two opcode-level cleanups are worth taking in the same slice because the
slice is already editing every one of those arms:

- `IN`'s dispatch switches on the CONTAINER's runtime tag (`vm.c:6128`;
  `compiler.c:2536` emits a flag). The compiler knows
  `node_type_kind(node->b)` (`:2534`); give `IN` a `PACKED` arg (the
  container's static kind + the `VELO_OP_IN_BYTE` flag, as `MAKE_SET` packs
  count + kind) and delete one class-B tag read (`vm-debox-design.md` §1.3
  C), keeping the `VELO_LT_ANY` → tag fallback `INDEX` documents for the
  below-checker path. The opcode number does not change.
- `FOR_ITER` dispatches on the iterable's tag too (`bk`, `vm.c:4552-4575`).
  Same fix, in S2 (`FOR_ITER` is `PACKED` already). *[S2a: stale -- `bk`
  was already `container_tag(<packed static kind>)` at `c39115a5` (de-box
  D); the family's remaining tag read was `FOR_VAL`'s, which S2a replaced
  with a packed static kind. DEC-412-S2-1.]*

**Typed opcode FAMILIES** (new rows) become necessary only when the OPERAND
slot changes — `LIST_GET_I64` vs `LIST_GET_F64` exist natively because the
slot's bits mean different things; on the VM they would exist for the same
reason once a list body is a `velo_list_i64`. That is family 2+ (§6), and
#410's spec makes it a row per op rather than a rewrite.

**#410 S2 (the 142 case bodies into per-family `.inc` fragments).** The
fragments are textual includes INSIDE the switch, so a `case` label's
position does not affect its number (fixed by `vm_ops.spec`'s include
order); the BODY layout is free. Recommendation for S2:

1. Lay out body fragments by the RUNTIME LIBRARY they call, not strictly by
   spec family: a `vm_ops_keyed.inc` holding every arm that touches a set or
   dict (`MAKE_DICT`, `MAKE_SET`, `SET_FROM_LIST`, `DICT_VIEW`, `DICT_GET`,
   the dict arms of `INDEX`/`SET_INDEX`, `MATCH_HASKEY`, the set/dict arms
   of `IN` and `EQ_VALUE`, the set/dict arms of `FOR_ITER`), a
   `vm_ops_list.inc` for the list family next, and so on. A fragment per
   spec family would scatter the keyed arms over `containers`, `access`,
   `match`, `control` and `struct`.
2. Fold the hook install/restore/drain span (`vm_set_ops_install` + the
   `soc.err != VELO_SUCCESS` drain, repeated twelve times, §2.1) into ONE
   helper before this slice lands — so this slice deletes one definition.
3. S2's object-code/size comparison is unaffected; S2 should still land
   BEFORE this slice's VM half, so the arms this slice edits are in one
   file.

### 4.5 The shared library: `include/velo/lang/cgkeyed.h`

One new header, in the `cgobj.h` dialect (ISO C11 `static inline`,
`velo__`-prefixed identifiers so it can sit in an emitted unit, no
thread-local of its own). Under IWYU it must be self-contained, so
`velo_list_i64` and `velo_cgdict_ii` MOVE into it (DEC-412-6 (a) includes
the move) and `cgobj.h` includes it; `set.c`/`dict.c` include it too. It
depends on `velo/arena.h` and `velo/types.h` only — never `cgrt.h` (the
thread-local latches) and never `value.h` (the VM's tagged slot), both
enforced by a grep gate on the `scripts/check-header-weight.sh` pattern.

```c
/* The one keyed-container ops record, the same on both backends. ctx is the
 * executor's: the VM's vm_set_ops_ctx_t (program + fault slot); native's
 * {velo__arena, <pool prefix>, velo__err}. false = the dunder faulted and
 * ctx holds why; the probe stops. */
typedef struct velo_cgkeyed_ops {
    bool (*hash)(void *ctx, const void *elem, int64_t *out);
    bool (*eq)(void *ctx, const void *stored, const void *query, bool *out);
    void *ctx;
} velo_cgkeyed_ops;

/* THE ONE PROBE (set.c:114-147 + codegen_stmt.c:7582-7595 become this). */
static inline int64_t velo_cgkeyed_find_h(const velo_list_i64 *k, const void *q,
        int64_t h, const velo_cgkeyed_ops *ops, bool *faulted);
/* Each mutator returns a velo_cgkeyed_rc: OK, FAULTED (ctx holds the
 * dunder's fault), MISSING (remove), or OOM — it allocates with
 * velo_arena_alloc DIRECTLY, never velo_cgalloc, so the OOM verdict is the
 * CALLER's to raise in its own contract (below). */
static inline velo_cgkeyed_rc velo_cgkeyed_add(velo_arena_t *, velo_list_i64 *,
        int64_t slot, const void *q, const velo_cgkeyed_ops *);
static inline velo_cgkeyed_rc velo_cgkeyed_remove(...);
static inline velo_cgkeyed_rc velo_cgkeyed_copy(velo_arena_t *, velo_list_i64 *dst,
        const velo_list_i64 *src, int64_t (*copy_slot)(void *ctx, int64_t slot),
        void *ctx);                             /* carries hashes, probes nothing */
```

A set IS the keyed body; a dict is the keyed body for its keys plus a
parallel values array (native: `velo_cgdict_ii`'s `velo__values`; the VM:
`velo_lang_value_t *values` in S1). So ONE probe serves both containers on
both backends, and the per-backend dict wrapper only stores or reads
`values[at]` after the shared `find_h`.

**The index.** The probe is `set.c`'s open-addressing one (`set_find`,
`set_index_put`, `set_index_reserve`), which already produces the C
backend's insertion-order visit of equal-hash elements (`set.c:114-121`).
Where its two fields (`ptrdiff_t *velo__index; int64_t velo__index_cap`)
live is DEC-412-12: on `velo_list_i64`/`velo_cgdict_ii` themselves (NULL/0
for a plain list; +16 B per native list OBJECT, not per element; the
positional `velo_cg_oom_list`/`velo_cg_oom_dict_ii` initialisers gain two
members — exactly how `velo__hashes` was added in #391), or on a distinct
keyed type that embeds the list. The remove's compaction
(`codegen_stmt.c:7661-7669` and `set.c:277-291`) becomes one function.
Native's probe becomes O(1); the count rule is preserved BY CONSTRUCTION
(one probe), which is what #391's five rule statements collapse to.

**The OOM contract (DEC-412-13).** Native's is fatal by design (§2.2): an
OOM latches `VELO_LANG_FAULT_OOM` with its message, and with no latch
bound the process `_Exit`s rather than print a zero result. The VM's is a
clean positioned fault ("out of memory", which `run_tests.py`'s arena-OOM
row asserts). The shared code therefore makes NO allocation verdict: it
returns `VELO_CGKEYED_OOM` and each wrapper raises it in its own contract —
the emitted native wrapper `if (!velo_cgerr_latch_kind(
VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) velo_cgalloc_die();`, the
VM wrapper the `VELO_ERROR_OUT_OF_MEMORY` fault the set natives already
raise (`native.c:1084-1086`). This is why `cgkeyed.h` cannot reuse
`cgobj.h`'s `velo_cglist_i64_append_hashed` (it goes through `velo_cgalloc`):
the grower moves into the shared header with the structs.

**Native call sites.** The per-struct helper is still emitted under the
same name, so `set_struct_helper_call`/`dict_struct_helper_call`
(`codegen.c:594`, `:616`) and `pool_args_string` are unchanged, but it
shrinks to a wrapper that builds the ops record from two emitted
trampolines adapting `velo_user_<S>__eq`/`__hash__` — whose real signature
carries the POOL PREFIX (`pool_prefix_strings`, `codegen_stmt.c:7496`) —
to the `(void *ctx, ...)` shape, with `ctx = {arena, pools..., err}` and
`xargs` spliced in, then calls the shared function and raises its `rc`.
The hashed/derived split (`struct_key_dunders_hashed`, `:7525`) stays only
if DEC-412-5 rules the derived path keeps its linear helpers; the
recommendation is to converge it too (§3's 18.5 s).

**VM call sites.** `velo_lang_set_add` & co. stay as thin wrappers in
`set.c`/`dict.c` over the shared functions, taking the ops record
EXPLICITLY (`velo_lang_set_add(set, elem, &ops)`): for a struct element the
VM's sub-VM callbacks (`vm_set_hash`/`vm_set_eq`, now taking `const void *`),
for a scalar element two VM-side callbacks over
`velo_lang_dict_key_hash`/`_eq` (`dict.c:104-119`, `:251-262`) — so every
VM set has ONE body shape (DEC-412-7 (b)) and `set.c`'s own probe is
deleted entirely, not kept for scalars. That deletes the thread-local
hook, `velo_lang_set_set_ops_hook`, `velo_lang_set_ops_current` and the
twelve install/restore spans; the VM builds its ops record once per arm
(three words) the way it builds `vm_set_ops_ctx_t` today.

---

## 5. First slice: sets and dicts KEYED by structs

### 5.1 Exact plan

1. `cgkeyed.h` (new): `velo_list_i64` and `velo_cgdict_ii` moved in, the
   index fields (DEC-412-12), the ops record, the `rc` enum, the probe,
   add/remove/copy and the grower, moved from `set.c`/`dict.c` and
   rewritten in the `cgobj.h` dialect with `velo_arena_alloc` and an
   explicit `rc`. `cgobj.h` includes it; its `velo_cglist_i64_append_hashed`
   / `velo_cgdict_ii_append_hashed` become calls into the shared grower
   wrapped in `velo_cgalloc`'s contract.
2. Native: `emit_native_struct_set_helpers_hashed` and the dict twin become
   wrapper + trampoline emission (pool prefix included); the derived
   helpers follow under DEC-412-5 (a); the crossing copy's hashed arm
   (`:8171-8205`) calls `velo_cgkeyed_copy`. `--emit-c` output changes ONLY
   for programs that lower a `CT_SET_STRUCT`/`CT_DICT_STRUCT`; the
   `check_emit_deterministic` and `echo_module_generated_fresh` gates stay
   green by construction (§3 item 4).
3. VM: `struct velo_lang_set`/`velo_lang_dict` take the §4.1 shape (inline
   key body + per-object arena; VM values parallel for a dict); `set.c`/
   `dict.c` shrink to the pool + wrappers + the scalar callbacks; the
   twelve hook spans become an explicit ops record; `FOR_ITER`/`DICT_VIEW`/
   render/`keys()` read keys through `vm_slot_to_value`;
   `lang_value_deepcopy`'s set/dict arms call the shared copier with a
   `copy_slot` callback that recurses as today and copies dict values
   beside it; `vm_call_dunder`'s callbacks take `const void *`.
4. `IN` gets its container kind arg (§4.4); the `MATCH_HASKEY` and `IN`
   arms stop reading the container tag.
5. Tests: `test_lang_keyed_counts` re-pointed (§5.4) + its native twin;
   `test_lang_pool_rewind.c` (calls `velo_lang_set_add`/`dict_set`) and
   `test_lang_vm.c` follow the signature change; bench rows; one RSS row;
   two ASan ownership rows.

### 5.2 What it deletes

- `set.c:21-147` (the struct/scalar dispatch and the probe) and
  `dict.c:20-86`, `:121-195` (the hook storage, dispatch and probe) — ~250
  lines, replaced by ~80 lines of wrappers and scalar callbacks.
- `velo_lang_set_ops_t`, `velo_lang_set_set_ops_hook`,
  `velo_lang_set_ops_current` (`dict.h:50-64`) and `vm_set_ops_install`'s
  twelve spans in `vm.c`.
- The emitted probe text in `codegen_stmt.c:7554-7682` and `:7858-7985`
  (~260 lines of emitter), replaced by wrapper + trampoline emission (~100).

### 5.3 What it keeps

- The VM's 16-byte operand slot and every tag WRITE site: untouched.
- Dict VALUES as VM values (DEC-412-11 (a)); `velo_lang_struct` (the
  element itself): untouched — families 1 and 4.
- The three VM-only struct-set shapes (`set()` of structs, `for`
  over a struct set, a struct-keyed dict crossing; README `:5802-5805`):
  still declined natively. Widening them is cheap after this slice (the
  shared copier exists) but is its own slice with its own parity pins.
- Natively, scalar sets/dicts (`Set[int]`, `Dict[str, V]`) keep their
  linear helpers until family 1 (§6); on the VM they already ride the
  shared body with scalar callbacks (DEC-412-7 (b)).

### 5.4 Proof

- **Byte-identical VM output on the corpus**: `tests/system/run_tests.py`
  (every lang row), `test_lang_vm`, `test_lang_parity`, `test_lang_eval` —
  no expected-output edit anywhere.
- **#391's pins unchanged in TEXT**: the 17 `dunder_*` codegen-parity cases
  (`tests/lang_cases/codegen.velo:68984` is one; `test_lang_codegen.c`
  differential half) and the 16 absolute VM trace pins
  (`test_lang_vm.c:520-680`, `vm_dunder_trace`).
- **`test_lang_keyed_counts`**: it drives `velo_lang_set_add` & co. with a
  counting HOOK whose callbacks take `const struct velo_lang_struct *`
  (`test_lang_keyed_counts.c:42-66`) and reads `->elems`/`->hashes`/
  `->entries`. After the slice the hook is the explicit ops record over
  `const void *` and the fields are the body's, so the test is RE-POINTED —
  the issue's "unchanged" cannot be literal for this test; what stays
  unchanged is its ASSERTIONS (growth, rebuild and copy run no dunder; eq
  argument order; insertion order across every index capacity boundary). A
  second copy of the same test runs against the NATIVE entry points
  (`velo_cgkeyed_*` with the counting callbacks and a `velo_arena_t`).
- **Teeth — stated honestly.** A plant INSIDE the shared probe (compare
  `__eq__` on every element; skip the index rebuild on remove) makes both
  backends print the same wrong trace, so every codegen-PARITY case still
  passes: parity cannot see a shared bug by construction. The teeth are
  therefore the ABSOLUTE pins: the VM trace pins (`dunder_set_collisions`,
  `dunder_set_remove`) and the native keyed-counts twin, which is REQUIRED
  in S1 for that reason — it is the first direct unit test of native's
  keyed probe, pinned today only end-to-end. Both plants run through
  `tools/teeth_run.sh` against those two.
- **`--emit-c` byte-identical** outside struct-keyed programs: a one-off
  diff of the full corpus emit before/after, counted in the commit message
  as #391's was ("all 3616 blocks except the 5 with hand-written dunders").
- Windows: `win_build` + `win_unit_tests` + `win_system_tests` (the shared
  header is the dialect `formatlang.c` already compiles into `velo.exe`;
  nothing platform-specific is added).

### 5.5 Perf measurement plan

- Promote the five probe programs to `bench_lang_eval` rows (the harness
  already has set/dict rows at `bench_lang_eval.c:875`, `:903`) at N = 10k,
  so `bench_lang_eval_runs` gates their EXIT STATUS (never their numbers:
  CLAUDE.md's rule), and a `tools/bench_report.sh` run on an idle box gives
  the before/after numbers for NEWS. Expected: native `hashed`/`derived`/
  `dict_hashed` at 100k from 5.3 s/18.5 s/5.4 s to well under 0.2 s (the
  VM's number is the upper bound: same probe, plus the sub-VM); VM within
  noise of today (1.30 s at 1M).
- RSS: the `tests/rss/` caps (`tools/rss_pin.sh`, ctest `scoped_pools_rss`)
  — none of those programs uses a struct set, so the expected delta is
  zero; add one row (`struct_set_loop.velo`: a per-iteration struct set
  that does not escape) pinning that the pool rewind finalises the
  per-object arena, and record the ~2x growth-garbage bound of (B) for a
  long-lived set there.

### 5.6 Size

VM ~600 lines changed (`vm.c` twelve spans + the loads + deepcopy +
`vm_call_dunder`; `set.c`/`dict.c` rewritten smaller; headers), native
~400 (`codegen_stmt.c` helper + trampoline emission, derived path, the copy
arm), the shared header ~350, tests ~400 (re-pointed keyed counts + native
twin + `test_lang_pool_rewind`/`test_lang_vm` follow-through + bench rows +
one RSS row + two ASan rows): ~1.6–2.2k lines, five to seven working
sessions including the review cycle. **Small-to-medium, one slice**, and it
is that small for one reason worth stating: #391 already made the two KEY
layouts twins. The code merge is what remains; the VALUE side (§6) is where
the real size is.

---

## 6. Later families, in order

Each later family changes what a SLOT holds and therefore is the
`vm-debox-design.md` S3–S9 ladder's work (live since the 2026-09-11
pivot, `vm-debox-design.md:444-449`), not this slice's. Ordered by (value
delivered) / (slot change required):

1. **Keyed containers of SCALARS natively, and dict VALUES.** The VM
   already has scalar callbacks after S1; native's `Set[int]`/`Dict[int,V]`
   move onto the shared probe (O(1); today 5.4 s at 100k) with the shared
   splitmix/FNV hash. Dict VALUES convert to slots here, which needs a
   stamped static value kind on the VM dict and a sum/None encoding (the
   `velo_cgproto` cell natively) — the first VM bit-reinterpretation
   (`velo_cg_f64_to_slot`), where `vm-debox-design.md` §7's float risk
   starts. Str-keyed containers wait for family 3 (a `velo_cgdict`'s keys
   are `velo_cgstr *`, `cgobj.h:1745`). Medium. **DONE: S2a (keys) + S2b
   (values, §11).**
2. **Lists of scalars** (`List[int]`, `List[bool]`, `List[float]`): the VM's
   `velo_lang_list` body becomes `velo_list_i64`; `append`/`pop`/index/
   slice/`==`/sort/`join` share `velo_cglist_i64_*`. The biggest memory win
   (16 → 8 B/element) and the biggest diff (every list arm in `vm.c`, the
   natives in `native.c`, comprehension lowering). Medium-large; it is
   `vm-debox-design.md` S5 verbatim, and the point at which DEC-412-4 (A)'s
   value arena replaces the per-object arenas.
   *[§12 (2026-10-13): designed, awaiting ruling; DEC-412-S3-3 AMENDS this
   clause -- measured, neither arena model saves memory on an append-built
   list.]*
3. **Strings**: `velo_lang_string` vs `velo_cgstr`. The crossing class is
   SHARED immutable (`docs/crossing-table-design.md`), both are
   `{bytes, len}` pool/arena objects; converging them unlocks str-keyed
   dicts and `List[str]`. Medium; touches `string.c`, `formatlang.c` and
   `exportvalue.c`.
4. **Structs**: `velo_lang_struct {owner, fields[], nfields, decl}` vs the
   emitted typed `struct velo_user_<S>`. The VM cannot hold a per-struct C
   layout without per-struct field OFFSET tables (the checker has them:
   field index → ctype → offset, `codegen_ctype.c`), and `GET_FIELD`/
   `SET_FIELD` would read a slot at an offset by the field's static kind —
   a tag-free struct on the VM, the end of the §3 item-3 memory cost, and
   the point at which `vm_call_dunder` can pass a native struct pointer to
   a shared `__eq__`. Large; this is the real "VM de-box" and the north
   star. Touches `exportvalue.c`.
   *[2026-10-15: split into gitea #560; the design round is
   `docs/vm-native-structs-design.md`.]*
5. Sum/protocol elements (`velo_cgproto` cells), tuples (the arena cell),
   closures: after 4.

What is NOT in the order: `Array[T]` (already unboxed, `array.h`), channels
and futures (already the core objects), files/sockets (handles).

---

## 7. Pins

| pin | where | what it holds |
|---|---|---|
| 17 `dunder_*` parity cases | `tests/lang_cases/codegen/`, `test_lang_codegen.c` | value + stdout differential, VM vs native, every implicit-dunder site (cannot see a SHARED bug — §5.4) |
| 16 VM trace pins | `test_lang_vm.c:520-680` | the ABSOLUTE H/E trace per case — the VM's teeth |
| `test_lang_keyed_counts` (re-pointed) + its native twin | `tests/unit/` | growth/rebuild/copy run no dunder; eq argument order; every index capacity boundary — against the ONE probe from both entry points; the twin is native's teeth |
| `scoped_pools_rss` + one new row | `tests/rss/`, `tools/rss_pin.sh` | the per-object arena dies with the pool rewind |
| two ASan ownership rows | `codegen_parity_asan` / `asan_runtime_tier` | a generator growing a root-owned struct set; a dunder mutating a struct-set field of `self` |
| `value_tag_reads` | `tools/check_value_tag_reads.sh` | the slice removes reads (the `IN`/`MATCH_HASKEY` container-tag switches); the gate scans `dict.c` and must gain `set.c` |
| `cgkeyed.h` include gate | `scripts/check-header-weight.sh` pattern | never `cgrt.h`, never `value.h` |
| `emit_deterministic`, `echo_module_generated_fresh` | ctest | emission still byte-deterministic; no checked-in unit moves |
| the corpus emit diff | one-off, recorded in the commit message | `--emit-c` identical outside struct-keyed programs |

---

## 8. Risks

1. **A partially converged VM has two allocators and two body shapes in
   flight** (keyed bodies in per-object arenas; lists/structs/strings and
   dict values in `malloc` pools). Correctness holds because the two never
   alias: a converged body holds POINTERS to pool objects, never pool
   storage, and the object's arena dies with the object's pool slot. The
   failure mode under (B) is only the growth garbage held to the object's
   death (~2x), never a wrong free; under (A) a wrong free IS possible if
   the owner invariant is missed, which is why (B) is S1's choice.
2. **The generic paths that read a container by TAG** — `value_equal`
   (`vm.c:2285`; its set/dict arms reuse cached hashes and move to the
   shared `find_h` with no semantic change), `IN`'s `switch (c.kind)`,
   `FOR_ITER`'s `bk`, `render_rec` — each is a site this slice EDITS, so the
   risk is a missed site. Mitigation: every `->elems`/`->entries`/
   `.as.set->`/`.as.dict->` read in the tree is enumerated in §2.1 (vm.c 21
   sites counting the two copy paths, native.c 11), and the body's field
   RENAMES (`elems` → `body.velo__items`) make a missed site a compile
   error, not a silent read.
3. **The thread-local latch trap.** `cgobj.h`'s `velo_cgalloc` reports OOM
   through `cgrt.h`'s per-TU thread-local and `_Exit`s when unbound —
   `formatlang.c:19` already lives inside that arm in the `velo` binary.
   Including `cgobj.h` into `set.c` would give the VM's keyed library a
   private, never-bound latch, so every VM OOM in a converged container
   would `_Exit(1)` instead of faulting cleanly. Mitigation: `cgkeyed.h`
   never includes `cgrt.h`, allocates with `velo_arena_alloc` and returns an
   `rc`, and each wrapper raises OOM in its own contract (DEC-412-13).
4. **Windows / MSVC.** The shared header is the same ISO C11 `static inline`
   dialect `cgobj.h` already compiles under MinGW (wine runs the whole
   suite) and the maintainer's MSVC ctest — and already into `velo.exe`
   through `formatlang.c`. `ptrdiff_t`/`int64_t` only; no
   `VELO_THREAD_LOCAL`; the arena is core. Gate: `win_build`,
   `win_unit_tests` (runs `test_lang_keyed_counts.exe` and its native twin).
5. **`@export` / `astvalue`**: no set/dict arm exists in `exportvalue.c`;
   `astvalue.c`'s dict is an AST literal. Zero exposure in this slice.
   Families 3 and 4 DO touch `exportvalue.c` — recorded there.
6. **The derived-struct native path changing cost class (18.5 s → ms)**
   could unmask a latent order dependence in a program that happened to
   work only because equal-hash derived elements were compared in full
   insertion order. The shared probe visits equal-hash elements in
   insertion order too (`set.c:114-121`'s argument carries over), and a
   derived `__eq__` has no side effect, so there is nothing observable to
   change; parity over the 31 derived case blocks is the proof.
7. **`--emit-c` churn** on struct-keyed case blocks is expected and
   REVIEWED, not waved through: the commit message records the emit diff
   count, as #391's did.
8. **Scope creep toward the slot shrink.** The temptation inside this slice
   is to also shrink `velo_lang_value_t` "while we are there". It is
   refused: `vm_slot_to_value` is the seam that keeps the slot work
   separate, and the slot shrink is `vm-debox-design.md`'s S3+ — live work
   since the 2026-09-11 pivot, but ITS OWN slices with their own pins, each
   of which this seam is designed to make smaller, not larger.

---

## 9. Slice plan with estimates

| slice | scope | size | gates |
|---|---|---|---|
| S0 (optional, with #410 S2) | `vm_ops_keyed.inc`; the hook span as one helper | small, mechanical | S2's own object-code proof |
| **S1** | §5: `cgkeyed.h`; struct-KEYED sets and dicts on both backends (values stay VM values); per-object arena; `IN` kind arg; pins re-pointed + native twin; bench rows; RSS + ASan rows | 5–7 sessions | §5.4 |
| S1b (only if S1 is split) | dicts after sets | halves S1 | same |
| S2 | family 1: scalar keys natively, dict values, `FOR_ITER` kind arg | 3–4 sessions | parity + `Set[int]` bench + the float-slot pins |
| **S2a** (landed) | native INT-like keys (`Set`/`Dict` of int/bool/enum/char) on the shared probe + one int-key rule set; the `FOR_ITER` family's last tag read (`FOR_VAL`) | 1 session | corpus + emit diff + parity/ASan on the 49 changed + bench row 31 + 3 plants |
| **S2b** (landed) | dict VALUES as slots on the VM; DEC-412-S2b-1 ruled (a): cells for sum/protocol/error-union values (§11) | 1 session | corpus + emit diff + parity/ASan on the new shapes + float-bit unit pins + the stamp pin + RSS row + 5 plants |
| S3a–S3c (proposed) | family 2, lists: accessors+stamps / tuple descriptors / the flip (§12.6) | 1 + 1 + 1–2 sessions | §12.5 |
| later | families 3–4 (§6) | each its own design paragraph + ruling | — |

S1 is deliberately one slice for sets AND dicts: the two helper families
are twins line for line (`set.c` ↔ `dict.c`, `:7550` ↔ `:7845`), and a
split would leave the thread-local hook alive for one of them, which
defeats the deletion. If the review finds it too large, S1b is the cut.

---

## 10. DEC list

**DEC-412-1 — Scope of "converge".** (a) converge the CODE: one shared
header both backends call, the VM object holding the native body inline
behind its own header (this document); (b) converge the SLOT too: shrink
`velo_lang_value_t` to 8 bytes in the same effort (`vm-debox-design.md`
S3–S9, live since the 2026-09-11 pivot); (c) descriptor-driven generic
routines instead (the issue's option 1). *Recommendation: **(a)**. (b) is
live but separately sliced work, and nothing in (a) is wasted by it — S1's
boundary helper is S3's seam; (c) keeps the #351 conversion cost the issue
rejected.*

**DEC-412-2 — The first family.** (a) sets and dicts KEYED by structs (the
issue's choice; #391's helpers); (b) scalar sets first (bigger native perf
win, no dunder callbacks); (c) lists of scalars first (biggest memory win).
*Recommendation: **(a)**: it is the only family whose layouts are already
twins, so it is the smallest proof that the mechanism works, and it
deletes the thread-local hook. (b) is S2.*

**DEC-412-3 — The shared probe's data structure.** (a) the VM's
open-addressing index on both backends; (b) native's linear scan on both
(the VM becomes O(n): ~33x slower at 100k, §3); (c) keep both and share
only the hash/eq dispatch. *Recommendation: **(a)**. (b) is a measured
regression; (c) is not convergence — it leaves two probes and the #391
drift surface.*

**DEC-412-4 — Who owns converged bodies on the VM.** (a) one per-run value
arena on `vm_state_t`, bundled into #228's scope mark, under the owner
invariant (§4.3); (b) a private arena per container object, finalised by
the pool rewind; (c) an allocator vtable on the shared helpers.
*Recommendation: **(b) for S1**, migrating to (a) when family 2 lands a
converged list body (§4.3 says why: (b) is owner-correct by construction
and keeps S1 out of the generator-root, holder and scope-bundle paths;
(a)'s correctness rests on an invariant the review showed three ways to
miss). (c) keeps two allocation models inside one function.*

**DEC-412-5 — `@derive[eq, hash]` structs natively.** (a) they take the
shared hashed probe too (their synthesized `__hash__` exists; 18.5 s →
ms at 100k; emit changes for 31 case blocks); (b) they keep the linear
`__eq__`-only helpers (`codegen_stmt.c:7686`, `:7986`), byte-identical emit.
*Recommendation: **(a)**: the "fast path" is the slowest measured path,
the derived dunders have no side effect so nothing observable changes, and
keeping (b) keeps a second probe alive.*

**DEC-412-6 — Where the shared code lives.** (a) a new
`include/velo/lang/cgkeyed.h` in the `cgobj.h` dialect, into which
`velo_list_i64` and `velo_cgdict_ii` MOVE (IWYU), included by `cgobj.h` and
by `set.c`/`dict.c`, depending on `velo/arena.h` + `velo/types.h` only
(never `cgrt.h`, never `value.h`); (b) inside `cgobj.h`, with `set.c`
including `cgobj.h` and its thread-local latches. *Recommendation: **(a)**
— risk §8.3 is real (`formatlang.c` is the live precedent), and (b) would
make a VM OOM an `_Exit(1)`.*

**DEC-412-7 — Scalar sets/dicts on the VM in S1.** (a) stay on the VM's
own probe (two body shapes per VM set, every read site keyed on
`elem_kind`); (b) ride the shared body with VM scalar callbacks (one body
shape; `set.c`'s probe deleted entirely; native scalar helpers unchanged
until S2). *Recommendation: **(b)**: (a) contradicts the §4.1 single-body
representation and would keep the code §5.2 deletes alive for scalars.*

**DEC-412-8 — `IN` and `FOR_ITER` kind args.** (a) `IN` takes the
container's static kind (a `PACKED` arg with the byte flag, with the
`VELO_LT_ANY` → tag fallback) in S1, `FOR_ITER` in S2; (b) neither.
*Recommendation: **(a)**: S1 is already editing those arms, and the
tag-read gate's sanctioned list should only ever shrink.*

**DEC-412-9 — #410 S2 layout.** (a) body fragments by runtime library
(`vm_ops_keyed.inc`, `vm_ops_list.inc`...), the hook span folded into one
helper, S2 landing before S1's VM half; (b) one fragment per spec family.
*Recommendation: **(a)**; it costs S2 nothing (numbers are fixed by the
spec, not the fragments) and makes every later family a one-file VM edit.*

**DEC-412-10 — `test_lang_keyed_counts`.** (a) re-point it at the explicit
ops record (callbacks over `const void *`, fields of the body) and add its
native twin against `velo_cgkeyed_*`, which is native's teeth; (b) keep
the thread-local hook alive solely so the test is byte-unchanged.
*Recommendation: **(a)**: the issue's "unchanged" names the ASSERTIONS;
keeping a deleted mechanism for a test is the inversion of the rule.*

**DEC-412-11 — Dict VALUES in S1.** (a) the key side converges (the shared
body, probe and hashes) and the VM keeps a parallel `velo_lang_value_t
*values` — not native-verbatim for the value column; (b) full slot
conversion of values in S1, with a stamped static value kind on the VM
dict and a stated sum/None encoding; (c) S1 = sets only, dicts in S2.
*Recommendation: **(a)**: (b) is family-1 work (every `ct_slot_storable`
value kind, the float reinterpretation, a cell for sums) smuggled into
S1, and (c) leaves the hook alive for dicts. The dict probe shares every
line with the set's under (a); only `values[at]` is per-backend.*

**DEC-412-12 — Where the index fields live.** (a) two fields on
`velo_list_i64` and `velo_cgdict_ii` themselves (NULL/0 for a plain list;
+16 B per native list OBJECT; the two positional OOM initialisers gain
members) — #391's `velo__hashes` precedent; (b) a distinct keyed type
embedding the list, which changes the C type every `CT_SET_*`/`CT_DICT_*`
site emits. *Recommendation: **(a)**: a per-object constant, no per-element
cost, and every existing native site that treats a set as a list
(iteration, `len`, copy, `keys()`) stays byte-identical.*

**DEC-412-13 — The OOM contract of the shared code.** (a) the shared
functions allocate with `velo_arena_alloc` and return `VELO_CGKEYED_OOM`;
the native wrapper re-raises through `velo_cgerr_latch_kind` /
`velo_cgalloc_die` (fatal-by-design preserved, message preserved), the VM
wrapper faults; (b) the shared functions write `*err` themselves (loses
the native fault kind, and in a task with no bound latch prints the
silent zero result `velo_cgalloc_die` exists to prevent). *Recommendation:
**(a)**.*

### S2 decisions (2026-10-13, the S2a lane; recommendations taken)

**DEC-412-S2-1 — `FOR_ITER`'s kind arg.** Already done before #412:
`FOR_ITER` packs `{static kind, exit jump}` and dispatches through
`container_tag()` since de-box D, so §4.4's premise was stale at `c39115a5`.
What the family still read off the tag was `FOR_VAL` (`for k, v in d`'s value
fetch): its arg is now the iterable's static kind (spec `NONE` -> `KIND`),
checked instead of `VELO_LANG_VALUE_TAG_READ`. No fallback for `VELO_LT_ANY`:
a checker-less dict loop already fails at `FOR_ITER`, so `FOR_VAL` never runs
there.

**DEC-412-S2-2 — One int-key rule set.** The VM's splitmix64 int hash moved
into `cgkeyed.h` (`velo_cgkeyed_int_hash`, `velo_cgkeyed_int_ops`); the VM's
scalar record returns it for every non-str kind and the native int-keyed
helpers pass it. Same function, so the VM's behaviour (and its corpus output)
is unchanged by construction; `test_vm_int_key_rules_are_the_shared_ones`
pins that the VM record computes it. (The record is a function-local static
in a `static inline` function, so each TU holds its own copy: compare
results, never record pointers.)

**DEC-412-S2-3 — Spelling: change the runtime, not the emitted text.** The
`cgobj.h` helpers that only ever see a set or an int-keyed dict
(`velo_cgset_add/new/remove/eq`, `velo_cgdict_ii_find/set/get/new/dup`)
keep their names and became keyed in place. Two emitted spellings changed,
because the old helper is shared with a LIST: `velo_cgset_contains` is also
`x in List[int]`'s scan, so a set's `in`/`contains()` emits
`velo_cgset_i64_contains`; `velo_cglist_i64_dup` is also the list crossing
copy, so `container_dup_fn(CT_SET_I64)` names `velo_cgset_i64_dup` (carries
the hash column; rebuilds the index). `velo_cgdict_ii_append` had no caller
left and is deleted. Result: `--emit-c` changed for exactly 49 corpus
programs, every changed line one of those two renames.

**DEC-412-S2-4 — The cut: S2 = S2a + S2b.** Dict VALUES as slots is not a
mechanical follow-on of S2a. It needs (i) a second stamped kind on
`MAKE_DICT` (`VELO_CONTAINER_ARG` packs a count and ONE kind) and on the
crossing/deepcopy path, (ii) a static-kind -> tag map at every value load
(`INDEX`/`DICT_GET`/`FOR_VAL`/`DICT_VIEW`/render/`value_equal`/deepcopy --
ten read sites, `grep -- '->values'`), with the float bit-reinterpretation
pins, and (iii) a VM encoding for a value whose static type is a sum,
`Optional`, protocol or error union -- its discriminant is a run-time fact,
so a slot needs a cell. (iii) is a representation choice under the
no-boxing invariant and no ruling covers it, so it is DEC-412-S2b-1 below
rather than a lane's call.

**DEC-412-S2b-1 — RULED (a) by the user, 2026-10-13: the VM's slot for a
dynamically tagged dict value.** (a) the native cell verbatim: a `velo_cgproto
{tag, obj}` minted in the dict's own arena (DEC-412-4 (b)), only for a
sum/Optional/protocol/error-union V -- exactly what the emitted C stores, so
it adds no boxing the C backend does not already have; every other V is its
bare slot; (b) keep a parallel `velo_lang_value_t` column for those V only
(two value-column shapes, the shape DEC-412-7 rejected for keys); (c) defer
every dict whose V is not slot-determined, converting only the rest (a dict
would carry two shapes by V). *Recommendation: **(a)**, preceded by a
census of what native stores per V (`ct_slot_storable` + the cgproto
lowering) so the VM copies it kind for kind.* **Ruled (a); the census and
what landed are §11.**

---

## 11. S2b as landed: the value-slot census (2026-10-13)

**The census -- what each side stores per static value type V** (native:
`ct_slot_storable`, `codegen_ctype.c`; VM: `dict.h`'s slot rule, one
predicate `velo_lang_dict_value_is_cell` asked by the store and the load):

| V | native `Dict[K, V]` value slot | VM value slot (S2b) |
|---|---|---|
| int, enum, char, bool | the integer (bool 0/1) | the integer (bool 0/1, loads as a BOOL) |
| float | IEEE bits (`velo_cg_f64_to_slot`) | the SAME helper (moved into `cgkeyed.h`) |
| struct (nullable) | the pointer, NULL = None | the pointer, 0 = None |
| str/bytes, List, Set, Dict, Array | the pointer | the pointer |
| heterogeneous tuple | pointer to an arena COPY (by-value shape) | the pointer (a VM tuple IS an immutable list object) |
| sum / protocol (nullable) | pointer to an arena `velo_cgproto {tag, obj}` cell | pointer to an arena `{tag, obj}` cell (a `velo_lang_value_t` copy) |
| error union | not storable -- the dict declines | a cell (no annotation spells `Dict[K, T ! E]` today; defensive) |
| Chan, Range, File, Socket, function, Future | not storable -- the dict declines | the pointer |
| `@extern` handle | (declines) | a cell: the compiler stamps it ANY -- its runtime tag is EXTERN, not STRUCT |
| None | -- | 0 |
| ANY (checker-less) / unresolved VAR | -- | a cell: always correct, never a guess |

Where the VM is wider than native it stores the bare pointer for kinds whose
tag the static kind already fixes; it mints a cell exactly where native does
(sum/protocol) plus the kinds native declines and the fallbacks. No new
boxing: a cell is the representation the C backend already has.

**What a value's tag is read for.** Nothing on the bare path: a store is a
field read by the STATIC kind (a float store reads `.as.f` -- the checker's
`mark_widen` makes an int flowing into a float slot float-tagged at the node,
the typed-float-op contract; KNOWN HOLE predating S2b: the int arm of a
conditional joining to float, `1 if c else 2.5`, is not widened and is
already garbage bits in a float local, list or dict -- to be filed), a load
writes the tag from the stamp. A cell
store copies the value whole (its tag is a run-time fact, carried, not
inspected); a cell load reads it back -- the one dynamic discriminant, as
native's cgproto read.

**The stamp.** `MAKE_DICT`'s arg is `VELO_DICT_ARG(count, key kind, value
kind)` (bytecode.h; 20/6/6 bits, `_Static_assert` that every kind fits 6
bits; a literal over `VELO_DICT_MAX_PAIRS` fails the compile loudly). The
compiler's `dict_value_kind` maps V's kind, an `@extern` struct to ANY; a
`**kwargs` pack reads the callee's annotation UNRESOLVED (the active bindings
are the caller's -- an unresolved var stays a cell). `velo_lang_dict_new`
leaves ANY (every value a cell) until the stamp; deepcopy carries it.

**Proof.** VM output byte-identical on the deterministic corpus (the S2a
corpus regenerated: every `tests/lang_cases` block, examples, apps-velo,
modules, tests/rss, tests/system/scripts, tests/latency -- 5239 programs; 18
nondeterministic by a base-vs-base rerun). `--emit-c` byte-identical on all
5239 (the async `for k, v` fix moves only an async loop whose value ctype
differs from its key's, and the corpus had none before the new pin). Peak RSS for two 1M-entry dicts
(`Dict[int, int]` + `Dict[int, float]`, VM, Debug): 203 MB -> 170 MB; time
unchanged within noise.
`parity.sh` and `parity-asan.sh` clean on every new native shape; the VM
under ASan clean on the new VM shapes and the RSS fixture.

**Pins.** `dict_value_slots` (codegen parity: every value kind native
lowers, -0.0/inf/NaN, replacing stores, `get`/`for k, v`/`values()`/`==`, a
spawn-arg + struct-field crossing); `dict_value_cells_vm` (VM-only: nullable
struct values, a sum dict with None through a replacing store, spawn and
channel crossings, generic `Dict[str, T]`, `**kwargs` of sums);
`test_vm_make_dict_stamps_value_kind` (the bytecode stamp -- a dropped stamp
changes no output, every value would just ride a cell);
`test_lang_keyed_counts`' four value-column tests (float bits incl. a NaN
payload, bare payloads, cells immutable across a replacing store and a copy,
the cell census); `for_kv_value_async_frame`; RSS `dict_cell_loop` (cells die
with the dict's arena at the iteration rewind; 10.6 MB VM / 2 MB native
under a 32 MB cap).

**Plants (each bites).** A: a float slot converted instead of reinterpreted
-- the bits test fails, the parity case's VM value moves. B: SUM moved to the
bare arm -- the cell and census tests fail, `dict_value_cells_vm` reads
1003. C: the compiler's value stamp dropped -- only the stamp pin fails
(output unchanged, by design). D: the async kv fix reverted -- `parity.sh`
exit 5 (float, native 3 vs VM 4.25) and exit 4 (sum). E: cells malloc'd
instead of arena-minted -- the RSS row's VM arm is killed over its cap.

**Residue found, not this slice's.** A per-iteration dict whose values are
handed to a callee (`size(d[k])`) is not a rewinding scope (`--why-not-rewind`:
a shared-arg escape -- #228's documented first-step strictness), on both
binaries before and after S2b; the RSS fixture matches in place instead.

---

## 12. Family 2: lists — the design paragraph (2026-10-13, for ruling)

Read at `171018d2`. Probes `/var/tmp/velo-scratch/probe-412d/` (not checked
in); numbers on the 32-thread desktop, Debug, `VELO_TENSOR_ACCEL=ON`, native
at the parity flags, every run caged, two runs each (identical to ~1%).

### 12.1 What the two sides store today

| | VM (`list.h`) | native (`cgkeyed.h`/`cgobj.h`) |
|---|---|---|
| object | `{owner, velo_lang_value_t *items, count, cap}` 32 B | `velo_list_i64` 48 B (`hashes`/`index` NULL for a list) |
| element | 16-byte tagged value, **no stamped kind**: `MAKE_LIST`'s arg is a bare count, a comprehension's collector gets 0 (`compiler.c:2976`, `:3016`) | 8-byte slot, meaning fixed by the static type at each use: int/bool/enum/char direct, float its IEEE bits, every by-pointer kind its pointer, sum/protocol a `velo_cgproto` cell, NULL = None (`ct_slot_storable`) — ONE layout for every `List[T]` (`CT_LIST_I64`), `List[str]` included |
| tuple | the SAME runtime object (`compiler.c:2971`: "a tuple is a runtime list") | uniform: a list; heterogeneous: an arena C struct copied by value |
| growth | `realloc` (glibc `mremap`s a large block in place; old freed) | arena new + copy, the old array ABANDONED until the arena dies |
| `==` | `value_equal` by tag | `velo_cglist_i64_eq` (bits) / its str and f64 siblings, kind-dispatched |
| allocator OOM | `false` -> the arm's fault | `velo_cgalloc` -> `cgrt.h` latch, `_Exit` unbound (the §8 item-3 trap) |

The element read/write surface on the VM (every list `->items[`, plus the
creators that must stamp):

- `vm_ops_list.inc` 13 (`MAKE_LIST`, `LIST_POP`, `FOR_ITER`, `INDEX`,
  `SLICE`, `SET_INDEX`, the length-pattern test, `IN`); `vm_ops_str.inc`
  (`bytes(xs)`); `vm_ops_keyed.inc` (`set(xs)`); `vm_ops_io.inc:51`
  (`lines`).
- `vm.c`: deepcopy `:1843`/`:1860`, `value_equal` `:2510`, the three
  generator collectors — `gen_collect_into` `:2850`/`:2861` (serves
  `GEN_COLLECT` AND `CALL_METHOD`'s runtime-dispatched generator branch) and
  the spawned child's `gen_acc` (`vm_ops_async.inc:295`, appended at
  `vm.c:5406`) — and `main`'s argv `:5998`/`:6006`. `*args` is a
  `MAKE_LIST` (`compiler.c:1340`).
- `native.c`: `nat_append` `:709` (the `append` builtin, `l8`'s hot path,
  through `velo_lang_list_append`), `len`, `join`, the render walk, and the
  six `velo_lang_build_*` producers (`split`/`splitlines`/`lines`/`chars`/
  `keys()`/`values()`).
- Boundaries: `extern_ffi.c` 4 (`List[str]` -> `char **`, `List[u8]` ->
  `uint8_t *`, a tuple return, and the `Emit` `(Chan[T], T)` pair read by
  fixed tag `:1025` — a heterogeneous tuple, S3b's); `exportvalue.c` 3 + the
  producer `:1086`; `ast_roundtrip.c:1036`; `astvalue.c` 27 (the macro
  layer's `List[Field]`/`List[Expr]`).
- Tests poking list internals: `test_lang_astvalue.c`,
  `test_lang_pool_rewind.c`, `test_lang_astexport.c`.

`sorted` is velo code (`stdlib/sort.velo`) over those ops and needs no
edit. The debugger/DAP render through `render_rec`.

### 12.2 Measurements (peak RSS, wall clock)

| program | VM | native |
|---|---|---|
| baseline (the loops, no list) | 10.5 MB, 0.30 s | 1.7 MB |
| `li`: one 1M `List[int]` by `append`, index-summed, iterated | 24.6 MB, 0.86 s | 17.4 MB |
| `lf`: the same, `List[float]` | 25.0 MB, 0.86 s | 17.6 MB |
| `l8`: eight 1M `List[int]` alive at once (`List[List[int]]`) | 134 MB, 2.47 s | 129.5 MB |
| `l8f`: the same, `List[float]` | 133 MB, 2.5 s | 129.7 MB |
| `ls8`: one 1M list + eight exact-size slice copies `xs[0:1000000]` | 150.6 MB | 80.6 MB |

What they say: (1) **an EXACT-size body halves** (16 -> 8 B/element).
(2) **An APPEND-grown body does NOT shrink under native's growth model**:
native pays 8 B x final cap PLUS ~the same again in abandoned arrays, so
`l8` is 129.5 MB natively vs the VM's 134 — the VM's `realloc` at 16 B and
native's abandon-in-arena at 8 B cost the same. The win for the common case
(a list built by `append`/comprehension) exists only if the VM keeps FREEING
its old array (DEC-412-S3-3). (3) Time is interpreter dispatch (0.56 s over
baseline for 1M appends + 2M reads); a slot store is a field write, so the
claim is "no slower", as S1's.

### 12.3 The design

**The VM list object embeds native's body and stamps its element kind** —
S2b's dict-value column, applied to a list:

```c
struct velo_lang_list {
    const void *owner;          /* unchanged: object.h prefix               */
    velo_lang_type_kind_t elem_kind;      /* the stamp (one kind)           */
    const velo_lang_type_kind_t *kinds; /* heterogeneous TUPLE: per-position
                                     kinds (DEC-412-S3-4), else NULL */
    velo_list_i64 body;         /* native's layout, verbatim                */
    velo_arena_t *cells;        /* lazily made, only a cell-kinded list     */
};
```

- **One slot codec for both value columns.** S2b's value codec —
  `velo_lang_dict_slot_value` (load), `dict_value_slot` (store),
  `velo_lang_dict_value_is_cell` — is renamed `velo_lang_slot_load` /
  `_store` / `_is_cell` and called by the dict value column and the list
  body alike; §11's census table IS the list's table, row for row (int/enum/
  char/bool direct, float via `velo_cg_f64_to_slot`, pointers bare,
  sum/protocol/error-union/`@extern`/ANY/VAR a `{tag, obj}` cell). **Slot 0
  loads as None for every POINTER and CELL kind; the cell arm NULL-checks**
  (native's NULL cgproto; amended by S3c-1, §15: a scalar kind's zero slot
  is its zero value -- 0, 0.0, False -- so S3c-2 must check that no reader
  of a pre-sized INT/FLOAT/BOOL list sees an unwritten slot, which reads
  as None today) — a list, unlike a dict, exposes unwritten slots (pre-sized
  producers, a partly built list on an error path). The KEY codec
  (`velo_lang_keyed_slot`/`_value`, `dict.h`) stays separate: keys are the
  cell-free subset and its ANY arm reads back as an int, a different rule
  for a different column.
- **The stamp is the OBJECT's, read at every load and store**
  (DEC-412-S3-2). `MAKE_LIST` packs count + kind (`VELO_CONTAINER_ARG`; a
  literal over 2^24-1 elements becomes a loud VM compile error — `MAKE_SET`,
  `compiler.c:2997`, silently truncates there today and gets the same check
  in S3a); the comprehension collector packs its kind; every runtime
  producer stamps what it builds (`split` STRING, `chars` CHAR, `keys()` the
  key kind, `*args` the annotation, extern/export/astvalue their declared
  element); the compiler records a generator's YIELD element kind on its
  chunk (beside `is_generator`) and all three collectors stamp from the
  callee's chunk — the runtime-dispatched method branch knows the callee
  only at run time. Deepcopy/CoW/slice carry the stamp. An unresolved VAR or
  a checker-less ANY stamps a cell — always correct, never a guess. Element
  access is `velo_lang_list_get(l, i)` / `_set` / `_append` (list.h); the
  field rename (`items` -> `body`) makes a missed site a compile error.
- **Cells are owned per list and replaced in place.** A replacing store
  into a cell slot OVERWRITES that list's own cell; cells are never shared
  between list objects (slice/copy/CoW/deepcopy mint fresh cells in the
  destination's arena). Safe because a load copies the 16-byte value out,
  so nothing aliases a cell. (S2b's dicts mint fresh on replace and lean on
  the iteration rewind; for a list, swaps, in-place sorts, heaps and
  `memo[i] = v` over `List[int | None]` are the hot path, so mint-fresh
  would leak 16 B per store until the list dies.) The first cell chunk is
  sized to `count x 16` (not `VELO_LANG_KEYED_ARENA_CHUNK`), so a small AST
  list does not pay a 256 B chunk. `velo_lang_list_pool_rewind`/`_free`
  finalise the cells arena with the list.
- **Shared code** (DEC-412-S3-3). The NON-ALLOCATING list core — bounds
  check, get, set, pop, kind-dispatched `eq` (floats as doubles: NaN != NaN,
  -0.0 == 0.0, as native's f64 sibling), the slice/copy walk INTO a
  caller-sized destination, the next-capacity rule — moves out of `cgobj.h`
  into `cgkeyed.h` (which already holds `velo_list_i64`, the f64 slot
  helpers and the header-weight allowlist entry; DEC-412-6's placement).
  Growth is each backend's thin wrapper over that core: native keeps
  `velo_cgalloc` from the task arena (emitted text unchanged), the VM
  `realloc`s and frees the old body as today. No allocator vtable inside a
  shared function, so DEC-412-4 (C)'s objection does not apply; what is
  shared is every line that decides an answer. (Keyed bodies keep growing
  INSIDE the shared code from their per-object arena: there growth and the
  index rebuild are one step. The asymmetry is intended.)
- **Boundaries.** Crossing (spawn/channel/await): deepcopy walks the body
  with the stamp — a scalar body is one `memcpy`. `@extern`: `List[u8]` and
  `List[str]` still marshal element-wise through the codec (a slot is not a
  `u8`); a returned tuple stamps the declared per-position kinds. `@export`
  mirror (`exportvalue.c`): element-wise through the codec; a scalar list
  whose mirror element is 8 bytes could hand the body over by `memcpy`
  later (an optimisation, not this family). Emitted C never sees a VM list:
  there is no other VM<->codegen edge, and `--emit-c` is unchanged.

### 12.4 Risks

1. **Store-time stamp/tag disagreement.** A bare store reads the payload by
   the STAMP (`.as.f` for a float list). A value whose tag is not
   admissible for the stamp — an int that missed `mark_widen` (§11's
   `1 if c else 2.5` join shape), a bool stored from an int — is silently
   garbage after the flip, where today the tagged column hides it.
   Mitigation (DEC-412-S3-5): a Debug-only assert `tag ∈ admissible(stamp)`
   (the codec table's own column: ENUM/CHAR stamp admits INT, a nullable
   STRUCT admits NONE, BYTES admits STRING, TUPLE admits LIST, ANY/VAR admit
   anything) at every bare store, run over the corpus in S3a; the §11 join
   hole is an S3a EXIT CRITERION, fixed before S3c.
2. **A missed stamp is invisible.** Cells are the always-correct fallback,
   so a producer that forgets to stamp costs only memory (the §12.5
   stamp-dropped plant shows it). S3a's proof therefore includes a CELL
   CENSUS: over the corpus, lists stamped ANY/VAR outside generic-struct
   method bodies and the checker-less path — expected 0, each hit a stamp
   bug (likeliest source: an empty literal whose element type is inferred
   late).
3. **Aliasing and `mut` params.** Unchanged in kind: a list is still one
   pool object borrowed by pointer; growth moves `body.velo__items` exactly
   as `realloc` moves `items` today, and no site caches the array across a
   call (FOR_ITER re-reads per step). CoW of a foreign list copies body +
   stamp + fresh cells together.
4. **Generic paths.** Generic tasks are monomorphized in the front end
   (`compiler.c:1413`); a generic STRUCT method's unresolved `List[T]` stamps
   VAR -> cells, and the object stamp (not the site) decides every later
   load, so a cell list read at a concrete site is still right.
5. **Sum/protocol elements** (`List[Shape]`, every `astvalue` `List[Expr]`):
   8 B slot + 16 B cell per element, plus one `velo_arena_t` and a first
   chunk sized to the list per cell-kinded list. The macro layer's AST lists
   get heavier; it runs at expansion time only.
6. **Small lists and tuples.** The object grows 32 -> 80 B (the verbatim
   `velo_list_i64` carries two unused keyed columns). A 2-tuple goes from
   32 + 32 to 80 + 16 B (+32 MB per million, before malloc overhead) —
   which is why heterogeneous tuples must not become cells (DEC-412-S3-4),
   and why the RSS rows include a pair-heavy program.
7. **`value_tag_reads` / VM de-box.** The flip REMOVES tag reads
   (`value_equal`'s list arm, `IN`'s bool normalisation, `join`'s STRING
   check, `exportvalue`'s element tags, `extern_ffi`'s `Emit` pair) and adds
   none outside the codec's cell arm; `vm-debox-design.md` S5 is this family
   verbatim.

### 12.5 Proof plan (as S2b)

VM output byte-identical, base vs head, on the deterministic corpus (the
S2b corpus regenerated: every `tests/lang_cases` block, examples, apps-velo,
modules, tests/rss, tests/system/scripts, tests/latency — ~5240 programs,
nondeterministic ones set aside by a base-vs-base rerun); `--emit-c`
byte-identical on ALL of them (the native wrappers keep their names); the
Debug admissibility assert silent and the cell census 0 over the same
corpus; `parity.sh` + `parity-asan.sh` on every new shape; the VM under ASan
on the cell and tuple shapes. Pins: a `list_slots` codegen-parity case
(every element kind, -0.0/inf/NaN, `==` on float lists incl. NaN, slices,
`in`, `pop`, crossings, `bytes(xs)`, `set(xs)`, `join`, generator
collection); a VM-only `list_cells_vm` (nullable struct, sum with None, an
unwritten/None cell slot loaded, generic-struct `List[T]`, heterogeneous
tuples through eq/crossing/export); a bytecode stamp pin (`MAKE_LIST`'s
kind); codec unit tests shared with the dict column. RSS rows:
`list_slots_1m` (the `l8` shape, cap ~100 MB — below the abandon model's
129.5 MB and today's 134, above the expected ~78); `list_cell_replace_loop`
(1M replacing stores into a 1k-element `List[int | None]`, cap baseline +
a few MB); `tuple_pairs` (a regression cap on 2-tuples). Plants: float
converted not reinterpreted; stamp dropped (only the stamp pin and the cell
census fail, by design); growth switched to abandon (`list_slots_1m`
bites); mint-fresh-on-replace restored (`list_cell_replace_loop` bites);
tuple descriptor dropped (the census and `tuple_pairs` bite); the assert
planted against a known-unwidened store.

### 12.6 Slice plan (one lane each)

| slice | scope | size | proof |
|---|---|---|---|
| **S3a** | accessors + stamps, column unchanged (the object gains `elem_kind`, 32 -> 40 B): `velo_lang_list_get/_set/_append`, every §12.1 site and the three tests routed through them, every producer stamped incl. the generator yield kind, `MAKE_LIST`/comprehension packing + the `MAKE_SET` count check, the Debug admissibility assert, the cell census; the §11 join hole fixed | 1 session, ~700 lines | corpus identical; assert silent; census 0; stamp pin |
| **S3b** | tuple descriptors (if DEC-412-S3-4 (b)): a `MAKE_TUPLE` op whose arg indexes a compiler-interned, program-lifetime kind array (the 8-bit kind field cannot carry one); extern returns build theirs from the extern desc; `Emit`'s pair read re-pointed | 1 session, ~350 lines | corpus identical; descriptor pin |
| **S3c** | the flip: `body` is `velo_list_i64`, the shared slot codec (dict column re-pointed), per-list cells replaced in place, the non-allocating core into `cgkeyed.h`, the VM realloc wrapper | 1–2 sessions, ~900 lines | §12.5 in full, RSS rows, plants |

Expected after S3c (8 B x 2^20 cap x lists + 10.5 MB baseline + the last
growth's transient): `l8` 134 -> ~78 MB, `ls8` 151 -> ~85 MB; time within
noise.

### 12.7 DEC list (family 2)

**DEC-412-S3-1 — Scope.** (a) EVERY list and tuple takes slots by §11's
slot rule (scalars bare, pointers bare incl. `str`, sum/protocol cells); one
body shape; (b) scalar lists only (`int`/`float`/`bool`/`enum`/`char`),
everything else keeps the 16-byte column — two body shapes picked by the
stamp at every site, the shape DEC-412-7 rejected for keys; (c) scalars +
`str`. *Recommendation: **(a)**: the codec already exists (S2b), a pointer
slot needs no string convergence, and (b) doubles every site instead of
converting it.*

**DEC-412-S3-2 — Where a load learns the kind.** (a) the OBJECT's stamp,
read at every load/store (S2b's model); (b) per-site typed opcodes
(`LIST_GET_I64`/`_F64`, native's model) — no stamp read, but a generic or
checker-less site has no kind and the generic paths (`value_equal`,
deepcopy, export) still need the object's. *Recommendation: **(a)**; typed
opcodes are the slot-shrink work (`vm-debox-design.md` S4+) and build on
it.*

**DEC-412-S3-3 — Growth storage. AMENDS the accepted DEC-412-4** (its
clause "migrating to (a) when family 2 lands a converged list body"). (a) a
per-list private arena, old arrays abandoned (native's model; DEC-412-4
(B)) — §12.2 shows NO peak-RSS win for an append-built list; (b) DEC-412-4
(A)'s per-run value arena, scope-marked — the same abandon cost,
accumulated across lists until a rewind, a regression for long loops that
are not rewind-eligible; (c) a shared NON-allocating core with a thin
per-backend grow wrapper (VM `realloc`/free, native task arena).
*Recommendation: **(c)** — a re-ruling, not a fresh one: for lists
neither arena model delivers the 8 B/element. Native's own 2x growth
garbage is a separate native issue (to file).*

**DEC-412-S3-4 — Heterogeneous tuples** (one runtime object with lists
today). The checker already restricts them — a constant index only, no
`for … in` ("requires a uniform sequence"), no slicing, no `in` — so every
ELEMENT load site knows its position's kind statically; only the generic
paths (`value_equal`, deepcopy without a type, export, astvalue) need
object-carried kinds. (a) stamp ANY: every element a cell — a 2-tuple
~64 -> ~400 B with its cell arena; (b) a compiler-interned per-position
kind array on the object (`kinds`), each position a bare slot by its own
kind, a sum position a cell — native's per-position typing, one source for
the load sites and the generic paths; (c) split tuples into their own object
kind and opcode family (largest; touches every tuple site); (d) the kind
per site in a constant-index `INDEX` arg, with the descriptor kept only for
the generic paths. *Recommendation: **(b)**, as S3b, landed BEFORE the flip
so no tuple ever rides cells; (d) needs (b)'s descriptor anyway and adds a
second source of the same fact.*

**DEC-412-S3-5 — A store whose tag is not admissible for the stamp.** (a) a
Debug-only `tag ∈ admissible(stamp)` assert at every bare store, run over
the corpus in S3a, each hit a checker/`mark_widen` fix before S3c; (b)
store by the VALUE's tag instead of the stamp (keeps hidden holes hidden;
adds a tag read per store); (c) nothing. *Recommendation: **(a)** —
`vm-debox-design.md` §7's float-tag risk, turned into a corpus-wide check
before it can bite.*

**DEC-412-S3-6 — The cut.** (a) S3a / S3b / S3c as §12.6, each corpus-
proved; (b) one slice. *Recommendation: **(a)**: S3a and S3b change no
output by construction, so the risky slice (S3c) is a field swap behind a
finished accessor layer — the S2b shape.*

---

## 13. S3a as landed: accessors and stamps (2026-10-13)

**What changed (no output change by construction, except at the literal
cap).** A list or set literal over `VELO_CONTAINER_MAX_COUNT` (2^24-1)
elements is now a VM compile error (pin
`test_vm_literal_count_cap_is_a_compile_error`): a set literal was silently
truncated before (#503); a list literal was not -- native accepts both, a
rejection asymmetry, as S2b's dicts. `struct velo_lang_list`
gains `elem_kind` (32 -> 40 B); its column is renamed `items` -> `elems`
so a site that bypasses the accessors is a compile error, and every §12.1
site (plus `test_lang_astexport.c`, `test_lang_pool_rewind.c`,
`test_lang_astvalue.c`) goes through `velo_lang_list_get` / `_set` /
`_append` (list.h; `get`/`set` static inline). `velo_lang_list_new` takes
the stamp, so a producer that forgets it does not compile.

**The stamps.** The compiler's `list_elem_kind` (the dict value column's
`dict_value_kind` over `List[T]`'s T; a fallible `List[T] ! E` reads its
ok type; a heterogeneous tuple ANY until S3b): `MAKE_LIST` for a literal,
a uniform tuple, a list comprehension's collector, and a `*args` pack
(`vararg_elem_kind`, the callee's annotation unresolved, as
`kwargs_value_kind`). A generator chunk records `gen_elem_kind`; all three
collectors (`gen_collect_into` for `GEN_COLLECT` and the runtime-dispatched
method branch, and a spawned generator child's `gen_acc`) stamp from the
CALLEE's chunk. Runtime producers: `split`/`splitlines`/`lines` STRING,
`chars` CHAR, `keys()`/`values()` the dict's own key/value stamps, `main`'s
argv STRING, astvalue's curated lists SUM (`List[Expr]`/`List[Stmt]`) or
STRUCT (every other curated list), exportvalue by the mirror's element kind,
an `@extern` `Out[T]` tuple ANY (S3b). Slice and deepcopy/CoW carry the
source's stamp.

**Census hits fixed first (each was ANY where a type existed):**
- an empty-list DEFAULT (`pos: List[SourcePos] = []` -- 27 of ast.velo's
  fields, `http.velo`'s `chunks_bytes`) was checked without an expectation,
  so its node typed `List` with no element: `type_empty_list_default`
  records the declared type on it (fields and parameters). `--emit-c` is
  unchanged by it.
- a generator METHOD's decl carried no type (only tasks recorded theirs),
  so its collectors stamped ANY: `check_method` records the declared
  `List[T]` as `check_task` does. `--emit-c` unchanged.
- astvalue's function-type `Type` shared ONE empty list across `extents`
  (`List[Expr]`) and `errors`/`qualifier` (`List[Type]`): three lists now,
  each with its own stamp (the shared one also aliased three mutable
  fields).

**What is left in the census (expected):** 151 heterogeneous-tuple literal
sites in 77 programs (S3b's descriptor replaces their ANY) and 6
unconstrained empty literals in 3 programs (`len([])`, `for v in []`,
`bytes([])` -- nothing can store into them). Zero VAR stamps (no generic
struct method in the corpus builds a `List[T]`).

**§11's known hole** (`1 if c else 2.5` unwidened) was already fixed by
gitea #471 (`cond_expr_join`'s `mark_widen`, 42a68c27) before this slice;
the admissibility check confirms it over the corpus (plant D below).

**Proof.** Corpus regenerated (every `tests/lang_cases` block, examples,
apps-velo, modules, tests/rss, tests/system/scripts, tests/latency: 5427
programs), Debug, base `5b9a456a` vs head: VM stdout + exit status + stderr
identical except 21 programs nondeterministic by a base-vs-base rerun
(watchdog timings, clocks, cwd) and one stderr log line carrying an
`astvalue.c` source line number; `--emit-c` byte-identical on all 5427; the
Debug admissibility check silent on all 5427; the VM under ASan clean on the
3071 list-touching programs. Pins: `test_vm_make_list_stamps_elem_kind`
(case `list_elem_kind_stamps`: every MAKE_LIST kind and count incl. both
empty defaults, a generator task's and a generator method's
`gen_elem_kind`), `test_vm_list_producers_stamp_elem_kind`,
`test_vm_slot_admits_table`.

**Plants (each bites).** A: the literal stamp dropped (ANY) -- only the
stamp pin fails, output unchanged (by design). B: `gen_elem_kind` dropped --
the stamp pin fails. C: `type_empty_list_default` a no-op -- the stamp pin
fails (the field default reads ANY). D: `cond_expr_join`'s `mark_widen`
removed -- the Debug check aborts on `[1 if c else 2.5, 3.0]` (the hole it
exists to catch). E: the generator-method record removed -- the stamp pin
fails.

---

## 14. S3b as landed: per-position tuple descriptors (2026-10-13)

**DEC-412-S3-4 RULED (b) by the user**: a heterogeneous tuple carries a
per-position kind descriptor, landed before the flip. Storage is unchanged
(16-byte values), so no output changes by construction.

**The object.** `struct velo_lang_list` gains `const velo_lang_type_kind_t
*kinds` (40 -> 48 B): NULL for every list and uniform tuple; for a
heterogeneous tuple, position i is stored by `kinds[i]` and `elem_kind` is
ANY (there is no uniform element). The array is BORROWED and
program-lifetime, never owned by the list. `velo_lang_list_slot_kind(l, i)`
is the one reader of the two stamps (S3c's loads read it); the Debug
admissibility check (`velo_lang_list_check_store`, now given the index) runs
per position. Constructors: `velo_lang_tuple_new(pool, n, kinds)` and
`velo_lang_list_new_like(pool, n, src)` (both stamps; deepcopy/CoW use it).
A slice keeps the S3a behaviour (the source's `elem_kind`): the checker
refuses slicing a heterogeneous tuple, and its ANY would be a cell anyway.

**The producers.**
- A literal whose static type is a heterogeneous `TUPLE` (`elem == NULL`,
  `nelems ==` the literal's arity) compiles to the new opcode `MAKE_TUPLE`
  (containers family, after `MAKE_LIST`; `BREAK` 148 -> 149). Its arg is
  `VELO_TUPLE_ARG(offset, arity)` (12-bit arity, 20-bit offset) into the
  chunk's `tuple_kinds` table, which `intern_tuple_kinds` fills: each
  position's kind by `list_elem_kind`'s rule (`dict_value_kind`, generic
  bindings resolved -- an unresolved var stays VAR, a cell), identical runs
  shared within a chunk. The table is complete before the chunk runs and
  freed with the program, so a borrowed pointer cannot dangle. A literal
  whose arity or offset would not fit falls back to S3a's `MAKE_LIST`
  stamped ANY (correct, never a truncation; no corpus program reaches it).
- An `@extern` `Out[T]` result tuple borrows its descriptor's
  `ret_tuple_kinds`, filled at compile time by
  `velo_lang_extern_result_kinds_finish` from the boundary ctypes in the
  order the call assembles the tuple (the C result unless void, then each
  out): an int width INT, f32/f64 FLOAT, bool BOOL, str STRING, a by-value
  struct STRUCT, an opaque handle ANY (a `VELO_LANG_EXTERN` value rides a
  cell -- S2b's rule).
- The `Emit` argument's `(Chan[T], T)` pair is a tuple literal, so it is a
  `MAKE_TUPLE`; its two reads in `extern_ffi.c` are by position.

**For S3c.** Runtime producers that build tuples without a descriptor keep
`kinds == NULL` (elem ANY: cells, correct), and a literal's descriptor
follows the LITERAL's own type, which can be narrower than the binding's
(`(Square(3), 4)` bound to `Tuple[Shape, int]` stamps STRUCT, not SUM): S3c
must load by the runtime descriptor (`velo_lang_list_slot_kind`), never by
the reader's static type.

**Proof.** Corpus regenerated (5441 programs: every `tests/lang_cases`
block, examples, apps-velo, modules, tests/rss, tests/system/scripts,
tests/latency), Debug, base `b039ec4f` vs head: VM stdout + exit status +
stderr identical except 20 programs nondeterministic by a base-vs-base rerun
and one more whose only difference is a watchdog overrun's millisecond
count (216 vs 220 ms); `--emit-c` byte-identical on all 5441; the Debug
check silent on all 5441. **Census** (an instrumented copy, not checked
in): 152 `MAKE_TUPLE` literal sites in 78 programs (S3a counted 151 on its
older tree), 0 heterogeneous tuples left on `MAKE_LIST`; the only cell
POSITIONS are `@extern` handles, by design -- one literal
(`tuple_holds_extern_handle`) and the `Out[handle]` results of 6 programs
(`sqlite3.velo`, `extern_out*`, `extern_bool_out`); the 6 unconstrained
empty literals of §13 remain. The VM under ASan on the 87 tuple- or
census-touching programs: no ASan error; the only LSan reports are inside
foreign libraries reached through libffi (GTK/GLib/the extern test
fixtures), none in velo frames. Pins: `test_vm_make_tuple_stamps_position_kinds`
(case `vm/tuple_position_kinds`: every descriptor, interning, a uniform
tuple staying `MAKE_LIST`, a generic clone's resolved position),
`test_vm_tuple_kinds_carried` (`slot_kind`, `new_like`, the extern result
descriptor), the codegen-parity case `tuple_position_slots` (every position
kind native lowers, `-0.0`/inf, `==`, destructuring, a spawn crossing;
`parity.sh` and `parity-asan.sh` clean).

**Plants (each bites).** A: `intern_tuple_kinds` always declines (every
tuple back on `MAKE_LIST` ANY) -- both stamp pins fail, output unchanged (by
design). B: the descriptor written reversed -- the Debug check aborts on
`(1, "one")` ("element 1 stamped kind 1 stored a value tagged 7"). C: an
extern f64 out mapped to INT -- `test_vm_tuple_kinds_carried` fails and the
Debug check aborts on `examples/extern_out.velo`.

---

## 15. S3c-1 as landed: the shared slot codec and the list core (2026-10-14)

The user split S3c (2026-10-14): **S3c-1** is the mechanical half, no layout
change; **S3c-2** is the flip. Nothing here changes what any program prints
or what `--emit-c` writes.

**The shared value slot codec** (§12.3's rename). S2b's dict-only codec moved
out of `dict.{h,c}` into its own VM-side home, `include/velo/lang/slot.h` +
`src/velo/lang/slot.c` (includes `arena.h`, `type.h`, `value.h`; `slot.c` adds
`cgkeyed.h` for the float rule), so a list body can include it without
including the dict:

| S2b name | S3c-1 name |
|---|---|
| `velo_lang_dict_slot_value` (load) | `velo_lang_slot_load(slot, kind)` |
| `dict.c`'s static `dict_value_slot(dict, v, &out)` (store) | `velo_lang_slot_store(cells, kind, v, &out)` -- the arena a cell is minted in is a parameter |
| `velo_lang_dict_value_is_cell` | `velo_lang_slot_is_cell` |
| `velo_lang_slot_admits` (S3a, in `list.{h,c}`) | unchanged name, moved beside the codec |

The dict value column calls the store with its own arena and value stamp,
and `velo_lang_dict_value_at` loads through `velo_lang_slot_load`. The Debug
admissibility abort now says "a value slot stamped kind ..." (it was "a dict
value ..."). The KEY codec (`velo_lang_keyed_slot`/`_value`, `dict.h`) stays
separate, as §12.3 says.

**Slot 0 is None for a pointer or cell kind** (§12.3). The cell arm
NULL-checks; a pointer kind's zero slot loads as None (before, only STRUCT
did, and a cell kind dereferenced it). A scalar kind's zero slot is its zero
value (0, False, 0.0). §12.3 says "every kind", but an int slot of 0 is the
int 0, so the rule can only cover the kinds whose slot is a pointer. For a dict this changes
nothing: it never exposes an unwritten slot, and the Debug check refuses a
None stored into a non-struct pointer slot. Pin `test_slot_zero_loads_none`
(`test_lang_keyed_counts`). The store still mints a FRESH cell on every
store (S2b's dict rule); per-list in-place cell replacement is S3c-2's.

**The non-allocating list core into `cgkeyed.h`** (DEC-412-S3-3), between
the float slot helpers and the keyed library, fault-free (a miss returns
false and the caller raises it in its own contract, DEC-412-13):
`velo_cglist_next_cap` (4, then doubling -- also the keyed append's rule),
`velo_cglist_index` (the Python index rule), `velo_cglist_get_slot` /
`_set_slot` / `_pop_slot`, `velo_cglist_slots_eq` (raw slot), 
`velo_cglist_f64_slots_eq` (IEEE: NaN != NaN, -0.0 == 0.0), and
`velo_cglist_walk` (the slice/copy walk into a caller-sized destination).
`cgobj.h`'s `velo_cglist_i64_new`/`_get`/`_pop`/`_append`/`_slice_step`/
`_eq` and `velo_cglist_f64_eq` are now thin wrappers that add the
`velo_cgfault_kind` latch and `velo_cgalloc`. The VM list's `append` takes
its growth capacity from `velo_cglist_next_cap` (same 4-then-double rule as
before). `--emit-c` is byte-identical because emitted C only calls these
helpers by name and `#include`s `cgobj.h` (include, not expand). Native
`xs[i] = v` is still emitted inline (`codegen_stmt_lower.c`), so
`velo_cglist_set_slot` has no native caller. Moving that to the helper would
change emitted text, so S3c-2 (or never) does it.

**Proof.** Corpus (every `@case` of `tests/lang_cases` incl. `codegen/`,
extracted per block, plus examples, apps-velo, modules, tests/rss,
tests/system/scripts, tests/latency: 5497 programs), Debug, base `6eeef2e4`
vs head, every program run by both binaries from the same paths: VM stdout
+ exit status + stderr (timestamps and the build-root path normalised)
identical except 21 programs, all 21 nondeterministic by a base-vs-base
rerun; `--emit-c` output and exit status identical on all 5497 (3788 emit
C; the rest are modules, error cases and declines), the one stderr
difference being a log line's timestamp and build path. `parity.sh` and
`parity-asan.sh` were clean on 25 list/dict-value/slice/tuple cases (incl.
`dict_value_slots`, `tuple_position_slots`, `list_pop_*`, `list_index_*`, a
`[-0.0] == [0.0]` float list). The VM under ASan was clean on those plus the
`dict_` VM cases (30).

**Plants (each bites).** S2b's plant A on the renamed store (a float slot converted
instead of reinterpreted): `test_dict_float_values_are_their_bits` fails, and
`{1: 2.5}[1]` prints `1e-323` on the VM. A new plant on the core: `velo_cglist_f64_slots_eq`
compares raw bits. `parity.sh` then reports DIVERGE on `[-0.0, 1.5] == [0.0, 1.5]`
(native False, VM True).

**For S3c-2 (the flip), starting from here:** swap `velo_lang_list::elems`
(16-byte values) for an embedded `velo_list_i64 body` plus a lazily made
`velo_arena_t *cells`. Rewrite `velo_lang_list_get`/`_set`/`_append` (`list.h`/`list.c`,
the only readers since S3a) as `velo_lang_slot_load`/`_store` over
`velo_lang_list_slot_kind(l, i)`. Give the store an in-place
cell-REPLACE arm for lists (§12.3: overwrite the slot's existing cell
instead of minting). Use `velo_cglist_*` for bounds, pop, eq and walk, and grow by
`realloc` to `velo_cglist_next_cap`. Then run §12.5's proof, the RSS rows
(`l8`/`ls8`) and the plants.

---

## 16. S3c-2 as landed: the flip (2026-10-14)

**The object** (§12.3's struct, 48 -> 80 B): `owner`, `elem_kind`, `kinds`,
`velo_list_i64 body` (native's layout verbatim; `velo__len`/`velo__cap` are
the count and capacity, the keyed columns stay NULL) and `velo_arena_t
*cells`. The old column and its `count`/`cap` fields are gone, so a site
that bypasses the accessors does not compile. `velo_lang_list_len` reads the
length; `velo_lang_list_get` is `velo_lang_slot_load(slot,
velo_lang_list_slot_kind(l, i))` (the RUNTIME stamp, §14's note); `_set`,
`_append`, `_pop` (`velo_cglist_pop_slot`), `_copy_into` (the slice/copy:
`velo_cglist_walk` for a bare body, element-wise into the destination's own
cells otherwise) live in `list.c`. Growth reallocs to `velo_cglist_next_cap`
and frees the old body (DEC-412-S3-3 (c)).

**Cells, as implemented.** §12.3 says "a replacing store overwrites that
list's own cell"; the implementation makes it total. **The cell invariant**
(`list.h`): every cell-kinded slot in `[0, len)` points to a DISTINCT cell of
this list, minted (holding None) by the constructor -- `list_new`,
`tuple_new`, `new_like`, for the cell positions only -- or by `append`, so
`velo_lang_list_set` always overwrites in place (list.c, the {tag, obj}
pair copied whole) and can neither allocate nor fail; its callers are unchanged. A
`pop` leaves its cell in the vacated slot as a dead cell the next `append`
reuses; a cell body's new tail is zeroed on growth. Cells are never shared:
a slice, deepcopy or CoW copy owns the cells its constructor minted. The
`cells` arena is made only when a cell position exists; a constructor's
chunk is sized to its cells (16 B each), and an append that mints a cell
sizes any NEW chunk to the body's remaining capacity, so an append-built
cell list's chunks double with its body (one chunk per element was the
review's blocker: 1M appends into a `List[Shape]` peaked at 79.9 MB vs the
base's 24.9; now RSS row `list_cell_append_1m`). The arena is finalised
with the list (`pool_rewind`/`_free`).
The dict keeps S2b's mint-fresh store.

**DEC-412-S3c-1 RULED (user, 2026-10-14): accepted.** An unwritten slot of
a pre-sized `INT`/`FLOAT`/`BOOL` (and `ENUM`/`CHAR`) list loads as 0 / 0.0 /
False; pointer and cell kinds load None (a cell slot holds a None cell).
**No program can observe it**: every pre-sized producer fills every slot
before the list is reachable -- `MAKE_LIST`/`MAKE_TUPLE` (from the stack),
the slice (`copy_into`), deepcopy/CoW (every element, or the copy fails),
`split`/`splitlines`/`lines` (counted, then filled), `chars` (UTF-8
validated and counted first), `keys()`/`values()` (the dict's count),
`main`'s argv, an `@extern` result tuple, and exportvalue's list from a
mirror (fills or fails the conversion); every astvalue list is
STRUCT/SUM-stamped (None, as before). A failing producer drops its partly
built list. Pin: `test_list_presized_unwritten_slots_load_zero`.

**Tag reads retired** (§12.4 item 7): `value_equal`'s list arm (one uniform
scalar stamp on both sides: `velo_lang_list_scalar_eq` over
`velo_cglist_slots_eq` / `_f64_slots_eq`; element-wise otherwise);
`OP_IN`'s per-element bool normalisation (`velo_lang_list_scalar_contains`:
an int/enum/char/bool body by the raw slot, a float body by IEEE value, a
str/bytes body by bytes; only an ANY/cell list, e.g. an unconstrained `[]`,
scans by tag); `join`'s per-element STRING check (a STRING stamp refuses
only an unwritten slot); exportvalue's element tags (`ev_value_tag`: a
scalar stamp fixes the tag). `extern_ffi`'s `Emit` pair was already read by
position (S3b). New shared core in `cgkeyed.h`: `velo_cglist_contains_slot`
and `velo_cglist_f64_contains`; `cgobj.h`'s `velo_cgset_contains` /
`_f64_contains` are now wrappers (emitted text unchanged).

**A divergence fixed on the way.** The VM's `in` over a list compared ints
as doubles (`2**53 + 1 in [2**53]` was True on the VM, False natively); the
slot compare is exact, and the ANY fallback now compares two ints exactly
too. Pinned in `list_slots`.

**Proof.** Corpus (every `@case` of `tests/lang_cases` incl. `codegen/`,
extracted per block, plus examples, apps-velo, modules, tests/rss,
tests/system/scripts, tests/latency: 5503 programs), Debug, base `4d48fbc9`
vs head, both binaries over the same paths: VM stdout + exit status +
normalised stderr identical except 20 programs, all among the 21 that
differ base vs base (watchdog overrun milliseconds, a `Date:` header, the
clock, the cwd); `--emit-c` output, stderr and exit status identical on all
5503 (3790 emit C). The Debug admissibility check printed nothing on any of
them. `parity.sh` over the 535 list/tuple/dict/slice/pop/index/
comprehension/sort/split/join/bytes/cell `codegen/` cases plus `list_slots`:
525 PARITY ok, 10 DECLINED (the cases named `*_declines` and
`mixed_list_no_common_type`, by design), and `dict_value_slots` reported
"both sides died (rc=127)" -- its `main` returns 1067417983, whose low byte
is 127, which `parity.sh` reads as a death on both sides; the ctest
`assert_codegen_value` pin compares it and passes (tooling false positive,
to file). `parity-asan.sh` over the same 536: 526 clean, the same 10 declined. The VM under ASan+LSan (`build-asan`) over the 1744 corpus programs that
touch a list or tuple, plus the two cell probes: no AddressSanitizer or
LeakSanitizer report.

**Memory and time** (Release, peak RSS by GNU time, desktop):

| row | base | head | native |
|---|---|---|---|
| `li` (one 1M `List[int]`) | 24.8 MB | 17.4 MB | 17.5 MB |
| `l8` (eight 1M lists alive) | 134.5 MB | 72.2 MB | 130.1 MB |
| `ls8` (1M + eight slice copies) | 150.0 MB | 79.9 MB | 80.5 MB |
| pairs (1M `(int, str)` alive) | 212.3 MB | 220.0 MB | -- |
| 1M appends into a `List[Shape]` | 24.9 MB | 33.2 MB | -- |

The pair row grows ~4% (the 80-byte object, §12.4 item 6); a sum-element
list grows by design (8 B slot + 16 B cell vs a 16-byte value, §12.4 item
5). Native's `l8`
is #502's growth peak, unchanged by this slice (its fix -- growing the
arena's last allocation in place -- needs a new arena primitive, not a
local change; #502 landed it, native `l8` is now 64.6 MB). `bench_lang_eval`, base vs head, best of two on a loaded
box: the list rows within noise (S1 `List[int]` 27.1 vs 28.1 ns/op at 1M;
bubblesort 498 vs 503 us; list ops 376 vs 382 us).

**Pins.** Unit (`test_lang_keyed_counts.c`): `test_list_body_is_native_slots`
(an int its value, a float its bits incl. -0.0/NaN/inf, a bool 0/1, no keyed
column, no cells, the growth rule), `test_list_presized_unwritten_slots_load_zero`
(DEC-412-S3c-1), `test_list_cell_replaced_in_place` (1000 stores, same cells,
arena unchanged; pop/append reuse; a copy's fresh cells),
`test_list_loads_by_runtime_descriptor`. VM: `test_vm_list_cells` (case
`vm/list_cells_vm`: replace loop, a slice untouched by a later store into
its source, pop/append, a nullable struct list, a generic `List[T]`, a
spawn crossing). Codegen parity: `list_slots` (every element kind, -0.0/
inf/NaN, `==`, slices, `in` incl. 2^53, `pop`, `join`, `bytes(xs)`, a
generator, a spawn crossing). RSS rows (`scoped_pools_rss`):
`list_slots_1m` (VM, cap 100 MB; Debug peak 71.5 MB, base 134 MB),
`list_cell_replace_loop` (VM, cap 20 MB; peak 10.3 MB),
`list_cell_append_1m` (VM, cap 40 MB; peak 33 MB), `tuple_pairs` (VM
and native, cap 64 MB; VM 51.8 MB, native 12.0 MB).

**Plants (each bites; a scratch copy, one at a time).**
- A, literal stamp dropped (`MAKE_LIST` stamps ANY): the stamp pins
  (`test_vm_make_list_stamps_elem_kind`, `..._tuple_...`) fail and
  `list_slots_1m` goes over its cap. Output changed only on `list_slots`'
  2^53 `in` row, through the ANY fallback's double compare -- which is how
  that fallback was found and made exact; with it, output is unchanged (by
  design).
- B, a float slot CONVERTED, not reinterpreted: 3 codec unit tests and 5
  VM tests fail; `[1.5, -0.0, 2.0]` prints `[5e-324, 0, 1e-323]`.
- C, a cell minted fresh on every store: `test_list_cell_replaced_in_place`
  fails and `list_cell_replace_loop` goes over its cap; output unchanged
  (by design).
- D, the wrong runtime descriptor (`velo_lang_list_get` reads `elem_kind`,
  ignoring a tuple's `kinds`): both unit binaries and the smoke programs
  SIGSEGV; `tuple_pairs` dies 139.
- E, growth switched to abandon (malloc + copy, old body leaked):
  `list_slots_1m` goes over its cap.
- G, the append path's chunk hint dropped (one arena chunk per appended
  cell, the review's blocker): `list_cell_append_1m` goes over its cap.
- F, the tuple descriptor dropped (`tuple_new` stamps ANY cells):
  `test_vm_tuple_kinds_carried` and `test_list_loads_by_runtime_descriptor`
  fail, `tuple_pairs` goes over its cap.

**For family 3 (strings, §6 item 3).** A `List[str]` slot is a pointer to a
`velo_lang_string`; natively it is a `velo_cgstr *`. Converging the two
string objects (`{bytes, len}` both; the VM's pool vs native's arena) makes
a str slot mean the same on both sides, unlocks str-keyed dicts on the
shared probe and lets `join`/`split`/`in` over `List[str]` share the core
(`velo_cgset_str_contains` is the native twin of the str arm of
`velo_lang_list_scalar_contains`). Left from family 2: tuples are still
the list object (80 B for a pair); `@export` could hand a scalar body over
by `memcpy`; the dict's value cells still mint fresh per store.
