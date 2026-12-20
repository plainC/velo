<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# One string runtime for both backends (gitea #533, #412 family 3)

## Current state (2026-10-15): F1-F4 (#534-#537), S1-S5 landed; the DECs are all ruled and done

**What this is.** This is family 3 of #412 (`docs/vm-native-layouts-design.md`
§6 item 3), split into its own issue. The VM holds a str as
`struct velo_lang_string` (`include/velo/lang/string.h:30`); the C backend
holds it as `velo_cgstr` (`include/velo/lang/cgstr.h` since S1). Most string
operations exist twice: once as a VM native or opcode, once as a `velo_cgstr_*`
helper. This round does three things: it censuses every operation, hunts for
VM/native divergence on edge inputs, and designs one shared core.

**The hunt (§2):** 463 probe programs under `tools/parity.sh` found four root
causes, filed and LANDED (0.1.2) as F1-F4 (#534-#537); every other two-copy
operation agreed (§2.4).

**S3 LANDED (§3.8 "S3 as landed").** Native `Dict[str, V]`/`Set[str]` were linear scans
(7.30 s natively vs 0.09 s on the VM at 100k keys). They now ride the
`cgkeyed.h` probe with ONE str-key rule set (hash `velo_lang_hash_bytes`, eq
`velo_cgstr_span_eq`), the same two functions the VM's record calls: a 100k
`Dict[str, int]` insert + lookup + `in` + iteration takes 19 ms natively,
where it took 24 s.

**Target (§3).** First, a shared, non-allocating span core in one new header
`include/velo/lang/cgstr.h`, in the pattern of `cgkeyed.h`/`slot.h`. Each
backend keeps only a thin allocating wrapper. Second, the VM string EMBEDS a
`velo_cgstr` after its `owner` word (DEC-533-1), so a slot, a keyed probe, or
a shared helper sees one layout on both backends.

**S1 LANDED (§3.6).** `cgstr.h` holds ONE copy of eq/cmp, search,
starts/endswith, the ASCII tables, strip, case, replace, join, the
split/splitlines scanners, the index rule and the numeric parse (VM, native
and the checker). Pins: `tests/lang_cases/codegen/20_strings_edges.velo`.

**S2 LANDED (§3.7 "S2 as landed").** `struct velo_lang_string {owner; velo_cgstr body}`:
a VM str slot (list/dict value column, keyed key column) now holds
`&s->body`, the pointee a native slot holds; every VM read goes through
`velo_lang_str_bytes`/`_len`; fresh bytes are written only through the mint
API (`velo_lang_string_alloc(pool, len, &bytes)`). Emitted C byte-identical
and VM output identical over 5500 programs; plants on the slot doors bite.

**S4 LANDED (§3.9 "S4 as landed").** A VM string is ONE allocation (object +
flexible byte tail), and a string literal is interned once per chunk
(`velo_lang_string_intern`, owner NULL, SHARED immutable): `MAKE_STRING`
pushes it with no allocation. `tests/rss/str_loop.velo` 36.0M -> 10.0M
allocator calls; 500k held strings 118.8 MB -> 67.6 MB RSS. The str-key record
swap was NOT mechanical (a tidy finding) and is left (§3.9).

**S5 LANDED (DEC-5..9, one commit each; §3.10).** `int()`/`float()` take
Python's grammar (DEC-5); a literal format spec is checked at compile time
(DEC-6); an empty `replace` old is a compile error / a fault (DEC-7); the
`0` flag pads after the sign (DEC-8); `nan`/`inf` have one spelling (DEC-9).

**Slices (§6), DECs (§7).** DEC-533-1..9 were ALL RULED by the user on
2026-10-14 as recommended (gitea #533); DEC-5..9 change behaviour, so they
land as S5, never inside a no-change slice.

**NEXT:** the str-key record follow-up (§3.9); the two-copy loops in "S2 as
landed"; #219 (the spec's `sign` field; may expose `=`, §3.10 DEC-8). Probes (not in the repo): `/var/tmp/velo-scratch/strings-probes/`.

---

## 1. What each side stores

### 1.1 The VM: `struct velo_lang_string`

- **Layout.** `{const void *owner; char *bytes; size_t len;}`
  (`string.h`), 24 bytes. (Before S2; since S2 it is
  `{owner; velo_cgstr body}` at the same offsets, §3.7.) `owner` MUST be the first field, because it
  is the shared `velo_lang_obj_header` prefix (`include/velo/lang/object.h:27-29`).
  `vm.c:1192` reads it without a per-kind switch, to decide whether a value
  is foreign to the running task (copy-on-write / deep copy across a task
  boundary).
- **Allocation.** Two mallocs per string: `calloc` for the header and
  `malloc(len + 1)` for the bytes (`src/velo/lang/string.c:52-66`). The
  string is then registered in a per-run pool, which is an array of pointers
  (`pool_add`, `string.c:27-49`; the pool type is `string.h:59-63`). The
  pool frees everything at the end of the run, or rewinds to a mark (gitea
  #228, `string.h` `velo_lang_string_pool_rewind`).
- **NUL.** The buffer is ALWAYS NUL-terminated at `len` (`string.c:64`).
  Embedded NULs are legal; `len` is the truth.
- **Literals.** NOT shared. `MAKE_STRING` mints a fresh pooled copy on every
  evaluation (`src/velo/lang/vm_ops_str.inc:241-251`), so a literal inside
  a loop allocates twice per iteration.
- **Immutability.** The bytes are `char *` (writable) only so that natives can
  fill a fresh string in place (`nat_upper`, `src/velo/lang/native.c:1013-1028`).
  Once a string is published as a value it is never written.

### 1.2 Native: `velo_cgstr`

- **Layout.** `{const char *velo__bytes; int64_t velo__len;}`
  (`cgobj.h:517-520`), 16 bytes, with no owner word.
- **Allocation.** Every helper bump-allocates the header and the bytes from
  the task's arena (`velo_cgalloc`). There is no per-string free: the arena
  dies with its task or region (region reclaim, `docs/arena.md`).
- **NUL.** NOT guaranteed. Most helpers write a terminator, but
  `velo_cgstr_lit` ALIASES the literal's static C bytes (`cgobj.h:526-537`),
  and `lines()` hands out strings that alias the File buffer
  (`include/velo/lang/cgfile.h:13-14`). That is why the numeric parse must
  copy first: `velo_cg_numbuf` (`cgobj.h:1698-1727`). **A shared core can
  rely on `len` only, never on a terminator.**
- **Literals.** The bytes are shared (static); each evaluation allocates only
  a fresh 16-byte header (`cgobj.h:526-537`).
- **OOM.** An allocating helper returns the static `velo_cg_oom_str`
  (`cgobj.h:524`) after the latch, and never NULL.

### 1.3 Shared semantics both already state

- **Crossing class.** `docs/crossing-table-design.md:81-83`: a str is SHARED
  immutable across E1 (spawn argument), because the parent outlives the
  joined child. E5/E6/E7 (await result, select capture, channel element)
  COPY it, natively with `velo_cgstr_dup` (`cgobj.h:546-572`) and on the
  VM by deep copy (`vm.c:1996-2002`).
- **Bytes vs code points.** `docs/lang/README.md` "byte/codepoint two-level
  rule": a str is UTF-8 BYTES. `len`, `s[i]`, slicing, `find` and `for c in
  s` are byte-level. The code-point level is `char`, reached through
  `s.chars()`, which uses the one shared codec (`include/velo/lang/utf8.h`,
  used by `velo_lang_build_chars` at `native.c:2160` and `velo_cg_chars` at
  `cgobj.h:1423`). Case mapping and classification are ASCII-only, by
  explicit tables on both sides (`native.c:965-1010`,
  `cgobj.h:1081-1127`). The locale is never consulted.
- **`bytes` shares the str object.** A `bytes` value is the same runtime object
  on the VM (`container_tag` folds BYTES onto STRING, `vm.c:1300-1309`)
  and is `velo_cgstr` natively (`velo_cgstr_byte`, `cgobj.h:920`).
  Converging str converges bytes.

### 1.4 The difference that matters for convergence

Both sides are `{bytes, len}`. They differ in four ways:
1. the VM's leading `owner` word;
2. `size_t` vs `int64_t` for `len`;
3. a NUL guarantee on the VM, none natively;
4. allocation: a pool of individual mallocs vs an arena bump.

Point 1 is the only one that blocks a shared slot or a shared keyed op. The
others are local to the allocating wrappers.

---

## 2. Census and divergence hunt

### 2.1 Method

Every two-copy operation was probed on the edge inputs the issue lists:
- empty strings, multi-byte UTF-8 (`é`, `日本`, `😀`) and embedded NUL
  (`chr(0)`);
- negative and out-of-range indices, slices with INT64_MIN/MAX bounds and
  steps;
- `split` with and without the separator (`maxsplit` does not exist; only the
  explicit-separator form exists, `docs/lang/README.md` strings section);
- strip sets (`\v`, `\f`, `chr(28)`, `chr(133)`, `chr(160)`), overlapping
  `find`/`in`, `replace` with an empty `old`, `join` of empty lists;
- `upper`/`lower` on non-ASCII text;
- `int()`/`float()` on 52 parse edge cases;
- `str()`/`print` of floats (±0, inf, nan, subnormal, 1e16 boundary);
- ~110 format specs over int/float/str/bool/char, with literal and runtime
  specs;
- ordering and equality, `hash`, `in` over str/List[str]/Set[str], str-keyed
  Dict;
- `match` on string literals, `min`/`max`, `sorted` (stdlib `sort`).

Each probe is one program. A fault or decline therefore masks nothing else.
`tools/parity.sh` compares stdout, the exit status, and the stderr fault line.
Runtime receivers were forced where the checker would fold a literal: the
`int`/`float`/`chars`/`decode` probes build `ss` through `ss = ss + …`. For
the main operations, `--emit-c` was checked to confirm the native side calls
the runtime helper (`velo_cgstr_strip`, `velo_cg_split`,
`velo_cgstr_slice_step`, `velo_cg_format_i64`, `velo_cghash_str`,
`velo_cgstr_cmp`, …) rather than a constant.

**Counts:** 463 programs; 386 PARITY ok, 35 DIVERGE, 16 compile errors, 26
declines.

### 2.2 The operation census

Key: **1** = one shared code path (no divergence possible). **2** = two
hand-kept copies. **3** = three copies. "VM" names the VM native or opcode;
"native" names the `velo_cgstr_*`/`velo_cg_*` helper. File:line is at
`4d48fbc9`.

| Operation | VM | native | Copies | Hunt result |
|---|---|---|---|---|
| `==` / `!=` | `EQ_STR`/`NE_STR` inline memcmp, `vm_ops_str.inc:22-37` | `velo_cgstr_eq`, `cgobj.h:623` | 2 | agree (NUL, é) |
| `< <= > >=` | `velo_lang_str_cmp`, `string.h:46` (also min/max, `native.c:158`) | `velo_cgstr_cmp`, `cgobj.h:852`; `velo_cgmin_str`/`_max_str` `:877/883` | 2 (documented twin, `string.h:40-45`) | agree |
| concat `+` | `velo_lang_string_concat`, `string.c:372` | `velo_cgstr_concat`, `cgobj.h:575` | 2 | agree |
| append `s = s + x` | `velo_lang_string_append` | `velo_cgstr_append` | 2 (one rule, `docs/arena.md`) | agree |
| `len(s)` | `nat_len`, `native.c:651` | inline `->velo__len` | 2 (trivial) | agree |
| `s[i]` | `INDEX` str arm, `vm_ops_list.inc:296-330` | `velo_cgstr_get`, `cgobj.h:888` | 2 (bounds rule copied) | agree, incl. INT64_MIN |
| `s[a:b]`, `s[a:b:c]` | `SLICE`, `vm_ops_list.inc:333-414` | `velo_cgstr_slice`/`_step`, `cgobj.h:951/981` | **1** for the bounds math (`velo_lang_slice_bounds`/`_count`, `include/velo/lang/int_ops.h:135`), 2 for the copy loop | agree, incl. INT64 bounds/steps |
| `for c in s` | `FOR_ITER` str arm, `vm_ops_list.inc:129` | `velo_cgstr_char`, `cgobj.h:1017` | 2 | agree |
| `sub in s` | `velo_lang_string_contains`, `string.c:390` (the `IN` op, `vm_ops_list.inc:473`, call at `:499`) | `velo_cgstr_contains`→`_find`, `cgobj.h:1199` | **3**: the VM has two substring searches (this one and `str_find`) | agree |
| `s.find(sub)` | `str_find`, `native.c:885` (`nat_find` `:1069`) | `velo_cgstr_find`, `cgobj.h:1181` | (the 3 above) | agree |
| `startswith`/`endswith` | `nat_startswith`/`_endswith`, `native.c:1153/1166` | `cgobj.h:1204/1211` | 2 | agree |
| `upper`/`lower` | `nat_upper`/`_lower` + `cp_to_*`, `native.c:994-1045` | `velo_cgstr_upper`/`_lower` + `velo_cg_cp_to_*`, `cgobj.h:1113-1156` | 2 (tables too) | agree (ASCII-only) |
| `strip()` | `nat_strip` + `cp_is_space`, `native.c:988/1047` | `velo_cgstr_strip` + `velo_cg_cp_space`, `cgobj.h:1105/1158` | 2 | agree |
| `isdigit`/`isalpha`/`isalnum`/`isspace` (str) | `str_all`/`class_apply`, `native.c:1182-1255` | `velo_cgstr_all`/`_is*`, `cgobj.h:1221-1253` | 2 | agree |
| … (char receiver) | `cp_char_is`, `native.c:1201` | `velo_cgchar_*`, `cgobj.h:1258-1282` | 2 | **F2**: native does not compile in a str-free program |
| `sep.join(xs)` | `nat_join`, `native.c:1260` | `velo_cgstr_join`, `cgobj.h:1286` | 2 | agree |
| `replace(old, new)` | `nat_replace`, `native.c:1315` | `velo_cgstr_replace`, `cgobj.h:1318` | 2 | agree (empty `old` → unchanged on both, see §2.5) |
| `split(sep)` | `velo_lang_build_split_n`, `native.c:2042` (`SPLIT`, `vm_ops_str.inc:203`) | `velo_cg_split`, `cgobj.h:1504` | 2 | agree; runtime empty sep faults on both |
| `splitlines()` | `velo_lang_build_splitlines`, `native.c:2094` | `velo_cg_splitlines`, `cgobj.h:1542` | 2 | agree (`\r\n`, lone `\r`, `\v`/`\f` NOT separators) |
| `s.chars()` | `velo_lang_build_chars`, `native.c:2160` | `velo_cg_chars`, `cgobj.h:1423` | **1** codec (`utf8.h`), 2 loops | literal receiver agrees; a runtime receiver DECLINES natively (backlog #44, `codegen_gate.c:1680-1698`) |
| `str(c)` (char) | `nat_str` char arm, `native.c:799` | `velo_cgstr_from_char`, `cgobj.h:1401` | **1** codec | agree |
| `ord(s)` / `chr(n)` | `nat_ord`/`nat_chr`, `native.c:1448/1463` | `velo_cgstr_ord`/`_chr`, `cgobj.h:1366/1375` | 2 | agree for an int argument (but the VM's int path also goes through a double, `native.c:1470-1471`: `chr(INT64_MAX)` is UB); **F4** for a float one |
| `hash(s)` | `nat_hash` → `velo_lang_hash_bytes`, `native.c:1428` | `velo_cghash_str` → same, `cgobj.h:542` | **1** (`int_ops.h:260`), but `dict.c:29-41` keeps a THIRD inline FNV-1a for the VM's str-key probe | agree |
| str-keyed `Dict`/`Set` | `cgkeyed.h` probe + `g_key_str_ops`, `dict.c:57` | linear scans `velo_cgdict_find` `cgobj.h:1860`, `velo_cgset_str_contains` `:640` | 2 (different algorithms) | agree on NUL keys; **7.30 s vs 0.09 s** at 100k (§3.4) |
| `str(int)` | `velo_lang_string_from_value`, `string.c:432` | `velo_cgstr_from_i64`, `cgobj.h:1625` | 2 (both `%lld`) | agree |
| `str(float)` / `print(float)` | → `velo_lang_float_shortest_repr`, `src/velo/lang/formatlang.c:211` | `velo_cgstr_from_f64` → same, `cgobj.h:1638` | **1** | agree (`-0`, `inf`, `-nan`, `5e-324`, `1e+16`) |
| `str(bool)` | `string_from_value` | `velo_cgstr_from_bool`, `cgobj.h:1659` | 2 (trivial) | agree |
| `int(s)` | `velo_lang_value_to_int`, `string.c:633` | `velo_cg_parse_i64` / `velo_cgstr_to_i64`, `cgobj.h:1742/1812` | **4** (two native + the checker's literal decision, `typecheck_sig.c:768-802`) | agree, but **F3** is wrong on both |
| `float(s)` | `velo_lang_value_to_float`, `string.c:662` | `velo_cg_strtod_ok`, `cgobj.h:1781` (ERANGE rule shared: `velo_lang_strtod_erange_ok`) | **3** (+ the checker, `typecheck_sig.c:768-802`) | agree, but **F3** is wrong on both |
| `format(v, spec)` / f-string spec | `nat_format` → `velo_lang_format_run`, `native.c:920`, `formatlang.c:303` | `velo_cg_format_i64/_f64/_str` → same, `cgobj.h` (static inline; moved there by #534) | **1** | **F1** (FIXED, #534): 35 fault-line divergences |
| f-string assembly | desugared to concat + `str()` by the parser (`parse_fstring`) | same | **1** (front end) | agree |
| `print(s)` | `render_rec`, `native.c:399` | `lower_render_cgstr` (`fwrite` of bytes/len), `src/velo/lang/codegen_render.c:503` | 2 | agree, incl. NUL bytes |
| `print([..str..])` (in a container) | `render_rec` | `lower_render` | 2 | agree: quoted, NOT escaped (§2.5) |
| `s.encode()` / `b.decode()` | identity / `DECODE_UTF8`, `vm_ops_str.inc:166` | identity / decode helper | 1 codec | agree |
| `match s: case "lit"` | lowered to `==` | lowered to `velo_cgstr_eq` | (as `==`) | agree (NUL-suffixed scrutinee falls through) |

**Already ONE code path (divergence impossible by construction):**
- slice bounds math (`velo_lang_slice_bounds`/`_count`);
- the UTF-8 codec behind `chars()` / `str(char)` / `decode`;
- `hash(s)` through `velo_lang_hash_bytes`;
- float rendering (`velo_lang_float_shortest_repr`);
- the format result (`velo_lang_format_run`);
- the strtod ERANGE rule (`velo_lang_strtod_erange_ok`);
- f-string desugaring (front end);
- literal decoding (`velo_lang_string_unescape`, `string.h`).

Everything else in the table is two or three copies.

### 2.3 The divergences found

| # | Operation | Input | VM | native | Which is right | Issue |
|---|---|---|---|---|---|---|
| F1 | `format()` / f-string spec error | `f"{42:+d}"`, `#x`, `,`, `_`, `%`, `c`, `n`, `E`, `G`, `=+8`, `-d`, ` d`; float `+.1f`, `,.2f`, `#.0f`, `.1%`; runtime spec `"1000000"`, `"<0"`; `f"{5:.2}"` (35 probes) | `runtime error: format(): unrecognized characters in the spec` (and the other rule texts) | `runtime error` (no message) | The VM: the message names the rule. The native wrappers `velo_cg_format_*` are compiled in the LIBRARY unit `formatlang.c` (`src/CMakeLists.txt:233`), while the native fault state is per-translation-unit (`static VELO_THREAD_LOCAL`, `include/velo/lang/cgrt.h:103/155/162/476`). A message latched there would never reach the program, so the wrappers pass none (`formatlang.c:474-478`). The fix moves the wrappers into a header the generated C includes, latching with `velo_cgmsgf("%s", buf)` in the program's own unit | **#534** |
| F2 | `c.isdigit()`/`isalpha()`/`isalnum()`/`isspace()` on a `char` in a program with no `str` (16 probes) | `('a').isdigit()` | `True` | the C does not compile: `implicit declaration of function 'velo_cgchar_isdigit'` (and `--emit-c` exits 0) | The VM. The cause is `program_has_native_strings` (`src/velo/lang/codegen_feature.c:239`), which counts CT_STRING nodes only, while the helpers live in `cgobj.h:1258-1282` | **#535** |
| F3 | `int(s)` / `float(s)` with an embedded NUL | `"1" + chr(0) + "9"`, `"1.5" + chr(0) + "x"` | `1`, `1.5` | `1`, `1.5` | NEITHER: it should be ValueError. Both copies test `*end == '\0'` instead of `end == bytes + len` (`string.c:649-650/678-679`, `cgobj.h:1752-1754/1791-1792/1825-1826`) | **#536** |
| F4 | `chr(x)` with a float `x` | `chr(65.7)`, `chr(-0.5)`, `chr(1e30)` | `"A"`, `"\x00"`, fault | DECLINES ("this statement does not lower natively") | NEITHER, as a language question: VM-only surface breaks the feature gate, and `(int64_t)` of an out-of-range double is UB (`native.c:1470-1471`), and the int path shares it (`chr(INT64_MAX)` rounds to 2^63 first). The twin `char(x)` (`native.c:1491`, row `:3975`) has the same VM-only float surface: `char(65.7)` runs on the VM and declines natively. Recommended: both take `int` only and read `.as.i` directly | **#537** |

F1 and F2 are real VM/native divergences. F3 is a shared wrong answer, which
`parity.sh` cannot see by construction; the probe's own expectation caught it.
F4 is a backend asymmetry (a decline, which is safe) wrapped around a VM-only
UB.

### 2.4 Probe results that agreed

Recorded here so that S1's proof can re-run them (§5).

- **Bytes/UTF-8.**
  - `len("日本")`=6.
  - `"é"[0]`/`[1]` give the lead/continuation bytes on both.
  - `"héllo!"[::-1]` reverses bytes (mangled UTF-8, the same on both).
  - `iter("é"+chr(0)+"x")` gives ords `195,169,0,120`.
- **Ordering.**
  - `"Apple"<"apple"` and `"é">"z"` (unsigned bytes).
  - `chr(0)<""` is False, `"a"+chr(0) > "a"`, `"a"+chr(0)+"b" < "a"+chr(1)`.
  - `sorted([...])` gives `"" < "B" < "a" < "a\0" < "b" < "é"`.
- **find/in.**
  - `"".find("")`=0, `"aaa".find("aa")`=0, `"héllo".find("l")`=3 (a byte
    offset).
  - The empty string is `in` everything.
- **split/splitlines.**
  - `"".split(",")` gives `[""]`, `",".split(",")` gives `["",""]`, and
    `"aaa".split("aa")` gives `["","a"]`.
  - `"a\r\nb\rc\n\n".splitlines()` gives `[a,b,c,""]`.
  - `"\r\r\n"` gives `["",""]`, and `\v`/`\f`/`\x1c` are not line breaks.
  - A runtime empty separator faults on both with the same message.
- **strip** removes ASCII ` \t\n\r\v\f` only. NUL, `\x1c`-`\x1f`, `\x85` and
  `\xa0` are kept on both.
- **upper/lower** pass non-ASCII through: `"aé Zß".upper()` gives
  `"Aé Zß"`.
- **Conversions.** These all agree, and some are questionable (§2.5):
  - `int("+5")`=5, `int("-0")`=0, `int("007")`=7, `int(" 12")`=12,
    `int("\n12")`=12.
  - `int("12 ")`, `int("0x10")`, `int("1_000")` and `int("٣")` are
    ValueError.
  - `int("9223372036854775808")` is ValueError, and INT64_MIN parses.
  - `float(" 1.5")`=1.5 but `float(" 1.5 ")` is ValueError.
  - `float("0x10")`=16, `float("0x1p3")`=8, and `float("inf"/"infinity"/"NaN")`
    parse.
  - `float("1e400")` and `float("1e-400")` are ValueError.
- **Format.**
  - Every accepted spec agrees on both backends (~70): fill/align/width, `0`,
    `.Nf`/`e`/`g`, `x`/`X`/`b`, str truncation by BYTES
    (`f"{'hé':.2}"` cuts mid-character), and inf/nan.
  - `f"{-42:05d}"` gives `"00-42"` on both (§2.5).
- **Index faults** (`s[3]`, `s[-4]`, `""[0]`, `s[INT64_MIN]`) and `ord("")`,
  `ord("ab")`, `chr(256)`, `chr(-1)` give the same fault line on both.

### 2.5 Agreed but questionable (both backends; for ruling, not bugs)

1. **`replace("", x)` returns the string unchanged**, on both
   (`native.c:1311-1312` says "not modelled"). Python inserts `x` between
   every character. The same bad-argument shape on `split` is a compile
   error for a literal and a fault at runtime (`docs/lang/naming.md`
   R32, cited by the README). → DEC-533-7.
2. **The zero-pad flag is not sign-aware**: `format(-42, "05d")` is `"00-42"`
   (DEC-64-2, documented at `formatlang.c:60-67`); Python gives `"-0042"`.
   → DEC-533-8.
3. **NaN spells `-nan`.** `str(inf - inf)` and `f"{nan}"` print `-nan`,
   because `%g`'s sign of the NaN is glibc's spelling
   (`formatlang.c:213-218`). Both backends call the same function, so they
   agree on any one platform, but the spelling is platform-dependent (MSVC's
   CRT prints `-nan(ind)`). → DEC-533-9.
4. **The runtime numeric grammar is C's `strto*`, not a velo grammar.** It
   accepts leading whitespace but not trailing, accepts hex floats and
   `infinity`, and rejects hex ints. The literal grammar
   (`velo_lang_float_shape_ok`, `string.h`) rejects all of these. → DEC-533-5.
5. **A literal bad spec is accepted at compile time and faults at run time**
   (`f"{x:+d}"`). Under the literal-decidability rule the
   checker could reject it. → DEC-533-6.
6. **A str inside a container renders quoted but unescaped**:
   `print(["q\"q", "\n"])` emits a raw `"` and a raw newline. `bytes` already
   has an escaping repr codec (`include/velo/lang/bytesrepr.h`). This is
   #219's `!r` territory, so it is noted only. (Escaped since gitea #547 S5,
   DEC-547-6 (b): render.h's `velo_lang_render_str_repr`.)

---

## 3. The target design

### 3.1 One span core, two thin allocators

**`include/velo/lang/cgstr.h`** is a new header. It is `static inline`, with
`velo__`-prefixed locals, ISO C11, and MSVC-clean, because generated C
includes it (the same contract as `cgkeyed.h`). It holds every
NON-ALLOCATING string algorithm over a `(const char *bytes, int64_t len)`
span:

- **equality and ordering**: `velo_cgstr_span_eq`, `_cmp`;
- **search**: `_find`, which becomes the ONE substring search that replaces
  `str_find`, `velo_lang_string_contains` and `velo_cgstr_find`;
  `_startswith`, `_endswith`;
- **ASCII tables**: `velo_cg_cp_{digit,alpha,alnum,space,to_upper,to_lower}`,
  moved out of `cgobj.h:1089-1127`, plus `velo_cgchar_class` and all four
  `velo_cgchar_is*` wrappers. No native header is always included (cgrt.h
  and cgobj.h are both conditional, `codegen_program.c:658/668-684`), so F2's
  fix is a LATCH: a char-receiver `isdigit/isalpha/isalnum/isspace` call
  (emit site `codegen_expr.c:2995-3002`) sets the strings-header latch
  beside `node_has_native_string` (`codegen_feature.c:217-239`);
- **strip**: `_strip_bounds(bytes, len, &lo, &hi)`;
- **replace**: `_replace_count` and `_replace_fill(dst, …)`. The exact-size
  arithmetic is written once; that is the underflow comment at
  `native.c:1339-1347`;
- **join**: `_join_size(sep, n, get_elem, ctx)` and `_join_fill`;
- **split / splitlines**: a SCANNER, `velo_cgstr_split_next(bytes, len, sep,
  seplen, &pos, &piece_lo, &piece_hi)`, and the same for lines. Each backend
  turns the pieces into its own list, so the "count first, then fill"
  loops at `native.c:2042-2092` and `cgobj.h:1504-1590` become one;
- **index rule**: `velo_cgstr_index(len, i, &ok)`. It joins the existing
  `velo_lang_slice_bounds`, which stays where it is (`int_ops.h:135`);
- **numeric parse**: `velo_cgstr_parse_i64(bytes, len, buf, bufcap, &out)`
  and `_f64`. They parse from a CALLER-supplied NUL-terminated copy and
  accept only when `end == buf + len` (the F3 rule). A tri-state result
  (ok / bad / too long for the buffer) leaves the heap fallback and its OOM
  report to each wrapper: `velo_cg_numbuf`'s OOM path
  (`cgobj.h:1698-1727`) calls cgrt.h's native-only latches, and the VM
  reports OOM through `ctx->error`. DEC-533-5's grammar lives here, and the
  checker's compile-time `int("…")`/`float("…")` decision
  (`typecheck_sig.c:768-802`, a fourth `strtoll`/`strtod` copy) calls it too;
- **hash**: `velo_lang_hash_bytes` (`int_ops.h:260`) stays the one hash.
  `dict.c:29-41` calls it instead of its own FNV loop.

**What stays per backend: allocation, and nothing else.**
- The VM keeps `nat_upper`, `nat_strip`, … as wrappers. Each mints a pooled
  string of the right size and calls the span function.
- `cgobj.h` keeps `velo_cgstr_upper`, `velo_cgstr_strip`, … under their
  CURRENT names and signatures. Each allocates from the arena and calls the
  same span function.

**Include weight.** The `velo_cgstr` typedef (`cgobj.h:517-520`) moves
into cgstr.h. cgstr.h includes only `<stdbool.h>`, `<stdint.h>`, `<string.h>`
and `int_ops.h`, never cgrt.h (its static thread-locals and static
`velo_cg_oom_str` must not reach VM units); cgobj.h and `string.h` include it.

Keeping the native names stable is what makes S1's emitted C byte-identical
(§5). This is the `cgkeyed.h` split of #412 S1 and the `slot.h` split of
S3c-1: the algorithm is shared, ownership stays local.

**`formatlang.c`** keeps `velo_lang_format_run` (already shared,
out-of-line). The F1 fix (#534, before S1) moves its three C wrappers
`velo_cg_format_i64/_f64/_str` out of the library unit into a static-inline
header the generated C includes, under the same names. There they pass a
stack errmsg buffer and latch `velo_cgmsgf("%s", buf)`. This also fixes an
adjacent latent bug: today `velo_cgalloc` inside those wrappers reaches
formatlang.c's own unbound `tl_velo_cg_err`, so a native format() arena OOM
`_Exit`s through `velo_cgalloc_die` instead of faulting catchably.

### 3.2 Layout: the VM string embeds a `velo_cgstr` (DEC-533-1)

```c
struct velo_lang_string {
    const void *owner;   /* MUST stay first: velo_lang_obj_header (object.h) */
    velo_cgstr body;     /* {velo__bytes, velo__len}: the one shared layout */
};
```

- A VALUE (`velo_lang_value_t.as.str`) still points at the outer object, so
  `owner` keeps working for copy-on-write (`vm.c:1192`) with no change.
- A SLOT holds `&s->body`, which is a `velo_cgstr *`, exactly what a native
  slot holds. `velo_lang_slot_store` (`src/velo/lang/slot.c`) writes
  `&s->body` for `VELO_LT_STRING`/`VELO_LT_BYTES`, and `velo_lang_slot_load`
  (`slot.c:128-130`) recovers the outer object with `VELO_CONTAINER_OF`.
  The keyed KEY column has its own codec, which changes the same way:
  `velo_lang_keyed_slot` / `velo_lang_keyed_value` (`include/velo/lang/dict.h:55-92`,
  read by `dict.h:163`, `set.h:70` and the str ops at `dict.c:31-55`).
  Every shared consumer of a slot sees one layout: the keyed probe's str
  ops, the list core's `_slots_eq`, a future shared `List[str]` join or
  sort.
- **Cost:** none in memory (still 24 bytes). It is a mechanical rename: 65
  `as.str->bytes`/`->len` sites in 10 files (`grep -rn
  "as\.str->\(bytes\|len\)" src/velo/lang`) plus every named-pointer access
  across the 25 files that use `struct velo_lang_string` (string.c and
  native.c alone hold ~85 `->len` reads). `len` becomes `int64_t`; no string
  can reach 2^63 bytes.
- **Writable bytes.** `velo_cgstr.velo__bytes` is `const char *`, but the VM
  fills freshly minted strings in place (`native.c:1023/1040`,
  `vm_ops_str.inc:160-161`, `vm_ops_list.inc:382`, `string.c:73/381-384`).
  S2 adds a mint API that hands back a writable `char *` before the string
  is published, so `const` is never cast away ad hoc.
- **The alternative** (DEC-533-1 (b)) adds an owner word to native
  `velo_cgstr`. It needs no interior pointer, but costs +8 bytes per native
  string header (16 → 24) and touches every emitted
  `->velo__bytes` reader, for no native benefit.

### 3.3 Ownership and literals

Ownership does not converge: the VM keeps its pool, native keeps its arena.
#412 left allocation per backend too (DEC-412-4, AMENDED by DEC-412-S3-3:
measured, an arena saves nothing on an append-built list). Two VM-side
improvements are separate and measurable (S4):

- **Literal interning (DEC-533-4).** A string literal becomes one immortal
  object per chunk (`owner = NULL`, read as "never foreign, never freed by a
  pool"). `MAKE_STRING` then pushes it instead of minting
  (`vm_ops_str.inc:241-251`). This matches native's static literal bytes.
  The risk is any code path that WRITES a fresh string's bytes and could be
  handed a literal. Today only freshly minted strings are written
  (`str_dup` + fill), and S4 must pin that. Two more S4 obligations: an
  interned literal must outlive every holder, including values exported to
  the host (`exportvalue.c`) and any REPL/session path that frees a chunk
  while its values live on; and interned bytes keep the VM's NUL guarantee
  until every VM `strtoll`/`strtod` caller goes through the shared parse.
- **One allocation per string (DEC-533-3).** Allocate header and bytes in a
  single `malloc(sizeof + len + 1)` (a flexible tail), halving VM string
  mallocs. The #228 pool rewind keeps working (the pool still owns
  pointers). An arena for VM strings is NOT recommended: the pool rewind is
  per-string free, and an arena would need its own mark model.

### 3.4 Str-keyed containers on the shared probe (S3)

Native `Dict[str, V]` (`velo_cgdict`, `cgobj.h:1848-1945`) and `Set[str]`
(`velo_cgset_str_*`, `cgobj.h:635-850`) are linear scans. The VM's are on the
`cgkeyed.h` probe (`dict.c:57`).

**Measured** (Debug build of `4d48fbc9`, the program
`strings-probes/perf_dict100.velo`: 100k `d["k"+str(i)] = i`, then 100k
lookups; native compiled `-O2`):

| | wall | max RSS |
|---|---|---|
| VM | 0.09 s | 39.6 MB |
| native | **7.30 s** | 12.5 MB |

S3 moves native str keys onto the probe with ONE `velo_cgkeyed_ops` for str,
whose hash and eq call the span core. After S2 that ops record is literally
shared: both backends' slots hold `velo_cgstr *`. This is #412 §6 item 1's
"str-keyed containers wait for family 3". The emitted text changes for every
str-keyed program, as S2a's did. Expected: native under 0.1 s at 100k, the
same shape as S1's struct-keyed 5.4 s → <0.1 s. **Landed as S3, before
S2 (§3.7):** the ops record is ONE rule set (the same hash and eq functions)
behind two thin slot adapters until S2 makes the slot one type.

### 3.5 `List[str]` after #412 S3c-2

S3c-2 (the other lane) gives the VM list native's `velo_list_i64` body with
pointer slots. With §3.2, a `List[str]` slot then holds a `velo_cgstr *` on
both backends. `velo_cglist_str_eq` (`cgobj.h:678`), `velo_cgstr_join` and
the set-of-str dedup become callable by the VM unchanged. Until §3.2 lands,
S3c-2 stores the OUTER `struct velo_lang_string *` in the slot (`slot.c:128`
today). S2 changes that one store/load pair; the layout doc's S3c-2 needs no
edit for it.

### 3.6 S1 as landed

**The core.** `include/velo/lang/cgstr.h` (static inline, `velo__` locals;
its one project include is the leaf `formatlang.h`, guarded by
`scripts/check-header-weight.sh` like `cgkeyed.h`). Every span function is
prefixed `velo_cgstr_span_` so it cannot be confused with a `velo_cgstr *`
helper:

| Operation | Core function(s) | VM wrapper | native wrapper (name unchanged) |
|---|---|---|---|
| `==` / ordering | `_eq`, `_cmp` (-1/0/1) | `EQ_STR`/`NE_STR`, `velo_lang_str_cmp`, `dict.c` key eq, `list.c` str `in` | `velo_cgstr_eq`, `velo_cgstr_cmp` |
| search | `_find` | `nat_find`, `nat_contains`, the `IN` op | `velo_cgstr_find`/`_contains` |
| prefix/suffix | `_startswith`, `_endswith` | `nat_startswith`/`_endswith` | same names |
| ASCII tables | `velo_cg_cp_*`, `_all`, `velo_cgchar_class`/`_is*` (moved whole) | `class_apply` | `velo_cgstr_is*`, `velo_cgchar_is*` |
| case | `_upper`, `_lower` (dst may alias src) | `nat_upper`/`_lower` | `velo_cgstr_upper`/`_lower` |
| strip | `_strip_bounds` | `nat_strip` | `velo_cgstr_strip` |
| replace | `_replace_count`, `_replace_len`, `_replace_fill` | `nat_replace` | `velo_cgstr_replace` |
| join | `_join_len`, `_join_fill` over a getter | `nat_join` (`join_elem`) | `velo_cgstr_join` (`velo_cgstr_join_elem`) |
| split / splitlines | `_split_next`, `_line_next` (scanners) | `velo_lang_build_split_n`/`_splitlines` (count pass + mint pass) | `velo_cg_split`/`_splitlines` |
| index | `velo_cglist_index` (cgkeyed.h; already the native list rule, so not duplicated in cgstr.h) | the `INDEX` op (str and list) | `velo_cgstr_get`, `velo_cgstr_byte` |
| numeric parse | `velo_cgstr_cstr_parse_i64`/`_f64` (on a terminated copy) and `velo_cgstr_span_parse_i64`/`_f64` (copy into a caller buffer; OK / BAD / LONG) | `velo_lang_value_to_int`/`_float` (in place when a VM string is terminated at its length, else through a copy (an append can take the terminator)) | `velo_cg_parse_i64_ok`/`velo_cg_strtod_ok` (stack buffer, LONG → `velo_cg_numbuf_heap`) |
| checker | the `_cstr` parse | `typecheck_sig.c`'s literal `int("…")`/`float("…")` verdict | -- |

**Deleted copies:** native.c's `str_find`, `cp_is_*`, `cp_to_*`, `str_all`,
`cp_char_is` and its two count-then-fill split loops; string.c's
`velo_lang_string_contains` (the third search) and both inline
`strtoll`/`strtod` arms; `dict.c`'s inline FNV loop (now
`velo_lang_hash_bytes`) and inline key memcmp; `list.c`'s, `EQ_STR`'s and
vm.c's `list_contains`/`value_equal` inline memcmp; the INDEX op's and
`velo_cgstr_get`/`_byte`'s inline index rule; the checker's own `strtoll`/`strtod` + ERANGE test; cgobj.h's
search/strip/replace/join/split/splitlines/parse bodies, `velo_cg_numbuf`
(replaced by the core's LONG answer + `velo_cg_numbuf_heap`) and the
`velo_cgstr` typedef (now in cgstr.h).

**Deviations from §3.1.** The functions carry a `_span_` infix (the §3.1
names collided with existing `velo_cgstr_*` helpers). cgstr.h includes
`<stdlib.h>`/`<errno.h>` (strtoll/strtod) and `formatlang.h` (the ERANGE
rule) rather than `int_ops.h`. `string.h` includes cgstr.h for
`velo_lang_str_cmp`. The VM parses in place through the `_cstr` entry (no
copy, no new OOM path); native and the core's buffer entry make the copy.

**Proof (S1).** Corpus of 5488 programs (every `@case` incl.
`tests/lang_cases/codegen/`, `examples/`, `apps-velo/`, `modules/`,
`bench/`, `tests/system/scripts`, `tests/rss`, `tests/latency`), parent
`68b424f1` vs S1: `--emit-c` byte-identical 5488/5488; VM stdout + exit
status identical except 3 clock/cwd programs (`http_response` Date header,
`date`, `pwd`), stderr identical modulo watchdog timings. The 463-probe hunt
corpus re-run with `parity.sh`: all 386 that agreed still agree, the 35 F1
probes now agree, the F3 probes now report ValueError on both, the 16 F2
probes still do not compile (#535) and the 26 declines are unchanged.
`parity-asan` clean on 37 string-heavy codegen cases. Plants in the shared
core (each bites on BOTH backends): search off by one, the whitespace set
missing `\f`, the parse accepting at a NUL (`*end == '\0'`), the split
scanner dropping a trailing empty field. New pins:
`20_strings_edges.velo` (`strings_edges_search`/`_ops`/`_parse`, absolute
stdout) and `test_tc_conv_literal_raw_nul` (the checker sees a raw NUL in an
`int("…")` literal, which #536 could not pin from source).

**S2's starting point.** The typedef `velo_cgstr` already lives in cgstr.h,
which `string.h` includes, so `struct velo_lang_string { const void *owner;
velo_cgstr body; }` needs no new include. Every VM wrapper above reads
`s->bytes`/`s->len` and passes a span, so S2's rename touches the wrappers'
argument lists only, not the algorithms. The remaining two-copy loops S1 did
not take (not on its list): slice copy loops, `for c in s`, `ord`/`chr`,
`str(int)`/`str(bool)`, `velo_lang_build_lines`, concat.

### 3.7 S2 as landed

**The layout.** `include/velo/lang/string.h`:
`struct velo_lang_string { const void *owner; velo_cgstr body; }`, with a
static assert that `owner` stays at offset 0 (the `object.h` prefix). The
offsets did not move: the old `{owner, bytes, len}` already had bytes at 8
and len at 16, so the struct is still 24 bytes and a VALUE (`as.str`) is
unchanged. What changed is what a SLOT holds.

**The four doors.** `string.h` defines `velo_lang_string_body(s)` (the
store half: `&s->body`, NULL for NULL so an unwritten slot and None stay 0)
and `velo_lang_string_of_body(b)` (the load half: `VELO_CONTAINER_OF`, NULL
for NULL). They are called at exactly four sites: `slot.c`'s
`velo_lang_slot_store` (a new explicit STRING/BYTES arm; it used to fall
into the generic `as.obj` arm) and `velo_lang_slot_load`, and `dict.h`'s
`velo_lang_keyed_slot` / `velo_lang_keyed_value`. `dict.c`'s
`key_str_hash` / `key_str_eq` now read the key slot as a `velo_cgstr *`
directly, which is the shape S3's one shared str ops record needs.

**Every read through the body.** `velo_lang_str_bytes(s)` (`const char *`)
and `velo_lang_str_len(s)` (`size_t`, the VM's arithmetic type; the span
core's callers keep their `(int64_t)` casts) replace every `s->bytes` /
`s->len` in 13 source files and 2 test files (~200 sites; the field names
are gone, so the compiler found every one). The only direct `body.velo__*`
accesses are the accessors themselves, `velo_lang_str_cmp`, `string.c`'s
`string_alloc` and pool free, and `dict.c`'s two key ops.

**The mint API.** `velo_lang_string_alloc(pool, len, char **bytes)` hands
back the writable bytes before the string is published; `string.c`'s
private `string_alloc(len, &bytes)` is the one place bytes are allocated.
Callers that wrote into a fresh string now write through that pointer:
`bytes(list)`, `b.hex()` and the strided slice copy (`vm_ops_*.inc`),
`nat_upper` / `nat_lower` (now mint + case-map from the source: one copy
instead of copy-then-map-in-place), `nat_replace` (now mint + fill: the
malloc'd scratch buffer and its second copy are gone; no match returns a
copy of `s` as before) and `velo_lang_string_concat`. The bytes are cast
away from `const` in three places only: `string.c`'s pool free (the owner)
and `extern_ffi.c`'s two `@extern` argument sites (`char *` and `char **`),
which the C callee borrows read-only, as before. `velo_lang_string_of_body`
takes a non-const `velo_cgstr *` so `VELO_CONTAINER_OF` drops no
qualifier; its callers convert the integer slot to it.

**DEC-3 / DEC-4 are NOT done** (S4). The embed does not make either free,
but the mint API makes DEC-3 a change to `string_alloc` and the pool free
only: nothing else allocates or frees string bytes. DEC-4's "no path writes
a published string" obligation is now a grep: only mint-API pointers are
written.

**Proof.** Corpus of 5500 programs (the S1 set), parent `2e55ff37` vs S2:
`--emit-c` byte-identical 5500/5500; VM stdout + exit status identical
except the 3 clock/cwd programs; stderr identical modulo watchdog timings
and one log line number. The 467-probe hunt corpus under `parity.sh`: 440
agree and 27 decline, identical per probe to the parent. `parity` and
`parity-asan` over 423 string-touching codegen cases (incl. all of
`20_strings_edges.velo`): parity-asan 420 clean + 3 declines; parity's two
failures (`open_faulting_arg_does_not_crash`'s fault line,
`dict_value_slots`) fail identically on the parent. VM ASan+LSan
(`build-asan`) over 556 string-touching programs: no report. RSS
(`tests/rss/str_loop.velo`, `keyed_loop.velo`, a 20k `Dict[str, int]`):
unchanged within noise (10.4 MB, 10.6 MB, 15.9 MB).
**Plants** (in a scratch copy, through `teeth_run.sh`; each run over 371
str-container programs vs the parent's output, plus `test_lang_vm`): the
load door without `VELO_CONTAINER_OF` (138 programs differ, test_lang_vm
segfaults); the value store keeping the outer pointer (97 differ, 9
test_lang_vm failures); the key store keeping it (122 differ, segfault);
the value load reading the slot as the outer object (97 differ, segfault).
Those four break ONE door, so the two halves disagree; a CONSISTENT revert
(both halves back to the outer pointer) round-trips and passed every test,
so the representation itself is pinned by
`test_lang_keyed_counts`'s `test_str_slots_hold_the_native_body`: a str
slot in the dict value column, a list body, and the dict and set key
columns equals `&s->body` and reads back as the string's `velo_cgstr`.
Teeth: `slot.c` reverted to the parent fails it, and so does the key
column's consistent revert (`dict.h` both halves + `dict.c`'s ops on the
outer object). Risk 3's Debug assert (`CONTAINER_OF(p)->body.velo__bytes
== p->velo__bytes`) is a tautology, so it was not added.

**Left for a later slice** (none became trivial with the embed; each needs a
new span-core function and a matching `cgobj.h` change): the slice copy
loops (contiguous and strided), `for c in s`, `ord`/`chr`,
`str(int)`/`str(bool)`, `velo_lang_build_lines`, concat.

### 3.8 S3 as landed

**What changed (all in `cgobj.h` + emitter spellings; the VM is untouched).**
- `velo_cgkeyed_str_ops()` (cgobj.h): the native str-key record. Its hash
  callback is `velo_lang_hash_bytes` over the `velo_cgstr`, its eq callback
  `velo_cgstr_span_eq` -- the same two functions `dict.c`'s `key_str_hash` /
  `key_str_eq` call, so the rule set is ONE (cf. DEC-412-S2-2 for int keys).
  The two records differ only in how a slot reaches its bytes (`velo_cgstr *`
  natively, the VM's string object there) until S2 makes the slot one type.
- `Set[str]`/`Set[bytes]` (`velo_list_i64` with live hash + index columns):
  `velo_cgset_str_contains`/`_add`/`_new`/`_eq`/`_remove` call the shared
  probe/add/remove; new `velo_cgset_str_dup` carries each cached hash
  through `velo_cgkeyed_append_hashed` and dups each string.
- `Dict[str|bytes, V]` (`velo_cgdict`): the same field layout as
  `velo_cgdict_ii` -- `velo__keys` is now `int64_t *` (a `velo_cgstr *` per
  slot) plus `velo__hashes`/`velo__index`/`velo__index_cap` -- kept a
  DISTINCT type so a str-keyed dict can never reach an int-keyed helper.
  `velo_cgdict_view`/`_store` are the `velo_cgkeyed_dict_view`/`_store`
  twins; `velo_cgdict_find`/`_set`/`_get`/`_new` keep their names and
  signatures (so the checked-in `modules/*.gen.c` are unchanged).
- **Iteration order.** Both backends were and stay insertion-ordered (the
  VM's body, native's append order before; the shared body now), and a
  remove keeps the survivors' order on both. No divergence found.

**Emitted text (corpus of 5500 programs, parent `2e55ff37`).** `--emit-c`
changed for 118 programs; every changed line is one of three kinds:
(a) 134 key reads gain a cast, `(velo_cgstr *)d->velo__keys[i]` (`for k in
d`, the render loop, the generated `_dict_eq` helpers, the struct-valued
dict copy) -- the slots are int64 now; (b) **rename 1**: `x in List[str]`
emits `velo_cglist_str_contains` (the linear scan, a LIST's membership),
because `velo_cgset_str_contains` is now the set's probe (S2a's
`velo_cgset_contains` / `velo_cgset_i64_contains` split, mirrored); (c)
**rename 2**: a `Set[str]` crossing copy emits `velo_cgset_str_dup` instead
of `velo_cglist_str_dup` (which stays the List[str] copy and would leave a
set with no index). No `modules/*.gen.c` changed. VM stdout + exit status
identical on all 5500 except the 3 clock/cwd programs; stderr identical
modulo watchdog timings.

**Proof.** `tools/parity.sh` over all 239 programs whose C names a str-keyed
helper (or changed): 237 agree, 2 return 127 on both sides before and after
(the programs' own masked result). `parity-asan` over the same 239 plus the
new case and a hand probe: 241/241 ASan clean. New pins: `strings_edges_keyed`
(`tests/lang_cases/codegen/20_strings_edges.velo`, absolute stdout: a key
pair differing only in its LAST byte, NUL, empty, UTF-8, update, remove,
growth past several index resizes, insertion order, and a spawn crossing
whose copies must still probe); `test_lang_keyed_counts_native`'s
`test_str_key_rules_are_the_shared_ones`, `_set_counts_under_the_real_rules`
(64 keys build with ZERO equality calls and each hit lookup runs exactly
one), `_set_is_a_keyed_body`, `_dict_is_a_keyed_body`; and the VM twin
`test_vm_str_key_rules_are_the_shared_ones`. **Plants** (`teeth_run.sh -d`,
each bites, the null plant is clean): native hash skipping the last byte
(3 native tests fail), native eq comparing lengths only (2), VM hash skipping
the last byte (1 VM test), VM eq comparing lengths only (1). Parity cannot
see either kind (a hash that collides more is still correct, and an eq only
runs on equal hashes), which is why the pins are unit-level counts and
direct rule checks.

**Perf** (native `-O2` binaries, Debug VM, best of runs, insert + lookup +
`in` + iteration; `perf/` programs in the lane's proof dir):

| keys | native before | native after | VM | native RSS before → after (100k) |
|---|---|---|---|---|
| `Dict[str,int]` 1k | 2.5 ms | 0.3 ms | 5.6 ms | |
| `Dict[str,int]` 10k | 222 ms | 1.8 ms | 19.5 ms | |
| `Dict[str,int]` 100k | **24.0 s** | **19 ms** | 159 ms | 12.7 MB → 19.3 MB (VM 40.1 MB) |
| `Set[str]` 1k | 1.3 ms | 0.3 ms | 5.2 ms | |
| `Set[str]` 10k | 92 ms | 1.2 ms | 14.5 ms | |
| `Set[str]` 100k | **11.3 s** | **11 ms** | 113 ms | 10.4 MB → 17.3 MB (VM 37.7 MB) |

The RSS growth is the hash + index columns (16-24 bytes a key) and the
abandoned growth arrays the arena keeps (the ~2x bound of §5.5 in the
layouts doc).

### 3.9 S4 as landed

**One allocation per string (DEC-533-3 (a)).** `string.c`'s
`string_alloc_extra` mallocs `sizeof(struct velo_lang_string) + len + 1
(+ extra)` and points `body.velo__bytes` at the tail right after the object
(`(char *)(s + 1)`; `sizeof` is a multiple of the object's alignment, so the
tail needs no padding). The pool's rewind/free and `pool_add`'s OOM path free
the object only. Nothing else allocated or freed string bytes (S2's mint API
confined both), so the change is those three sites. `velo_lang_string_alloc`
no longer zeroes the bytes: every caller (`bytes(list)`, `b.hex()`, the
strided slice, `nat_upper`/`nat_lower`, `nat_replace`) fills all `len` bytes
before publishing (the S2 reviewer's nit); the header now says so.

**Literal interning (DEC-533-4 (a)).** `velo_chunk_t.str_lits` is now
`struct velo_lang_string **`: the compiler's `store_str_lit` interns each
str/bytes literal once (`velo_lang_string_intern`: one allocation, owner
NULL, in no pool) and `velo_chunk_free` releases it with
`velo_lang_string_intern_free`. `MAKE_STRING` pushes `chunk->str_lits[arg]`
itself: no allocation per evaluation. Ownership, path by path:
- **Pool rewind / free** (#228): only `pool->items` are freed, and an
  interned literal is never added to a pool. Debug asserts every freed item's
  `owner` is the pool (a literal has NULL).
- **COW / crossing** (`lang_cow_value`): an owner of NULL is not foreign, so
  a literal is never re-minted when it crosses to a child, a channel or
  another core: SHARED immutable, per `docs/crossing-table-design.md`. A
  deep copy (spawn snapshot, awaited result) still re-mints into the
  destination pool, as before; that copy is a pooled string.
- **Lifetime.** A literal lives as long as its program. Every run's pools are
  freed before its program (`run_vm_teardown`; a noreturn job's program is
  RETAINED with its literals); `velo_lang_vm_exec` refuses a compound top
  result; the macro evaluator reifies its result before the sub-program is
  freed; `exportvalue.c` copies bytes out. No REPL/session path frees a chunk
  while values live.
- **Never written.** Only mint-API pointers are written (S2). A Debug build
  seals each literal: the hash of its bytes sits after its NUL and
  `velo_lang_string_intern_free` asserts it (and the NUL) unchanged, so a
  path that wrote a literal through a cast-away const aborts a Debug run.
- **NUL.** Interned bytes keep the NUL terminator (`string_alloc_extra`).

**The str-key record: SWAPPED (gitea #561).** `dict.c` now passes native's
`velo_cgkeyed_str_ops()` for a str / bytes key and the VM's two adapters
(`key_str_hash` / `key_str_eq`) are gone: one record, one rule set. The swap
alone made clang-analyzer follow the header-inline callback into
`velo_lang_keyed_slot` and report a NULL dereference for a None str key (a
path the checker excludes, but the zero-findings tidy gate fails); the fix is
a NULL guard in the callbacks (None hashes as 0 and equals only None, never
`""`), which defines the unreachable case and is the contract the analyzer
reads. Pinned by `test_vm_str_key_rules_are_the_shared_ones` and the native
twin, plus a None-slot row.

**Proof.** Corpus of 5526 programs (lang cases incl. the `codegen/`
subdirectory, examples, system scripts, rss, apps-velo, latency, modules),
parent `23055339` vs S4: `--emit-c` byte-identical 5526/5526; VM stdout +
exit status identical except 3 clock/cwd programs and 2
`typecheck_socket` cases whose rc depends on the environment (identical on
re-run); stderr identical modulo timestamps and watchdog timings. `parity.sh`
over the 1206 string-touching codegen cases: 1175 agree, 24 decline, 7 fail
(5 extern compile, 2 known) -- identical per case to the parent. `parity-asan`
over the same: 1177 clean, 24 decline, 5 extern compile. The 467-probe hunt
corpus: 440 agree, 27 decline, identical to the parent. VM ASan+LSan
(`build-asan`) over 2044 string-touching programs: the only reports are
leaks inside foreign libraries (glib/gtk/fontconfig, libpq/@extern test
libraries), no velo frame. TSan (`build-tsan`, `--cores 4`): a program whose
16 placed children all key dicts with, concat and compare the same literals:
no report. New pin `strings_edges_interned`
(`tests/lang_cases/codegen/20_strings_edges.velo`, absolute stdout): one
literal transformed every way (upper, replace, concat, slice, reversed, hex),
a list of it with one cell rewritten, as a Set/Dict key, and crossing to a
child and back; the literal must read unchanged every pass.
**Plants** (scratch copy, `teeth_run.sh -d`): `nat_upper` writing the case
map into the source in place (the Debug seal aborts the VM and the codegen
test binary, 134); `MAKE_STRING` also registering the literal in the run's
pool (the rewind's owner assert aborts the VM, test_lang_vm and the codegen
binary); the byte tail at the wrong offset (overlapping `velo__len`: the VM
segfaults, the test binaries segfault or hang).

**Allocator calls and RSS** (Debug VM, an `LD_PRELOAD` malloc/calloc/realloc
counter; RSS best of 3):

| program | allocs before | allocs after | RSS before -> after |
|---|---|---|---|
| `tests/rss/str_loop.velo` (2M passes) | 36.0M | 10.0M | 9.9 -> 10.2 MB (rewound per pass) |
| split/strip/join, 200k lines | 8.0M | 3.8M | 10.5 -> 10.2 MB |
| literal compare in a 1M loop | 6.0M | 345 | 10.4 -> 10.1 MB |
| 500k held `"k" + str(i)` | 3.0M | 1.0M | **118.8 -> 67.6 MB** |

### 3.10 S5 as landed

Each ruling is its own commit with its own pins and NEWS bullet; the proof
for each is the VM-output diff of the S4 corpus (5531 programs) plus the 463
hunt probes against the parent, where every changed line is the ruling.

**DEC-533-5 (a), the numeric grammar.** `cgstr.h`'s
`velo_cgstr_cstr_parse_i64`/`_f64` strip the whitespace set
(`velo_cg_cp_space`) from both ends and check the SHAPE themselves
(`velo_cgstr_span_int_shape` / `_float_shape`) before `strtoll`/`strtod`
convert it, so C's extensions (hex floats, `nan(chars)`) are unreachable.
The checker's literal verdict calls the same function, so `float("0x1p3")`
is now a compile error and `int(" 42 ")` a plain int. Corpus diff: the
probes `int_1`, `int_16`, `float_1` (trailing whitespace: ValueError ->
the number) and `float_7`, `float_21` (hex float: the number ->
ValueError), and `strings_edges_parse`'s two trailing-whitespace cells.
Pins: `strings_edges_parse_grammar` (absolute stdout),
`conv_literal_hex_float`, `conv_literal_surrounding_ws_ok`.

**DEC-533-9 (a), the NaN spelling.** `formatlang.c`'s `nonfinite_spelling`
is asked first by `velo_lang_float_shortest_repr` (str, print, a hole with
no spec, a container's elements) and by `velo_lang_format_run`'s two float
paths (`f`/`e`/`g`, and an explicit `.prec` with no type), so a NaN is `nan`
whatever its sign bit, and the padding applies to the word as before
(Python: `format(nan, "010f")` is `0000000nan`). Corpus diff: the probes
`print_11`, `str_11`, `fmt_float_8_0..2` (`-nan` -> `nan`), nothing else.
Pin: `strings_edges_nan` (absolute stdout). **Not covered:** the
`--print-result` echo of a float `main` result (`src/velo/main.c` and the
native driver `tests/system/codegen_driver.c`) is still printf `%g`, six
significant digits, so `-nan` there; it is a CLI echo, not a velo render,
and converging it (both sites at once) is a separate change.

**DEC-533-8, sign-aware zero padding.** `parse_spec` maps the `0` shortcut
to fill `0` with an internal `=` alignment (no spec letter yet: gitea #219
adds the `sign` field and may expose `=`); `velo_lang_format_run` writes a
leading `-` first and pads after it, and treats `=` as `>` for a str (the
shortcut's old meaning, kept: a str has no sign). An explicit `0>` is the
plain fill, as before. Python agrees on every pinned row except where the
float repr differs (`format(-2.0, "07")`: `-000002` here, `-0002.0` in
Python, the integer-valued-float spelling of formatlang.h, not this ruling)
and on a str (`format("ab", "05")`: `000ab` here, kept; Python 3.10+ gives
`ab000`).
Corpus diff: the probes `fmt_int_1_0` (`00-42` -> `-0042`) and
`fmt_int_1_7` (`00000-42` -> `-0000042`), nothing else. Pin:
`strings_edges_zero_pad`.

**DEC-533-7 (c), `replace("")`.** The checker rejects a literal `""` old
string in the method path (`typecheck_call.c`, before the receiver is
spliced in, the same 2-byte-text test as `split`). At run time `nat_replace`
faults with the new `VELO_LANG_FAULT_REPLACE_EMPTY_OLD` text, and natively
`velo_cgstr_replace` takes `velo__err` and latches the same kind;
`codegen_feature.c` lists REPLACE among the faulting calls, so a program that
calls `replace` now threads the error latch (the emitted-C change: 22
programs, 13 in the tree and 9 probes, gain `, velo__err)` on the call and the fault-edge scaffolding,
nothing else; no `modules/*.gen.c` calls it). Corpus diff: `replace_0`,
`replace_1`, `replace_7` (literal `""`: output -> compile error),
`replace_dyn_empty` (`[ab]` -> the fault) and `strings_edges_ops`'s old
`"xy".replace("", "Z")` cell (replaced in the case). Pins: typecheck
`error_replace_empty_literal_old`; codegen
`strings_edges_replace_empty_faults` (fault position + text on both
backends, inside a struct method called from a loop's `if` arm).

**DEC-533-6, literal format specs.** `formatlang.c`'s spec parse and the
type-vs-kind rules moved into one `spec_check`; `velo_lang_format_run` calls
it first and the new `velo_lang_format_spec_ok` exposes it. The checker
(`typecheck_sig.c`'s `check_literal_format_spec`, after `format`'s argument
loop) asks it about a `VELO_AST_STRING` spec (the f-string desugar's lifted
literal included) against arg 0's static kind, and fails with the render's
own message plus the spec. A spec computed at run time, or a value with no
static kind, is left to the render. Corpus diff: 31 hunt probes holding a
literal unsupported spec (`+d`, `#x`, `,`, `%`, `E`, `n`, `.2` on an int,
...) move from a runtime fault to a compile error (rc 1 both ways; stderr
and `--emit-c` change), nothing in the tree. Pins: typecheck
`error_format_literal_spec_fstring`, `error_format_literal_spec_kind`,
`format_literal_spec_runtime_ok`; parity's `format_bad_spec` keeps the
runtime half.

---

## 4. Risks

1. **A shared wrong answer is invisible to parity.** F3 is the precedent,
   and so is MEMORY's "shared C core means parity can't catch a shared wrong
   answer" (#12 bits). Converging copies turns every remaining disagreement
   into an agreement, right or wrong. Mitigation: §5's ABSOLUTE expectations
   (each probe's expected output is written down, not derived from the VM),
   kept as a checked-in case file.
2. **The NUL-termination asymmetry.** Any span function that calls `strlen`,
   `strstr`, `strtod` or `%s` on the bytes is wrong natively (aliased
   literals, `lines()`) while it looks right on the VM. The rule is that
   `cgstr.h` reads `len` only. `velo_cgstr_span_terminate` (the parse core's
   buffer entry) is the one sanctioned terminator copy, with cgobj.h's
   `velo_cg_numbuf_heap` as its LONG fallback. Plant: a probe on a `lines()`-aliased string for every
   helper that S1 moves.
3. **The interior pointer (S2).** A slot's `velo_cgstr *` is NOT an object
   header pointer. Reading `owner` through it reads the bytes pointer.
   Mitigations:
   - there are exactly two doors back to the outer object: the value
     column's `velo_lang_slot_load` (`slot.c`) and the key column's
     `velo_lang_keyed_value` (`dict.h`), plus the str ops in `dict.c:31-55`
     that read a key slot directly;
   - add a Debug assert that `VELO_CONTAINER_OF(p)->body.velo__bytes ==
     p->velo__bytes`;
   - run `parity-asan` over every str-slot pin.
4. **Native fault state is per translation unit.** Anything in a LIBRARY
   unit that touches cgrt.h state (`velo_cgmsg*`, `velo_cgalloc`'s latch) is
   silently unbound: it latches into that unit's own `static
   VELO_THREAD_LOCAL` copy (`cgrt.h:103/155/162/476`), never the program's.
   This is F1's real root cause. A shared helper that can fault must either
   be static-inline in a header the program includes, or return a status
   the program-side wrapper latches.
5. **Emitted-text churn.** S1 must keep every `velo_cgstr_*` name and
   signature that `codegen_*.c` emits. Proof: `--emit-c` is byte-identical
   over the corpus. S3 changes text deliberately (str-keyed containers), as
   S2a did, and the diff is reviewed per program class.
6. **Performance of the wrappers.** The span functions are `static inline`
   in a header the VM also includes, so the VM pays no call it does not pay
   today. The scanner shape for split may cost a second pass where the
   current count-then-fill loops already make two. No regression is
   expected, but `tools/bench_report.sh` must be run, not assumed (the
   ladder has no bench rung).
7. **Windows/MSVC.** `cgstr.h` is included by generated C on MSVC (C mode),
   so it must avoid VLAs, statement expressions and `ssize_t`. It
   follows `cgkeyed.h`'s existing posture; `win_build` plus `win_unit_tests`
   gate it.
8. **Behaviour rulings leaking into a refactor.** DEC-533-5/7/8/9 change
   output. They must land as their own slice (S5) with their own pins, never
   folded into S1's "no behaviour change" proof.

---

## 5. Proof plan

- **Corpus identical (S1, S2).** Run VM stdout and `--emit-c` over every
  program in `examples/`, `apps-velo/`, `modules/`, `bench/` and every
  `tests/lang_cases/**/*.velo` case, parent vs slice, as #412 S3c-1 did
  (5497 programs). They must be byte-identical, against a parent that
  already carries the F1-F4 fixes (those change emitted text or behaviour
  and land first, each with its own pins).
- **The hunt corpus becomes pins with absolute expectations.** S1 adds
  `tests/lang_cases/codegen/20_strings_edges.velo`: the ~460 probes
  collapsed into cases grouped by operation, each printing its results.
  Codegen cases carry no `@expect`: the absolute stdout lives in the C test
  file via `assert_codegen_out(name, "…")`, which also runs parity. Each
  FAULTING probe needs its own case (a program stops at its first fault),
  and the F1 message pins use `assert_fault_position`
  (`tests/unit/lang_codegen_harness.c:1493`, message half at `:1573-1582`).
  F3's pin expects ValueError, so it fails today on BOTH backends; that
  failure is the teeth. (The probe corpus's 3 `charsL_*` literal-receiver
  `chars()` probes were run by hand and agree; they have no `out/` log.)
- **parity-asan** on every new pin, and on the existing str-keyed and
  `lines()` cases after S1/S2.
- **Plants (teeth, via `tools/teeth_run.sh`).** For each function moved into
  `cgstr.h`, plant an off-by-one in the SHARED function and confirm that pins
  fail on BOTH backends. That proves both backends really call it. Plant in
  one wrapper only, and confirm that parity catches it.
  - F1: move the wrappers back into `formatlang.c`, and the fault-line pin
    fails.
  - F2: drop the header latch, and the char-only case does not compile.
  - F3: revert to `*end`, and the NUL pin returns 1.
- **Perf (S3).** The §3.4 program at 20k/100k keys, both backends, wall and
  RSS. Bench rows by hand (`tools/bench_report.sh`).

---

## 6. Slice plan

| Slice | Content | Size | Gates on |
|---|---|---|---|
| **F1-F4** | The four filed bugs, each a standalone small commit with its own pins: #534 (format wrappers into a program-included header), #535 (char-class header latch), #536 (`end == buf + len`), #537 (`chr`/`char` take `int` only). | Small each | #537's ruling |
| **S1** | `cgstr.h` span core for the most-used operations: eq/cmp, find/contains (3 copies → 1), starts/endswith, the ASCII tables + `velo_cgchar_*`, strip, upper/lower, replace, join, split/splitlines scanners, index rule, numeric parse (VM, native and the checker's `typecheck_sig.c:768-802` all call it), `dict.c` hash → `velo_lang_hash_bytes`, the `velo_cgstr` typedef. VM natives and `cgobj.h` helpers become wrappers, keeping their names. No behaviour or emitted-text change. Pins: `20_strings_edges.velo`. | Medium (one lane; ~800-1200 lines moved, net negative) | DEC-533-2; F1-F4 landed |
| **S2** (LANDED, §3.7) | Layout embed (§3.2): `struct velo_lang_string {owner; velo_cgstr body}`; the rename (65 `as.str` sites + named-pointer accesses in 25 files); a writable-mint API; the value-slot codec (`slot.c`) AND the key-column codec (`dict.h` `keyed_slot`/`keyed_value`) store `&s->body`; the keyed str ops read the slot as `velo_cgstr *` (`velo_lang_str_cmp` keeps its object signature; §3.7). No behaviour change. | Medium-small | DEC-533-1, after #412 S3c-2 lands (it touches `slot.c` too) |
| **S3** | Native `Dict[str,V]`/`Set[str]` on the `cgkeyed.h` probe with the ONE str ops record; emitted text changes; perf rows. | Medium | S2 |
| **S4** (LANDED, §3.9) | VM literal interning + one malloc per string; RSS/bench rows (the str-key record swap deferred, §3.9). | Small-medium | DEC-533-3/4 |
| **S5** (LANDED, §3.10) | Behaviour rulings: the numeric grammar (DEC-5), literal spec validation (DEC-6), `replace("")` (DEC-7), sign-aware zero-pad (DEC-8, with #219), NaN spelling (DEC-9). Each is a separate small commit with its own pins and a NEWS bullet. | Small each | the rulings |

F1 to F4 land BEFORE S1 as standalone small commits (#534-#537): F2 adds an
`#include`, F1 changes the fault line, F3 and F4 change behaviour, so none of
them may ride S1's no-change proof (risk 8). S1 then moves their fixed code
into the shared core unchanged.

---

## 7. DEC list (for the user)

**DEC-533-1 — Converged layout.**
- (a) The VM string embeds `velo_cgstr body` after `owner`. Values point at
  the outer object; slots and shared code see `velo_cgstr *` (an interior
  pointer, recovered with `VELO_CONTAINER_OF`).
- (b) Add an owner word to native `velo_cgstr`: +8 bytes per native string,
  and every emitted reader changes.
- (c) Keep both layouts and share only the span core: no shared str slots or
  keyed ops, so S3 stays native-only.

**Recommend (a):** no memory cost, the native layout is untouched, and the
`object.h` prefix invariant is kept.

**DEC-533-2 — Shape of the shared core.**
- (a) Non-allocating span functions plus per-backend allocating wrappers
  (`cgkeyed.h` pattern).
- (b) Shared allocating functions that take an allocator callback.

**Recommend (a):** allocation and OOM conventions differ (NULL vs
`velo_cg_oom_str` + latch), and (b) would thread a callback through hot
paths for no sharing gain.

**DEC-533-3 — VM string allocation.**
- (a) One `malloc` per string (header + flexible bytes tail), still pooled.
- (b) Arena-allocate VM strings.
- (c) Keep two mallocs.

**Recommend (a), in S4, measured.** (b) conflicts with the #228 per-string
rewind.

**DEC-533-4 — VM literal sharing.**
- (a) Intern each literal once per chunk as an immortal object
  (`owner = NULL`).
- (b) Keep minting per evaluation.

**Recommend (a):** it matches native's static bytes and removes two mallocs
per literal evaluation. It needs an S4 pin that no path writes into a
published string.

**DEC-533-5 — Runtime `int(s)`/`float(s)` grammar** (it lives in one place
after S1).
- (a) Python's rule, ASCII-only and without `_` (Python itself also accepts
  `_` and Unicode digits): ASCII whitespace stripped on BOTH sides; int is decimal
  with an optional sign; float is decimal/exponent plus `inf`/`infinity`/`nan`
  (case-insensitive); no hex float, no `_`.
- (b) Exactly the literal grammar (no whitespace, no inf/nan). Note the int
  literal grammar takes `0x`/`0b`/`0o` with a bit-pattern wrap
  (`string.c:475-509`), so `int("0xffffffffffffffff")` would be -1 unless
  prefixes are ruled out.
- (c) Status quo, C's `strto*`: leading whitespace only, hex floats accepted.

**Recommend (a):** this is the input-parsing use case (`lines()` fields),
and it removes the leading/trailing asymmetry. The F3 fix applies under
every option.

**DEC-533-6 — Literal format specs.** Validate a LITERAL spec (f-string
`{x:+d}`, `format(x, "...")` with a literal) in the checker, as a compile
error, under literal decidability. A runtime spec keeps faulting.
**Recommend yes**, as S5. #219 adds the missing spec features; this only
moves the rejection earlier.

**DEC-533-7 — `s.replace("", x)`.**
- (a) Keep "unchanged" (today; documented in `native.c:1311-1312` only).
- (b) Python's insertion between characters.
- (c) The `split` rule: a literal `""` is a compile error, a runtime `""`
  faults.

**Recommend (c):** one rule for every "empty pattern" argument
(`docs/lang/naming.md` R32). (a) silently does nothing, and (b) is
byte-level insertion that would split UTF-8 characters.

**DEC-533-8 — Sign-aware zero padding.** `format(-42, "05d")`: keep
`"00-42"` (DEC-64-2), or switch to Python's `"-0042"`.
**Recommend switching, together with #219** (which adds `=` alignment, the
mechanism Python uses for it). The current output is almost certainly not
what a user wants.

**DEC-533-9 — NaN/inf spelling.**
- (a) Canonical `nan`/`inf`/`-inf` (NaN's sign bit is dropped), written by
  `velo_lang_float_shortest_repr` and `velo_lang_format_run` themselves
  instead of `%g`.
- (b) Keep the platform's `%g` (`-nan` on glibc, `-nan(ind)` on MSVC).

**Recommend (a):** one spelling on every platform, matching Python. The
change is in one shared function, so both backends move together.
