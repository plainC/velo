<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# One numeric semantics for both backends (gitea #548, #429)

## Current state (2026-10-23): DEC-548-1..5 RULED (all recommendations); S1-S4 LANDED; #548 COMPLETE (S5 does not run: DEC-548-3 ruled keep); #772 LANDED (native int `+ - *` through the helpers)

**Rulings (user, 2026-10-15), every one its recommendation:** DEC-548-1 (a)
wrap, pinned by absolute rows; DEC-548-2 (a) `int()`/`round()` of
nan/inf/out-of-range FAULT (S3); DEC-548-3 (a) keep the double compare for
0.1.2 (S5 does not run); DEC-548-4 (a) the one constant fold lives in a
`velo_lang` `.c` (S2); DEC-548-5 (a) `tools/parity-ubsan.sh` + the
`codegen_parity_ubsan` ctest gate (skips 77 without `build-ubsan/`).

**S1 landed (gitea #548 S1):** `int_ops.h` gained `velo_lang_irange_len`
(VM `range.c`, native `velo_cgrange_new`, both for-range count emissions;
include latch `native_has_range_loop`, gone since #772: `int_ops.h` is
always included), `velo_lang_iabs` and
`velo_lang_islice_at` (the four strided walks). Pins: absolute rows in
`tests/lang_cases/codegen/22_numeric_edges.velo` (`numeric_*`, run under
UBSan on both sides by `codegen_parity_ubsan`, `tools/parity-ubsan.sh`).
Proofs at landing: run output changed only for the N1 programs; teeth on
`codegen_stmt.c` and `cgrt.h` (full record §5.0). Gate reading AT THE TIME
(superseded by #789, below: generated C then kept `-fwrapv` with the
signed-overflow check off, so overflow reports came from the VM side, where
N6/N7 fired).

**N1 RESIDUE = gitea #587, CLOSED** (both walkers leave before an advance that
would cross the stop, `stop - v > step` unsigned; #563 S3's lane).

**S2 landed:** `velo_ast_fold_int` (ast.c) is THE constant fold (the
checker's `try_fold_int` wraps it); codegen prints the folded literal only
for a subtree that WRAPS (#429/N3); `const_int_index`/`tuple_const_pos` read
it (N8, no INT64_MIN negation UB); `~` on a runtime bool emits
`(((int64_t)(x)) ^ -1)` (#581/N2; a plain cast is not enough, gcc's
-Wbool-operation looks through it). `--emit-c` identical over 3,933 corpus
programs; pins `int_const_wrap_fold`, `bool_tilde` (absolute).

**S3 landed (gitea #582, DEC-548-2):** `include/velo/lang/float_ops.h`
(`f2i`/`fround`/`fdiv`/`ffloordiv`/`fpow`, the leaf float twin of `int_ops.h`)
read by both backends; the ONE fault row `VELO_LANG_FAULT_FLOAT_TO_INT`;
`round` of an int-like is the identity. Proofs, pins, teeth: §5.1.

**S4 landed (gitea #583):** `int_ops.h` gained `velo_lang_imin`/`imax`
(integer compare) and `velo_lang_ishl`/`ishr`/`ishift_ok` (a count outside
[0, 64) faults, `<<` wraps, `>>` arithmetic through the complement), read by
both backends; `docs/lang/README.md` "Numbers" states the rules. Pins
(absolute): `numeric_minmax_int_past_2p53`, `numeric_shift_edges`,
`numeric_wrap_rows`, `numeric_int_float_compare_widens`,
`shift_range_fault_*`. Teeth and the 1,474-program identity proof: §5.2.

**#772 landed:** native runtime int `+ - *`, unary `-`, `+=`/`-=` and the
for-range loop var call `velo_lang_iadd/isub/imul/ineg` (`cg_int_wrap_fn`;
sites listed in the `cg_*_int_wraps` predicate docs, `codegen_types.c`); a
constant subtree keeps the raw operator. Left raw: bounded advances/counters.
Proof: without `-fwrapv`, under `-fsanitize=signed-integer-overflow`, 233
programs run clean natively. Pins `numeric_wrap_*`. **#789 landed:**
`-fwrapv` is gone from the preamble note and from `tools/codegen_parity.cflags`
(so from parity-ubsan's native side, whose `-fno-sanitize=signed-integer-
overflow` went too); `codegen_parity_ubsan` stays 235/235 clean on both sides,
now with the signed-overflow check live on the native one. The product builds
of checked-in units keep `-fwrapv` as a belt.
**#787 landed:** a compound store reads its target BEFORE the RHS on both
backends (README "Numbers"; `compound_old_decl`, `codegen_stmt_lower.c`).
**#788 landed:** a compound sum must fit its slot (`aug_sum_narrows`). **#810:** an inferred local is the exception: `x += v` rewrites to `x = x + v` and rebinds like the plain form.

**#548 COMPLETE.** S5 (exact int/float compare) does not run: DEC-548-3 was
ruled (a) keep; it is re-opened only if a user hits the asymmetry.

---

### Design round (2026-10-15, as written before S1)

**What this is.** Area 5 of the convergence programme (#412 family): the
integer and float operators and the numeric conversions. `int_ops.h` already
holds ONE copy of `//`, `%`, `**`, the wrap rule for `+ - *` and unary `-`,
slice bounds and the scalar hash, and BOTH backends call it for `// % **`.
This round censuses the rest (§1-§2), hunts divergence on edge inputs (§3) and
designs the one-definition target (§4), as `docs/vm-native-strings-design.md`
did for strings.

**The hunt (§3).** 130 probe programs (`/var/tmp/velo-scratch/numeric-probes/`,
not in the repo; `gen.py` regenerates 125 of them, `extra/` holds 5) through
`tools/parity.sh`, every one also run on a UBSan build of the VM and natively
compiled with the parity cflags plus `-fsanitize=undefined,float-cast-overflow`.
Result: 102 parity, 20 checker rejections / declines, **3 DIVERGE (exit 5)**,
**5 did-not-compile (exit 4)**, and 15 probes that trip UBSan on one or both
sides (13 generated + j02/j04). The real differences, each a bug to file (§3.3):

- **N1 (DIVERGE) native `range()` count overflows**: `range(INT64_MIN, INT64_MAX,
  INT64_MAX)` runs 0 times natively, 3 on the VM (signed span formula,
  `codegen_stmt.c:1011-1049`, `cgrt.h:897`; the VM's `range.c:75` negates
  `step` signed, UB at INT64_MIN).
- **N2 (exit 4) `~` on a runtime bool** emits `~` on a C `bool`
  (`-Werror=bool-operation`); the VM answers -2 (B2I then BITNOT).
- **N3 (exit 4, = #429, DEC-563-7 RULED: wrap at fold time)**: five constant
  overflow shapes (four programs); every RUNTIME wrap agrees under `-fwrapv`.
- **N4 (shared UB) `int(float)` / `round(float)`** of NaN, inf, |x| >= 2^63 are
  a bare `(int64_t)` cast on both (`string.c:699`, `native.c:135`,
  `codegen_expr.c:3224, 3258`): INT64_MIN at run time, a saturated constant
  when gcc folds it. DEC-548-2 (fault, recommended).
- **N5 (shared wrong answer) `min`/`max` on ints compare as double**:
  `max(2**53, 2**53+1)` is 2**53 on both. Parity is blind; an absolute pin sees it.
- **N6 (VM UB) `abs(INT64_MIN)`** raw negation `native.c:161` (the velo binary
  has no `-fwrapv`). **N7 (UB at four sites)** the slice walk's trailing `k += step`
  (`cgkeyed.h:257`, `cgobj.h:1051`, `list.c:233`, `vm_ops_list.inc:391`).
  **N8 (compiler UB)** `typecheck_types.c:557`, `codegen_render.c:80` (#429). **N9 (documented asymmetry, DEC-548-3)**
  int/float compare and `in` widen to double past 2^53 on both.

**Target (§4).** `int_ops.h` keeps the integer rules and gains `iabs`,
`imin/imax`, `ishl/ishr` (range-checked), `irange_len`, `islice_at`; the
#429 fold is one AST fold function in a `velo_lang` `.c` (DEC-548-4); a new leaf twin
`include/velo/lang/float_ops.h` holds `f2i` (the DEC-548-2 rule), `fround`,
`ffloordiv`, `fdiv` (the zero rule), `fpow`, and the int/float compare rule;
both backends call them, codegen emits the helper NAME, never the operator,
wherever an edge exists. Floats-to-text already has one copy
(`formatlang.c`, §2) and needs no slice.

**Slices (§5)** S1 N1+N6+N7 (run output identical except the three range
programs; the emitted range count and an include latch change); S2 N2+N3+N8
(constant fold + the bool cast); S3 the float twin
under DEC-548-2; S4 N5 exact min/max; S5 (only on DEC-548-3 = exact) the
compare rule. **DECs (§6)** DEC-548-1..5, all with recommendations.

**#372 fuzzer shapes (§7):** float literals and `/ // **`, runtime shift
counts, `int()`/`float()`/`round()`/`abs()`/`min`/`max` over edge constants,
wide `range()` spans, bool operands, `~`.

**NEXT:** see the Current state header above (S1 + S2 landed; S3 next).

---

## 1. What each backend does, per operation

Lines are at master `0def60fe`. The VM's opcode arms live in
`src/velo/lang/vm_ops_scalar.inc` (a fragment included into `vm.c`'s dispatch
switch; "inc:" below); the compiler picks the opcode in `compiler.c`
(`binop_int_typed` :2270, `binop_float_typed` :2316, the binary lowering
:3020-3080 where `a_intlike` :3032 covers int/bool/enum/char and `mixed` :3044
inserts I2F; unary :2857-2900, bool gets B2I before NEG/BITNOT). Natively the
expression emitter is `codegen_expr.c` (binary :337-903, unary :904-943), the
gate `codegen_gate.c` (binary :989-1287, unary :1289-1305); every int literal
is `((int64_t)N)` and INT64_MIN is spelled `INT64_MIN` (`codegen_cx.c:219-229`).
Generated C is compiled with `-fwrapv` (`tools/codegen_parity.cflags:33`,
`src/CMakeLists.txt:727-742`); the `velo` binary itself is NOT (only the
`.gen` units, apps, modules and plugins get the flag), which is why a raw
negation in `native.c` is UB where the same expression in `cgrt.h` wraps.

| Op | VM | native | shared? |
|---|---|---|---|
| int `+ - *` | ADD/SUB/MUL_INT -> `velo_lang_iadd/isub/imul` (inc:61-78) | raw `(a OP b)` via `native_binop` (`codegen_types.c:2337-2362`, `codegen_expr.c:885-902`); wraps under `-fwrapv`; a CONSTANT overflow is `-Werror=overflow` (N3) **[as of the round; since #772 the same helpers]** | rule yes, code no |
| unary `-` int | NEG_INT -> `velo_lang_ineg` (inc:204) | `(-x)` (`codegen_expr.c:939`); only `-<INT literal>` == INT64_MIN is special-cased (:928-937, #422); `- -0x8000000000000000` and `0 - 0x8000000000000000` still fail to compile | rule yes, code no |
| float `+ - * ` unary `-` | inline IEEE (inc:213-230, 295-297) | raw operator | IEEE on both |
| mixed int/float | compiler emits I2F `(double)` then the FLOAT op (`compiler.c:3044-3064`) | C's usual arithmetic conversion; `**` and tensor broadcast add an explicit `(double)` (`codegen_expr.c:679, 768-772`) | same rounding past 2^53 |
| bool arithmetic | B2I then the int op (`compiler.c:3050-3060`); `-True` -1, `~True` -2 | C promotes `bool`; `-true` -1 OK; **`~<runtime bool>` does not compile (N2)** | diverges on `~` |
| `/` (always float) | both sides I2F, DIV_FLOAT: `b == 0.0` (incl. -0.0) FAULTS "division by zero" (inc:231-241, `faultmsg.h:191`) | `velo_cgdiv_f(a, b, err)` (`cgrt.h:721`), same test and message | two copies, agree |
| int `//` | FLOORDIV_INT: `b == 0` faults "division by zero", else `velo_lang_ifloordiv` (inc:79-89) | `velo_cgfloordiv_i` (`cgrt.h:768`) -> `velo_lang_ifloordiv` | int_ops.h |
| float `//` | `b == 0.0` faults, else `floor(a / b)` (inc:242-252) | `velo_cgfloordiv_f` (`cgrt.h:826`) `floor(a/b)` | two copies, agree |
| `%` | int only (checker `typecheck_expr.c:993-1000`); MOD_INT: `b == 0` faults "modulo by zero", else `velo_lang_imod` (inc:90-100) | `velo_cgmod_i` (`cgrt.h:780`) -> `velo_lang_imod` | int_ops.h |
| int `**` | POW_INT: `b < 0` faults "negative exponent needs a float base (e.g. 2.0 ** -1)", else `velo_lang_ipow` (inc:101-111) | `velo_cgpow_i` (`cgrt.h:791`) -> `velo_lang_ipow` | int_ops.h |
| float `**` | `pow(a, b)` (inc:253-258), never faults: `0.0 ** -1.0` inf, `(-8.0) ** 0.5` nan | `pow((double)a, (double)b)` (`codegen_expr.c:765-773`) | libm on both |
| `<<` | `b < 0 \|\| b >= 64` faults "shift amount out of range [0, 63]", else `(int64_t)((uint64_t)a << b)` (inc:130-140) | `velo_cgshl_i` (`cgrt.h:803`), same | two copies, agree |
| `>>` | same range fault, then `a >> b` arithmetic (inc:141-151) | `velo_cgshr_i` (`cgrt.h:814`), same | two copies, agree (impl-defined, not UB) |
| `& \| ^ ~` | inline (inc:112-129, 207-209) | raw operator; `@flags` `~` is `(mask & ~x)` (`codegen_expr.c:914-927`); `==` against `(x & C)` goes through `velo_cgbitcmp_opaque` (:820-835) | agree |
| int compares | inline (inc:152-203) | raw operator | agree |
| int vs float compares | I2F then FLOAT compare (`compiler.c:3044-3064`, inc:259-294): **inexact past 2^53** | implicit `(double)`: same | same wrong answer vs Python (N9) |
| bool/char vs int | bool: B2I then INT op; char vs int `==` rejected, ordering needs char vs char (`typecheck_expr.c:819-871`) | plain integer compare | agree |
| `in` List[int] | `velo_lang_list_scalar_contains` -> `velo_cglist_contains_slot` exact (`list.c:261-276`) | `velo_cgset_contains` -> same (`cgkeyed.h:223`) | cgkeyed.h |
| `in` List[float] with an int key | `(double)key` then `velo_cglist_f64_contains` (`list.c:278-283`) | C argument conversion then the same helper (`cgkeyed.h:236`) | same; inexact past 2^53 (N9); an unstamped VM list compares int/float via double at `vm.c:2341-2372`, `value_equal` `vm.c:2383-2410` |
| `abs` | int: **`a < 0 ? -a : a` raw (`native.c:161`, N6)**; float `fabs` | `velo_cgabs_i64` (`cgrt.h:842`, same expression under `-fwrapv`); `fabs` | two copies |
| `min`/`max` | every arg through `as_double_kind`, compared as double, original returned (`native.c:89-107, 170-216`) | `velo_cgmin/max_{i64,f64,str}` left fold (`cgrt.h:850-871`): the i64 forms ALSO compare as double | same wrong answer (N5) |
| `round` | **`(int64_t)rint(x)` (`native.c:135`)** | **`(int64_t)rint((double)(x))` (`codegen_expr.c:3256-3261`)** | same UB (N4) |
| `int(float)` | **`(int64_t)v.as.f` (`string.c:699`)** | **`(int64_t)(x)` (`codegen_expr.c:3224-3229`)** | same UB (N4) |
| `int(bool/char/enum)` | 0/1, code point (`string.c:701`, `native.c:845-848`) | `(int64_t)(x)` | agree |
| `int(str)` | `velo_cgstr_cstr_parse_i64` (`cgstr.h:563`, DEC-533-5 grammar; `string.c:705`) | same core via `velo_cgstr_to_i64` (`cgobj.h:1717`) -> `velo_cg_parse_i64_ok` (`cgobj.h:1650`), or the per-program `velo_cgint_eu` wrapper (`codegen_eq.c:1901`); the latching `! ValueError` form sets a bare `VELO_ERROR_LANG_RUNTIME` with no `velo_cgfault_kind` | cgstr.h; the fault TEXT differs in the latching form (#544 territory) |
| `float(int)` | `(double)` (`string.c:722`) | `(double)(x)` (`codegen_expr.c:3246`) | agree |
| `float(str)` | `velo_cgstr_cstr_parse_f64` (`cgstr.h:585`; ERANGE rule `formatlang.c:319`) | same core (`cgobj.h:1729, 1672`) | cgstr.h |
| `chr(int)` | outside 0..255 faults "chr() needs a byte value 0..255" (`native.c:1398-1416`) | `velo_cgstr_chr` (`cgobj.h:1355`), same; `chr(float)` is a compile error (#537) | two copies, agree |
| `char(int)` | `velo_utf8_is_scalar` else faults (`native.c:1424-1436`) | `velo_cgchar` (`cgrt.h:690`) | utf8.h |
| `ord(str)` | byte length != 1 faults (`native.c:1384-1395`) | `velo_cgstr_ord` (`cgobj.h:1346`) | two copies, agree |
| `str(float)`, `print(float)`, f-string hole | `velo_lang_float_shortest_repr` (`formatlang.c:235`; shortest round-trip, `-4 < decpt <= 16` fixed else `%e`, whole values print "1" not "1.0", nan/inf/-inf) via `string.c:501`, `native.c:427` | the SAME function: `velo_cgstr_from_f64` (`codegen_expr.c:3158`), `lower_render_float` (`codegen_render.c:554-575`) | formatlang.c |
| `format(float, spec)` | `velo_lang_format_run` (`formatlang.c:388`) | `velo_cg_format_f64` -> the same (`cgobj.h:1165`) | formatlang.c |
| `str(int)` | `"%lld"` (`string.c:494`) | `"%lld"` with a `(long long)` cast (`codegen_render.c:776`, `cgobj.h:1578`) | agree |
| `hash` | int-like: `velo_lang_hash_i64`; `hash(float)` is a checker error (`typecheck_sig.c:703`) | `velo_lang_hash_i64((int64_t)(x))` (`codegen_expr.c:3283`) | int_ops.h |
| `range()` count | `velo_lang_range_len` unsigned span, clamped (`range.c:58-76`); **`(uint64_t)(-r->step)` at :75 is UB at INT64_MIN** | **signed `(stop - start + step - 1) / step` and `(start - stop - step - 1) / -step` (`codegen_stmt.c:1011-1015, 1040-1049`; `velo_cgrange_new` `cgrt.h:897`): wraps for a span past INT64_MAX, gives <= 0 (N1)** | diverges |
| slice step walk | `velo_lang_slice_bounds/_count` (int_ops.h, unsigned magnitude) then a loop on `j < n` whose TRAILING **`k += step` is signed (`vm_ops_list.inc:391`, `list.c:233`; `cgkeyed.h:257` is shared)** | `cgkeyed.h:257` (list), `cgobj.h:1051` (str) | four copies of one loop, same UB (N7) |
| literals | decimal via `strtoll`, ERANGE -> checker error naming the INT64_MIN spellings (`string.c:520-568`, `typecheck_expr.c:1808-1846`); prefixed via `strtoull` + cast, so `0x8000000000000000` IS INT64_MIN; `1e400` is a compile error, underflow allowed (`string.c:660-688`) | lexeme printed; `0.0` for an underflowed float (`codegen_expr.c:167-184`); #430 backstop :134-144 | one lexer |
| constant folding | `try_fold_int` (`typecheck_macro.c:1019-1112`) uses the int_ops helpers, used only for refinements/`@compile_assert`/`@sizeof`; `const_int_index` **raw `-*out` (`typecheck_types.c:557`)** | codegen folds nothing (N3); `tuple_const_pos` **raw `v = -v` (`codegen_render.c:80`)** | N8 |

What the language does NOT have (each a checker error on both backends, so
not a divergence surface): float `%`, `bool()`, truthiness (`and`/`or`/`not`
take bool only), `divmod`, `pow` as a builtin (it is `math.pow`), char
arithmetic, `hash(float)`, mixed-type `min`/`max`, `sum`, a `,` or `%` format
type.

## 2. Census: one path or two

| class | ops | copies | note |
|---|---|---|---|
| ONE definition (int_ops.h / cgstr.h / cgkeyed.h / formatlang.c / utf8.h) | `// % **` (int), slice bounds+count, `hash`, `int(str)`, `float(str)`, float->str (repr, format spec, nan/inf), `in` List[int], `char(int)` | 1 | the precedent; the range/slice WALK loops are the only shared code with a defect (N7) |
| two copies, same rule | `/` zero fault, float `//`, `<< >>` range fault, `chr`, `ord`, `abs` (int), `min`/`max` | 2 | agree today by discipline; the rule is restated in cgrt.h/cgobj.h beside the VM's |
| two copies, no rule written | `+ - *` unary `-` (VM helper vs raw operator + `-fwrapv`), `& \| ^ ~`, compares, mixed widening, `int(float)`, `round`, `float(int)`, `range()` count | 2 | this is where the hunt's findings are: N1, N2, N3, N4, N9 |
| one copy, one backend | `~` on bool (VM B2I), constant folds (`try_fold_int` checker-only) | 1+0 | the asymmetric ones produce exit 4 (N2, N3) |

The two-copy total is small (about 20 helper-sized sites) because `int_ops.h`
already carried the hard ones; what is left is mostly a RULE that nobody
wrote down (what `int(nan)` is), so each side inherited C's answer, and C's
answer is UB.

## 3. The divergence hunt

### 3.1 Corpus and method

125 generated probes (`/var/tmp/velo-scratch/numeric-probes/gen.py`, groups a-i)
plus 5 hand-written (`extra/j0*.velo`): runtime overflow (`id()` wrappers
defeat folding), the #429 constant shapes, shifts by negative / >= 64 / with
overflowing results, int-vs-float compares around 2^53 and 2^63, `in` with
mixed keys, NaN compares, `int()` of NaN/inf/+-1e19/+-2^63, `round` of the
same, `float()` of 2^53+1 and the int64 extremes, every division/modulo by
zero (int, float, mixed, constant), floor-division signs and inf/nan
operands, `**` with negative/zero/huge exponents, bool arithmetic through every
operator, float->str over 30 values in `print`/`str`/f-string/containers,
format specs on nan and -0.0, range and slice extremes. Each probe went
through `tools/parity.sh` (exit 0/3/4/5), the VM of a UBSan build
(`-fsanitize=undefined,float-cast-overflow -fno-sanitize-recover=all`; a
`tools/scratch_copy.sh` copy, `-j4`), and a native compile with the parity
cflags plus the same sanitizer flags (`native_ubsan.sh`; note that
`-fwrapv` is in the cflags, so signed overflow in GENERATED code is defined
and cannot fire -- only casts, shifts and the velo libraries can).

### 3.2 Results

| exit | n | which |
|---|---|---|
| 0 parity | 103 | everything else, including every runtime wrap, every zero fault, every shift fault, every float render, every `**` edge |
| 3 decline / checker reject | 20 | 14 are checker rejections identical on both sides (literal out of range, `in` type, `hash(float)`, `max(List[float])`, `sum`, `ord(char)`, uncheckable `int("9223372036854775808")`, `Tuple` spelling); 6 are gate declines (list `[::k]` with a runtime step, `abs(bool)`/`max(bool,bool)`, str `join` of a comprehension) -- declines are safe |
| 4 did not compile | 5 | a12/a13/a15/a17 (N3 = #429), g01 (N2 `~bool`) |
| 5 DIVERGE | 3 | j01/j02/j05 (N1 range count) |

UBSan, VM binary (13 generated + 2 extra probes): `native.c:161`
abs(INT64_MIN) x3 (N6); `string.c:699` int(float) x8 (N4); `native.c:135`
round x2 (N4); `range.c:75` step INT64_MIN (j02, N1); `cgkeyed.h:257` slice
walk (j04, N7). Logs: `ubsan-vm.txt`, `ubsan-native.txt`, `parity-codes.txt`,
`extra/results.txt` in the probe directory. UBSan,
native (10 probes): the same `int()`/`round` casts in the generated C (N4);
nothing else, because `-fwrapv` defines the rest. Zero signed-overflow
findings in `int_ops.h` itself.

### 3.3 Findings (filed 2026-10-15: N1-N2, N4-N7 = #580-#585; N3 = #429; N8 rides #429)

**N1 (gitea #580) -- Codegen: native `range()` count wraps on a wide span (DIVERGE).**
`range(INT64_MIN, INT64_MAX, INT64_MAX)` iterates 0 times natively, 3 on the
VM; `range(5, -5, INT64_MIN)` 0 vs 1; `range(0, INT64_MAX, 4611686018427387904)`
0 vs 2 (probes `extra/j01, j02, j05`). The emitted count
`(stop - start + step - 1) / step` and its negative-step twin
(`codegen_stmt.c:1011-1015, 1040-1049`; `velo_cgrange_new` `cgrt.h:897`)
overflow in signed arithmetic (wrap under `-fwrapv`, <= 0, so the loop is
skipped); `-step` wraps at INT64_MIN. The VM's `velo_lang_range_len`
(`range.c:58-76`) computes the span unsigned and clamps, but `(uint64_t)(-r->step)`
at `range.c:75` is UB for `step == INT64_MIN` (UBSan fires). Fix: ONE
`velo_lang_irange_len(start, stop, step)` in `int_ops.h` (unsigned span, `0u -
(uint64_t)step`, clamp to INT64_MAX), called by `range.c`, `velo_cgrange_new`
and the two for-range count emissions. Pin: the three programs as codegen
parity cases plus an absolute `@compile_assert`-free print of the counts.
Labels: area/codegen, kind/bug, divergence. S1 closed the plain loop, the
comprehension and the range value; the resumable/coop and generator walkers
were #587 (Current state, "N1 RESIDUE", closed).

**N2 (gitea #581) -- Codegen: `~` on a runtime bool does not compile (`-Werror=bool-operation`).**
`print(~idb(True))` emits `(~velo_user_idb(...))` on a C `bool`; gcc refuses
it under the parity cflags (parity exit 4); `~True` on a literal compiles; the
VM answers -2 (B2I then BITNOT, `compiler.c:2857-2900`). Gate
`codegen_gate.c:1293-1298` (`ct_is_int_like`, which includes bool) admits it,
emitter `codegen_expr.c:939` writes the raw operator. Fix: in the unary
emitter, emit `(~(int64_t)(x))` only when `ctype_of(n->a) == CT_BOOL` (the
B2I the VM performs); every other `~` keeps its raw operator and its emitted
bytes. Pin: `g01_bool_arith` as a parity case. Labels: area/codegen,
kind/bug.

**N3 -- = #429** (DEC-563-7 ruled: wrap at fold time). Probe confirmation:
`9223372036854775807 + 1`, `0x8000000000000000 * -1`, `0 - 0x8000000000000000`,
`-0x8000000000000000 - 1`, `-(-0x8000000000000000)` are exit 4; `2 ** 63`,
`1 << 63`, `-9223372036854775807 - 1` and every runtime form agree. The
slice (§5 S2) folds a constant `+ - *` / unary `-` subtree through
`velo_lang_iadd/isub/imul/ineg` in codegen before printing it, which is
exactly the VM's runtime answer; nothing else in the emitted C changes.

**N4 (gitea #582) -- Lang: `int(float)` and `round(float)` of NaN/inf/out-of-range are C UB on both backends.**
`string.c:699` `(int64_t)v.as.f`, `native.c:135` `(int64_t)rint(...)`,
`codegen_expr.c:3224` `(int64_t)(x)`, `:3258`. UBSan fires on both sides for
`int(1e19)`, `int(-1e19)`, `int(nan)`, `int(inf)`, `int(2.0**63)`,
`int(float(INT64_MAX))` (rounds to 2^63, so even that is out of range),
`round(1e19)`, `round(nan)`. Today both print INT64_MIN (x86's integer
indefinite) in the Debug builds probed; a compiler MAY fold a constant cast
to a different value (not measured here -- an `-O2` native probe is S3's
first plant), so the answer is the optimiser's, not the language's. Needs DEC-548-2 (fault recommended). Fix: one
`velo_lang_f2i(double, int *ok)` in `float_ops.h`, both sites call it, and
`round` goes through `velo_lang_fround` -> the same. Pins: absolute rows for
the in-range cases, fault rows for the edge cases (`21_fault_positions`
style). Labels: area/lang, kind/bug, divergence (optimiser-dependent).

**N5 (gitea #583) -- Lang: `min`/`max` on ints compare as double (wrong past 2^53, both backends).**
`max(9007199254740992, 9007199254740993)` prints 9007199254740992 and
`min(9007199254740993, 9007199254740992)` prints 9007199254740993 on BOTH
backends (`native.c:89-107, 170-216` `as_double_kind`; `cgrt.h:850-857`
`velo_cgmin/max_i64`). Parity is green; the answer is wrong. Fix: integer
compare for the int-like kinds on both sides (`velo_lang_imin/imax` in
`int_ops.h`), double only for float. Pin: an absolute `assert_codegen` row
(the parity diff cannot see a shared wrong answer). Labels: area/lang,
kind/bug.

**N6 (gitea #584) -- Lang: `abs(INT64_MIN)` is signed-negation UB in the VM (`native.c:161`).**
The velo binary is not built with `-fwrapv`; UBSan fires on `abs(id(INT64_MIN))`,
`abs(-9223372036854775807 - 1)`, `abs(0x8000000000000000)`. Natively
`velo_cgabs_i64` (`cgrt.h:842`) is the same expression, defined only by the
generated-C `-fwrapv`. Fix: `velo_lang_iabs` in `int_ops.h` (`a < 0 ?
velo_lang_ineg(a) : a`), both call it. Labels: area/lang, kind/bug.

**N7 (gitea #585) -- Lang: the strided slice walk `k += step` overflows (shared `cgkeyed.h:257`; VM twins `vm_ops_list.inc:391`, `list.c:233`).**
`xs[1::INT64_MAX]`, `"abc"[1::INT64_MAX]`: after the last element `k` is
advanced once more, `1 + INT64_MAX`. FOUR copies of one loop: `cgkeyed.h:257` (list, shared), `cgobj.h:1051`
(native str), `list.c:233` and `vm_ops_list.inc:391` (VM). All four already
stop on `j < n`; the UB is the one extra `k += step` after the last element.
UBSan fires in the VM (a runtime-step list slice is a native gate decline
today). Fix: compute `k = velo_lang_islice_at(lo, step, j)` (unsigned) per
iteration and drop the trailing increment, at all four sites. Labels:
area/lang, kind/bug.

**N8 -- Lang: compile-time negation UB at `typecheck_types.c:557` and `codegen_render.c:80`** (named in #429): `t[-0x8000000000000000]` negates INT64_MIN inside the compiler. Fix: `velo_lang_ineg`; rides #429 (S2), which moves both onto the one fold.

Not bugs, recorded: `>>` of a negative value is implementation-defined (both
arithmetic); `x / 0.0` FAULTS on both (Python raises too); `0.0 ** -1.0` is
inf and `(-8.0) ** 0.5` nan on both (libm); `**` with a negative int
exponent faults on both; `0x8000000000000000` is a legal INT64_MIN literal
on both while decimal `9223372036854775808` is rejected by the one checker;
`str(float)` agreed on all 30 values and the special spellings (one copy).

### 3.4 The shared-wrong-answer class: absolute expectations

| program | both backends print | absolute expectation | status |
|---|---|---|---|
| `max(2**53, 2**53+1)` | 9007199254740992 | 9007199254740993 | N5 |
| `int(1e19)`, `int(nan)`, `int(inf)`, `round(nan)` | -9223372036854775808 (and a saturated constant under an optimiser) | a fault (DEC-548-2) | N4 |
| `9007199254740993 == 9007199254740992.0` | True | False (Python); True if DEC-548-3 keeps widening | N9 |
| `9007199254740993 in [9007199254740992.0]` | True | same DEC | N9 |
| `abs(INT64_MIN)` | -9223372036854775808 | -9223372036854775808 (wrap; it is the defined int rule) but computed without UB | N6 |
| `2 ** 64`, `3 ** 41`, `INT64_MAX + 1` | 0, -420491770248316829, INT64_MIN | the same: wrap IS the language rule (`codegen_parity.cflags:31`) | pin as absolute rows so a future "fault on overflow" change is deliberate |
| `range(INT64_MIN, INT64_MAX, INT64_MAX)` count | VM 3 / native 0 | 3 | N1 |
| `print(1.0)`, `print(1e16)`, `print(1e22)` | `1`, `1e+16`, `1e+22` | Velo's documented repr (not Python's `1.0`, `1e+16`, `1e+22`) -- consistent with `docs/lang` | fine |

## 4. Target: one definition per operation

**Rule.** Every numeric operator and conversion that has an EDGE (an input
where C is undefined, implementation-defined, or where the language's answer
is not C's) is ONE `static inline` function in a leaf header, and both
backends call it by name: the VM from its opcode arm or builtin, codegen by
emitting the call. An operator with no edge (`& | ^`, int compares, float
`+ - *`) stays a raw operator on both sides -- a helper there buys nothing
and (for `+ - *`) would reorder side-effecting operands, the reason
`int_ops.h:58-66` gave for keeping the raw operator under `-fwrapv`.
**Superseded for int `+ - *` by gitea #772** (see Current state): gcc can
fold a RUNTIME subexpression into a constant overflow, and the emitter
already sequences side-effecting operands into temps (gitea #281), so the
reordering objection does not hold.

**`include/velo/lang/int_ops.h` gains** (all wrap-defined, unsigned inside):

| helper | replaces | callers after the slice |
|---|---|---|
| `velo_lang_iabs(a)` | `native.c:161`, `cgrt.h:842` | nat_abs, velo_cgabs_i64 (or codegen emits it directly) |
| `velo_lang_imin/imax(a, b)` | the double compare in `native.c:170-216`, `cgrt.h:850-857` | nat_minmax int arm, velo_cgmin/max_i64 |
| `velo_lang_ishl/ishr(a, b, int *ok)` | inc:130-151, `cgrt.h:803-814` | the two VM arms, velo_cgshl/shr_i (the fault stays where the fault infrastructure is; the helper reports `ok`) |
| `velo_lang_irange_len(start, stop, step)` | `range.c:58-76`, `cgrt.h:897`, `codegen_stmt.c:1011-1049` | N1 |
| `velo_lang_islice_at(lo, step, j)` | the four trailing `k += step` walks | N7: `k = islice_at(lo, step, j)` per iteration, `lo + j * step` in unsigned |

NOT in `int_ops.h`: the #429 constant fold. It takes an AST operator kind and
`try_fold_int` needs the checker's `tc_t` (`typecheck_macro.c:1020`), so it
cannot live in a leaf header that generated C includes through `cgrt.h`. It
becomes ONE AST fold function in a `velo_lang` `.c`, built on the existing
`velo_lang_iadd/isub/imul/ineg`, called by the checker and by codegen
(DEC-548-4).

**New leaf twin `include/velo/lang/float_ops.h`** (`<math.h>`, `<stdint.h>`
only; included by its CONSUMERS -- `native.c`, `string.c`, the VM, `cgrt.h` --
not by `value.h`, so `<math.h>` stays out of a widely included header; the
VM's `int()` maps `ok` onto the existing `velo_lang_conv_t`, `string.h:192`):

| helper | rule | replaces |
|---|---|---|
| `velo_lang_f2i(double x, int *ok)` | DEC-548-2: `ok = (x >= -0x1p63 && x < 0x1p63)` (NaN fails both; `int(float(INT64_MIN))` is in range), else the caller faults with the ONE `VELO_LANG_FAULT_*` row DEC-548-2 names; in range, truncate toward zero | `string.c:699`, `codegen_expr.c:3224` |
| `velo_lang_fround(double x, int *ok)` | `rint` then `f2i` (half-to-even stays) | `native.c:135`, `codegen_expr.c:3258` |
| `velo_lang_fdiv(a, b, int *ok)` | `b == 0.0` -> `ok = 0` ("division by zero"), else `a / b` | inc:231-241, `cgrt.h:721` |
| `velo_lang_ffloordiv(a, b, int *ok)` | same zero rule, `floor(a / b)` | inc:242-252, `cgrt.h:826` |
| `velo_lang_fpow(a, b)` | `pow` (one place to pin the libm edges) | inc:253, `codegen_expr.c:765` |
| `velo_lang_if_eq/lt(int64_t, double)` (only under DEC-548-3 = exact) | Python's exact int/float compare: compare as double when |i| < 2^53, else compare the double's integral part against i in int64 (nan -> unordered) | `compiler.c:3044-3064` + inc:259-294, `native_binop` mixed arm, `velo_cglist_f64_contains` with an int key |

**Float -> text needs no slice:** `formatlang.c` is already the single copy
for `str`, `print`, f-strings, `format` and the nan/inf spellings
(DEC-533-9); the 30-value probe agreed byte-for-byte.

**Risks.** (1) A helper call where a raw operator was changes evaluation
order of side-effecting operands (`int_ops.h:58-66`; #572 just sequenced the
walkers): every new emission site uses `cg_expr_operands`'s temps, as `/`
and `//` already do. (2) The shared-wrong-answer bet: a helper that is wrong
is wrong on both sides; every slice carries absolute rows (§3.4), not only
parity. (3) `--emit-c` byte identity is the no-change proof for S4 only; S1
changes the emitted count of EVERY for-range loop (fast path included) and
adds an include latch, so its proof is run-output identity plus an emit diff
normalised for that one pattern; S2/S3/S5 are behaviour slices and say so in
NEWS. (4) The UBSan build is not a ctest gate;
`tools/parity-asan.sh` does not carry `-fsanitize=undefined`. A follow-up
(cheap) is a `codegen_parity_ubsan` sibling with
`-fsanitize=undefined,float-cast-overflow`, which would have caught N4 and N7
on the first run.

**Proof plan per slice:** `tools/parity.sh` + `tools/parity-asan.sh` over the
probe corpus (0 exit-5, the exit-4 count falls to 0 after S2); corpus-wide
`--emit-c` identity against the previous commit for every program the slice
does not name; the UBSan VM binary over the corpus (0 findings after S1+S3);
plants: revert the helper call at one site and the named parity case or
absolute row must fail (`tools/teeth_run.sh`).

## 5. Slices

| slice | content | behaviour change | model |
|---|---|---|---|
| **S1** (LANDED, see Current state) | N1 `irange_len` (both backends + the two count emissions; a bare for-range loop pulls in no `cgrt.h`/`int_ops.h` today -- `native_has_range` -> `program_has_native_range`, `codegen_feature.c:748`, latch list `codegen_program.c:631-659` -- so a new include latch is an S1 item, the `chan_cap` precedent at `codegen_program.c:651-658`; the checked-in `modules/wc/wc.gen.c` has the pattern, so `echo_module_generated_fresh --fix` runs), N6 `iabs`, N7 `islice_at` at the four walks; if DEC-548-5 = (a), `tools/parity-ubsan.sh` | run OUTPUT changes only for the three N1 range programs; emitted C changes at every range count and at the latch | Fable (four walk sites incl. `velo_cglist_walk`, the latch) |
| **S2** (LANDED, see Current state) | N3 the one AST fold (DEC-563-7 ruled, DEC-548-4) used by codegen before printing a constant subtree; N8 `tuple_const_pos`/`const_int_index` onto the same fold; N2 the `CT_BOOL` cast in the unary `~` arm | the 5 exit-4 programs start compiling and agree with the VM; no other emitted byte changes (a `~` on int keeps its raw operator) -- **LANDED**: `velo_ast_fold_int` (`ast.c`; `try_fold_int` wraps it with the `@sizeof` hook); codegen prints its value only for a WRAPPING constant subtree (`cg_fold_wrapped_int`, subsuming #422's arm; `-<literal>` is a spelling, not a wrap); `~` on a RUNTIME bool emits `(((int64_t)(x)) ^ -1)` (gcc sees through a cast on a comparison or `!`; a bool literal keeps `(~true)`); corpus `--emit-c` identical outside the new cases `int_const_wrap_fold`, `bool_tilde` | Opus (small, well-specified) |
| **S3** (LANDED, see Current state) | `float_ops.h`: `f2i`, `fround`, `fdiv`, `ffloordiv`, `fpow`; both backends call them (each emission needs its include latch, as S1's); the ONE N4 fault row (`faultmsg.h`, #544 renderer); an `-O2` native probe of the constant cast as the first plant | `int()`/`round()` of nan/inf/out-of-range FAULT (DEC-548-2), and so do `math.floor`/`math.ceil` (`stdlib/math.velo:234-240` go through `int(_floor(x))`) -- `math.floor(nan)` starts faulting, say so in NEWS | Fable (a new fault kind through both backends and the fault-wording census of #544) |
| **S4** (LANDED, see Current state) | N5 `imin/imax`, `ishl/ishr` helpers; absolute rows for §3.4; `docs/lang` numeric section states the rules (wrap, shift range, zero faults, `int()` edges, compare widening) | `min`/`max` past 2^53 | Opus |
| **S5** (only if DEC-548-3 = exact) | `if_eq/lt` at the three mixed-compare sites and `in` | `9007199254740993 == 9007199254740992.0` becomes False | Fable |

Every slice is one lane; S1 and S2 are independent (S1 never touches
`codegen_expr.c`'s unary arm, the literal printer, `codegen_render.c` or
`typecheck_types.c`); S3 creates `float_ops.h` and reuses S1's latch pattern;
S4 adds to `int_ops.h` after S1; S5 waits for its DEC.

### 5.0 S1 landing record (2026-10-15, moved from Current state at S4)

**S1 landed (gitea #548 S1):** `int_ops.h` gained `velo_lang_irange_len`
(the VM's `range.c`, native `velo_cgrange_new` and BOTH for-range count
emissions in `codegen_stmt.c` -- the plain loop and the comprehension -- call
it; the signed `(stop - start + step - 1) / step` and its `-step` twin are
gone; the resumable and generator walkers, the N1 RESIDUE below, were closed by gitea #587), `velo_lang_iabs` (`nat_abs`,
`velo_cgabs_i64`) and `velo_lang_islice_at` (the four strided walks:
`cgkeyed.h`, `cgobj.h`, `list.c`, `vm_ops_list.inc`, no trailing `k +=
step`). A for-range loop now pulls in `int_ops.h` through its own latch
(`native_has_range_loop`, `codegen_program.c`); `modules/wc/wc.gen.c` was
regenerated. Pins: `tests/lang_cases/codegen/22_numeric_edges.velo`
(`numeric_*`, every row ABSOLUTE via `assert_codegen_value`: the three N1
programs plus the fast-path, comprehension and range-value shapes, the
range-value-with-runtime-step VM row pinned as a native decline,
`abs(INT64_MIN)` = INT64_MIN, the INT64_MAX-step slices = right answers);
`codegen_parity_ubsan` holds the `numeric_` corpus and `examples/` UBSan
clean on both sides (`tools/parity-ubsan.sh`, `tools/ubsan_rebuild.sh`).
Proofs at landing: run output changed only for the N1 programs (VM output
identical on 340 programs = examples + apps-velo + the 135 probes; native
parity on the probes went 3 exit-5 -> 0); `--emit-c` changed only the
range-count line (21 programs) and the new include (36 programs; the latch
is over-approximate on purpose, a loop in a task the gate declines still
sets it); UBSan over the probe corpus + cases + examples: 0 findings on
either side after S1 except the N4 class, which is S3's. Teeth: reverting
`codegen_stmt.c` fails `numeric_range_wide_span` (3 -> 0), reverting
`cgrt.h` fails `numeric_range_value_wide_span`; the pre-S1 UBSan VM
reports `native.c:161`, `range.c:75` and `cgkeyed.h:257` on the same cases.
One lesson for the gate's reading: the generated TU keeps `-fwrapv` and
has the signed-overflow check disabled explicitly (the language's wrap), so
the native side reports overflow only inside the instrumented libs and every
other UB class anywhere; the VM side (no `-fwrapv`) is where N6/N7 fired.

### 5.1 S3 landing record (2026-10-16)

**Shape.** `float_ops.h` is included by its consumers -- `string.c`,
`native.c`, `vm.c`, `cgrt.h` -- never by `value.h` (`<math.h>` stays out of
the wide headers). The VM reads it from `velo_lang_value_to_int` (a new
`VELO_LANG_CONV_BAD_FLOAT`, mapped by `nat_int` onto the row), `nat_round`
and the DIV/FLOORDIV/POW_FLOAT arms; native from `cgrt.h`'s new `velo_cgf2i`
/ `velo_cgfround` (`int(<float>)` and `round(<float>)` now thread
`velo__err`: `node_has_fallible` admits exactly those two shapes) and
`velo_cgdiv_f` / `velo_cgfloordiv_f` / `velo_cgpow_f`. cgrt.h is the one
include point, as for `int_ops.h`; no new latch was needed because every
emission site already forces cgrt.h (fallible for the conversions and `/`,
`native_has_math` for float `**` and `//`). `round` of an int-like
(int/bool/enum) is the identity on both backends -- it used to go through a
double, so `round(9007199254740993)` printed `...992`, and once the float
path faulted `round(INT64_MAX)` would have faulted in a program with no
float. `math.floor`/`math.ceil` reach the row through `int()` and blame the
stdlib's own `return int(_floor(x))` (`<math>:L:C`, THE POSITION RULE).

**Pins** (`tests/lang_cases/codegen/22_numeric_edges.velo`, every row
absolute): `numeric_f2i_in_range` (truncation, -0.0, half-to-even),
`numeric_f2i_below_2p63` (2^63 - 1024), `numeric_f2i_int_min` (-2^63
round-trips), `numeric_f2i_ok_boundary` (-9.2e18),
`numeric_round_int_identity` (INT64_MAX and 2^53 + 1 unchanged),
`numeric_float_ops_div_pow`; nine `float_to_int_fault_*` rows (nan, inf,
-inf, 1e19, -9.3e18, 2^63 = `float(INT64_MAX)`, a CONSTANT 1e19, `round` of
nan and 1e19) through `assert_fault_position_msg` (line + column + path + the
row's text on both backends); the two stdlib rows through
`assert_stdlib_math_fault` (path `<math>`, line/col located in the embedded
source).

**Proofs at landing** (5,597-program corpus = examples + apps-velo + the 130
probes + every extracted lang case, pre-fix vs post-fix binaries): VM output
identical except the 10 N4 probes that now fault (d02-d08, d10, d11, d20);
`--emit-c` identical on 5,450, changed only at a conversion site on 128
(`velo_cgf2i`, `velo_cgfround`, `velo_cgpow_f`) and on 19 programs whose
ONLY fallible op was `int(<float>)`/`round(<float>)`, which gained the
fallible threading (the `velo__err` guards: the cost of a fault). UBSan: 0
findings on either side over the probes + `numeric_` cases (122/143 clean;
the 21 rest are checker rejections and declines), so the N4 class is gone.
The `-O2` plant: gcc 15.2 printed INT64_MIN for every constant AND runtime
cast at -O0 and -O2 alike on this box (the UB answer happened to be stable
here); both backends now print the fault line.

**Teeth** (`tools/teeth_run.sh --from=4125487a`, one revert at a time,
target `test_lang_codegen_entry_extern_eval`): reverting `string.c` (the
VM's `int()`) -- `float_to_int_fault_*` and the stdlib rows fail ("the case
no longer faults on the VM"); reverting `native.c` (`nat_int`'s row mapping,
`nat_round`) -- the message rows fail ("cannot convert to int"); reverting
the native emitter set (`codegen_expr.c` + the `call_is_round` rename in
`codegen.c`/`codegen_internal.h`/`codegen_gate.c`) -- the native position
driver prints `OK` where the fault line is expected. The review's four
plants (upper bound `<=`, lower bound `>`, an unchecked `velo_cgf2i`, a
fault-less `nat_round`) each failed a named row.

### 5.2 S4 landing record (2026-10-16, moved from Current state at #772)

`velo_lang_imin`/`imax` are read by `nat_minmax`'s all-int-like arm and
`velo_cgmin/max_i64` (a mixed int/float call was already a compile error);
`velo_lang_ishl`/`ishr`/`ishift_ok` (the rule both backends already agreed
on; `>>` of a negative value is now an arithmetic shift through the
complement instead of the implementation-defined signed `>>`, same answers)
by `SHL_INT`/`SHR_INT` and `velo_cgshl_i`/`shr_i`.
`numeric_minmax_int_past_2p53` is 1111 (0 before). Teeth: reverting
`native.c` or `cgrt.h` alone fails the min/max pin. Proofs: over 1,474
programs (examples, apps-velo, the probes, the `numeric_`/`native_` cases)
`--emit-c` is byte-identical and VM output identical (logs normalised)
except the N5 probe `extra/j03` and the new pin.

## 6. Decisions for the user (DEC-548-*)

**RULED 2026-10-15 (user): every DEC takes its recommendation** -- DEC-548-1
(a) wrap + absolute pins; DEC-548-2 (a) FAULT; DEC-548-3 (a) keep the double
compare; DEC-548-4 (a) the fold in a `velo_lang` `.c`; DEC-548-5 (a)
`tools/parity-ubsan.sh` + `codegen_parity_ubsan`. The table below is the
question as it was put.

| DEC | question | options | recommendation |
|---|---|---|---|
| **DEC-548-1** | overflow of `+ - * ** <<` and `abs(INT64_MIN)` | (a) wrap, two's complement (today's rule, `codegen_parity.cflags:31`, every runtime probe agrees); (b) fault on overflow (a checked-arithmetic helper on every `+`, measurable cost, and `**`/`<<` would need the same) | **(a)**, and PIN it with absolute rows so (b) can only ever be a deliberate change; DEC-563-7 already assumes (a) |
| **DEC-548-2** | `int(x)`/`round(x)` for NaN, +-inf, \|x\| >= 2^63 | (a) FAULT: one new `VELO_LANG_FAULT_FLOAT_TO_INT` row with the ONE fixed text `float does not fit an int (nan, inf or out of range)`, rendered by the #544 renderer like every other fault (Python raises ValueError/OverflowError); (b) saturate to INT64_MIN/MAX, NaN -> 0; (c) leave the cast (UB, optimiser-dependent) | **(a)**: it is the only answer that is neither silent nor arbitrary, and it matches the division-by-zero precedent (a fault, not inf). (b) is defensible for a numerics-heavy user but hides bugs; (c) is not an option after this hunt |
| **DEC-548-3** | int vs float `==`/`<`/`in` past 2^53 | (a) keep widening to double (today, both backends agree, documented as "int/float compare is a double compare"); (b) Python-exact compare (S5) | **(a) for 0.1.2** with the rule written into `docs/lang`; (b) is a correctness improvement nobody has asked for, costs a helper on every mixed compare, and the fuzzer (§7) can hold the (a) rule as an oracle meanwhile. Revisit if a user hits it |
| **DEC-548-4** | where the one constant fold lives | (a) one AST fold function in a `velo_lang` `.c`, shared by `try_fold_int` and codegen, built on `velo_lang_iadd/isub/imul/ineg` (not in `int_ops.h`: it needs the AST operator kind and the checker's `tc_t`, and the leaf header is included by generated C); (b) codegen emits `velo_lang_iadd(...)` calls for constant subtrees instead of folding | **(a)**: (b) changes the emitted C for every constant expression (corpus identity lost, and the emitted-C churn is the real cost); (a) prints the folded literal, the VM's own runtime answer |
| **DEC-548-5** | a UBSan parity gate | (a) `tools/parity-ubsan.sh` + a `codegen_parity_ubsan` ctest (skips 77 without a `build-ubsan/`, like `codegen_parity_asan`); (b) fold `-fsanitize=undefined` into `parity-asan.sh` | **(a)**: ASan and UBSan builds have different costs and the asan gate's skip-77 rule carries over verbatim; N4/N7 are its first plants |

## 7. What the fuzzer (#372) should gain from this round

`docs/convergence-root-cause-design.md` §9 makes the fuzzer the measure. The
numeric shapes it does not generate today and should (each a generator row,
each with the edge CONSTANTS in its literal pool: `0`, `1`, `-1`, `2**53`,
`2**53+1`, `INT64_MAX`, `INT64_MIN` spelled `-9223372036854775807 - 1`,
`0x8000000000000000`, `2**62`, `63`, `64`, `-1` as a shift count, `0.0`,
`-0.0`, `float("nan")`, `float("inf")`, `1e19`, `2.0**63`, `0.1`, `1e16`,
`1e22`, `5e-324`):

- Float expressions: `/`, float `//`, float `**` (negative and fractional
  exponents, zero base), mixed int/float arithmetic, `float()` of int-literal
  pool values, `str()`/f-string/`format(spec)` of float pool values.
- Integer division family with pool divisors: `//`, `%`, `**` with pool
  exponents (negative = a fault edge).
- Shifts `<<`/`>>` with RUNTIME counts from the pool (negative, 63, 64, 100)
  and with results that overflow; `& | ^ ~` on bool and int operands.
- Conversions: `int()`, `round()`, `abs()`, `min()`/`max()` over the float
  pool and over the int pool near 2^53 and the int64 extremes; `chr()`/`char()`
  of pool ints; `int(str)`/`float(str)` of the edge spellings.
- Comparisons and `in` mixing int and float pool values (the DEC-548-3
  oracle), NaN on either side, bool vs int.
- `range()` with pool start/stop/step (N1's class) and list/str slices with
  pool steps (N7's class).
- A tag print after each expression so a fault edge is observable as a
  position, not only as an exit.

The coverage number the fuzzer reports should list these as kinds, so a
seed range that never produced a shift by 64 is visible as a gap.
