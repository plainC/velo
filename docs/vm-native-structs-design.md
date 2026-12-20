<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Struct values share one layout on both backends -- design round (gitea #560, #412 family 4)

## Current state (2026-10-15): EPIC COMPLETE -- S1-S6 LANDED; NEXT in the family: the VM de-box (#72)

**What this was.** Family 4 of #412: the VM held a struct as a 32-byte
header plus a 16-byte tagged value per field in a separate `calloc`;
native emits 8-byte members. DECs (§8) RULED 2026-10-15: every one.

**What it is now (§4).** The VM struct is `{owner; layout; int64_t
slots[]}` -- native's member layout verbatim (int/enum/char/bool/pointer
bare, float as IEEE bits, a sum/protocol/error-union/ANY field an INLINE
16-byte `{tag, obj}` cell, None = 0), bump-minted in the pool's
mark/rewind ARENA (chunks 128 B -- 1 KiB until S6 -- doubling to
256 KiB, kept across a rewind; ASan poisons a rewind and a 16-byte gap after each body;
`@align[N]` honoured). The LAYOUT is interned once per (decl, resolved
type arguments) in the program -- `{decl, targs, nfields, kinds[],
offsets[], ftypes[], size, align}` -- and drives GET/SET_FIELD,
MAKE_STRUCT, deepcopy, exportvalue, astvalue and the Debug store /
site-kind checks with no tag read. **Measured** (§3.1): `Point` ~108 ->
~40 B list-held; `struct_slots_1m` 103.1 -> 49 MB, `struct_cells_1m`
173.5 -> 80 MB (RSS rows pinned at 50 / 82 MB).

**By slice** (detail in §7's rows and §9). S1: members only through the
`velo_lang_struct_get/_set/_nfields/_decl/_layout_of` accessors. S2: the
interned layout, the per-chunk `slayouts` table, every mint site stamped,
census 0. S3: the flip to `slots[]` + inline cells; deepcopy by
`ftypes[]`. S4: arena bodies. S5: `include/velo/lang/cgstruct.h` -- the
derived `eq`/`hash`/`str` are ONE routine over a `velo_cgstruct_layout`
on both backends (native emits a shell + a `static const` layout table,
the VM short-circuits at CALL_METHOD / `vm_call_dunder` / the render
hooks; `velo_cgstruct_layout_carried` names what it does not carry).
S6: one predicate, `velo_lang_struct_layout_memcpyable` (struct.h; a
flag set when the layout is interned: every field a bare 8-byte scalar
on a TYPED layout), read by `lang_value_deepcopy`'s STRUCT arm -- every
VM crossing (spawn arg/result, channel send/recv, dict/list element, CoW
copy) of such a struct is ONE `memcpy` of `layout->size`; pointer
fields, cells and untyped layouts keep the field walk. And the arena's
first chunk 1 KiB -> 128 B: every in-flight envelope owns a struct pool
for its one copy. Release medians: 1M channel sends of a 4-field
all-scalar struct 0.44 -> 0.38 s (memcpy) -> 0.23 s and 1.28 GB ->
408 MB peak (chunk; row `struct_chan_inflight_1m`, cap 512 MB); 1M
spawn-arg crossings 0.575 -> 0.54 s (spawn-dominated). #1792: such a
struct's channel send rides a FLAT envelope (`chan_env_flat_t`, body
inline, no holder): that row 550 -> 114 MB, cap 256 MB.

**Deviation (S6, deliberate):** the `@export` mirror walk got NO memcpy
arm. exportvalue.c's only VM-side callers are the macro layer's `ast`
structs, whose layouts are UNTYPED (str/list/sum fields), so the arm
could never run; it is added, with a pin, when a typed struct first
crosses the bridge from the VM (the predicate's doxygen says so).
`@extern` NATIVE returns keep their per-member walk (C widths).

**Proof of the last slice.** 5505 programs (examples incl. import dirs,
apps-velo, modules, bench, every `@case` block): VM stdout + exit and
`--emit-c` identical to `c8e1a795`. Pin `struct_memcpy_crossings`
(absolute; parity + parity-asan clean; run under ASan by
`asan_runtime_tier`): plants making the predicate true for a SUM field
or a STR field each report heap-use-after-free (a child-minted value
returned into the parent's pools).

**Follow-ups (filed):** #592 (the harness oracle buffer fails output over
512 bytes), #593 (no step into a derived dunder; RULED 2026-10-16 accepted,
debugger-core.md §3.2). **Next:** #72, VM de-box (§5; `docs/vm-debox-design.md`).

---

## 1. What each side stores today

### 1.1 The VM object

```c
struct velo_lang_struct {              /* include/velo/lang/struct.h:33-41 */
    const void *owner;                 /* object.h prefix: the minting pool */
    velo_lang_value_t *fields;         /* a SEPARATE calloc, 16 B per field */
    size_t nfields;
    const struct velo_ast_node *decl;  /* borrowed STRUCT_DECL; NULL untagged */
};
```

32 bytes (`sizeof`, measured) plus `nfields x 16` in a second `calloc`
(`struct.c:20-22`), plus an 8-byte slot in the per-run pool
(`velo_lang_struct_pool`, `struct.h:44-48`; `struct.c:30-43`). The pool is
rewound by count (`velo_lang_struct_pool_rewind`, `struct.c:48-61`; the
scope-mark contract, `scope_mark.c:75`) and freed once at the end of a run.
`velo_lang_value_t` is the 16-byte `{kind, as}` union pinned by
`value.h:156`; a STRUCT value borrows the pointer (`as.strct`), None is the
NULL pointer (`vm_ops_struct.inc:103-105`).

**Field access.** `GET_FIELD` / `SET_FIELD` (`include/velo/lang/
vm_ops_struct.spec:26-31`; `vm_ops_struct.inc:102-127`): arg = the field
INDEX the checker resolved (`typecheck_expr.c:1544-1550`, `annotate(node,
idx)`; the compiler reads `node->aux`, `compiler.c:4564`, `:5367`,
`:5379`). The op copies the 16-byte value in or out and reads NO tag: a
NULL `as.strct` is the None fault (`vm_ops_struct.inc:110`, `:124`; the texts are
identical to native's `faultmsg.h:150-153`). An `@extern` VIEW struct's field is `EXTERN_VIEW`
instead (`vm_ops_struct.spec:33-38`; `compiler.c:4550-4562`), read through
the modelled C layout of `extern_ffi.h:181-190` (`extern_view_field`,
`compiler.c:7287-7318`) -- the ONE place the VM already reads a field at a
BYTE OFFSET by a kind.

**Construction.** `MAKE_STRUCT` (`vm_ops_struct.inc:48-64`): arg indexes
the chunk's `sdecls` table (`bytecode.h:502-507`), N = `decl->items.count`
fields popped back to front; the compiler pushes omitted trailing defaults
in the struct's own module (`compiler.c:3520-3542`; the flat ctor at
`:3667`). Structs are also minted by natives with 2 fields and a decl from
`chunk->sdecls` (`ValueError`-class error structs: `vm_ops_str.inc:96`,
`:192`; `vm.c:3068`, `:3118`), by the deep copy, by `exportvalue.c:876`,
`extern_ffi.c:1221` and the macro layer (`astvalue.c`, 53 `fields[]`/
`decl` sites).

