<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# One renderer for both backends (gitea #547, #412 family / K4)

## Current state (2026-10-16): design round DONE; DEC-547-1..7 RULED (all recommendations); S0 LANDED (R1 #594, R3 #562; R2, strable, join by #560 S5, #596, #595); S1 LANDED (`render.h` + the VM adapter); S2 LANDED (native descriptors behind a latch + named render declines); S3 LANDED (native print calls the walker, `lower_render` deleted); S4 LANDED (both result printers + the main-error line through the walker); S5 LANDED (DEC-547-6 (b): nested strings escaped); the epic's slices are DONE

**What this is.** Area 4 of the convergence programme
(`docs/convergence-root-cause-design.md` §2.3 (f), K4 RUNTIME): how a value
becomes text -- `print`, `str()`, an f-string hole, the `main` error line,
`--print-result`. Before S1 the VM walked the VALUE at run time
(`render_rec`) and the C backend the TYPE at compile time (`lower_render`,
deleted in S3): two copies of one grammar (§1-§2).

**Census (§2):** 29 operations; 6 are ONE copy (float repr, bytes repr, the
format-spec engine, the enum string-form predicate, the print stream, the
fault-position rule), **20 are two copies** (every container walk, every
quoting rule, None/`#<Name>` spellings, `__str__` dispatch, fault staging,
`--print-result` -- `main.c:890`, `codegen_driver.c:172-262`), 3 VM-only.

**Hunt (§3):** 83 probes (`/var/tmp/velo-scratch/render-probes/`, `gen.py`
regenerates; not in the repo) through `tools/parity.sh` (+ parity-asan): 51
parity, 15 checker rejections, 12 native declines, **5 DIVERGE** -- R1 (#594,
the VM's depth-64 cap), R2 (a hoisted float ctor arg typed `int64_t`, fixed by
#560 S5), R3 (#562, `--print-result` `%g`); beside the area #595 (the
`[None] if … else [1]` join) and #596 (two "strable" predicates). §3.2-§3.3.

**Intentional, documented differences from Python (§3.3, KEEP):** integral
floats without `.0`, tuples list-style, nested strings double-quoted (unescaped
until S5), enums by integer/declared form, `#<Name>`, insertion-ordered sets.

**Target (§4):** one `static inline` walker `include/velo/lang/render.h`
(the `cgkeyed.h`/`cgstr.h`/`slot.h` pattern): `velo_lang_render_slot(sink, ops,
desc, slot, quoted)` over the SHARED slot codec and a small runtime type
descriptor, with a per-backend ops record for the user `__str__`/enum form
(the VM's sub-VM call; native's emitted dispatcher). Native emits one
descriptor per rendered type and one call instead of a walk per `print`; the
VM's `render_rec` becomes an adapter. #560 S5's derived `__str__` is a CALLEE
of the walker, never a second walker (§4.3).

