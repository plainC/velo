<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Composite keys: tuples and optional scalars as Set elements / Dict keys (gitea #1834, #1830)

## Current state (2026-12-04)

Slice 1 (tuple keys, gitea #1834) built as below: the checker's
`tuple_key_ok`, the VM's composite rules (dict.c), and natively the
`CT_SET_STRUCT` / `CT_DICT_STRUCT` families named by the tuple
(codegen_composite_keyed.c). Slice 2 (OK-2, gitea #1830,
docs/optional-design.md 3h) built on the same representation: an
`int | None`, `bool | None`, `char | None` or `enum | None` key (VM key
kind `VELO_LT_OPTIONAL`, a two-slot key operand flagged by
`VELO_KEY_CELL_BIT`; natively the families named by the `velo_cgopt_<t>`
record, every key argument lowered to the record by `cg_seq_key`).
Crossings (gitea #1880): a composite-keyed Set / Dict crossing a task
(a spawn argument or result, a channel element, an ask or a reply, a
lambda's captures, a struct field, a nested container) or copied by
`.deepcopy()` goes through the minted copy generator
(codegen_copy.c): the flat keyed dup keeps the cached hashes, then every
key record is re-minted in the destination (`CP_SLOT_TUP`, a uniform
tuple's nested list, `CP_SLOT_OPT`; a Dict's keys first, then its
values); pins `tuple_keys_cross_edges`, `optional_scalar_keys_cross_edges`,
`*_cross_capture_field_nested`.
`popitem()` of a cell key or value (a tuple, an optional, a sum) lowers
natively (gitea #1935; an error-union position still declines). Residue:
natively a composite-keyed Dict whose VALUE is a struct does not cross.
Out of scope, unchanged: a `float` (or a tuple or optional
holding one) stays refused, a `P | None` over a struct stays refused (gitea
#1862), a tuple holding an optional position is refused naming the
position (`tuple_key_optional_refused`); a struct position inside a tuple
key is refused, and section 4 says how it is added later without a third
representation.

## 1. The rule

A COMPOSITE key is a key whose static type is built from other key types:
a tuple whose every position is a key, or an optional `T | None` whose `T`
is a scalar key. The checker admits it in `hashable_key_ok`
(typecheck_types_proto.c), recursively: `Tuple[...]` iff every position
is a key, `T | None` iff `T` is. Equality is structural: two tuples are
equal iff they have equal positions; None equals only None; a present
optional compares its payload. Hashes are not observable (iteration is
insertion order), so the backends agree on equality only.

## 2. One representation

A composite key's keyed SLOT is a POINTER to the immutable record that
holds the value, the same record a `List[K]` element of that type already
holds; the one exception is an optional's None, the 0 slot. No tag is
stored with it and nothing is boxed: the container's STATIC key type says
what the pointer points at, exactly as a struct key's pointer does today.

| key | VM slot | native slot |
|---|---|---|
| tuple (uniform or mixed, nested) | the tuple's `velo_lang_list *` (per-position kinds ride the list: `elem_kind` / `kinds`) | a uniform tuple's `velo_list_i64 *`; a mixed one's minted `velo_cgtup_<t>` record |
| `T \| None`, T int / bool / char / enum | 0 = None, else a `{tag, as}` cell minted in the container's arena | 0 = None, else a minted `velo_cgopt_<t>` record |

A lookup never mints: the query slot points at the operand (VM) or at a
stack record (native). An insert stores the slot of a record the container
can keep: a tuple is immutable and already a record, an optional's cell /
record is minted into the container's arena once the probe misses.

## 3. How a composite key hashes and compares

Both backends pass the shared probe (cgkeyed.h) one `velo_cgkeyed_ops`
record per composite key type; its hash and eq walk the key STRUCTURALLY,
position by position, down to the leaf rules the scalar keys already use
(`velo_cgkeyed_int_ops` for int / bool / enum / char, `velo_cgkeyed_str_ops`
for str / bytes, a NULL str for a `str | None`'s None).

- VM: the dict / set key kind is `VELO_LT_TUPLE` or `VELO_LT_OPTIONAL`, and
  `velo_lang_keyed_composite_ops` (dict.c) hands one record per kind: each
  reads what it needs off the slot itself (the tuple list's per-position
  kinds, the cell's tag), so no descriptor is stamped on the container
  beyond its key kind. An optional key operand is the two-slot cell on the
  operand stack (the op's arg carries `VELO_KEY_CELL_BIT`); the op keys by
  its address (`vm_key_slot`), and an insert that misses copies the cell
  into the container's arena (`velo_lang_keyed_slot_owned`), as do the bulk
  ops for every key they bring in.
- Native: a Set / Dict over a composite key IS `CT_SET_STRUCT` /
  `CT_DICT_STRUCT`: the struct-keyed families' names and parameter lists,
  the infix the tuple's C name (`keyed_helper_infix`), so every call site
  serves both. The key parameter is a mixed tuple's record by value (a
  probe passes its address; an insert that misses stores a minted copy) or
  a uniform tuple's list. Per key type `<tuple>___I___khash` / `keq` walk
  the slot to the leaf rules (`velo_cgkeyed_int_hash`,
  `velo_cgkeyed_str_hash` / `_eq`) and nested positions' own pairs, folded
  by `velo_cgkeyed_combine` as the VM's rules are. An optional key's
  family is named by its `velo_cgopt_<t>` record and takes the record by
  value; every key argument (a T, a None, an optional) is lowered to it
  (`cg_seq_key`, `keyed_arg_ctype` answers CT_OPTIONAL), a None probes with
  the 0 slot and an insert that misses keeps `<rec>___I___cell`'s copy.

## 4. A struct inside a composite key (later, not slice 1)

A struct position is one more LEAF of the same walk: on the VM the
composite record's ctx carries the executor's struct-dunder record and
the struct leaf calls it (as a struct key does today); natively the
generated tuple `hash` / `eq` call the struct's keyed trampolines, whose
ctx (the pool prefix) the composite helper family threads exactly as the
struct-keyed family does. Neither backend needs a third slot shape.