**Copy, CoW, crossings.** A struct is a reference: two names or two
containers alias one pool object (probes `d02`, `d14`). A spawn/await/
channel crossing deep-copies by the FIELD's static type
(`lang_value_deepcopy`, `vm.c:1874-1930`): `decl->items.items[i]->rtype`,
substituted for a generic instantiation when the value is reached with its
precise type (`subst_field_rtype`, `vm.c:1616`); otherwise -- a NULL decl,
or a generic reached behind a protocol -- **the field falls back to the
runtime tag** (`vm.c:1909-1917`). CoW before a mutation privatises a
foreign object by `owner` (`lang_cow_value`, `vm.c:2303-2345`;
`COW_LOCAL`/`COW_VALUE`, `vm_ops_struct.inc:23-47`).

**Equality, hash, render.** `==` on two values of one struct type that
DECLARES `__eq__` is rewritten by the checker into a method call
(`typecheck_expr.c:787-797`); otherwise it is identity, `EQ_REF`
(`vm_ops_scalar.spec:105`; `compiler.c:2954`). A struct in a keyed container
hashes/compares through `__hash__`/`__eq__` run in a fresh sub-VM
(`vm_call_dunder`, `vm.c:3627-3708`; the callbacks `vm.c:3711-3750`; the
ops record `vm_keyed_open`, `vm.c:572-607`) -- a linear scan of
`program->functions` by `(method_of == decl, name)` per call. Render:
`__str__` through the executor hook, else the opaque `#<Name>`
(`native.c:340-385`); `id()` is the pointer (`native.c:1307-1335`).
Method dispatch `CALL_METHOD` resolves on `recv.as.strct->decl` by the same
linear scan (`vm_ops_call.inc:527-566`). `MATCH_TYPE` compares `decl`
(`lang_value_struct_is`, `vm.c:1737-1739`; the one DECL test).

**`@derive`, generics, refinements, error structs, sums/protocols.**
`@derive[str, eq, hash, iter]` synthesizes METHODS before Pass 2
(`typecheck_derive.c:1-35`; `meta.c:1088-1096`), so no backend learns a
thing. A generic struct WITH methods is monomorphized (one clone per
instantiation, `struct_is_monomorphized`, `typecheck_types.c:1925-1937`); a
METHODLESS generic is recorded, never cloned -- its fields project per
instance through the recorded type (`typecheck_internal.h:377-388`), so on
the VM `Box[int]` and `Box[str]` share ONE decl whose field rtype is the
VAR `T`. A refinement-typed field (`p: Pos`) is its base scalar at runtime
(probe `d05`). An invariant struct (`struct X = Base where ...`) gets the
base's fields (`expand_invariant_structs`, `typecheck.c:700-705`), minted
constructors/conversions (`mint_ctor_pass`, `:736-741`) and a spliced
mutation check after every field write (`typecheck_stmt.c:187-240`;
`splice_invariant_check`, `typecheck_derive.c:790-797`; the hidden builtin
`native.h:302-320`, native arm `codegen_expr.c:2778-2812`). An `error
struct` is an ordinary struct carrying the parser's error marker
(`op = KW_ERROR`, `parser.c:5491-5494`). A sum or
protocol VALUE is a struct pointer or None on the VM (`slot.h:30-33`); in a
container slot it rides a `{tag, obj}` cell (`slot.c:26-40`).

### 1.2 The native side

```c
struct velo_user_Mixed {   /* emitted for probe rss/s1mx.velo */
    int64_t i;             /* int, char, enum-with-a-wide-member */
    double f;              /* float */
    int64_t b;             /* bool: an int64_t MEMBER (cgexport.h:416-417) */
    struct velo_user_Inner *n;  /* struct: by pointer, NULL = None */
};
struct velo_user_Holder { velo_cgproto s; int64_t k; };  /* sum: BY VALUE */
struct velo_user_Mix { int64_t b; enum velo_user_Color e; int64_t i; };
```