**Slices (§5):** S0 fixes (R1-R3 + the two checker finds, each its own
issue) -> S1 `render.h` + VM adapter (Fable, corpus-identical) -> S2 native
descriptors behind a latch (Opus, corpus-identical) -> S3 native calls the
walker, `lower_render` deleted (Fable, the designed emitted-text change) ->
S4 both result printers + main-error line (Opus, R3) -> S5 DEC-547-6's escaping.
**DECs (§6):** 1..7 RULED 2026-10-16 (all recommendations). **Fuzzer (§7).**
**S0-S2 LANDED:** S0 = R1 (#594, `render_depth_65`), R3 (#562), R2 /
strable / join (#560 S5, #596, #595); S1 = `render.h` is THE walker, the VM
renders through it; S2 = native interns one descriptor per printed type.
**S3 LANDED:** a native `print` makes ONE call of the unit's
`velo__render_print` (stack-first sink, ONE write, only when nothing
faulted); `lower_render` deleted; a by-value tuple's descriptor carries each
member's width; `velo_lang_print_line_lock` / `_print_buf_t` retired.
**#653:** a by-value tuple's record reaches the walker as an untyped
`velo__record`, never the `const int64_t *` column (C11 UB at 4-alignment).
**S4 LANDED:** `--print-result` on both sides is
`velo_lang_render_result_line` (an enum result stays its integer:
`lang_print_result_enum`); main's error line on both is
`velo_lang_render_main_error` (`__str__` through the backend's ops; native
emits `velo__render_main_error`). **S5 LANDED:** a nested str/char is the
escaped literal (`velo_lang_render_str_repr`: `\"` `\\` `\n` `\t` `\r`,
`\xHH`); top-level/`__str__`/enum text verbatim. Each its §5 row.
**Remaining:** none in this epic's slices; the follow-up (`\xHH` as a
str-LITERAL escape) is DONE (gitea #662, see the S5 row).

---

## 1. What each backend does, per rendering path

### 1.1 The paths and their entry points

| path | VM | native | notes |
|---|---|---|---|
| `print(a, b, file=f)` | `OP_PRINT`, `src/velo/lang/vm_ops_io.inc:107`: installs the struct + enum render hooks (`vm.c:3719`, `vm.c:3756`), calls `velo_lang_render_line` (`native.c:615`) which renders the WHOLE line into a malloc'd buffer (`render_line`, `native.c:600`: args space-separated, `quoted=false` at top level, `\n`), then ONE `fwrite` to `velo_lang_print_stream()` or `velo_lang_file_write` for `file=` | `lower_native_print_stmt`, `codegen_render.c:1267`: evaluates every arg into a typed temp, gates all writes on `*velo__err == VELO_SUCCESS` (fault-in-arg), then emits `lower_render` per arg with `quoted=false`; the sink is the print stream (`fwrite`/`fprintf`/`fputs` per piece), the File (`velo_cg_put`), or -- when `render_may_run_str` (`:1228`) says a user `__str__` can run -- a `velo_lang_print_buf_t` staging buffer flushed only on a clean render (`print_stream.h:117`); a placed-spawn program takes `velo_lang_print_line_lock` around the pieces | the checker rewrites an enum arg with a string form into `str(arg)` first (`typecheck_call.c:2325`); the fault-mid-render contract is "write NOTHING" on both (README 3018) |
| `str(x)` | `nat_str`, `native.c:742`: struct -> the str hook (`vm_str_struct`, `vm.c:3806`, a sub-VM run of `__str__`) else `str_opaque_struct` (`:357`, `#<Name>`); `Array[U8]` -> byte copy; char -> UTF-8; else `velo_lang_string_from_value` (`string.c:489`: int `%lld`, float shortest repr, `True`/`False`, `None`, str identity) | `codegen_expr.c:3065-3171`: `str(Array[U8])` -> `velo_cgstr_from_u8_array`; char -> `velo_cgstr_from_char`; str identity; struct -> `(x == NULL ? "None" : __str__(x) / "#Name")`; else a ternary over `velo_cgstr_from_i64/_f64/_bool` (`cgobj.h:1579/1592/1613`) | admitted kinds: `VELO_NAT_ARG_STRABLE` (`typecheck_sig.c:646`): int/float/bool/None/str/char/struct (not `@extern`)/rank-1 `Array[U8]`; an enum with a string form via the rewrite; NEVER a container, tuple, sum, protocol or bytes (`str() cannot take List[int]`, `... use b.decode()`). **`str(None)` DECLINES natively** (`b03`; the ternary's else arm is bool) |
| f-string hole | `parse_fstring`, `parser.c:770`: `{e}` -> `str(e)`, `{e:spec}` -> `format(e, "spec")`, `{e=}` -> label + `str(e)`; `!r`/`!s` -> parse error (`:808`, DEC-64-4); so a hole IS `str()`/`format()` on both backends | same desugar (one parser) | a literal spec is checked at compile time (DEC-533-6); `format` admits int/float/str only (`typecheck_sig.c:713`): no bool/char/None/enum/container |
| `format(v, spec)` | `nat_format`, `native.c:936` -> `velo_lang_format_run` (`formatlang.c:388`) | `velo_cg_format_i64/_f64/_str` (`cgobj.h:1153-1179`) -> the SAME `velo_lang_format_run` | ONE engine; only the dispatch and the fault plumbing are per backend |
| fallible `main`'s error line | `lang_vm_render_main_error`, `vm.c:3888`: `__str__` via the str hook -> `Name: <text>`, else or on a faulting `__str__` `#Name` | `emit_main_error_render`, `codegen_task.c:777`: the same two forms; a fault inside `__str__` is cleared and the opaque form printed | parity on `k04`/`k05`/`k06`; the ONLY render that survives pool teardown (README 88-110) |
| `--print-result` | `print_lang_value`, `main.c:890`: int `%lld`, **float `%g`**, bool, None, char UTF-8; a non-scalar is rejected by the VM | `tests/system/codegen_driver.c:172-262`: the same five arms, **float `%g`** | two copies of their own; R3 |
| `velo_lang_render_sink_t` (`native.h:421`) | the VM's byte sink: `sink_puts/putc/printf` (`native.c:261-277`) over a growable buffer | none -- native spells the sink per site (`lower_sink_put`, `codegen_render.c:478`: `fwrite`, `velo_cg_put`, `velo_lang_print_buf_put`) | the shared walker needs ONE sink type (§4.1) |

### 1.2 The VM walk: `render_rec` (`native.c:413-557`)

Type-directed (de-box D): dispatch on `ty->kind`, recurse by `ty->elem` /
`ty->key` / `ty->elems[i]`; no runtime tag is read for a checked program; a
NULL type renders the inert `<value>` placeholder (`:567`).

| kind | rendering | line |
|---|---|---|
| INT | `%lld` | 422 |
| ENUM | `render_enum` (`:328`): the enum render hook when `velo_lang_enum_str_form(sdecl) != NONE` (a `__str__` method or the `@derive[name]` task, run in a sub-VM, `vm.c:3756`), else the integer | 425 |
| FLOAT | `velo_lang_float_shortest_repr` (`formatlang.c:235`), 32-byte stack buffer | 428 |
| BOOL | `True`/`False` | 437 |
| NONE | `None` | 440 |
| STRING | raw bytes; `"…"` around it when `quoted` (nested); **no escaping** | 443 |
| BYTES | `b"…"` repr through `bytesrepr.h` at top level AND nested; `quoted` ignored; >128 bytes mallocs | 453 |
| CHAR | UTF-8 encoding (`velo_utf8_encode`); quoted when nested | 478 |
| LIST, TUPLE | `[e0, e1]`; a tuple's position i renders by `ty->elems[i]` (its uniform `elem` is NULL); elements `quoted=true` | 495 |
| DICT | `{k: v, …}`, keys and values quoted; insertion order (`velo_lang_dict_key_at`) | 512 |
| SET | `set()` when empty, else `{e0, …}`; insertion order | 524 |
| RANGE | `range(start, stop, step)` | 537 |
| STRUCT, PROTOCOL, SUM | `render_struct` (`:378`): NULL object -> `None`; the struct render hook (`vm_render_struct`, `vm.c:3719`, runs `__str__` in a fresh sub-VM, copies the bytes out; a fault latches in the ctx and every later hook call renders nothing) else `#<Name>` | 542 |
| FUTURE, CHAN, FILE, SOCKET, FUNC | `<future>`, `<channel>`, `<file>`, `<socket>`, `<function>` | 547-561 |
| depth > 64 | `...` (R1; cap DROPPED in S0, #594) | -- |

### 1.3 The native walk: `lower_render` (`codegen_render.c:710-1225`; deleted in S3 -- kept as the record of what the descriptors mirror)

Compile-time, keyed on `cg_ctype_t` with the recorded `velo_lang_type` for the
sub-kinds a ctype folds (char inside CT_INT, bytes inside CT_STRING, the
element/key/value types). Its gate is `render_type_ok` (`:259-355`).

| ctype | rendering | line |
|---|---|---|
| CT_INT (char) | `velo_utf8_encode` into a 4-byte stack buffer; quoted when nested | 716 |
| CT_ENUM with a string form | `enum_str_callee` (`:582`: the `__str__` C name or the minted `@derive[name]` task) through `lower_render_str_call` (`:628`, the native calling convention: arena/files/chans/sockets/err then self) | 764 |
| CT_INT / plain CT_ENUM | `lower_render_scalar` `%lld` (`fprintf` or a 32-byte `snprintf` buffer for a non-stream sink) | 778 |
| CT_FLOAT | `lower_render_float` (`:554`) -> `velo_lang_float_shortest_repr` | 780 |
| CT_BOOL | `fputs("True"/"False")` or the sink put with the literal length | 785 |
| CT_STRING (bytes) | `velo_cgstr_repr` (`cgobj.h:589`, the same `bytesrepr.h` codec) then a raw write | 797 |
| CT_STRING | raw bytes; `\"` puts around it when quoted; no escaping | 797 |
| CT_LIST_I64, CT_SET_I64/STR/STRUCT | a `for` over `velo__items`, each slot read back through `cg_slot_expr` by the element's own type (bool/char/enum/float/struct/str), `set()` arm for an empty set | 839 |
| CT_DICT_SI | `{k: v}` over `velo__keys`/`velo__values`; key rendered as CT_STRING with the recorded key type (bytes keys) | 915 |
| CT_TUPLE | by-value temp, `[p0, p1]`, each position by its own type; a shape `tup_cname_buf` cannot name (a sum / container / generic-struct position: `su01`; a nested tuple names since gitea #527) **declines at the gate since S2** -- it used to pass `render_type_ok` and `cg_fail` here | 966 |
| CT_DICT_II, CT_DICT_STRUCT | the SI shape with int-slot keys read back by the key's real type | 1009 |
| CT_STRUCT | NULL -> `None`; else `lower_render_struct_body` (`:680`): `__str__` call or the `#Name` literal | 1066 |
| CT_SUM (a sum) | `velo_cgproto {tag, obj}`: `obj == NULL` -> `None` (never the tag), else a `switch (tag)` with one `case` per variant through `lower_render_struct_body` | 1111 |
| CT_PROTOCOL, RANGE, CHAN, FUTURE, FILE, SOCKET, FUNC | declined by `render_type_ok` (default arm) | 346 |
| depth | none (R1) | -- |

### 1.4 The dunder dispatch and the fault contract

- **Struct `__str__`.** VM: a sub-VM per call (`vm_render_run`), bytes
  copied out before the sub-VM's pools are freed; a fault or a suspension
  attempt latches in `vm_render_ctx_t` and `OP_PRINT` drops the staged line
  and re-raises it through `vm_sub_fault_propagate` (`vm.c:694`, the
  innermost position wins). Native: a direct call; the line is staged in a
  `velo_lang_print_buf_t` whenever `render_may_run_str` is true, flushed only
  when `*velo__err` is still clear. Both backends: `st04` (a faulting
  `__str__` inside a list: nothing written, the fault positioned at the
  dunder) and `st05` (a `print` inside `__str__` comes out BEFORE the line)
  agree, under ASan too.
- **Enum string form.** ONE predicate (`velo_lang_enum_str_form`) read by
  the checker's `str()` rewrite, `render_enum`, `enum_str_callee` and
  `render_may_run_str`; the `@derive[name]` task is a pure if-chain (cannot
  fault), a hand-written enum `__str__` can (`en02`: parity).
- **`@derive[str]`.** `synthesize_str_method` (`typecheck_derive.c:856`)
  injects `def __str__(self) -> str: return "Name(" + str(self.f0) + ", " +
  … + ")"` BEFORE pass 2, so both backends compile it as user code -- there is
  no derived-render code in either backend today. A plain-enum field is
  wrapped as `int(self.f)`. A field `type_is_strable` (`:42`) refuses
  (char, bytes, any container) is a compile error, so `@derive[str]` is
  narrower than `print` of the same struct's fields. #560 S5 moves this body
  into a shared routine (`cgstruct.h`); see §4.3.
- **The opaque form.** `#<Name>` is spelled in FOUR places: `native.c:363`
  and `:393` (VM `str()` / render), `codegen_expr.c:3156` and
  `codegen_render.c:694` (native `str()` / render), plus the two main-error
  renders.

## 2. Census: one copy or two

| operation | VM | native | copies |
|---|---|---|---|
| float -> shortest repr | `formatlang.c:235` | same function (`cgobj.h:1592`, `codegen_render.c:554`) | **1** |
| bytes repr `b"…"` | `bytesrepr.h` | same header | **1** |
| format spec parse + render | `formatlang.c:67/388` | same (`cgobj.h:1136-1179`) | **1** |
| enum string-form predicate | `velo_lang_enum_str_form` | same | **1** |
| the print stream slot | `velo_lang_print_stream()` | same | **1** |
| fault position at a `__str__` boundary | innermost wins (`vm_sub_fault_propagate`) | first-wins site slot | 1 rule, 2 mechanisms (#544) |
| int -> text | `%lld` (`native.c:422`, `string.c:497`) | `%lld` (`codegen_render.c:778`, `cgobj.h:1579`) | 2 (4 sites) |
| bool -> text | `native.c:437`, `string.c:507` | `codegen_render.c:785`, `cgobj.h:1613` | 2 (4 sites) |
| None -> text | `native.c:440`, `string.c:510`, `render_struct`, `nat_str` | `codegen_render.c:1086/1138/1396`, `codegen_expr.c:3115` | 2 (8 sites) |
| char -> UTF-8 | `native.c:478`, `nat_str:817` | `codegen_render.c:716`, `cgobj.h:1382` | 2 |
| nested-string quoting (`"…"`, unescaped) | `native.c:443` | `codegen_render.c:797` | 2 |
| list / tuple walk `[…]` | `native.c:495` | `codegen_render.c:839/966` | 2 |
| dict walk `{k: v}` | `native.c:512` | `codegen_render.c:915/1009` | 2 |
| set walk `{…}` / `set()` | `native.c:524` | `codegen_render.c:839` | 2 |
| separator `, ` / `: ` | `native.c` | `codegen_render.c` | 2 |
| tuple per-position typing | `ty->elems[i]` | `ty->elems[i]` + `tup_cname_buf` | 2 |
| struct `__str__` dispatch | hook + sub-VM | direct call, staged buffer | 2 |
| `#<Name>` opaque form | 2 sites | 2 sites | 2 (6 with main-error) |
| sum `{tag, obj}` render, None = NULL obj | `render_struct` (the VM holds a struct pointer) | `switch (tag)` | 2 |
| enum nested render by name | `render_enum` + hook | `enum_str_callee` | 2 |
| depth cap | 64 -> `...` (dropped in S0, #594) | none | was **2, DIVERGE (R1)**; now none on either side |
| range `range(a, b, c)` | `native.c:537` | declined | VM only |
| `<future>`/`<channel>`/`<file>`/`<socket>`/`<function>` | `native.c:547` | declined | VM only |
| protocol value render | `render_struct` | declined (LG-S4) | VM only |
| print line assembly (space, `\n`) | `render_line` | `lower_native_print_stmt` | 2 |
| fault-in-arg: write nothing | arg evaluation faults before `OP_PRINT` | `if (*velo__err == VELO_SUCCESS)` gate | 2 |
| fault-in-`__str__`: write nothing | staged line dropped | `print_buf` flushed only when clear | 2 |
| `--print-result` scalar | `main.c:890` | `codegen_driver.c:172-262` | 2, both `%g` (R3; both shortest repr since S0, #562) |
| main-error line | `vm.c:3888` | `codegen_task.c:777` | 2 |

**Counts.** 29 rows: 6 one copy, 20 two copies, 3 VM-only (native
declines). **Sizes.** The VM renderer is 419 lines (`native.c:222-640`); the
native renderer + gate + print statement is 1,192 lines
(`codegen_render.c:259-1450`), of which the walk proper (`lower_render`) is
515. The native walk is mechanical repetition of the VM's grammar in
`cx_textf` calls: the same 20 two-copy rows above, each spelled as
C-emitting C.

## 3. The divergence hunt

### 3.1 Method and corpus

83 programs under `/var/tmp/velo-scratch/render-probes/` (`gen.py` writes
them; `run.sh` runs `tools/parity.sh` from inside the lane worktree; `logs/`
holds every run; `vm_outputs.txt` holds every VM output for the absolute
pass). Shapes: floats (edge values, non-finite, integral, `-0.0`, specs),
ints (INT64 edges, specs), bools and None in every container slot, strings
with quotes/newlines/backslashes/NUL nested and top-level, chars, bytes,
empty containers, dict/set insertion order after growth and re-add, tuples
(one element, mixed, nested, struct/sum/list positions), nesting depth
(64/65/70), structs (opaque, `__str__`, None, faulting `__str__`, printing
`__str__`, generic, `@derive[str]` with every field kind, `__str__` returning
quotes/commas/brackets, struct set/dict-key members), sums (None cells,
variants with and without `__str__`), protocols, enums (plain, `@derive[name]`,
`@derive[str]` with a quote in the text, hand-written `__str__`, faulting),
`str()`/f-string over containers, `!r`, `format` of bool/char, `print(file=)`
of every shape, `print()` with no args, the main-error line (three forms),
`--print-result`, range/chan values, a faulting argument.

Outcome: **51 parity, 15 rejected by the checker (both backends, §3.4), 12
native declines (§3.5), 5 DIVERGE** (two root causes), 16 ASan-clean.

### 3.2 The real differences (each an issue; texts in the lane report)

**R1 -- depth cap (render, VM-only behaviour).** `n03`/`n01`: a 65- or
70-deep `List[List[…]]` literal (`x: List[List[…List[int]…]] = [[…[1]…]]`,
65 brackets each side; `print(x)`) prints `[[…[...]…]]` on the VM
(`VELO_RENDER_MAX_DEPTH 64`, `native.c:222/417`) and the full value
natively. The cap predates de-box D (a boxed value could alias itself); a
checked program's container cannot contain itself (a `List[Node]` holds
struct POINTERS and a struct renders through `__str__` or `#Node`, never a
field walk), so the cap is unreachable except by an honest deep literal.
Fix: delete the cap (S0), or carry it into the shared walker on BOTH sides
(DEC-547-2). Pin: a 65-deep literal as an absolute row.

**R2 -- ctor float argument hoisted through an `int64_t` temp (value
corruption, NOT a render bug).** `st19`/`st20`/`st06`:

```python
struct E:
    c: float
    p: Point
    def __str__(self) -> str:
        """s"""
        return f"E({self.c})"
print(E(-1.5, Point(1, 2)))   # native E(-1), VM E(-1.5)
```

The later argument has an effect (a ctor call), so the eval-order sequencer
hoists `-1.5` into a temp; the ctor site types that temp with
`annotation_ctype(cg, sd->items.items[i]->a)` (`codegen_expr.c:2646`). The
`float` field annotation carries no recorded rtype, so `annotation_ctype`
falls to `ctype_of_type(NULL)` = `CT_OTHER`, which the temp declaration
spells `int64_t` (reviewer-instrumented; str, bool, List and struct field
annotations DO carry an rtype and type correctly). The emitted
`int64_t velo__aseq7 = 0; … velo__aseq7 = ((-1.5)), … velo_new_E(velo__arena,
velo__aseq7, …)` stores `-1.0`; `-0.0` becomes `0`; `x * 2.0` with `x = 2.5`
becomes `5` (parity-visible only when the product is non-integral or the
sign of zero is printed, which is why `[E(1.5, …)]` agreed and `-0.0`
exposed it). A task call hoists the same argument into a `double`
(`cg_seq_plain`, `codegen_seq.c:288`, `ctype_of(arg)`). Every struct with a
float field constructed beside an effectful argument is affected, printed
or not. **Blocker.** Fix: find why a `float` field annotation is unstamped
(checker), and/or type the temp from `ctype_of(arg)` coerced to the field
kind; audit every other annotation kind left unstamped (any `CT_OTHER` field
annotation gets the same `int64_t` temp). Pin with an absolute row
(`E(-1.5, Point(1, 2)).c` == `-1.5` on both) and a
`print([E(-0.0, Point(1, 2))])` parity case. Teeth: the program above goes
parity 5 -> 0.

**R3 -- `--print-result` float (shared wrong answer, parity-blind).**
`task main() -> float: return 0.1 + 0.2` prints `0.3` under `--print-result`
on both backends (`%g`, `main.c:927` and `codegen_driver.c:213`) where
`print(0.1 + 0.2)` and `str()` print `0.30000000000000004`; `1e16` prints
`1e+16` either way only by luck of `%g`'s exponent switch. Unlike every
other float render; undocumented (README 131-139 promises print's rendering
only for a `char`, and says an enum renders its INTEGER there, "unlike
`print`"). Repro: `task main() -> float: return 0.1 + 0.2` under
`velo --quiet --print-result`. Fix (S4): both result printers call the
shared core for the float; the enum stays an integer (§5 S4). Pin: a
`--print-result` system row with `0.30000000000000004` (the VM) and the
driver's output compared by `codegen_parity` (it already is: both would
change together).

**Found beside the area (issue texts in the report):**
- the checker accepts `print([None] if False else [1])` and the VM prints
  `[<value>]` (`b02`; `[None]` alone is `List[None]` and is rejected at an
  annotated binding, but the conditional's join erases the element type to
  NULL and the render falls to `render_rec`'s placeholder arm); native
  declines. A `List[None]` literal should be a compile error wherever it
  appears, or the join must refuse it.
- `@derive[str]` refuses a `char` field (`type_is_strable`,
  `typecheck_derive.c:42`, lacks `TY_CHAR`) while `str(c)` is admitted
  (`VELO_NAT_ARG_STRABLE`, `typecheck_sig.c:646`): two copies of "strable"
  that disagree. One predicate.
- `task main() -> char: return c` is rejected as "returning int from a task
  declared to return char" (`k13`), both backends; a checker bug in the
  return-type check for char, outside this area.

### 3.3 Absolute expectations: what velo prints, what Python prints

Parity cannot see a shared wrong answer, so every passing probe's VM output
(`vm_outputs.txt`) was read against Python 3's `print`. Rows marked KEEP are
documented velo choices; rows marked WRONG are R3 and the DECs.

| shape | velo (both backends) | Python | verdict |
|---|---|---|---|
| `print(100.0, -0.0, 1e15, 2.0 ** 53)` | `100 -0 1000000000000000 9007199254740992` | `100.0 -0.0 1000000000000000.0 9007199254740992.0` | KEEP (README 9441 "`1.0` prints as `1`", 9707 `format(0.0, "")` is `"0"`); DEC-547-5 asks whether to keep it |
| `1e16`, `1e-5`, `0.1 + 0.2`, `1/3`, `1e23`, `5e-324`, max double | `1e+16 1e-05 0.30000000000000004 0.3333333333333333 1e+23 5e-324 1.7976931348623157e+308` | same | match (#124) |
| `nan inf -inf`, `[nan, inf, -inf]` | `nan inf -inf` / `[nan, inf, -inf]` | same | match (DEC-533-9) |
| `--print-result` of `0.1 + 0.2` | `0.3` | n/a (`print` says `0.30000000000000004`) | **WRONG, R3** |
| `print(True, None)`, `[True, False]`, `{True: 1}` | `True None`, `[True, False]`, `{True: 1}` | same | match |
| `print("a\"b")` top level | `a"b` | same | match |
| `["a\"b", "x\ny", "it's"]` | `["a\"b", "x\ny", "it's"]` (S5; before: `["a"b", "x<newline>y", "it's"]`) | `['a"b', 'x\ny', "it's"]` | CHANGED by DEC-547-6 (b) in S5: double quotes, escaped |
| `print('a', ['a', '\n'])` (chars) | `a ["a", "\n"]` (S5) | `a ['a', '\n']` | as strings; escaped since S5 |
| `print(b"a\x00\xff\"\\")`, nested | `b"a\x00\xff\"\\"` both | `b'a\x00\xff"\\'` | KEEP (DEC-B-4: a re-parseable velo literal) |
| `[]`, `{}`, `set()`, `[[]]`, `{"k": []}`, `{1: set()}` | `[] {} set() [[]] {"k": []} {1: set()}` | `[] {} set() [[]] {'k': []} {1: set()}` | match up to quoting |
| `(1,)`, `(1, "a", 2.5, True)`, `[(1, "x")]` | `[1] [1, "a", 2.5, True] [[1, "x"]]` | `(1,) (1, 'a', 2.5, True) [(1, 'x')]` | KEEP (README 9441 "`[1, 2, 3]` for a list/tuple"); DEC-547-7 |
| dict after `d["a"] = 20; d["z"] = 0` | insertion order, update in place | same | match |
| set `{3, 1, 3, 2}`; after `remove(1); add(1); add(0)` | `{3, 1, 2}` / `{3, 2, 1, 0}` | hash order | KEEP (deterministic insertion order on both, pinned at `tests/lang_cases/codegen/01_scalars_containers.velo:953`) |
| `print(Plain.A, Named.Y, Str.P)` | `0 Y pee"q` | `Plain.A Named.Y Str.P` | KEEP (README 3005-3045) |
| `{Named.X: 1}`, `{1: Str.P}`, `[Hand.H1]` | `{X: 1} {1: pee"q} [hand]` (names unquoted, no escaping) | `{<Named.X: 0>: 1}` … | KEEP; the unquoted name is a consequence of DEC-547-6's answer |
| struct without `__str__` | `#Op`, `[#Op, None]` | `<__main__.Op object at 0x…>` | KEEP (README 6333) |
| `__str__` returning `"\"quoted\", with, commas"` nested | `["quoted", with, commas]` | n/a | KEEP (the text is written verbatim; DEC-547-6 would NOT quote a `__str__` result either -- it is the struct's own rendering) |
| sum: `[C3, None, #Rect]`, `{"c": C1, "n": None}` | as shown | n/a | match on both |
| `print()`; `print("", "")`; `print("a", "", "b")` | `<newline>`; ` `; `a  b` | same | match |
| `print(range(0, 10, 3))` | `range(0, 10, 3)` (VM; native declines) | `range(0, 10, 3)` | match where it runs |
| `print(chan)` | `<channel>` (VM; native declines) | n/a | VM-only spelling |
| main error with `__str__` / without / faulting `__str__` | `velo: error: Oops: oops 3` / `#Oops` / `#Oops` | n/a | match (README 95-102) |
| `f"{x:.2f}|{x:10.3f}|{x:<8.1f}|{x:e}|{x:g}|{nz:.1f}|{big:.3e}|{2.5:.0f}|{0.5:.0f}|{1.5:.0f}"` | `3.14|     3.142|3.1     |3.141590e+00|3.14159|-0.0|1.000e+300|2|0|2` | same (banker's rounding via `%.*f`) | match |
| `f"{nan:.2f}|{inf:>6}|{nan:08.2f}|{nz:08.2f}|{inf:.1f}"` | `nan|   inf|00000nan|-0000.00|inf` | `nan|   inf|     nan|-0000.00|inf` | **differs on `nan` with a `0` flag**: Python never zero-pads a non-finite; velo pads. Minor; DEC-547-5 (b) |
| `f"{255:x}|{-5:08d}|{1234567:,}"` | `,` is a compile error ("unrecognized type") | `1,234,567` | gap in #64 (not this area); `+`/`#` likewise (#219) |

### 3.4 Rejected by the checker on both backends (not renders)

`str()`/f-string of a List/Dict/Set/Tuple/sum/protocol/bytes
(`x01`/`x02`/`t01`/`su01`/`pr01`/`y02`); `str()` of a plain enum (`en03`;
README 3008: a plain enum has no `str()`); `format()` of a bool/char
(`x04`/`x05`); `!r`/`!s` (`x03`, DEC-64-4); a float dict key (`f03`); a
struct dict key without `@derive[eq, hash]` (`st01`); `@derive[str]` with a
bytes/char/container field (`st10`/`st06`/`st07`). These are language
decisions, not divergences; a shared walker does not change them. The
asymmetry "print renders it, `str()` refuses it" (a container, a sum) is a
DEC (DEC-547-4): `str(xs)` through the shared walker is one line once it
exists.

### 3.5 Native declines seen (safe; the widening list)

`str(None)` and `f"{None}"` (`b02`/`b03`; the `str()` ternary has no None
arm), `print(set())` and `set(xs)` (`e02`/`o04`, known), a tuple with a
struct / sum / list / tuple position in a PRINT (`t02` passes, `su01`/`t04`/
`n05` `cg_fail` in the emitter: "a tuple shape could not be named for
rendering" -- the gate's own comment at `codegen_render.c:280` calls this a
permissive gate over a refusing emitter), a protocol value print (`pr01`,
LG-S4), `d["n"] = None` into a `Dict[str, Point]` (`st02`), `print(range(…))`
and `print(chan)` (`k01`/`k02`). Every decline above reports only "this
statement does not lower natively (codegen_gate_stmt.c:909)": the print
gate is not instrumented per rule, so `--why-not-native` names the LINE but
not the shape. S2 adds a `CG_DECLINE` per `render_type_ok` arm. **DONE
(S2):** `su01` now declines with "print of a tuple with a position the native
tuple namer cannot name …", `pr01` / `k01` / `k02` with "print of a protocol
value / a range / a channel …"; `t04` / `n05` / `st02` / `e02` / `o04`
decline on a non-print statement (a nested-tuple LET, the `set()` call, the
None store), not at the render gate.

## 4. The target: one walker

### 4.1 `include/velo/lang/render.h`

A `static inline` header both runtimes compile (the `cgkeyed.h` / `cgstr.h`
/ `slot.h` precedent), with ONE copy of §2's 20 two-copy rows:

```c
typedef struct velo_lang_render_desc {
    velo_lang_type_kind_t kind;          /* INT, ENUM, FLOAT, BOOL, NONE, STRING,
                                            BYTES, CHAR, LIST, TUPLE, DICT, SET,
                                            RANGE, STRUCT, PROTOCOL, SUM, FUTURE… */
    const struct velo_lang_render_desc *elem; /* list/set element, dict value */
    const struct velo_lang_render_desc *key;  /* dict key */
    const struct velo_lang_render_desc *const *elems; /* tuple positions */
    uint32_t nelems;
    int32_t  sindex;                     /* struct index for the str callback;
                                            -1 = opaque; an enum's decl index */
    const char *name;                    /* "#<Name>" spelling; the sum's variant
                                            table rides on elems */
    uint8_t  enum_form;                  /* velo_enum_str_form_t */
} velo_lang_render_desc_t;

typedef struct velo_lang_render_ops {
    /* run the user __str__ of struct `obj` (sindex) into `sink`; false = no
       method (render the opaque form); a fault latches in ctx */
    bool (*str_struct)(void *ctx, velo_lang_render_sink_t *sink, int32_t sindex,
                       const void *obj);
    bool (*str_enum)(void *ctx, velo_lang_render_sink_t *sink, int32_t eindex,
                     uint8_t form, int64_t v);
    bool (*faulted)(const void *ctx);    /* stop rendering after a fault */
    void *ctx;
} velo_lang_render_ops_t;

/* the ONE sink: the existing velo_lang_render_sink_t (native.h:421) gains a
   `put` callback + ctx (or is replaced by that pair); native's three puts
   become implementations -- never a second sink type beside it */

static inline void velo_lang_render_slot(velo_lang_render_sink_t *sink,
                                    const velo_lang_render_ops_t *ops,
                                    const velo_lang_render_desc_t *d, int64_t slot,
                                    bool quoted);
static inline void velo_lang_render_slots(velo_lang_render_sink_t *sink,
                                    const velo_lang_render_ops_t *ops,
                                    const velo_lang_render_desc_t *const *ds,
                                    const int64_t *slots, size_t n);
```

- **The value is a SLOT.** Since #412 a list body, a keyed column and (after
  #560 S3) a struct body are 8-byte slots on both backends, decoded by kind
  through `slot.h` (`velo_lang_slot_load`, `slot.h:89`; the VM's
  `velo_lang_list_get` reads through it, `list.h:25`). The walker reads a
  slot by the descriptor's kind: an int/bool/char/enum directly, a float by
  bit pattern, a str as `velo_cgstr *` (the VM string EMBEDS one since #533
  S2, so `&s->body` IS the native pointee), a list/dict/set/struct as the
  body pointer, a sum cell as the `{tag, obj}` pair. Nothing boxes. TWO
  GAPS the walker must close (S1 names both in its scope): (a) a NESTED
  container or string slot is a different pointer per backend -- the VM slot
  holds the `struct velo_lang_list *` / `struct velo_lang_string *` wrapper
  (`owner` at offset 0, `body` after it, `list.h:34-76`, `string.h:42-50`),
  the native slot holds the `velo_list_i64 *` / `velo_cgstr *` body itself;
  so the ops record carries a per-backend `body_of(slot, kind)` op (or a
  backend-constant body offset) the walker applies on every recursion, not
  only at the adapter boundary; (b) a native TUPLE is a by-value C struct
  (`tup_cname_buf`) and a top-level native sum/protocol argument is a
  by-value `velo_cgproto`, where the VM holds a list / a cell pointer: S3
  hands the walker the ADDRESS of the local `velo_cgproto` as the cell, and
  a tuple either through its arena cell (the slot form a tuple already
  takes inside a container) or a per-position descriptor with C offsets
  emitted beside the tuple's typedef. Until S3 proves both with parity rows
  (`t05`, `su02`, `t02`), "one walker" is unproven for TUPLE and SUM.
- **The type is a DESCRIPTOR.** The VM already has one (`velo_lang_type_t`,
  `type.h:162`: `kind`, `elem`, `key`, `elems`/`nelems`, `sdecl`); the
  descriptor is that struct's render-relevant projection, so the VM adapter
  can pass `velo_lang_type_t` itself behind a thin view, or `render.h` can
  take `velo_lang_type_t` directly (DEC-547-3). Native today has no runtime
  type: S2 emits one `static const velo_lang_render_desc_t` per DISTINCT rendered
  type (interned by the emitter the way #560 S2 interns a layout), one line
  per `print` argument instead of a walk per argument.
- **The dunders are CALLBACKS**, exactly the `velo_cgkeyed_ops` shape
  (`vm_keyed_open`, `vm.c:669`): the VM passes `vm_render_struct`'s sub-VM
  call; native passes an emitted dispatcher `switch (sindex)` over the
  program's `__str__` functions (one per struct with a method; the same
  table #560 S5's derived dunders need). A fault latches in the ops ctx; the
  walker checks `faulted` before each element so nothing after a fault is
  written -- the rule both backends already have, now in one place.
- **The sink is ONE callback.** The VM's buffer sink and native's three
  (`fwrite`, `velo_cg_put`, `velo_lang_print_buf_put`) become `put`
  implementations. The print statement's "render the whole line, write it
  once" contract (README 3018, #447 S4's atomic `fwrite`) is then the SAME
  on both: native renders every line into a `velo_lang_print_buf_t` (it
  already does when a `__str__` may run) and writes once -- which also
  retires `velo_lang_print_line_lock` for placed spawns (one write is
  atomic under stdio's lock). Cost: one buffer per `print`; measured in S3
  against `examples/print.velo` in a loop (the VM already pays it).
- **What native loses.** The compile-time specialisation of the walk (a
  `for` over `velo__items` with the element kind known at C compile time).
  The shared walker dispatches on `d->kind` per element at run time -- the
  VM's cost today. For `print` this is noise against the write; it must be
  measured (S3's bench row) rather than assumed.

### 4.2 What stays per backend

The str/format scalar wrappers (`velo_cgstr_from_*`, `velo_cg_format_*` on
native; `velo_lang_string_from_value`, `nat_format` on the VM) are already
thin over shared cores and stay; `str(struct)`'s `__str__` call stays a
direct call (no walk). The main-error line and `--print-result` call the
walker on one slot (S4). `render_type_ok` stays as the gate but shrinks to
"is there a descriptor for this type" (a protocol, range, chan gain one in
the same slice that gives them a descriptor; until then they decline).

### 4.3 Relation to #560 S5 (derived dunders)

S5 (`docs/vm-native-structs-design.md` §7) moves `@derive[str]`'s body into
`velo_cgstruct_derived_str(layout, …)` over kinds/offsets, called by the VM
at the render hook and by native instead of an emitted body. That routine
renders FIELDS -- the scalar rows of §2 -- and must not become a second
container walker: a field's rendering is `velo_lang_render_slot(sink, ops,
field_desc, slot, /*quoted=*/false)` once `render.h` exists (`str(self.f)`
semantics: top-level, unquoted), so the derived `__str__` is a CALLEE of the
shared walker, and `Name(` / `, ` / `)` are its only own spelling. Sequencing:
S5 may land first with its own scalar spellings (it is small and the
derived-field set is scalar + struct + enum), and S1 then replaces those
spellings with `velo_lang_render_slot` calls -- a one-commit follow-up, named in
S5's commit. Not the other way round: this round must not redesign derived
`__str__` (lane rule).

### 4.4 Risks

- **The emitted-text change (S3)** touches every program with a `print` of a
  non-scalar. Mitigation: S1-S2 are corpus-identical by construction (no
  emitter output changes until S3); S3's `--emit-c` diff is read and bounded
  to the render sites; parity + parity-asan over every `print`-bearing
  `codegen/` case (2,162 `print(` sites across the 22 files) and the probe
  corpus; the examples-native count must not drop (the gate's admission set
  is unchanged, so every current native program stays native).
- **The sub-VM `__str__` call from inside a shared static-inline walker**
  re-enters the VM (`vm_render_run`) through a callback -- the same shape the
  keyed probe already uses for `__hash__`/`__eq__` (#412 S1), proven there.
- **`#<Name>` from a descriptor** needs the name at run time natively: a
  string literal per descriptor (today the literal is emitted per site).
- **The depth cap** (R1): DEC-547-2 (a), no cap; `render_depth_65` is the
  absolute row a plant that re-adds it to one side fails (teeth verified).
- **Performance**: run-time kind dispatch per element natively. S3's bench
  row (`bench_lang_eval_runs` gates exit status only; numbers from
  `tools/bench_report.sh`) and the RSS rows pin the cost; a regression over
  ~10% on `examples/print.velo`-shaped loops is a stop-and-redesign (a
  per-kind `static inline` fast path for `List[int]`/`List[str]` is the
  obvious one, still one copy).

### 4.5 Proof plan (every slice)

Corpus output identical on both backends (VM output over examples + apps +
`tests/lang_cases` + the 83 probes); `--emit-c` byte-identical in S1-S2 and
diff-bounded in S3-S4; `tools/parity.sh` + `tools/parity-asan.sh` over the
probe corpus and every `print`-bearing `codegen/` case; plants: (A) a one-
side-only quoting change in the walker's STRING arm (detected by the
corpus, since both sides run the same code it can only be planted in an
adapter -- the plant goes in the VM adapter's top-level `quoted` argument
and fails the absolute codegen rows that print a top-level string, 20 of
them, as S1 measured; NOT `20_strings_edges`, whose `strings_edges_*` cases
print no top-level string), (B) the depth cap re-added on the VM adapter (fails
the 65-deep absolute row), (C) `%g` restored in `print_lang_value` (fails
the R3 row), (D) the ctor temp retyped to `CT_INT` (fails R2's absolute row).
Teeth per slice: `tools/teeth_run.sh` with the slice's `.c`/`.h` reverted.

## 5. Slices (one lane each; model = who must do it)

| slice | model | scope | proof | size |
|---|---|---|---|---|
| **S0 fixes** (each its own issue and commit, before S1) -- **DONE 2026-10-16**: R1 (#594, cap dropped, row `render_depth_65`) and R3 (#562, row `lang_print_result_float`) landed in this lane; R2 DONE by #560 S5 (d8e22e9f), strable DONE by #596, join DONE by #595 | Opus (R1, R3, strable, join) / **Fable** (R2: it is in the sequencer, the eval-order fix's own area) | R2 the ctor temp type; R1 drop the VM depth cap (or share it per DEC-547-2); R3 `--print-result` float through `velo_lang_float_shortest_repr` on both printers (a behaviour change: NEWS); the two-copy `strable` predicate; the `[None] if … else [1]` join | absolute rows for each (R2: `E(-1.5, Point(1, 2)).c`, `[E(-0.0, Point(1, 2))]`; R1: a 65-deep literal; R3: a `--print-result` system row); parity on `st19`/`st20`/`st06`/`n03` goes 5 -> 0; plants B, C, D | small each |
| **S1 `render.h` + the VM adapter** -- **DONE 2026-10-16** | **Fable** | the header (§4.1: desc, ops, sink, `velo_lang_render_slot`, `velo_lang_render_slots`); the VM's `render_rec`/`render_line`/`render_struct`/`render_enum` became adapters (`render_slot_of_value`, `velo_lang_render_body_of`, `vm_render_open`'s record; the thread-local render/enum/str hooks retired like the keyed hooks were in #412 S1); `nat_str`'s struct/opaque arm calls the same callee; the `body_of` op and the tuple/sum cell forms (§4.1's two gaps; `velo__offsets` for S3's by-value tuple); `--print-result` and the main-error line untouched (S4); #560 S5's derived-`__str__` field spellings replaced by `velo_lang_render_slot` calls (§4.3), `velo_cgstruct_sb` a typedef of the sink. Deltas from the §4.1 sketch, all in the header's doc: `enum_form` is decided at descriptor-build time; the ops carry `obj_name` (the VM names a protocol/sum object by its own decl) and `faulted`; the sink is a growable buffer only (every line is staged whole); a SUM descriptor may carry its variant table on `elems` by tag; a by-value tuple position reads a `bool` at its one-byte width (an ENUM position's width is S3's to settle) | VM output byte-identical over the corpus (examples, apps-velo, modules, bench, every `@case`, the 83 probes) vs a 3b061e0c build; `--emit-c` byte-identical over the same corpus; plant A (the adapter quoting at the top level) fails 20 absolute codegen rows (not `strings_edges_*`, which print no top-level string); parity + parity-asan on the probes unchanged (58 parity, 26 reject/decline, 0 diverge; asan 30 clean); the walker pinned without a backend in `tests/unit/test_lang_render.c` (incl. the by-value bool position and the body-op guards); `test_lang_cgstruct` re-pointed | medium |
| **S2 native descriptors behind a latch** -- **DONE 2026-10-16**: as scoped; the appended block names its own `#include "velo/lang/render.h"` (guarded; file scope after the bodies), so no earlier line moves; `body_of` / `obj_name` left NULL (S3's: the container columns and the by-value tuple / top-level cell hand-off; a native cell names its variant through the descriptor's tag table); the ops record carries no ctx (S3 copies it per print site and sets its `velo__render_env_t`). Every descriptor's text is built unbounded (review: fixed buffers turned a 16-position long-named tuple and a 150-variant sum, which emitted at the base, into emit errors; pinned by `render_desc_tuple_wide_long_name` / `render_desc_sum_many_variants`). Proof: `--emit-c` over 5,549 programs (examples, apps-velo, modules, every extracted `@case`, the 84 probes, the two new cases) vs f7d6f1a3: 1,224 changed, each = ONE appended block (comment + include, descriptors, positions/offsets, the root table, the env typedef, the dispatcher thunks, the faulted callback, the ops record, the latch), nothing else; emit status identical (`su01` stays an exit-1 program, now a named decline instead of an emit error); every changed unit compiles under `codegen_parity.cflags` with gcc's warning count unchanged (clang, untested here, warns `-Wunused-function` -- demoted, non-fatal -- on the unused `static inline` latch); the first decline line differs in exactly 4 programs (`su01`, `pr01`, `k01`, `k02`), all render shapes now named; parity on the probes 57 ok / 27 decline / 0 diverge; rows `why_not_native_render_tuple_sum_pos`, `why_not_native_render_range`; 15 checked-in `modules/*.gen.c` regenerated (additions only). No test reads the tables yet: S3 budgets plants against them | Opus | the emitter interns one `velo_lang_render_desc_t` per rendered type and emits the `__str__`/enum dispatcher table (`velo_lang_render_ops_t`) -- but `lower_render` still emits the walk; a `CG_DECLINE` per `render_type_ok` arm (§3.5's naming gap); `tools/codegen_parity.cflags` unchanged | `--emit-c` diff = added `static const` tables only, read and bounded; corpus identical; `--why-not-native` names the render shape | medium |
| **S3 native calls the walker** -- **DONE 2026-10-16** (Opus with mitigations: a plant per site class, ASan on every touched shape, two review passes): as scoped, with these deltas -- the walk is called from ONE emitted per-unit helper `velo__render_print(<frame>, [pf,] ix, slots, n)` rather than spelled per site (the descriptor table is defined after the bodies, so a site holds `static const uint32_t` indices, read through `velo_lang_render_slots_ix`); the line is staged in render.h's stack-first sink (256 B on the stack, the heap past it) instead of a `velo_lang_print_buf_t` (retired); a per-position WIDTH table settles S2's ENUM-in-tuple question; the frame's five pool/latch members are one table (`rd_frame`) read by the prototype, the env record, the site and the dispatcher; an uncalled helper (a user task shadows `print`) is `static inline`. Proof: `--emit-c` over 5,683 programs (examples, apps-velo, modules, bench, every extracted `@case`, the 88 probes) vs 9ca76b4d: emit status identical (3,966 emit / 1,717 refuse); 1,296 changed; outside print sites only the `render.h` include, the helper's prototype and the appended block differ; every line of all 3,907 rewritten print sites is an argument temp, the fault guard, the slot array, the index array, the call or a brace (scripted, 0 unclassified); every changed unit compiles under `codegen_parity.cflags` with the same warning count (1,246 = 1,246). Parity: the 88 probes 60 ok / 28 decline / 0 diverge; 1,221 print-bearing cases 1,077 ok / 133 decline / 0 new divergence (10 need the extern fixture's headers, run by `test_lang_codegen_extern_abi`; `esc_print_file_parks`'s fault MESSAGE differs, identically at the base -- filed as #652, FIXED: one faultmsg.h row, `VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE`, checked before the write on both backends); parity-asan over the same 1,309: 1,138 clean, 0 findings. Plants (each caught by the codegen suite unless noted): a bool descriptor as INT, `body_of` reading past an owner word, no write, every width 8 (`render_tuple_enum_width`, absolute), writing despite a fault (`render_fault_stops_walk`, absolute); dropping the walker's `faulted` callback is NOT observable natively (a dunder entered with the latch set skips its own print) -- recorded, not pinned. Bench (Release, by hand, medians of 9, a loaded box): `print(i)` x1e6 24.9 -> 26.7 ms (+7%), a 4-value mixed line x5e5 175.5 -> 157.8 ms (-10%), `List[int]`+`List[str]` x2e5 72.4 -> 46.3 ms (-36%), `Dict[str, int]`+tuple x2e5 44.8 -> 24.7 ms (-45%) -- inside §4.4's 10% line. #447 tearing: `cores_pfor_print` natively at `VELO_CORES=4`, 50 runs each: the S3 build (no lock) 0 torn, the base (lock) 0 torn, a per-byte-`fwrite` plant 50/50 torn | **Fable** | `lower_native_print_stmt` emits `velo_lang_render_slots(&sink, &ops, descs, slots, n)` into a print buffer and ONE write; `lower_render` and its 11 arms deleted (`codegen_render.c:478-1225`, ~750 lines); `velo_lang_print_line_lock` retired if the single write covers #447 S1n's measurement (re-measure at 4 cores); `str(None)` gains its arm; the tuple-position `cg_fail` disappears with the walk | the DESIGNED emitted-text change: `--emit-c` diff bounded to print sites; parity + parity-asan over every print-bearing case + probes; examples-native count unchanged or up; bench row; the #447 tearing measurement repeated | large |
| **S4 the two result printers** -- **DONE 2026-10-16** (Opus with mitigations): as scoped. Two render.h entry points, each the ONE copy: `velo_lang_render_result_line(sink, kind, slot)` (a zeroed descriptor of the result kind, NULL ops, so an ENUM result is its integer whatever its string form; a float the shortest repr; a char its UTF-8) called by `print_lang_value` (main.c, which now reads the value as its 8-byte slot) and the driver's five arms (`driver_print_result`); and `velo_lang_render_main_error(sink, ops, desc, obj, has_str)` (`Name: ` + the walker's render of the struct through the backend's ops, or -- no `__str__`, or a `__str__` that faulted -- the walker's opaque `#Name` with NULL ops), called by the VM's `lang_vm_render_main_error` (a stack descriptor over the error's decl and `vm_render_open`'s ops; `vm_str_struct` deleted) and by native's emitted `velo__render_main_error(<main's pool/latch FIELDS>, obj, ix, has_str)` (forward-declared ahead of the bodies like the print helper, defined after the tables; the error struct's descriptor interned by `cg_render_desc_struct`; the unit includes render.h when main is `T ! E`; the helper clears the latch a faulting `__str__` set -- the old emitted rule). Proof: VM `--quiet --print-result` output over 5,799 programs (examples, apps-velo, bench, every extracted `@case`, the probes) byte-identical to the pre-S4 build (1 diff, an HTTP `Date:` header); `--emit-c` over the same: 26 changed, every one a fallible-`main` unit and each diff = the helper's prototype, the call replacing the inline malloc/memcpy, the error struct's descriptor, the helper's definition; parity + parity-asan clean on the main-error and result probes and the four `entry_fallible_*` fixtures. New row `lang_print_result_enum` (absolute `256`, `wide!` refused; its codegen-parity pass runs the driver). Plants, each caught by an existing absolute row on the side it touches: no reset after a faulting `__str__` (`entry_fallible_str_faults`, both), FLOAT rendered as INT (`lang_print_result_float`, both), `has_str` false natively / on the VM (`entry_fallible_error_str`), a char result as INT in the driver / main.c (`lang_example_char_result`). The enum-integer rule has no plantable site (NULL ops cannot reach a string form): the new row pins the documented behaviour | Opus | `print_lang_value` (`main.c`) and the driver's result arms call `velo_lang_render_slot` with a descriptor whose `enum_form` is NONE and no enum ops, so an enum result KEEPS rendering as its integer (README 135-137, documented; changing it would be a DEC); the main-error line on both sides calls it for the `__str__` text | R3's row (landed in S0, with the README float rule; S4 keeps it green); `codegen_parity` (driver output changes together with the VM's) | small |
| **S5 behaviour DECs** (RULED 2026-10-16: only DEC-547-6 (b) lands; 5 and 7 stay (a)) -- **DONE 2026-10-16** (Opus with mitigations): DEC-547-6 (b) as ruled. ONE codec, `velo_lang_render_str_repr(sink, bytes, n)` in render.h (`"` `\\` newline tab CR as `\"` `\\\\` `\n` `\t` `\r`; every other byte < 0x20 and DEL as `\xHH`, lowercase, bytesrepr.h's spelling; printable ASCII and every UTF-8 byte verbatim; written in runs), called by the walker's STRING and CHAR arms when nested -- the one copy `!r` (DEC-64-4, still a parse error) will call. A top-level str/char, a `__str__` result (doc row 318) and an enum's string form are never passed through it (the ops write them). Corpus: VM output over 5,973 programs (examples, apps-velo, bench, modules, tests/system, every extracted `@case`, the probes) vs the S4 build: the ONLY changes are 8 probes (`s01`, `s04`, `c01`, `c02`, `t01`, `t04`, `t05`, `fl01`), each a nested `"`/`\\`/newline/tab now escaped -- the ruling's consequence; no in-tree program or pinned row printed an escapable nested string, so no existing row changed (the unit row `test_str_quoted_only_when_nested_and_bytes_always_repr` was the one pin of the unescaped form: updated + every escape class). New absolute case `render_nested_str_escapes` (list/char/dict/set/tuple, a control byte and DEL, UTF-8, a quoting `__str__` and enum form verbatim, a top-level str raw); parity + parity-asan + parity-ubsan clean on it and the changed probes. Plants (each caught by the unit row AND the case's absolute output): the STRING arm raw, the CHAR arm raw, control bytes verbatim, UTF-8 bytes hex-escaped. Note: `\xHH` was the DEC's spelling but not yet a str-literal escape (the lexer took `n t r \\ " '` only, gitea #484), so a rendered control byte was not re-parseable -- DONE in gitea #662: the str/char literal grammar takes `\xHH` (exactly two hex digits, either case, ASCII `\x00`-`\x7f`; one rule, `velo_lang_str_hex_escape`), and `str_hex_escape_round_trip` pins a printed nested control byte read back as its own literal on both backends. NEWS: BREAKING | Opus | DEC-547-6 (escape nested strings / `!r`); ~~DEC-547-7 (tuple parens), DEC-547-5 (integral floats)~~ ruled keep -- each a separate commit with NEWS, every pinned row updated | corpus diff read as the ruling's consequence | small-medium each |

S0 lands before S1 because S1's proof is a corpus diff of VM output; an
agreeing pair is the baseline. S1 and S2 are independent lanes after S0.

## 6. DEC list -- RULED 2026-10-16 by the user: every recommendation adopted

Rulings: **1 (a)** one walker; **2 (a)** drop the depth cap; **3 (b)** a
separate descriptor type; **4 (a)** `str(container)` stays an error for
0.1.2 (file (b)); **5 (a)** integral floats without `.0`, documented (the
stale README line is S0's docs fix); **6 (b)** escape nested strings as velo
literals, in S5; **7 (a)** tuples print list-style. The option text below is
kept as the record of what was weighed.

**DEC-547-1 -- one walker or keep two walks + a conformance corpus?**
(a) one `render.h` walker both backends call (§4); (b) keep both walks, add
the probe corpus as `codegen/` cases and a per-arm checklist. **Recommend
(a)**: 20 two-copy rows and R1 happened under (b)'s regime; the K4 precedent
(`int_ops.h`, `cgstr.h`, `cgkeyed.h`) retired its class each time.

**DEC-547-2 -- the depth cap.** (a) drop it on the VM (R1; native already
has none; a checked program cannot cycle); (b) keep a cap in the shared
walker, one copy, both sides, at 64 with `...`. **Recommend (a)**: a cap
that cannot be reached except by an honest value is a wrong answer waiting;
`__str__` recursion is user code and faults as a stack overflow on both
sides regardless (not this round's to bound).

**DEC-547-3 -- the descriptor type.** (a) `render.h` takes
`velo_lang_type_t` directly (the VM's type object; native emits instances
of it); (b) a separate `velo_lang_render_desc_t` projection (§4.1). **Recommend
(b)**: `velo_lang_type_t` carries checker-only fields (tsubst, refinement,
names) native would have to emit or leave NULL; a 7-field projection is
what the walker reads and what the emitter can intern by value.

**DEC-547-4 -- `str()` of a container / sum / tuple.** Today a compile
error (`str() cannot take List[int]`) while `print` renders them. (a) keep
the error (a container has no "string form", only a display form); (b)
admit `str(xs)` = the print rendering (one call into the walker). **Recommend
(a) for 0.1.2** and file (b): the asymmetry is a language DEC, not a
convergence one, and (b) widens the `VELO_NAT_ARG_STRABLE` set on both
backends at once once the walker exists (S3+).

**DEC-547-5 -- integral floats (`100.0` -> `100`) and `nan` under a `0`
flag.** (a) keep (documented, README 9441/9707, pinned); (b) adopt Python's
`100.0`/`-0.0` and Python's no-zero-pad for non-finite. **Recommend (a)
now**: it is documented and every float row in the corpus pins it; (b) is a
corpus-wide behaviour change for a cosmetic gain and belongs to #124's
owner if ever. Note the stale README line 9441 ("`%g`"; "`Point(3, 4)` for a struct")
should say "shortest round-trip" and "`#<Name>` / its `__str__`" (docs fix
in S0).

**DEC-547-6 -- nested strings: quote style and escaping.** Today `"…"`
unescaped (`["a"b", "x<newline>y"]`), so a printed list is not re-parseable
and a quote inside a nested string is ambiguous. (a) keep; (b) escape
`"`, `\`, control bytes as `\"`, `\\`, `\n`, `\xHH` (the velo str-literal
grammar's named escapes, plus `bytesrepr.h`'s `\xHH` -- which the str
LITERAL grammar takes since gitea #662, see the S5 row); (c) also switch to Python's
single quotes. **Recommend (b)** as S5 (one copy in the walker's STRING and
CHAR arms; the `__str__`/enum-name text stays verbatim, since it is the
struct's own rendering): the bytes rule (DEC-B-4) already chose
re-parseability, and `!r` (DEC-64-4) will need exactly this codec. Not (c):
velo's literal grammar is double-quoted.

**DEC-547-7 -- tuples print as lists.** (a) keep `[1, "a"]` (documented,
every tuple row pins it); (b) Python's `(1, "a")` / `(1,)`. **Recommend
(a)**: a tuple is a list at run time on the VM and the display says what
the value is; (b) is a one-line change in the walker if ever ruled, after
S3, with every tuple row updated.

## 7. Fuzzer shapes for #372 (rendering)

The generator should produce, with a `print` of the value as the oracle
(both backends compare the whole line):

- every scalar kind in every container slot: list element, set element,
  dict key, dict value, tuple position, struct field under `@derive[str]`,
  sum cell -- with the EDGE VALUES per kind (`-0.0`, `nan`, `inf`,
  `INT64_MIN`, `""`, a string with `"`/`\`/`\n`/NUL, a 4-byte char, `b""`,
  `None` in a struct/sum slot);
- nesting to depth 2-5 of mixed containers (the shape that found R1 was a
  hand-written 65; the fuzzer should bias a few seeds to depth 64-66);
- a struct constructed BESIDE an effectful argument (R2's shape): a float /
  negative / non-integral argument before a nested ctor or call, then
  printed -- and the same for every field kind (`st21`'s shape, which the
  checker rejected for an unrelated reason: use typed temps);
- `__str__` that prints, faults, returns quotes/brackets/commas, returns
  `""`; an enum `__str__` that faults; a `@derive[name]` enum nested;
- `print(file=)` of each shape, then the file read back and printed;
- `str()` and `f"{…}"` of every admitted kind beside the same value printed
  (the print/str agreement is a second oracle the fuzzer gets for free);
- `--print-result` of each scalar return kind (R3's class) compared to a
  `print` of the same value in the program;
- the dict/set ORDER shapes under growth, re-add after remove, duplicate
  literals (#570 classifies these as "deterministic at `--cores 1`"; the
  render is where the order becomes visible).

Record per slice in this doc's Current state: the fuzzer's render-shape
coverage and its findings; the probe corpus under `render-probes/` is the
seed table until the generator has these shapes.
