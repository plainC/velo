<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `@extern` marshalling -- one table for both backends (design round, gitea #569)

## Current state (2026-10-23): DEC-569-1..8 RULED (all recommendations); S0-S6 landed; #657 residue retired

**Ruling (user, 2026-10-16): DEC-569-1..8 = every §5 recommendation** --
X-macro header; plan side table; refuse `int`/`float` struct fields; row
cast + warning for constants; left to right; prefix by-value return
illegal; keep the `.def` regex + a comparison ctest; `@extern` only.

**S0 landed:** fixture library `tests/fixtures/extern_abi/` (bare soname);
corpus `tests/lang_cases/codegen/23_extern_abi.velo` run by
`test_lang_codegen_extern_abi` (ABSOLUTE `extern_abi_*` cases; S0's
`extern_div_dN_*` divergence pins, all since flipped);
`tests/system/scripts/extern_abi_complex.velo`; `VELO_PARITY_LIB_PATH`.

**S1 landed:** `include/velo/lang/extern_abi.h` (12 scalar rows + aliases +
11 shapes) replaces every per-ctype table and switch in both backends (no
`default:`); cross-check `test_lang_extern_abi.c`.

**S2 landed (the recorded plan):** `extern_plan.c` classifies every
`@extern` once over the checked program (C slots: kind, declared param,
velo arg, `Out[T]` pointee, the checker-resolved struct and its modelled
layout; the return; a coroutine's arg kinds and table index); `--dump-extern-plan`. Readers:
`build_extern_table` / `build_coro_table` (copies -- no `ci`/`p` cursor),
the three native wrapper emitters, the wrapper-shape predicates, the
dispatch gates, the call site, the coroutine spawn. Retired:
`classify_extern_type`, `find_struct_decl`, `extern_annot_struct` /
`extern_param_struct` (no BY-NAME struct lookup on the extern path), the
coroutine-kind twin. The rows gained a POS column (the S1 residue): the plan
refuses a slot its row does not admit. Leg 3: `tests/lang_cases/extern_plan.velo` as an absolute
dump + both backends under a Debug recorder
(`tests/unit/extern_plan_xcheck.c`, also over the whole corpus in
`test_lang_exit_plan`). Found + fixed: a coroutine extern with a `str`
param got a dead `velo_extwrap_` calling an undeclared C function.

**#657 landed (S2's residue, every item):** (1) the checker's parameter /
return / `Out[T]` / field rules read the POS column
(`typecheck_decl.c` `extern_scalar_spelled`; a field spells the row by NAME,
not an alias), so `test_extern_abi_positions` checks one
source -- designed change: a plain `float` VIEW field is refused; (2) the
VM descriptor carries the plan's `velo_arg` per slot (`velo_args`), read by
`extern_marshal`, its struct write-back and `velo_lang_extern_arg_kinds`
-- no second cursor; (3) the plan records a coroutine extern's
`coro_index`, read by `coro_lookup` through the resolved callee (the plan
lives for the whole VM compile); (4) native view-field reads ask
`cg_extern_view_field_kind` (the view model; pin `extern_abi_view_widths`);
(5) a dotted name (`lib.i32`) is never a row, in the checker or the plan; a
refined `Out[T]` has its own message; (6) leg 3's `extern_plan_dotted`
(`m.H`, `Out[m.H]`, a row-named handle `m.i32`); (7) no uncalled
`velo_extwrap_` beside a `runtime=` trampoline (11 corpus programs' C
shrinks; nothing else changed). Review fix-up: one annotation -> row reader
for every site (`velo_lang_extern_ann_ctype`, unqualified only); the VM
spawns an imported / aliased coroutine extern (the old name scan missed an
alias, a Debug kind-walk abort).

**S4 landed (D1 fixed):** extern / `@native` args join the call-arg
sequencing; `runtime="complex"` evaluates into statement temps. Pins
`extern_abi_arg_order{,_shapes,_native}`, `emit_arg_order`.
**S5 landed (D5 fixed):** every scalar arg crosses with its row's explicit C
cast; the checker warns on a constant the width does not hold (once per
position). Pin `extern_abi_const_narrow`.
**S3 landed (D2, D3, D4 fixed for every native build):** the checker
refuses a plain `int`/`float` transparent-struct field (hint: a width;
`typecheck.velo` `extern_struct_plain_int`/`_float`). Native emits, from
`velo_lang_extern_struct_model` (the VM's model), per crossing field
`_Static_assert`s on `offsetof`, member `sizeof` and float/int class, plus
`sizeof(T)` for a by-value return (`emit_extern_layout_asserts`). Pins
`extern_layout_{d2_prefix_ret,d4_field_order,member_width,member_class}`
(compile failure + assert text), `extern_abi_struct_ptr_prefix`. Residue: a
VM-only run of a D2/D4 shape is the README contract, not a check (D4's VM
answer stays pinned; D2 SIGSEGVs the VM). Views get the same three asserts (gitea #648, `emit_extern_view_asserts`: offsetof on the pointee type from `name=`, member size, member class; a `str` field asserts a char / void pointer); the plain-`float` view field was already refused by #657 item 1. The
VM resolves an extern's struct like native (recorded type, then
module-scoped; was first-by-name: two modules' `S` swapped layouts); a dotted
transparent struct in a signature is refused (native could not lower it).

**S6 landed (the #372 shapes, §6.1):** `tools/fuzz.sh --ext S` builds all
seven shapes over a C library GENERATED PER SEED beside the program
(`#H| `/`#C| ` lines, compiled by `fuzz.sh`), so shape 3 draws a random
layout on both sides; `--asan` runs the leak class through
`tools/parity-asan.sh`; `fuzz_smoke` runs `--ext all`. Not generated: a
strided `Array[U8]` view (a type error on a run-time-length array).

**What this is.** #563 §9's gap family: `@extern` conversion written twice
(VM `extern_ffi.c`, native `codegen_extern.c`), struct-by-NAME lookups, a
regex `.def` reader. §1 census, §2 measurement, §3 target, §4 slices, §5 DECs.

**Measured (§2; now the S0 corpus).** Scalars both ways, `bool`, NULL
`str`, handles, `Out[i32]`, counted buffers, struct widths, `runtime=
"complex"` AGREE, ASan-clean. Five divergences, all flipped: D1 (#627, S4)
argument order; D2 (#628, S3) prefix by-value return SIGSEGVs the VM; D3
(#629, S3) plain `int`/`float` struct fields; D4 (#630, S3) field order;
D5 (#631, S5) out-of-width constant. A uniform-out tuple declined the
WHOLE program (`codegen.c`), even uncalled; since #632 it declines per CALL
SITE (`codegen_gate.c`, rule text "values share one type") and an uncalled
declaration lowers (its wrapper is simply not emitted).

**Target (§3).** The row table (S1, landed) + ONE classifier run by the
checker and recorded per declaration (`extern_plan.c`, S2), read by the VM
descriptor builder, the native wrapper emitters and the gates in place of
the by-name lookups; a cross-check test walks every row (§3.4).

**Slices (§4):** S0, S1, S2, S3 (ahead of S2: it reads the layout model
directly), S4, S5, S6 LANDED. Not
this round: `@export`, Emit/GI callbacks beyond the table, the uniform-out
tuple decline.

---

## 1. Census (master `8803dccf`)

### 1.1 Who decides what an annotation means

| Reader | Where | What it derives |
|---|---|---|
| Checker | `typecheck_decl.c:1719` `extern_boundary_ok`, `:1733` `extern_param_boundary_ok`, `:1748` `extern_fixed_width_type`, `:2720` `check_extern_task`, `:3782` `check_extern_struct` (views / handles), `:3899` `check_native_extern_struct` (transparent fields; admits `int`/`float`) | admission per position; fixed-width -> velo `int`/`float` |
| Shared name table | `extern_ffi.c:44` `velo_lang_extern_scalar_ctype` (14 names) | name -> `velo_extern_ctype_t`; 29 callers in 11 files |
| Shape predicates (shared) | `extern_ffi.c:76` `_out_type`, `:99` `_emit_type`, `:118` `_u8_array_type`, `:138` `_u8_buf_type`, `:262` `_decl_has_outs` | already ONE copy each (a review once found three drifted copies) |
| VM descriptor builder | `compiler.c:7916` `classify_extern_type`, `:7988` `build_extern_table` (C-cursor `ci` vs decl `p`), `:7975` `find_struct_decl` BY NAME, `:7947` `extern_view_field`, `:8224` `coro_param_kind` | `param_kinds[]`, `out_mask`, layouts, `ret_kind` |
| VM layout model | `extern_ffi.c:291` `extern_ctype_size` (`default:` 8), `:311` `velo_lang_extern_layout_finish` (natural alignment) | modelled offsets for STRUCT_PTR / STRUCT_VAL / views |
| VM runtime | `extern_ffi.c:407` `ffi_type_for` (`default:` void), `:454` `extern_pack_field` / `:512` `extern_unpack_field` (`default:` INT), `:810` `extern_marshal`, `:1206` `extern_unmarshal`, `:1511` dispatch | the libffi call |
| Native sync wrapper | `codegen_extern.c:332` `emit_extern_wrappers`; `:101` `extern_scalar_c_type` (`default:` `int64_t`, no BOOL arm); `:151` / `:241` velo-facing int64/double; `:1804` `extern_needs_wrapper` | `velo_extwrap_<name>` |
| Native dispatch wrappers | `codegen_extern.c:998` noreturn, `:1243` complex; gates `codegen_classify.c:1891` / `:1971` | `velo_extnrt_` / `velo_extcpx_` |
| Native call site | `codegen_expr.c:3560-3620` (wrapper routing, bool `!= 0` normalisation `:3610`/`:4081`), `:3729` sequencing EXCLUDES extern | direct call or wrapper |
| Native helpers | `codegen_feature.c:1264` `extern_param_struct`, `:1279` `extern_param_is_float`; `codegen_async_spawn.c:38` `coroutine_param_ctype`; `codegen_struct.c:122` handle pins + view None fault | |
| MSVC `.def` | `cmake/VeloHostExports.cmake`, `cmake/host_exports.cmake` (regex over stdlib `.velo`) | host-symbol export list (resolution, not marshalling) |

Struct lookup is BY NAME on both sides (`find_struct_decl`,
`find_struct_by_name`) even where the checker resolved it
(`annotation_struct` is tried first only at three of nine native sites,
`codegen_extern.c:401`, `:475`, and `lower_out_velo_type`): the #563 K1
residue, and the reason a dotted `mod.H` type needed two separate fixes.

### 1.2 Per type, per direction

Columns: VM = pack (arg) / unpack (result) site; native = emitted
spelling; probe = §2 id (`=` agree, `!=` diverge, `-` not probed).

| Type / position | VM | Native | Probe |
|---|---|---|---|
| `int`, `i64` arg | `slots.i64` (`extern_ffi.c:1139` default arm) | velo `int64_t` expr into the prototype (direct) / `int64_t velo__aN` (wrapper `codegen_extern.c:451`) | p01 = |
| `i8..i32`, `u8..u64` arg | explicit `(intN_t)` narrowing `:1106-1131` | NO cast: prototype conversion of an `int64_t` (direct call) | p01 =, p01b != (D5) |
| `f32` / `f64` / `float` arg | `(float)` / `double` `:1132-1137` | `double` expr, prototype converts | p01 = |
| `bool` arg | `as.b ? 1 : 0` into `i32` `:1115` | `int64_t` 0/1, prototype converts | p02 = |
| integer returns | `ret.i` read of `ffi_arg` (libffi promotes) `:1284` | `int64_t velo__r = sym()` (C conversion) `:687` | p01 = (u64 max -> -1 both) |
| float returns | `ret.f32` widened / `ret.f64` `:1268` | `double velo__r` | p01 = |
| `bool` return | `ret.i != 0` `:1277` | `(call != 0)` at the expression `codegen_expr.c:3610` | p02 = |
| `None` return | `velo_lang_none()` `:1274` | `void` wrapper / statement | p06 = |
| handle arg / ret | `void *` / `velo_lang_extern_value` `:871`, `:1214` | the `name=` type verbatim `:448`; pin `velo_cghandle_ptr_*` `codegen_struct.c:122` | p08 = (NULL <-> None) |
| `str` arg | BORROWED bytes, NULL -> `""` `:1016`; dispatch deep-copies (`owned_strs`, `:1441`, `:1555`) | `velo__aN->velo__bytes` `:715`; nrt `velo__extern_strdup` | p02 = |
| `str` return | copy into pool; NULL -> `""`; `free=` releaser after copy, NULL-guarded `:1240-1263` | `velo_cg_extern_str` (`cgobj.h:1092`, NULL -> `""`), `free=` after copy `:799` | p02 = |
| `List[str]` arg | malloc `char *[]`, bytes borrowed, refused under `runtime=` `:874` | arena `char **`, `(void *)` cast, static empty fallback `:542` | - (stdlib pins) |
| `List[u8]` + `array_len` | malloc copy, `(uint8_t)` per element, `ARRAY_LEN` slot auto-filled `uint64` `:989`, `:863` | arena copy, `(size_t)velo__arrnN` `:592` | p09 = |
| `Array[U8]` + `array_len` | BORROW storage, strided view FAULTS `:925` | borrow, strided FAULTS `:654`; the fault TEXT is two literal copies (not `faultmsg.h`) | p09 = |
| transparent struct arg (by ptr) | calloc modelled size + 256 slack, pack BY OFFSET, writeback BY OFFSET (sync only) `:1031`, `:1366` | `T velo__cN = {0}` packed BY MEMBER NAME `:506`, `&velo__cN`, writeback by name `:772` | p10 =, p03 != (D4), p05 != (D3) |
| transparent struct ret (by value) | `FFI_TYPE_STRUCT` from MODELLED fields `:699`, unpack by offset `:1217` | `T velo__r = sym()`, ctor by member name `:822` | p05 != (D3), p04 != (D2, VM SIGSEGV) |
| struct arg, `runtime=complex` | input-only (no writeback, DEC-CX-3) | job packs, frees after fulfil | p11 = |
| struct ret, `runtime=complex` | as sync | `_Static_assert(sizeof)` <= 128 `:1346` | p11 = |
| `Out[scalar]` | zeroed `outbuf` slot, `extern_unpack_field` widen `:848`, `:1303` | `intN_t velo__oN = 0`, `&velo__oN`, cast to int64/double `:487`, `:867` | p06 = |
| `Out[handle]` | `outbuf.p` | `T velo__oN = NULL` `:483` | (examples/extern_out.velo) |
| `Out[bool/str/struct/None]` | refused by the checker; dormant `BOOL` pack arm `:470` | refused | - |
| uniform-out tuple | list | DECLINES the CALL SITE by name (#632; used to decline the whole program, even uncalled); an uncalled declaration lowers | p06b decline |
| view field read | `VELO_OP_EXTERN_VIEW` at modelled offset (`compiler.c:4874`) | real member access | (examples/extern_view.velo) |
| `Emit[T]` callback | two C slots: stub fn + run-owned envelope `:1062` | `int (*)(void *)`, `void *` + `emit_cast=` `:445`, `:741` | - (GI system rows) |
| coroutine args | `velo_module_arg_t` kinds `compiler.c:8224` | `codegen_async_spawn.c:38` | - |
| error returns | none at the boundary: a C status is a plain scalar the binding tests; only marshalling OOM / strided view / no tier scheduler fault (`faultmsg.h:216` for the last) | same | - |

### 1.3 Policy that is NOT per type

Ownership (`str` arg borrowed, `str` return copied, `free=` =
transfer-full, `List[str]` array owned / bytes borrowed, `Array[U8]`
borrowed and refused under `runtime=`), dispatch (`runtime=` deep-copies
`str`, struct args input-only), and the `nparams - nouts - nemits -
narraylens` velo arity (`extern_ffi.c:820`) are spelled once per backend
and agree today; they become COLUMNS of the plan (§3.2), not rows.

## 2. Measurement

Library: `probe.{h,c}` / `probe2.{h,c}` (`libprobe.so`, `libprobe2.so`)
in `/var/tmp/velo-scratch/extern-probes`; parity run with
`CC="cc -I$D -Wl,--no-as-needed $D/libprobe.so -Wl,-rpath,$D"` (parity.sh
links only `--link-libs` aliases; a path `lib=` needs the CC override --
S0 makes this a fixture).

| Probe | Shape | parity.sh | parity-asan (native) |
|---|---|---|---|
| p01 | i8/u8/i16/u32/u64 args via a non-constant, u64/u32/i8/u8/f32 returns, f32 arg incl. `1e40` | 0 agree | clean |
| p01b | `echo_i8(300)` constant | **4** (`-Werror=overflow`) | - |
| p02 | bool 1024, bool arg, NULL str, static str, `chr(0)` in a str arg | 0 | clean |
| p03 | transparent struct, fields reordered vs C | **5** (30102 / 30201) | clean |
| p04 | by-value return, 2 of 3 C fields modelled | **5** (VM SIGSEGV in callee: sret pointer garbage) | clean |
| p05 | `int` fields over `int32_t` members, arg + by-value ret | **5** (15 vs 0; `6 7` vs `30064771078 <garbage>`) | clean |
| p06 | `-> None` + one `Out[i32]` (bare) | 0 | clean |
| p06b | `-> i32` + `Out[i32]` + `Out[u8]` | 3 (uniform tuple) | - |
| p07 | `pair(side(1), side(2))`, `pair(trace(3), trace(4))` | **5** (order) | clean |
| p08 | handle in / out, NULL both ways | 0 | clean |
| p09 | `List[u8]` with 256/257/-1 elements, empty list, `Array[U8]` filled by callee | 0 | clean |
| p10 | struct of i8/u32/f32/u64, narrowing in, callee writes, widening back | 0 | clean |
| p11 | `runtime="complex"`: struct arg, u8 ret, by-value struct ret (`VELO_EXTERN_SCHEDULERS=1`) | 0 | - |

Under the ASan VM (`build-asan/src/velo`): p04 is a SEGV inside
`pr_make_big3` (the callee stores through the sret register libffi
never set; log `asan-vm-p04.txt`). p05's by-pointer half (`wh_area`)
reads within the 256-byte slack, so ASan is silent and the answer is
just wrong; its by-value half (`make_wh`) is D2's mechanism: libffi
reads a modelled 16-byte struct from rax:rdx while the callee returns 8
bytes in rax -- the class the slack comment at
`extern_ffi.c:384` already names as invisible.

Root of each finding:

- **D1** `codegen_expr.c:3729` `seq_args = !is_extern_call && ...`. The
  comment says "its cross-backend order is not the VM's to begin with";
  measured, the VM evaluates left to right like any call, so the
  exclusion IS the divergence. Applies to `@native` calls by the same
  predicate (not probed).
- **D2** `extern_ffi.c:699-714` builds `FFI_TYPE_STRUCT` from the
  modelled fields; the in-code comment at `:383` concedes "a prefix model
  there is an ABI mismatch slack cannot fix", while README's complex
  paragraph calls a shorter prefix "legal". Nothing refuses it. The
  crash is ABI-dependent (sret above 16 bytes on SysV, above 8 on Win64);
  any size mismatch misclassifies.
- **D3** `check_native_extern_struct` (`typecheck_decl.c:3899`) admits
  `TY_INT`/`TY_FLOAT` fields -- a RECORDED decision (the view twin's
  comment, `:3841-3848`: "the native (transparent) struct keeps its
  established int/float admission"), which DEC-569-3 (a) reverses; the
  view check refuses them (README "a plain `int`/`float` is refused,
  because it does not name the C member's width"). The transparent
  struct has the same problem and no refusal.
- **D4** `codegen_extern.c:506-521` / `:772` pack by member NAME
  ("field ORDER is irrelevant", `:276`); the VM by declaration ORDER.
- **D5** the direct call passes `((int64_t)300)` to an `int8_t`
  parameter; gcc's `-Woverflow` on a constant is fatal under
  `tools/codegen_parity.cflags`. The VM narrows explicitly
  (`extern_ffi.c:1106-1131`); a wrapper converts a non-constant `int64_t`
  through the prototype, so the warning never fires there (an explicit
  `(int8_t)((int64_t)300)` compiles clean under the parity cflags).

## 3. The target

### 3.1 The row table (`include/velo/lang/extern_abi.h`)

```c
/* X(ID, velo name, C spelling, ffi type, size, slot kind, positions) */
#define VELO_EXTERN_SCALAR_ROWS(X)                                         \
    X(INT,  "int",   int64_t,  sint64, 8, VELO_LT_INT,   P_ALL_SCALAR)      \
    X(I8,   "i8",    int8_t,   sint8,  1, VELO_LT_INT,   P_ALL_SCALAR)      \
    ...                                                                     \
    X(BOOL, "bool",  int32_t,  sint32, 4, VELO_LT_BOOL,  P_ARG | P_RET)     \
    X(F32,  "f32",   float,    float,  4, VELO_LT_FLOAT, P_ALL_SCALAR)
```

- The X-macro (not a `const` array) because three consumers need the C
  spelling as TOKENS: native emits it as text (`#C`), the VM's pack /
  unpack expand `(C)v.as.i` / `memcpy` per row, and the cross-check test
  casts with it. `velo_lang_extern_scalar_ctype`, `ffi_type_for`,
  `extern_ctype_size`, `extern_ctype_slot_kind`, `extern_pack_field`,
  `extern_unpack_field`, `extern_scalar_c_type`, `extern_param_is_float`
  and the `"double" : "int64_t"` ternaries (`codegen_extern.c:151`, `:241`,
  `:460`, `:1126`, `:1469`) all become row expansions.
- Non-scalar SHAPES (HANDLE, STR, STR_ARRAY, U8_ARRAY, U8_BUF,
  STRUCT_PTR, STRUCT_VAL, EMIT_FN/ENV, ARRAY_LEN, VOID) are an enum
  `velo_extern_shape_t`; the VM marshal / unmarshal and each native
  emitter `switch` over it with NO `default:`. A new shape is a compile
  error in every consumer, which is what the eight `default:` arms
  (`extern_ffi.c:305`, `:347`, `:444`, `:501`, `:565`, `:1138`, `:1283`,
  `codegen_extern.c:124`) prevent today. `-Werror=switch` sees only a
  switch whose controlling expression has ENUM type, and kinds travel as
  `uint8_t` today (`param_kinds[]`, `ffi_type_for(uint8_t)`): the shape
  and ctype switches take `velo_extern_shape_t` / `velo_extern_ctype_t`,
  and the scalar arms stop being switches at all (row expansions, total
  by construction).
- The `positions` column encodes admission (arg / ret / out / field /
  view / coro); the checker's `extern_boundary_ok` family and the views'
  fixed-width rule read it, so "bool is not an Out" or "int is not a
  field" is one bit, not a comment beside a dormant arm.
- Fault texts (strided `Array[U8]`, the "Emit cannot cross a runtime=
  dispatch" belt, `List[str]` under `runtime=`) move into `faultmsg.h`
  rows like `EXTERN_NO_SCHEDULER` already did.

### 3.2 The plan (`extern_plan.c`)

The checker classifies each `@extern` declaration ONCE into
`velo_lang_extern_plan_t { ret slot; slot[] { row | shape, out?, layout *,
sdecl *, c_index, velo_index }; nouts; nemits; narraylens; wrapper
needs (arena / latch / str copy) }`, keyed by decl (the `cancel_plan.c`
side-table shape), with `--dump-extern-plan` and a recorder
cross-check. Readers: `build_extern_table` (the `ci`/`p` cursor and the
count/fill pair go: the plan already has both indices),
`emit_extern_wrappers` / `_nrt_` / `_cpx_`, `extern_needs_wrapper` and
the eight `extern_has_*` / `extern_returns_*` predicates, the gates
`complex_` / `noreturn_extern_signature_ok`, and the coroutine arg kind
(`compiler.c:8224` and `codegen_async_spawn.c:38` collapse). The
`sdecl` is the checker's resolution, so `find_struct_decl` /
`find_struct_by_name` leave the extern path.

### 3.3 One layout rule

A transparent struct (arg or return) and a view share the rule the
VIEW already has: fixed-width or `str` fields only (D3), declared as
the C struct's leading members IN ORDER (D4). Native keeps member-name
access (so the C compiler checks names) and additionally emits, from
the SAME modelled layout the VM uses, one
`_Static_assert(offsetof(T, m) == <off>, "...")` AND
`_Static_assert(sizeof(((T *)0)->m) == <row size>, "...")` per field
(the width: an `i64` over an LLP64 `long` keeps its offset and changes
size), plus, for a BY-VALUE RETURN, `_Static_assert(sizeof(T) ==
<size>, ...)` (a prefix model is illegal there, D2) and a `_Generic`
float-vs-integer check per field (equal size, different libffi class).
The asserts are per platform, so S3 builds `build-win` too. Any build that compiles the native C
(every parity run, CI) then refuses a layout the VM would mis-read;
the VM-only user keeps the documented contract. The 256-byte slack
stays for by-pointer prefixes.

### 3.4 The cross-check unit test (`tests/unit/test_lang_extern_abi.c`)

1. **Rows vs C.** For each scalar row and each edge value in a fixed
   list (integer rows: 0, -1, min, max, and max+1 / 2^63 spelled
   through `uint64_t`; float rows only: 0.1, 1e40, NaN -- a float to
   integer conversion out of range is UB in C), compare
   `extern_unpack_field(extern_pack_field(v))` (the VM path) against
   `(int64_t)(C)v` / `(double)(C)v` expanded from the same row in the
   test TU (native's semantics), and `sizeof(C) == size`,
   `ffi_type_X.size == size`.
2. **Layout model vs C.** An X-macro-generated C struct per probe
   layout (mixed widths, the `struct tm` prefix, a `str` field): the
   VM's `velo_lang_extern_layout_finish` offsets == `offsetof`.
3. **Plan vs both emitters.** For each declaration in a fixture module
   (one per shape x position), the plan dump, the VM descriptor's
   `param_kinds`/`out_mask`/`nparams`, and the native wrapper's
   parameter spellings agree slot by slot -- compared IN-PROCESS by
   reading the plan the native emitter consumed (an `--emit-c` grep of
   `velo_extwrap_` would see only wrapped declarations). Plant: change one row's C spelling; legs 1 and
   3 fail.
4. **End to end.** The probe corpus becomes codegen-parity cases over
   a built test library (`tests/fixtures/extern_abi/`, a CMake
   `SHARED` target the harness links), so `apps_velo_codegen_parity`-
   style runs exercise a real `lib=` path rather than libc only.

## 4. Slice plan (one lane each; corpus-identical = VM bytecode AND `--emit-c` identical over the 5.5k-program corpus except where named)

| Slice | Model | What lands | Proof | Retires |
|---|---|---|---|---|
| S0 fixture library **(LANDED)** | Opus | `tests/fixtures/extern_abi/` (probe.c/probe2.c generalised, `PR_API` exports so MinGW/MSVC build it) as a CMake shared lib; `lib=` names it by bare soname (`libvelo_extern_probe.so`): the unit binary `test_lang_codegen_extern_abi` links it into each generated program (-I/-L/-rpath) and finds it for the in-process VM through its own RUNPATH; `tools/parity.sh` / `parity-asan.sh` learn `VELO_PARITY_LIB_PATH` (`tools/parity_lib_path.sh`, no CC override); cases in `tests/lang_cases/codegen/23_extern_abi.velo` (POSIX; the Windows `.dll` story is a later row): p01 (every width both ways), p02, p06, p08, p09, p10 plus a fitting struct ptr/ret as 9 ABSOLUTE `extern_abi_*` cases; p11 (`runtime="complex"`) as `tests/system/scripts/extern_abi_complex.velo` in the runtime-extern parity loop with an absolute expectation. **Deviation from the plan:** p07/p04/p05/p03/p01b became `extern_div_d1..d5_*` CASES pinning each backend's CURRENT answer (D2's VM half skipped: it SIGSEGVs) instead of comment rows, so S3/S4/S5 must flip a pin | the cases pass; `cases_registered`; `codegen_parity_asan` runs the 9 `extern_abi_*` cases (ASan clean) | the libc-only coverage of the extern path |
| S1 row table **(LANDED)** | Opus | `extern_abi.h` + every row expansion of §3.1; shapes enum switched with no `default:`; extern fault texts into `faultmsg.h`; legs 1-2 of the cross-check | corpus-identical; plant: one row's SIZE -> legs 1-2 fail (measured: U32 4->8 also fails `extern_abi_struct_widths`); a C token of the right size but wrong signedness -> leg 1's signedness check; the libffi column's signedness is held only by the S0 corpus (return direction) | eight `default:` arms, the 5 int64/double ternaries, two fault-text copies |
| S2 recorded plan **(LANDED)** | **Fable** (ran as Opus + mitigations) | `extern_plan.c`, `--dump-extern-plan` (one `cli_options.spec` row), recorder cross-check; `build_extern_table`, the three native emitters, the predicates and gates read it; by-name struct lookups leave the extern path; leg 3 | corpus-identical (measured: `--emit-c` and `--dump-bytecode` byte-identical over 5,921 programs -- examples, every `@case`, stdlib, apps-velo, modules, system scripts -- except the new leg-3 fixture, after the coroutine-wrapper fix); recorder 0 disagreements over ~4,600 declarations; plant: drop an ARRAY_LEN slot from the plan -> leg 3 + the recorder fail (plus a plant per reader class, see the commits) | `classify_extern_type`, `find_struct_decl`, the `ci`/`p` two-cursor walk, the coroutine-kind twin, every native by-name extern struct lookup |
| S3 layout soundness (BEHAVIOUR) **(LANDED)** | **Fable** (ran as Opus + mitigations) | D3: checker refuses `int`/`float` fields in a transparent struct (hint: name a width); D4/D2: native `_Static_assert` per field offset + by-value-return `sizeof`; README contract text (prefix legal by pointer only) | p05 a typecheck row (D3); p03/p04 a C compile error naming the field, pinned by a codegen UNIT row that expects the compile failure and the assert text (parity's rc 4 is not an `assert_codegen` expectation); `build-win` + wine gates; stdlib / GI corpus unchanged (sampled bodied structs -- TS, LLDivT, Tm, Cap128 -- already use fixed widths; S3 pre-counts first) | D3; D2/D4 for every NATIVE build -- a VM-only run stays the documented contract (named residue) |
| S4 argument order (BEHAVIOUR) **(LANDED)** | Opus | the call-arg sequencing (`codegen_expr.c:3729`) admits extern and `@native` calls: hoist each side-effecting velo argument into a comma temp BEFORE the Emit fan-out / Out slots / array_len are spelled | p07 as a parity case; `--emit-c` changes only for extern calls with a side-effecting argument (diffed, counted: 8 of 5643 corpus programs, every hunk an extern / `@native` call with a call argument); parity-asan | D1 |
| S5 constant narrowing (BEHAVIOUR) **(LANDED)** | Opus | per DEC-569-4: the row's C spelling emitted as an explicit cast at every scalar argument (direct and wrapper), plus a checker WARNING for a constant outside the declared width | p01b as a parity case (both wrap); `--emit-c` changes by the cast (diffed: 246 of 5643 corpus programs, every hunk an added row cast); the warning fires in no stdlib / example / app program | D5 |
| S6 fuzzer shapes **(LANDED)** | Opus | §6 (as landed: §6.1) | teeth per shape: §6.1's table, every plant found, the layout plant as class 4 only | the #372 row for this family |

Why Fable for S2 and S3: S2 rewrites the descriptor builder whose
count/fill and two-cursor arithmetic produced a recorded heap
corruption and an Emit-slot ASan SEGV (comments at `compiler.c:7996`,
`:8073`, `extern_ffi.c:1348`); S3's failure mode is a silent wrong
answer or a VM crash in a real binding, and its refusal changes what the
stdlib / GI generator may emit.

Sequencing: S0 first (it is the measuring stick for every later
slice). S1 and S4 are independent of each other; S2 needs S1's rows; S3
needs S2's plan (the layout lives there); S5 needs S1. S4 touches
`codegen_expr.c`'s call lowering -- serialize with any #563 / #567 lane
editing the same seam. The GI binder (`gi_bind.velo`) emits transparent
structs: S3 must run its generator corpus before landing.

## 5. Decisions for the user

**RULED 2026-10-16 (user): DEC-569-1..8 = (a), (a), (a), (b), (a), (a), (a),
(a) -- every recommendation below.**

- **DEC-569-1 table form.** (a) X-macro header (`faultmsg.h`); (b)
  `const` row array (`g_natives`). **Recommend (a):** the native
  emitter, the VM's typed pack and the test all need the C type as a
  token; a row array would carry it only as a string and the VM would
  keep its own switch.
- **DEC-569-2 where classification is recorded.** (a) a plan-TU side
  table keyed by decl (§3.2); (b) fields on `velo_lang_extern_desc_t`
  computed by the checker. **Recommend (a):** the native backend never
  builds a desc, and the plan shape already has a dump + recorder
  pattern.
- **DEC-569-3 plain `int`/`float` in a transparent struct (D3).** (a)
  refuse, as views do; (b) give `int` a meaning (C `int64_t` member) and
  keep native's C conversion. **Recommend (a):** (b) still lets the VM
  pack 8 bytes over a 4-byte member, the bug itself; a width is what
  the boundary needs.
- **DEC-569-4 constant narrowing (D5).** (a) checker ERROR (the #614
  precedent for `int()` of an out-of-range float constant); (b) explicit
  row cast natively + a WARNING. **Recommend (b):** the non-constant
  value already wraps on both backends, and an error for the constant
  only would make `f(300)` and `f(x)` with `x = 300` disagree in
  acceptance; the cast is the row's own spelling.
- **DEC-569-5 argument order (D1).** (a) left to right on both, like
  every other call; (b) declare it unspecified for `@extern`. **Recommend
  (a):** the invariant is that backends agree; (b) leaves a silent
  divergence the fuzzer will keep finding.
- **DEC-569-6 prefix model on a by-value return (D2).** (a) illegal,
  enforced by native `sizeof` assert and stated in README; (b) teach
  the VM to call through a pointer-returning thunk -- impossible
  without the real C type. **Recommend (a).**
- **DEC-569-7 the MSVC `.def` reader.** (a) keep the regex parser in
  `host_exports.cmake` (it runs before `velo` exists) and add a ctest
  that compares its list with `--dump-extern-plan` over the stdlib; (b)
  bootstrap a velo to generate it. **Recommend (a):** (b) is a build
  cycle; the comparison pins drift at the one point it can occur.
- **DEC-569-8 scope.** (a) the table covers blocking calls, dispatch
  wrappers, views and coroutine arg kinds; `@export` (C calling velo,
  `codegen_export.c`) stays out; (b) include `@export`. **Recommend
  (a):** `@export` reuses the fixed-width names but owns its own
  lifetime rules; it can read the rows later without a design change.

## 6. Fuzzer shapes for #372

The generator (`tools/fuzz/gen.velo`) cannot reach an `@extern` today
(its declarations are templated text). Each shape is a templated
declaration block over the S0 fixture library plus a random call site,
behind one knob, with a teeth run in a scratch copy before it ships:

1. **Scalar width sweep.** A random row (§3.1) x random position (arg,
   return, `Out`) x a value from the edge pool (constant AND laundered
   through a helper task, the D5 pair). Teeth: flip one row's VM pack to
   a wider type.
2. **Argument order.** An extern call whose arguments mix the
   side-effecting `tag` helpers with pure expressions, two to four deep,
   incl. a nested extern call as an argument. Teeth: re-exclude extern
   from sequencing (D1).
3. **Struct layout.** A random transparent struct (2-6 fixed-width
   fields drawn from the rows, in C order) generated together with its C
   counterpart in the fixture (a generated header + `.c`, compiled per
   seed), passed by pointer, mutated by the callee, returned by value.
   Teeth: reorder two fields on the velo side only (D4) -- must now be a
   C compile error, never rc 5.
4. **Strings and ownership.** `str` args with `chr(0)`, empty, long;
   `str` returns NULL / static / `free=`-owned (fixture `strdup`), under
   `parity-asan` (the leak class). Teeth: drop the `free=` call on one
   side.
5. **Counted buffers.** `List[u8]` with out-of-byte elements, empty;
   `Array[U8]` full, sliced, strided (the fault position on both).
6. **Handles.** NULL in and out, `== None`, a handle stored in a
   container and passed back.
7. **Dispatch** (under #372's concurrency knob): shapes 1 and 3 behind
   `runtime="complex"` with `VELO_EXTERN_SCHEDULERS`, incl. a bounded
   `Domain` that abandons the wait.

### 6.1 As landed (S6, 2026-10-22)

- **A library per seed, not the S0 fixture.** `tools/fuzz/gen.velo`
  (`--ext S`) prints the C header as `#H| ` comment lines and the source as
  `#C| ` lines; `tools/fuzz.sh` extracts them into `seed_<N>.ext/`,
  compiles `libvelo_fuzzext.so` (`-Wall -Wextra -Werror`; a failure is a
  generator failure) and runs parity with `VELO_PARITY_LIB_PATH` on it and
  `VELO_EXTERN_SCHEDULERS=1`. The C never prints and never relies on UB
  (except an out-of-range double -> `float`, an f32 return or field: ISO C
  6.3.1.5 UB, defined under Annex F -- gcc/glibc give inf).
- **Shapes as generated** (`docs/fuzzer.md` "v2 slice 4" has the detail): 1
  every row of `VELO_EXTERN_SCALAR_ROWS` plus the `float` alias, at arg /
  return / `Out[T]`, with pool and width-edge values, constant or laundered;
  2 `xp2`..`xp4` over side-effecting tags and nested extern calls; 3 a
  random 2-6-field struct and its C twin (by pointer, mutated; by value; a
  C digest); 4 `chr(0)` / empty / long `str` args, NULL / static /
  `free="free"` returns; 5 `List[u8]` incl. out-of-byte and empty,
  `Array[U8]` whole and sliced (a slice past the end is the fault edge);
  6 NULL handles in and out, in a List and a Dict; 7 `runtime="complex"`
  scalar and struct results as bindings over a local argument, and a
  bounded `Domain` abandoning a slow call. **Not generated:** a strided
  `Array[U8]` view (`a.slice[..]()` needs a statically shaped source --
  a type error here), a complex call with a call argument (it declines).
- **Teeth** (each plant in a `tools/scratch_copy.sh` copy through
  `tools/teeth_run.sh -d`, one at a time, the family run alone; smoke =
  `fuzz_smoke`'s 15 seeds
  with `--conc mix --ext all`; the unplanted build agrees on every seed):

| Plant | smoke | targeted run | class |
|---|---|---|---|
| the VM reads an `i16` 4 bytes wide (`velo_lang_extern_unpack_scalar`) | 6/15 (shape 3's writeback and by-value return, shape 7's complex struct result) | `--ext 1`: 0/40, 2/120 (an `Out[i16]` with a negative value) | 5 |
| D1 re-planted: an extern call leaves the call-arg sequencing (`codegen_expr.c`) | 8/15 | `--ext 2`: 29/40 | 5 |
| D4 re-planted in the GENERATOR: two struct fields swapped on the velo side only | 9/15 (6 checker-rejected: the swapped ctor) | `--ext 3`: 25/40 class 4, 0 class 5 | 4, the `_Static_assert` naming the field |
| native drops `free=` (`codegen_extern.c`) | `--ext 4 --asan`: 15/15 (LeakSanitizer); plain parity: 0/15; the unplanted `--asan` control: 0/15 | -- | 5 (asan) |
| a sliced `Array[U8]` crosses from its base, not its offset | 0/15 (`xt` runs last; an earlier fault often ends the program first) | `--ext 5`: 8/40 | 5 |
| the VM returns a NULL handle as a live one | 15/15 | `--ext 6`: 40/40 | 5 |

  Shape 7 has no plant of its own: the `i16` plant reaches it (the complex
  struct result).
- **Campaign:** 2000 seeds (20000-21999, `--conc mix --ext all`, sizes 1-6,
  every child caged): 1999 agree, 0 declines, 0 checker rejections, 0
  library failures, every `ext_*` key reached. A first 322-seed attempt
  found one generator bug (6 seeds): an all-float struct's C digest left
  its parameter unused, refused by the library's `-Werror` (fixed:
  `(void)p;`). The one class 5 (seed 20134, `--conc 1`) is in the slice-3
  CONCURRENCY family, not in an `@extern` line: two channel workers'
  lines swap around a `time.sleep(1ms)` park, i.e. the N = 1 order depends on
  the wall clock under a loaded box; 0 of 24 caged reruns reproduce it
  (saved under the lane's findings for filing as a generator-timing
  issue, not a backend one).