`emit_native_struct_def_one` (`codegen_struct.c:317-409`): fields in
declaration order, `@align[N]` as `_Alignas` on member 0 with a
`_Static_assert` receipt, a field-less struct gets a `char velo__unit`
placeholder so two values never alias (`:324-332`). Member spellings:
`emit_native_type` (`codegen_types.c:1000-1070`) -- `struct velo_user_S *`
for a struct, `enum velo_user_E` (a C `int`, 4 bytes) for an enum unless a
member is wide (then `int64_t`, `:1028-1036`), `velo_cgproto` by VALUE for
a sum/protocol/`any` (`:1050`; the typedef `{int32_t velo__tag; void
*velo__obj}` is emitted per program, `codegen_program.c:897-908`, None =
`obj == NULL`, tag -1), tuples and error unions by value, `velo_list_i64 *`
for every list/set, `velo_cgstr *` for str/bytes. The ctor `velo_new_<S>`
arena-allocates and stores positionally (`:410-437`); the boundary copy
`velo_cguser_copy_<S>` is flat or map-threaded (`:499-560`); a struct used
as a set element or dict key gets `velo_cgkops_<S>_hash/_eq` trampolines
adapting its `__hash__`/`__eq__` to the shared probe (`:985-1000`,
`:1060-1078`); a protocol method is a `switch (velo__self.velo__tag)` over
`struct_index` (`:1603-1735`; `codegen.c:704-717`: the struct's ordinal
among the program's STRUCT_DECLs). A field read is
`(p != NULL ? p->x : (velo_cgfault_kind(err, NONE_FIELD_GET), 0))`
(`codegen_expr.c:1110`), a write the mirrored `NONE_FIELD_SET`
(`codegen_stmt_lower.c:667-669`). Crossing classes: `CG_CROSS_STRUCT` /
`_SUM_PROTOCOL` (`codegen_cross.c:141-145`), the copy at `:83-92`. The
ctype map is `ctype_of_type` (`codegen_ctype.c:22-50`); what a container
SLOT may hold is `ct_slot_storable` (`:567-577`): int/bool/enum/float/
tuple/pointer/cgproto.

### 1.3 The already-typed twins

Two VM paths already hold a struct as KINDS + OFFSETS: the `@export`
mirror shape tables (`cgexport.h:454-483`, `velo_export_field_t {offset,
size, kind, ...}` pinned with `offsetof`/`sizeof`; walked positionally
against `fields[i]` by `exportvalue.c:534` / `:854`) and the `@extern`
view layout (`extern_ffi.h:181-190`; `velo_lang_extern_layout_finish`).
Both are the design's descriptor in miniature; neither is reachable from
`GET_FIELD`.

---

## 2. Census: the surface a layout change touches

### 2.1 Every reader/writer of `fields[]`, `nfields`, `decl`

| file | sites | what |
|---|---|---|
| `src/velo/lang/astvalue.c` | 53 | the macro layer reflects `velo_ast_node_t` into the curated `ast` structs and back: fills `fields[i]`, reads them by TAG (21 of the 86 tag reads) |
| `src/velo/lang/vm.c` | 16 | deepcopy (`:1874-1930`), `lang_value_struct_is` (`:1739`), dunder/render lookups (`:3827`, `:3910`), main-error render (`:3994`), native-minted error structs (`:3068`, `:3118`) |
| `src/velo/lang/exportvalue.c` | 16 | to/from the `@export` mirror, positional by shape (`:534-620`, `:854-920`) |
| `src/velo/lang/vm_ops_struct.inc` | 7 | `MAKE_STRUCT`, `GET_FIELD`, `SET_FIELD` |
| `src/velo/lang/vm_ops_call.inc` | 5 | `CALL_METHOD`'s decl dispatch; a 2-field mint (`:100`) |
| `src/velo/lang/extern_ffi.c` | 5 | struct-by-pointer marshalling out (`:1055`) and a struct return in (`:1221-1229`, `:1374`) |
| `src/velo/lang/vm_ops_str.inc` | 2 | `ValueError`-class mints (`:96`, `:192`) |
| `src/velo/lang/native.c` | 2 | the opaque render (`:346`, `:378`) |
| `src/velo/lang/compiler.c`, `ast_roundtrip.c` | 1 + 1 | the sdecls table; a roundtrip check |
| tests | 66 + 9 + 7 + 2 | `tests/integration/test_lang_astexport.c` (66 hits, 4 direct mints: `:1287`, `:1348`, `:1349`, `:1460`), `test_lang_keyed_counts.c`, `test_lang_astvalue.c`, `test_lang_pool_rewind.c` poke `fields[]` directly |

(`grep -rn -e '->fields\[' -e '->nfields' -e 'strct->decl' -e 's->decl'`
over `src/velo/lang`, restricted to `velo_lang_struct` pointees; the
`typecheck_*.c` hits are AST `->decl`, not struct objects.) Every site is
a compile error once the member is renamed (S1), the S3a lesson.

### 2.2 What the corpus exposes

1127 top-level `struct`/`@derive` lines (`grep -c '^struct \|^@derive'`;
indented and `error struct` declarations excluded) across
`tests/lang_cases/codegen/*.velo`; 55 of 206 `examples/*.velo` declare a
top-level struct (60 counting `error struct`); 3 apps/stdlib/module files.
The keyed-container exposure (31 hand-written `__hash__` blocks, 31
`@derive[eq, hash]`) is `vm-native-layouts-design.md` §3 item 4.

### 2.3 The tag reads, by file (the `vm.tag_read_sites` metric)

86 at master (`tools/static_report.sh`'s own filter: code lines of `*.c`/
`*.h` under `src/` + `include/`; the `.inc` fragments are OUTSIDE the
metric -- 23 more there, 21 of them `vm_ops_tensor.inc`, 2 in
`vm_ops_call.inc`; the filter is `--include='*.c' --include='*.h'`). By
file: `vm.c` 39, `astvalue.c` 21, `exportvalue.c` 7, `native.c` 5,
`string.c` 3, `slot.c`/`list.c`/`dict.c`/`array.c` 2 each, `value.h` 1,
`main.c` 1, `ast_roundtrip.c` 1 (= 86). The 0.1.1 report recorded 75
(`docs/reports/0.1.1/static-20261013T213438Z.tsv`); the delta is `vm.c`
29 -> 39 (the #544 fault-position slices), `slot.c` 0 -> 2 (S3c-1),
`list.c` +1, `dict.c` -2. §5 says which of the 86 this family retires.

### 2.4 The divergence hunt

24 programs under `/var/tmp/velo-scratch/structs-probes/div/`, each run
with `tools/parity.sh` (emit, compile at the parity flags, run both, diff
stdout + exit status + the fault line). Result: **21 PARITY ok, 3 exit 4,
0 exit 5**. The three exit-4 programs each contain a user-written
SELF-comparison (`n == n`, `nan == nan`, `a == a`), the known
`-Werror=tautological-compare` class (gitea #368; `docs/dev/
teeth-and-parity.md:136-144` keeps it fatal on purpose); their twins with
the self-compare rewritten to a second value agree. Shapes covered:

| probe | shape | agreed output (both) |
|---|---|---|
| `d01b` | `@derive[str, eq]` over a nullable `next: Node`; `str()`, f-string, `== None`, None receiver/argument | `Node(1, Node(2, None))`, `n == b` False both ways |
| `d02` | nested structs; aliasing through a second name and a list; derived eq recursing | the alias's write is visible through every path |
| `d03` | a SUM field: match on it, replace it, None it; a `List[Holder]` of them | `area(None)` takes the `_` arm |
| `d04` | generic `Box[T]` at int/str/float/bool/`Box[Box[int]]`; a generic with methods (`swap`), `Box(None)` via a typed None | `Box(Box(3)) == Box(Box(3))` True |
| `d05` | a refinement-typed field filled through `case Pos as p` | `S(5, 10)`; a `None` for the refused subject |
| `d06` / `d06b` | invariant struct conversions both ways; a write that breaks the predicate faults (rc 1, same line) | `refused X 1700` |
| `d07` | the opaque form: `#P`, inside a list `[#P, None, #P]`, a generic `#Box` | identical text |
| `d08` | hand-written and `@derive[eq, hash]` keys in `Set`/`Dict`, replacing stores, `in` | `2 True False` / `1 p` |
| `d09b` | float fields: `-0.0` renders `-0`, `inf`, NaN renders `-nan` on both, `F(0.0) == F(-0.0)` True, NaN != NaN | agreed (the `-nan` spelling is #533 DEC-9's) |
| `d10` | bool/enum/int fields derived; a char field printed (`@derive[str]` refuses a char field on both: `'c' of type char cannot be rendered`) | `Mix(True, 1, -3)` (an enum renders its ordinal) |
| `d11b` | identity: `a == c` (alias) True, `a == b` (equal fields) False, `id()` | `True False 0` |
| `d12` | `error struct` with `__str__`; `T ! E` through `match` and `!`; `print(e)` | `Oops(1: x)` |
| `d13` | a struct with a nested struct and a list crossing spawn + await; the child mutates its copy | parent untouched, result is a fresh copy, `got == r` False |
| `d14` | one object in two lists and a dict value; writes through each; a typed-None dict value | `5 5 5` |
| `d15` | str fields: content equality, f-string, a replacing write | agreed |
| `d16` | `@align[64]` + derived str/eq | nothing observable |
| `d17` / `d18` | field read / write on a None struct | both fault at the same line with the shared text |
| `d19` | `Box[Leaf]` holding None, derived eq both directions | `True False False True` |
| `d20` | default field values incl. a nullable struct default; `R()` | `R(1, d) R(2, d) R(3, z)` |
| `d21` | a struct sent through a `Chan[Msg]` and received by another task; the sender writes after sending | receiver's copy untouched |
| `d22` | a protocol-typed FIELD, method call through it, a `List[Holder]` of implementors | agreed |

Declines (exit 3, safe) found while writing the probes, each a gate, none
a divergence: assigning into a protocol-typed field (`h.g = fi`:
"this statement does not lower natively", `codegen_gate_stmt.c:907`);
`print(h.g)` of a protocol value (`codegen_render.c:343`, deliberate); an
`await` of a None-returning child (`codegen_gate_spawn.c:959`). Checker
rejections that bit both backends identically: `@derive[str]` on a char or
List field; `Box(None)` / `{1: None}` without a typed None.

**Nothing to file.** The only candidate (`x == x` -> exit 4) is #368.

---

## 3. Measurements

Debug build, 32-thread desktop, native at the parity flags (`-O0`), every
run caged (`systemd-run --scope -p MemoryMax=8G`), peak RSS by GNU `time`,
two runs of the timing rows (both quoted).

| program | VM peak RSS | native peak RSS | VM wall | native wall |
|---|---|---|---|---|
| `base` (the loop, no struct) | 10.3 MB | 1.9 MB | 0.35 s | 0.00 s |
| `s1m`: 1M `Point{x, y: int}` alive in a `List[Point]` | **118.7 MB** | **33.7 MB** | 0.94 s | 0.01 s |
| `s1m4`: 1M `Quad` of four ints | 150.3 MB | 49.0 MB | 0.84 s | 0.02 s |
| `s1mx`: 1M `Mixed{int, float, bool, Inner}` + 1M `Inner{int}` | 236.2 MB | 64.9 MB | 0.99 s | 0.03 s |
| `field10m`: 10M x `a.x = a.x + a.y` on one struct | 10.2 MB | 1.9 MB | 4.05 / 3.79 s | 0.01 s |
| `local10m`: the same loop over locals | 10.3 MB | 2.0 MB | 3.19 / 3.07 s | 0.00 s |

What the numbers say:

1. **~108 B per VM `Point` against 16 B natively.** `(118.7 - 10.3) MB /
   1M` = 108 B measured against 112 B nominal: the 32-byte object + the
   32-byte `fields` array + two glibc chunk headers (16 B each) + the
   8-byte pool slot + the 8-byte list slot (the pool array's doubling
   leaves part of its slot unmapped at the peak). Native: `(33.7 - 1.9)` = 31.8 MB = 16 B struct + 8 B list
   slot + ~8 MB of abandoned list growth (#502). `Quad`: 140 B vs 47 B.
   The mixed pair: 226 B vs 63 B. Every extra field costs 16 B on the VM
   and 8 B natively; the VM's fixed overhead per object is ~76 B.
2. **`GET_FIELD`/`SET_FIELD` are already tag-free; their cost is
   dispatch.** The field loop is 0.7-0.9 s slower than the locals loop over
   10M iterations: ~0.07-0.09 µs per read+write pair (Debug; `DUP` +
   `GET_FIELD` + `GET_FIELD` + `SET_FIELD` + `COW_VALUE`-free, 4 extra
   dispatches). A slot load/store is a field read by a static kind, the same
   cost class as the 16-byte copy, so the time claim for the flip is "no
   slower" (S2b's and S3c-2's claim, both held).
3. **Sizes.** `sizeof(velo_lang_value_t)` 16, `sizeof(struct
   velo_lang_struct)` 32, `sizeof(struct velo_lang_list)` 80; native
   `Point` 16, `Mixed` 32, `velo_cgproto` 16 (`sizes.c` probe).
4. **The projected win (§4.4):** one object of `16 B header (owner,
   layout) + 8 B x fields`: `Point` 32 B, `Quad` 48 B, the mixed pair
   48 + 24. At S3 (one `calloc` each) a `Point` costs 32 + 16 (chunk
   header) + 8 (pool slot) + 8 (list slot) = 64 B; at S4 (arena-minted, no
   chunk header, no pool slot) 32 + 8 = 40 B, 2.5x native's 16 + 8. `s1m`
   would land near 10 + 40 + growth = ~55 MB from 118.7. To be MEASURED at
   S3 and S4 and pinned as RSS rows.

### 3.1 Measured at S3 (2026-10-15, Debug unless stated, 4 lanes sharing the box)

| program | before (`32f783bb`) | after S3 | cap pinned |
|---|---|---|---|
| `struct_slots_1m` (1M `Point{x, y: int}` append-built into a `List[Point]`) | 103.1 MB | **72.0 MB** | 90 MB (the pre-flip binary is killed) |
| `struct_cells_1m` (1M `Holder{shape: Shape, n: int}` + 1M variants) | 173.5 MB | **111.2 MB** | 130 MB (killed) |
| `field10m` (10M x `a.x = a.x + a.y`), Release, 3 runs | 0.34 / 0.34 / 0.33 s | 0.36 / 0.35 / 0.35 s | -- |
| `field10m`, Debug, 3 runs | 3.83 / 3.74 / 3.88 s | 4.13 / 4.17 / 4.24 s | -- |

**At S4 (2026-10-15, arena bodies; same box, 4 lanes).** Peak RSS by GNU
`time`, two runs each, `7c447e52` (S3) against S4:

| program | S3 Debug | S4 Debug | S3 Release | S4 Release | cap pinned |
|---|---|---|---|---|---|
| `struct_slots_1m` | 71.0 / 71.5 MB | **48.4 / 49.2 MB** | 71.9 / 72.3 MB | **49.6 / 48.5 MB** | 50 MB (51200 KB) |
| `struct_cells_1m` | 110.4 / 109.9 MB | **79.7 / 79.9 MB** | 111.1 / 111.1 MB | **81.2 / 80.3 MB** | 82 MB (83968 KB) |

`struct_slots_1m`: `(49 - ~10) / 1M` = ~39 B per `Point` against the 40 B
projected (32 B body + 8 B list slot). Wall time moves with it (Debug 0.71
-> 0.68 s, Release 0.10 -> 0.09 s; `struct_cells_1m` Release 0.20 -> 0.15
s). The caps sit between the S4 figure and plant F's (a `calloc` per
struct, not even a pool slot: 64.3 / 95.5 MB peak, killed): the cgroup
charge is ~7 MB under the GNU-time peak, measured by bisecting the cap
(the plant dies at <= 54 / 86 MB, S4 runs at 50 / 82 MB in every run).

`struct_slots_1m` is `(72.0 - ~10) / 1M` = ~62 B per `Point` against the
64 B projected (32 B object + 16 B chunk header + 8 B pool slot + 8 B list
slot); the pre-flip figure differs from §3's `s1m` (118.7) because this
fixture appends (one growth chain) where `s1m` pre-built. `struct_cells_1m`:
a `Holder` is 16 + 16 (inline cell) + 8 = 40 B, its variant 24 B. The field
loop: a load is now a call into the codec (`velo_lang_slot_load_inline`)
plus a kind switch where it was a 16-byte copy; Release inlines most of it
(~3%, within the run-to-run spread), Debug does not (~9%). S4's arena
removes the chunk header and the pool slot (`Point` -> 40 B list-held).

---

## 4. The design

### 4.1 The target layout

```c
/* include/velo/lang/struct.h (S3) */
typedef struct velo_lang_struct_layout {
    const struct velo_ast_node *decl;   /* the STRUCT_DECL (MATCH_TYPE, dispatch, render) */
    const struct velo_lang_type *inst;  /* the instantiation, or NULL (deepcopy's `inst`) */
    uint32_t nfields;
    uint32_t size;                      /* bytes of slots[]: 8 per bare field, 16 per cell */
    const velo_lang_type_kind_t *kinds; /* nfields: the STATIC kind per field, resolved */
    const uint32_t *offsets;            /* nfields: byte offset of field i in slots[] */
} velo_lang_struct_layout_t;

struct velo_lang_struct {
    const void *owner;                        /* MUST stay first (object.h) */
    const velo_lang_struct_layout_t *layout;  /* borrowed; program lifetime */
    int64_t slots[];                          /* native's members, verbatim */
};
```

- **A bare field is one 8-byte slot by §11's codec row** (`slot.h:18-28`):
  int/enum/char/bool the integer, float its IEEE bits
  (`velo_cg_f64_to_slot`, one copy for both backends), every heap object its
  pointer (a str slot already holds `&s->body`, a `velo_cgstr *`, since
  #533 S2), a struct its pointer with 0 = None.
- **A CELL field (sum, protocol, error union, `@extern` handle, ANY/VAR) is
  an INLINE 16-byte `{tag, obj}` pair** at its offset -- native's by-value
  `velo_cgproto` member, which is the same two words as a
  `velo_lang_value_t` (`slot.h:36-38`). DEC-560-3. The load copies the pair
  out; the store overwrites it in place; nothing allocates, nothing is
  shared, there is no cells arena. The list's cell model (one arena cell per
  slot, `list.h:74`) exists because a list slot must stay 8 bytes; a struct
  member need not.
- **`offsets[]` is what makes the layout native's, not a uniform array.**
  For the common kinds the two layouts are byte-identical: `Point` is
  `{int64_t, int64_t}` on both; `Holder` is `{cgproto 16, int64_t}` on
  both. They differ where native spells a member narrower or by value: an
  enum member is a C `enum` (4 bytes; DEC-560-6), a tuple/error-union/
  range/closure member is by value (rare as a FIELD; the VM keeps them an
  8-byte pointer or cell), an `@extern` NATIVE struct's `u32`/`f32` members
  have their C widths (those already have the `extern_ffi.h` model and are
  marshalled at the boundary, `extern_ffi.c:1055`). So "one layout" is
  exact for int/float/bool/char/str/struct/list/dict/set/array/sum/protocol
  fields (for the SLOT shape: a pointer field's VM pointee -- a
  `velo_lang_list` with its `owner` prefix -- is still not native's
  `velo_list_i64`) and documented-different for the four rare member
  classes; no VM site ever hands a raw struct pointer across to emitted C
  in this family, so the difference is a memory/ABI fact, not a
  correctness one.
- **The two header words.** `owner` is the CoW/lifetime domain
  (`lang_cow_value`, `vm.c:2335`) and `layout` replaces both `decl` and
  `nfields` (`layout->decl`, `layout->nfields`). (S3 as landed: the layout
  carries `targs[]` (S2) rather than one `inst` pointer, and `ftypes[]`, each
  field's resolved rtype, so deepcopy's walk stays type-directed with the
  `inst` substitution done once at intern time, `struct.c:field_rtype`.) `@align[N]` is honoured
  by the pool allocator reading `layout->align` (S4, landed; before it the
  VM ignored the request and nothing could observe that, probe `d16`).

### 4.2 Where the layout comes from (DEC-560-2)

The compiler builds the descriptor from the checker's recorded types -- the
FIELD node's `rtype` (`decl->items.items[i]->rtype`, what deepcopy reads
today, `vm.c:1919-1920`), substituted through the ctor node's own `rtype`
for a generic instantiation (what `subst_field_rtype` does at run time,
`vm.c:1616`; moved to compile time). One descriptor per (decl,
instantiation), interned in the program (`velo_lang_program_t`, beside
`functions`). The chunk's `sdecls` table (`bytecode.h:502-507`) STAYS a
table of decls -- `MATCH_TYPE` (`vm_ops_struct.inc:84`) and the native
error mints (`vm_ops_call.inc:98`, `chunk->eu_valueerror`) read it as one;
`MAKE_STRUCT` alone indexes a PARALLEL per-chunk `slayouts` table whose
entry i is the layout the compiler chose for ctor site i (the arg is
unchanged in shape).
Every minting site stamps a layout:

| mint site | layout |
|---|---|
| `MAKE_STRUCT` (`vm_ops_struct.inc:48`) | the chunk's `slayouts` entry the compiler chose from the ctor node's `rtype` |
| deepcopy (`vm.c:1889`) | the SOURCE's (carried; the `inst` fallback-to-tag at `:1909-1917` is deleted) |
| native-minted error structs (`vm_ops_str.inc:96`, `:192`; `vm_ops_call.inc:100`; `vm.c:3068`, `:3118`) | the decl's sole, non-generic layout (`chunk->sdecls[...]` already names the decl at each) |
| `exportvalue.c:876`, `extern_ffi.c:1221`, `astvalue.c` | the decl's non-generic layout (these decls are never generic: `cgexport.h:427`, the `ast` structs) |

**Every non-generic STRUCT_DECL gets its layout interned EAGERLY** when
the program is built, not only at ctor sites: an `@export`ed or
`@extern`-returned struct, or an `ast` struct the macro layer mints, may
never have a `MAKE_STRUCT` in the program (`exportvalue.c:877`,
`extern_ffi.c:1221`, `astvalue.c:388` look a layout up BY DECL). The macro
layer's layouts are owned by its `velo_astvalue_decls_t` (minted at
expansion time, freed with it). A DECL-LESS mint -- today's "untagged
struct" (`vm.c:1909`; the unit tests' `velo_lang_struct_new(&pool, n)`,
`test_lang_keyed_counts.c:120`, `test_lang_pool_rewind.c:112`) -- takes an
interned ALL-CELL layout per `nfields` (every field a cell: always
correct), and S1's constructor takes the layout as an argument so no mint
site can forget one.

A methodless generic `Box[T]` therefore has one layout per instantiation
(`Box[int]`: kinds `{INT}`; `Box[str]`: `{STRING}`) with no clone of the
DECL, exactly as tuples got per-position descriptors without a new object
kind (S3b). The checker-less path (`program == NULL`, ANY) and an
unresolved VAR stamp a cell kind: always correct, never a guess (S2b's
rule). The instantiation count is already bounded (`record_struct_inst`,
`typecheck_sig.c:1360`, its depth + count caps at ~`:1400-1435`), so the
table is bounded by the checker's own caps (DEC-560-7).

**The site also knows the kind** (every `p.f` is checked; a generic task
is cloned in the front end, `typecheck_internal.h:361-368`), so `GET_FIELD` could pack
it (`VELO_CONTAINER_ARG`'s 24+8 split, `bytecode.h:240-243`) -- the
list design rejected site kinds as THE source (DEC-412-S3-2: generic
routines -- deepcopy, export, equality, render -- need the object's). Here
the recommendation is the object's layout as the source and the site's
kind as a Debug cross-check in `GET_FIELD`/`SET_FIELD` (`velo_lang_slot_
admits`, `slot.h:71-72`, extended with "site kind == layout kind"), which
is how a mis-stamped layout is caught before it is garbage.

### 4.3 The ops after the flip

- `GET_FIELD`: `velo_lang_slot_load(*(int64_t *)(s->slots_bytes +
  layout->offsets[i]), layout->kinds[i])`; the cell arm reads the inline
  pair instead of dereferencing a cell pointer -- a second entry point in
  `slot.c` (`velo_lang_slot_load_inline`), not a fork of the codec.
- `SET_FIELD`: the store half; a cell kind copies the 16-byte value in
  place. A store cannot fail (no allocation), so the opcode keeps its
  shape; `COW_VALUE` before it is unchanged.
- `MAKE_STRUCT`: one allocation of `sizeof(header) + layout->size`, slots
  stored back to front by kind.
- deepcopy: by `layout->kinds[i]` with the destination's layout = the
  source's; the generic `inst` plumbing (`type_scratch_t`,
  `subst_field_rtype`) goes.
- `value_equal` never sees a struct (the checker routes `==` to `__eq__`
  or `EQ_REF`); the keyed callbacks pass the pointer as today.
- `exportvalue.c`: field i of the value is `slots` at `offsets[i]` with
  `kinds[i]`; the mirror's own `offset`/`size` stay the destination. For a
  struct whose every field is a bare 8-byte kind and whose mirror member is
  8 bytes (int/float/bool/enum-wide), the walk collapses to `memcpy` (S6).
- `astvalue.c`: reads and writes by kind; its 21 tag reads become kind
  reads (§5).
- render, dunders, dispatch: unchanged (`layout->decl`).

### 4.4 Allocation (DEC-560-4)

S3 keeps one `calloc` per struct (header + slots: `Point` 16 + 16 = 32 B,
plus a chunk header and the pool slot: ~64 B per list-held `Point` against
~108 today) and the pool's pointer array.
S4 mints bodies from a per-pool arena with mark/rewind: the pool already
rewinds BY COUNT (`struct.c:48-61`; `scope_mark.c:75`), and an arena mark
is the same contract. That removes the chunk header and the pool slot:
`Point` 32 B (40 B list-held). It is the model DEC-412-4 (b) chose for keyed bodies and
DEC-412-S3-3 rejected for append-grown LISTS (growth abandons); a struct
never grows, so the objection does not apply. Measured before ruling: the
S3 RSS rows are re-run under both allocators. As landed (S4) the chunks are
KEPT across a rewind, so a pool that once held 1M structs keeps ~40 MB of
chunks until the run ends (the arena's high-water mark, by design).

### 4.5 What stays per backend

The VM keeps its allocator, pools, CoW and sub-VM dunders; native keeps
`velo_cgalloc` from the task arena, `velo_cguser_copy_<S>`, the
`struct_index` tag and the per-struct keyed trampolines. Nothing in
`cgobj.h`/`cgkeyed.h` changes in S1-S4, and `--emit-c` is byte-identical
through S4 by construction (no emitter is touched).

---

## 5. What it unlocks, and the relation to the VM de-box (#72)

### 5.1 Unlocked

1. **Memory.** §3 item 4: 108 -> ~64 (S3) -> ~40 B per list-held `Point`
   (S4);
   every extra field 16 -> 8 B. A struct-heavy VM program (an AST in the
   macro layer, a 1M-record table) halves or better. Pinned by RSS rows.
2. **Tag-free generic walks.** deepcopy's fallback-to-tag for a generic
   reached behind a protocol (`vm.c:1909-1917`) and `exportvalue`'s
   `ev_value_tag` are replaced by `layout->kinds`. The macro layer's `ast`
   structs are read by kind.
3. **Shared DERIVED dunders (S5, DEC-560-5).** With one layout and one
   kinds vector, `@derive[eq]`/`[hash]`/`[str]` need no per-struct code at
   all: ONE C routine `velo_cgstruct_derived_eq(layout, a, b)` /
   `_hash` / `_str` in a shared header walks `kinds[]`/`offsets[]`, and
   BOTH backends call it -- native instead of emitting
   `velo_user_<S>___S_____eq__` per struct (the emitted text changes: S5
   is the first behaviour-neutral but text-changing slice), the VM instead
   of running the synthesized method in a sub-VM (`vm_call_dunder` stays for
   HAND-WRITTEN dunders: the VM cannot call emitted C, and native cannot
   call the VM -- "one native function both backends call" is true exactly
   for the derived family, whose semantics are structural). Two seams the
   VM side needs: (i) a plain `a == b` on a derived-`__eq__` struct never
   reaches `vm_call_dunder` -- the checker rewrites it into a method call
   (`rewrite_eq_dispatch`, `typecheck_derive.c:100`) that runs through
   `CALL_METHOD`, and `__str__` runs through the render hook -- so the
   short-circuit to the shared routine sits in `CALL_METHOD` and the render
   path as well; (ii) a derived dunder whose FIELD is a struct with a
   HAND-WRITTEN dunder must call that user dunder, so the shared routine
   takes a per-backend callback record (`cgkeyed.h`'s `velo_cgkeyed_ops`
   shape: native passes the struct's `velo_cgkops_<S>_*` trampolines, the
   VM its sub-VM callbacks). "No per-struct code" is literally true for
   structs whose fields are scalar or derived-only; the callback covers the
   rest. The derived
   `__eq__`'s None-safety (probe `d01b`: the `and` short-circuit guards the
   None receiver) is one `if` in the shared routine instead of two
   synthesized trees. Faults inside a derived dunder (a NaN hash? none
   today: `@derive[hash]` refuses float fields) keep each backend's own
   edge.
4. **Crossings without conversion.** For a struct whose fields are ALL
   SCALAR (int/float/bool/char/wide enum) and whose mirror members are all
   8 bytes, the `@export` mirror walk collapses to a `memcpy` of the slot
   run (S6); the `velo_export_field_t` tables stay the destination's truth.
   An `@extern` NATIVE struct return keeps its per-member walk whenever a C
   member is narrower than 8 bytes (`u32`/`f32`, the `extern_ffi.h` model).
   A spawn/await copy of an all-scalar struct is one `memcpy` + header; a
   struct with a pointer field (str, list, nested struct) still deep-copies
   its pointees (`lang_value_deepcopy`'s recursion; the `d13`/`d21` shapes).
5. **`CALL_METHOD` and the dunder lookup** keep scanning
   `program->functions` (`vm_ops_call.inc:550-558`); a per-layout method
   table is a natural S7 but is not this family's claim.

### 5.2 Which of the 86 tag reads disappear

- **Retired by S3:** `astvalue.c`'s FIELD/ELEMENT reads -- "is this value
  the STRUCT/LIST I expect" on a field or element of a kind-stamped `ast`
  struct (`:2139`, `:2322`, `:2371`, `:2639` and the LIST reads beside
  them); NOT the reads that test a function's top-level `value` argument
  (`:2128`, `:3461`; `:2441`, `:2725`, `:2845`, `:3156` are entry-value
  tests to classify at S3), the same class the doc excludes for
  `exportvalue.c:1081`/`:1140`. `exportvalue.c` 2 of 7 (`:370`, the
  `ev_value_tag` default, and `:496`, a list field's None/LIST test; `:325`
  becomes the inline cell's own tag read, native's cgproto read; `:610`,
  `:1081`, `:1140` are top-level values). `native.c:1328` (`nat_id`) reads
  the arg's tag where `native_arg_kinds` already fixes it (de-box A) -- a
  one-line retire alongside. The deepcopy fallback read is `vm.c:1838`
  (`type != NULL ? ... : TAG_READ(src)`), which serves every untyped copy
  (checker-less, ANY lists, protocol erasure): S3 NARROWS it (a struct
  field never routes there) but does not retire it. Expected: roughly
  18-25 of 86, the exact number pinned at S3.
- **Not this family's:** `value_equal`'s scalar arms (`vm.c:2528-2548`,
  11+ reads: #72 S4 scalars), the error-union discriminant
  (`lang_value_is_struct`, `:1725`: #72 S1's named predicate, reading the
  VALUE's tag not a field's), the debugger/DAP reads, `string.c`'s
  `conv_tag` (format specs by static kind), the EXTERN handle tests in
  `lang_cow_value` and the spawn copy.
- The metric is not a gate; the number is reported per slice and the
  expected delta is a pin (`tools/check_value_tag_reads.sh` keeps bare
  reads out).

### 5.3 What still needs #323, #545 and the root-cause round

- **#323 (the checker's results as data).** The layout descriptor IS such
  data: field kinds and offsets per instantiation, built once. Today the
  compiler re-derives it from `rtype`s at every ctor node and deepcopy
  re-substitutes at run time. S2 builds it in the compiler; the #323 round
  can later hand it to the compiler as a resolved-AST table and to the C
  backend as the SAME table (so `emit_native_struct_def_one` reads offsets
  it did not compute) -- the point at which the two backends have one
  layout by construction instead of by agreement. Until then the Debug
  site-check (§4.2) and the parity pins are the agreement's teeth.
- **#545 (control flow lowered twice).** S5's shared derived dunder is the
  first routine CALLED from emitted C and from the VM that can FAULT
  (`__hash__` on a field kind with no hash: refused by the checker today;
  `__str__` of a struct whose field's render faults). Each backend's fault
  edge differs (`velo__err` latch + `goto velo__terminate` vs `rc` +
  `goto done`), so the shared routine must be non-faulting (return a
  status, never latch) -- the `cgkeyed.h` convention. A derived dunder
  that needs a park is refused by the checker (#472), so no suspension
  crosses it. The order-of-evaluation and error-union edges #545 names are
  untouched by this family.
- **The root-cause convergence round** (#412's north star): after S5, the
  remaining per-backend struct code is the allocator, the CoW copy and the
  hand-written dunder call. The VM's `velo_lang_value_t` on the operand
  stack is still 16 bytes (#72 S3/S4); this family does not shrink it and
  does not need to.

---

## 6. Risks

1. **Store-time kind/tag disagreement** (S3c's risk 1, now per field). A
   bare store reads the payload by the layout's kind; a value whose tag the
   kind does not admit (an int reaching a float field without
   `mark_widen`; a bool from an int) is silent garbage. Mitigation: the
   Debug admissibility check at every `SET_FIELD`/`MAKE_STRUCT` store
   (`velo_lang_slot_admits`) plus the site-kind cross-check, run over the
   whole corpus in S2 (before the flip) as an EXIT CRITERION; the
   `1 if c else 2.5` join hole named in §11 of the layouts doc is tested
   against a float FIELD in S2's probes.
2. **A missed or wrong layout stamp.** A mint site that stamps the decl's
   non-generic layout for a GENERIC instantiation reads a VAR field as a
   cell (correct, costs 8 B) -- invisible. Mitigation: the S2 LAYOUT
   CENSUS over the corpus (objects whose layout has a VAR/ANY kind outside
   the checker-less path: expected 0), and plant A (the ctor stamp
   replaced by the decl's generic layout: the census reads non-zero and
   the generic RSS row grows).
3. **The macro layer** (`astvalue.c`, 53 sites, 21 tag reads) is the
   largest single consumer and runs at expansion time with its own `ast`
   structs minted from C. Its layouts are non-generic and interned once;
   every site becomes an accessor call in S1. `test_lang_astvalue.c`'s 7
   direct pokes are rewritten with it. The S1 proof includes the macro
   corpus (`10_macros.velo`, `tests/lang_cases/macro*.velo`).
4. **Native-minted error structs** (`ValueError`, the error-union mint,
   TLS errors: 5 sites)
   are 2-field structs whose decl comes from `chunk->sdecls`; they need a
   layout, which the program table provides by decl. Plant B: one site left
   stamping NULL -> the Debug check aborts at the first `GET_FIELD` on it;
   Release reads 0/None (a wrong but bounded answer) -- which is why the
   check runs over the corpus's error-path cases in S2.
5. **`@extern` structs.** A VIEW struct never takes `GET_FIELD`
   (`EXTERN_VIEW`); a NATIVE (transparent) extern struct is an ordinary VM
   struct with int/float fields (probe `extern_native_struct`,
   `02_structs_enums_match.velo`) and gets a layout like any other; its C
   widths matter only at the marshalling boundary (`extern_ffi.c:1055`),
   which keeps its per-field walk. A HANDLE value is `VELO_LANG_EXTERN`,
   never a `velo_lang_struct`, and is fenced before any struct deref
   (`vm.c:2309`).
6. **Aliasing and CoW** are unchanged in kind: one pool object borrowed by
   pointer; `owner` at offset 0; a CoW copy carries the layout.
7. **The `@align` request** was ignored by the VM before S4 (unobservable);
   S4's arena allocator honours `layout->align` (landed) so an `@align[64]` struct
   minted by the VM is 64-aligned too, which an `@extern` consumer of a
   VM-minted struct could later observe.
8. **Emitted text.** S1-S4 touch no emitter: `--emit-c` byte-identical is
   a corpus diff, not an argument. S5 changes every program with a derived
   dunder (~62 case blocks + `examples/derive.velo`); its diff is read.
9. **Self-comparison** (`a == a`) stays exit 4 (#368); the probes avoid
   it, and S5's shared `_eq` does not change that (the call site's operands
   are what the warning sees).

---

## 7. Slice plan (one lane each; model = who must do it)

| slice | model | scope | proof | size |
|---|---|---|---|---|
| **S1 accessors + rename** (LANDED) | Opus | `velo_lang_struct_get(s, i)` / `_set` / `_nfields` / `_decl`; `fields` -> `body` so every direct site fails to compile; convert the 2.1 census (astvalue 53, vm 16, exportvalue 16, extern_ffi 5, the `.inc` 14, native 2, 4 test files incl. `test_lang_astexport.c`); the constructor takes a layout argument (the all-cell layout until S2 interns real ones); Debug `velo_lang_slot_admits` check in `_set` against the FIELD's rtype kind (the checker's) | corpus VM output + `--emit-c` identical; the touched unit binaries (four test files); no emitter touched; pin `struct_holds_extern_handle` | small-medium (~250 sites, mechanical) |
| **S2 the layout descriptor** (LANDED) | **Fable** | `velo_lang_struct_layout_t` interned per (decl, inst) in the program; the compiler builds `kinds[]`/`offsets[]`/`size` from the ctor node's `rtype`; non-generic layouts interned eagerly per STRUCT_DECL, generic ones per instantiation; `MAKE_STRUCT` indexes a parallel per-chunk `slayouts` table (`sdecls` stays for `MATCH_TYPE` and the error mints); every mint site stamps (deepcopy carries; 5 native-minted error structs, exportvalue, extern_ffi, astvalue by decl; the decl-less all-cell layout); `decl`/`nfields` become `layout->`; S1's `rtypes_live` flag is deleted (the check reads `kinds`; the macro layer's layouts come from its own decls, never from a `--ast-roundtrip` `ast` decl's FIELD rtypes, which are dangling there -- S1 finding); the site-kind Debug cross-check in `GET_FIELD`/`SET_FIELD`; the LAYOUT CENSUS and the admissibility sweep over the corpus; `test_vm_make_struct_stamps_layout`, a generic-instantiation pin | corpus identical; census 0; plants A (generic stamp) and B (NULL stamp) | medium (the soundness slice: a wrong stamp is silent garbage after S3) |
| **S3 the flip** (LANDED) | **Fable** | `int64_t slots[]` + inline cells; `GET_FIELD`/`SET_FIELD`/`MAKE_STRUCT`/deepcopy/exportvalue/astvalue/extern_ffi by `layout->kinds`/`offsets`; `velo_lang_slot_load_inline`/`_store_inline` in `slot.c`; the deepcopy `inst` plumbing deleted; `nat_id`'s tag read retired | corpus identical; `parity.sh` + `parity-asan.sh` over every struct-touching `codegen/` case + a new `struct_slots` case (every field kind, -0.0/NaN/inf floats, None in struct/sum/protocol fields, a generic at 3 instantiations, a replacing cell store, spawn + channel + dict-value crossings); the VM under ASan over the struct corpus; RSS rows `struct_slots_1m` (VM, cap from the measured peak) and `struct_cells_1m`; plants C (float field converted), D (cell shared instead of copied), E (deepcopy by tag restored); `vm.tag_read_sites` delta reported | medium-large |
| **S4 arena bodies** (LANDED) | Opus | the struct pool becomes a mark/rewind arena (DEC-560-4); `@align` honoured; RSS rows re-pinned at the arena figure; plant F (arena swapped back to calloc: the row goes over its cap) | corpus identical; rows; ASan | small-medium |
| **S5 shared derived dunders** (LANDED) | **Fable** | `include/velo/lang/cgstruct.h`: `velo_cgstruct_derived_eq/_hash/_str(layout, ...)` over kinds/offsets, non-faulting; native emits a call per derived dunder instead of a body (the emitted text CHANGES, by design); the VM short-circuits a derived method to the routine at `CALL_METHOD`, the render hook and `vm_call_dunder`; a per-backend callback record for hand-written field dunders; `@derive[eq]`'s None-safety and `[str]`'s format in one copy | VM output identical; `--emit-c` diff read and bounded to derived-dunder programs; parity + ASan over the derive cases; bench rows for struct-keyed sets (§3 of the layouts doc) | medium |
| **S6 crossings by memcpy** (LANDED; the export arm deferred, the arena's first chunk 1 KiB -> 128 B -- Current state) | Opus | exportvalue/spawn copies of ALL-SCALAR structs (8-byte mirror members) as one `memcpy`; the per-field walk stays for pointer fields, cells, narrow extern members and by-value mirrors | corpus identical; the export + extern suites | small |

S1-S4 and S6 are corpus-identical on both outputs by construction (no
emitter is touched); S5 is the one DESIGNED change (emitted text only) and
lands alone, after S3, with its own NEWS bullet.

---

## 8. DEC list (rule each; recommendation attached)

**RULED 2026-10-15 (user): DEC-560-1..7 = every recommendation below --
1 (a), 2 (c), 3 (a), 4 (b), 5 (a), 6 (a), 7 no new cap.**

**DEC-560-1 -- Layout target.** (a) native's member layout as 8-byte
slots by the shared codec, a sum/protocol field an INLINE 16-byte pair,
offsets in a per-layout table (§4.1): byte-identical to native for every
common field kind, documented-different for enum members (C `enum`, 4
bytes) and by-value tuple/error-union/range/closure members; (b) the EXACT
C layout, the VM modelling C widths and alignment for every member kind
(the `extern_ffi.h` model generalised to tuples, error unions, enums); (c) a
uniform `int64_t[nfields]` array with every cell field a POINTER to an
arena cell (the list model verbatim). *Recommendation: **(a)**. (b) buys
only enum/tuple exactness, which no VM site consumes (no raw pointer
crosses to emitted C), at the cost of an ABI model the C compiler owns
today; (c) is cheaper to write but costs a cell allocation per sum field
per object and an indirection per read, and is LESS native's layout than
(a).*

**DEC-560-2 -- Where a load learns the field kind.** (a) the OBJECT's
layout (`s->layout->kinds[i]`), interned per (decl, instantiation); (b)
the SITE's packed kind in `GET_FIELD`'s arg, the object carrying only its
decl; (c) (a) as the source with (b) as a Debug cross-check.
*Recommendation: **(c)**: the generic routines (deepcopy, export, astvalue,
the S5 dunders) need the object's; a site kind alone cannot serve the
checker-less path; the cross-check is what catches a mis-stamp before it is
garbage (risk 1). DEC-412-S3-2's reasoning, plus teeth.*

**DEC-560-3 -- Cell fields.** (a) INLINE 16-byte `{tag, obj}` at the
field's offset (native's by-value `velo_cgproto`); (b) an 8-byte pointer
to a cell in the struct's own arena, overwritten in place (the list model,
`list.h:74`); (c) a pointer to a cell in the POOL's arena. *Recommendation:
**(a)**: no allocation, no arena, no sharing question, and it IS native's
member; the 8-byte-slot uniformity (b)/(c) preserve matters for a list
body, not for a struct with an offsets table.*

**DEC-560-4 -- Allocation.** (a) one `calloc` per struct + the pool's
pointer array (S3 only; ~64 B per `Point`); (b) the pool becomes a
mark/rewind ARENA, bodies minted in place (S4; ~32 B); (c) one per-run
arena for every pool (DEC-412-4 (a), rejected there). *Recommendation:
**(b)** in S4, after S3's rows are measured under both; a struct never
grows, so DEC-412-S3-3's abandon objection does not apply.*

**DEC-560-5 -- Derived dunders.** (a) ONE shared non-faulting routine per
derived dunder over the layout, called by both backends (S5; emitted text
changes); (b) keep per-backend: the VM's sub-VM over synthesized velo,
native's per-struct C. *Recommendation: **(a)**, as its own slice after
S3: it is the one place "both backends call one native function" is
literally true, and it retires the sub-VM for the derived family.
Hand-written dunders stay (b) by necessity.*

**DEC-560-6 -- Native enum members.** (a) leave `enum velo_user_E`
(4 bytes) and accept that a struct with an enum field is not byte-identical
across backends; (b) native emits `int64_t` for every enum member
(emitted text changes for every program with an enum field; +4 B per such
member natively). *Recommendation: **(a)** now; revisit if S6 or a later
consumer wants a raw-pointer crossing of such a struct.*

**DEC-560-7 -- Caps.** The layout table is bounded by the checker's
instantiation caps (`record_struct_inst`); `VELO_EXTERN_MAX_FIELDS` (32)
stays the cap for `@extern` structs only (views and native structs passed
by pointer, `extern_ffi.h:180`); an ordinary struct keeps no new field cap
(`nfields` is `uint32_t`, `offsets[]` grows with it). *Recommendation:
accept as stated; no new cap.*

---

## 9. Pins and plants (summary; each slice's row in §7 is normative)

Pins: `test_vm_make_struct_stamps_layout` (S2), `test_struct_body_is_native_slots`
(S3: an int its value, a float its bits incl. -0.0/NaN/inf, a bool 0/1, a
sum field an inline pair, None 0), `test_vm_generic_struct_layouts_distinct`
(S2; `Box[int]` vs `Box[str]` kinds), `test_struct_cell_replaced_in_place`,
`test_struct_layout_field_types_resolved` (S3: `ftypes[]` -- the argument
itself, a layout-owned `List[int]`, NULL for a tuple-position parameter),
codegen parity `struct_slots`, VM-only `struct_cells_vm`, RSS rows
`struct_slots_1m` / `struct_cells_1m`, the `vm.tag_read_sites` delta.
Plants A-F as named in §6/§7; each bites a named pin, one at a time, in a
scratch copy (`tools/scratch_copy.sh`), never the tree. S3's, as run
(2026-10-15): C (the float store arm converts, `(int64_t)value.as.f`) --
`test_struct_body_is_native_slots` fails and the `struct_slots` VM value
moves; D (deepcopy copies a cell field's PAIR without recursing: the
pointee SHARED across the pool boundary) -- `struct_cells_vm`'s child
append reaches the parent's list and the child-minted variant returned in
a cell is a heap-use-after-free under the ASan run of `test_lang_vm`
(review finding: the first cut of the case replaced whole cells only and
passed under this plant); D2 (the inline-cell store writes a POINTER to
the value, the list model) -- the `struct_slots` and `struct_cells_vm`
values move and `test_lang_vm` dies with SIGSEGV; E (`ftypes[]` left NULL:
the run-time tag walk restored) -- `test_struct_layout_field_types_resolved`
fails and nothing else moves, by design (the walk is correct either way).
S4's, as run (2026-10-15): F (`velo_lang_struct_new` back to one `calloc`
per struct, no pool slot even -- the leanest non-arena mint) --
`scoped_pools_rss` kills both `struct_slots_1m` (50 MB cap) and
`struct_cells_1m` (82 MB cap); the S3 binary (`calloc` + pool slot) is
killed by both too.
