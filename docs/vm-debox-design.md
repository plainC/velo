<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# VM boxing removal — design round (gitea #72)

## Current state (2026-10-24 refresh): `.kind` is DROPPED (S5); the VM's only tagged type is the cell

**Shipped.** S0 (`c74f44b5`): every value-tag read goes through
`VELO_LANG_VALUE_TAG_READ()`, frozen by `value_tag_reads`. S1 (`fca57e97`):
the error-union discriminant is one named predicate (`lang_eu_classify`).
S3a (§R5): 39 static-fixable reads retired, **113 -> 74**; the gate scans
five more files (DEC-72-R5) and pins the count. S3b: `==`/`in`, **74 -> 51**.
S3c: debugger reads by static kind + a written bitmap, **51 -> 45**. S3d:
the untyped fallbacks and the result printers, **45 -> 41**.
**S5-S8 (container and struct STORAGE) are DONE, by the #412 family, not by
this ladder** (§R2): lists/tuples, dict keys and values, sets and struct
fields are native's 8-byte slots through ONE codec (`slot.h`); strings embed
`velo_cgstr`; a sum/protocol/error-union/ANY value rides a `{tag, obj}`
CELL. S2 (the erased-generic residue) is closed in effect by #560 S3: the
generic's instantiation rides the object's layout (DEC-72-R6 asks for the ruling).

**S5 SHIPPED (2026-10-23, §R8): the uniform value has no tag.**
`velo_lang_value_t` is the 8-byte payload, read by a static kind;
`velo_lang_cell_t` (`{tag, as}`, `velo_cgproto`'s shape) is the only tagged
type, used only for a cell kind. The boundaries are views (DEC-72-S5-1: a
cell kind's view is a borrowed pointer, `velo_lang_cell_view`); a value
crossing a task boundary rides as a cell (DEC-72-S5-3); the macro bridge was
cells (DEC-72-R3 (b)), typed since #635 (below); the host entry's result is
a cell. Corpus-identical (17536 / 17538 runs, the two benign), 34 / 35 S4
plants + 5 S5 plants, no measurable time change. The tag-read gate is
narrowed to cell reads (45, pinned; 44 after the #742 census; **14 after
#635**). **#72's ladder is complete; S3e (DEC-72-R3 (b)) was residue until
#635 closed it.** The history below is kept as written.

**Census after S5 (§R9, gitea #742, 2026-10-23).** What still produces an
ANY cell or reads a cell's tag where the static type says what it is: the
checker's `TY_ANY` is the inference lattice's poison element (rejected on
every value expression of the recording pass, never reaches a backend); the
one legitimate ANY cell left is the `@extern` handle `{EXTERN, ptr}`; the
unrecorded-type defaults (29 sites) are reachable only by a checker-less unit
test (0 firings in 6005 corpus programs); the macro bridge is #635. Fixed in
the census lane: the comprehension's placeholder native-arg kinds, the
unstamped `velo_lang_dict_new`, the Array element / reduction pushes (the
Array API now returns a bare value plus `velo_lang_array_elem_kind`), the
equality stamp fallback and `vm_render_run`'s tag fallback (both measured
dead). Remaining: the checker-less tier (#753), a
handle kind (#752, shipped: below); §R9.4.

**#635 SHIPPED (2026-10-23, §R10): the macro bridge is typed** (the `ast`
layouts' kinds from the annotations, DEC-635-1, pinned equal to the
checker's; every bridge read by static kind; gate **44 -> 14**). The known
unboxing is complete except the `@extern` handle kind (§R9.4 item 3, filed).

**#752 SHIPPED (2026-10-23, §R11): the `@extern` handle is its own bare slot
kind** (`VELO_LT_HANDLE`, a slot kind only: one 8-byte slot, the foreign
pointer, 0 = None, bare tag `VELO_LANG_EXTERN`; its static type stays the
extern STRUCT). ANY is no longer a value kind of a checked program: the
programs whose `--dump-bytecode` carries an ANY row went **220 -> 1** (the
one is `for v in []`, the unconstrained literal's bottom element, §R9.1),
`VELO_LT_ANY` code lines 81 -> 70. A handle inside a sum / error union rides
that cell tagged EXTERN. **The known unboxing is complete**: what is left is
#753 (the checker-less tier's dead defaults)
and the optional `Never` element kind. The cell-tag gate stays at
14 (none of the 14 read a handle's tag: handles were dispatched by static
type since S3a).

**#797 SHIPPED (2026-10-24, §R13): the VM unboxing is COMPLETE.** The user
ruled DEC-753-1 (b): iterating an UNCONSTRAINED empty literal (`for v in []`,
`for k in {}`, `for x in set()`, `[x for x in []]`, `{k: 1 for k in []}`, the
set / dict comprehensions over them) is a compile error, "an empty list needs
a type annotation", like `xs = []` (`fail_unnamed_empty_iterable`, called from
`iter_elem_via_dunder`, the one choke point of every `for` and comprehension).
The same test runs by TYPE (an iterable with no element type: `[][:]`,
`{}.keys()`, `set([])`, a join of two empty literals), the review's finding.
No loop binder can be the bottom element, so `iter_elem_kind` asserts a typed
element and **no `--dump-bytecode` row of a checked program is ANY**. The
three #797 crashes are refused. What stays, deliberately: `print({})` /
`print(set())` / `len([])` type the literal `Dict[<none>, <none>]` (element
pointers NULL, no value of that kind can exist), the container-kind stamp
`node_dict_key_kind` / `node_elem_kind` / `dict_value_kind` / `dict.c`'s ANY
key reads for it describes a container that holds nothing, not a value. The
remaining residue is only the
body-less shells' `ret_kind`.

**#753 SHIPPED (2026-10-24, §R12): the checker-less tier is gone.** The VM
compiler REQUIRES recorded types (`compile_one`: Debug assert, Release
`VELO_ERROR_INVALID_ARGUMENT`); its unrecorded-type ANY defaults are
assertions, the chunk's `unchecked` flag is gone (the kind walker proves
every chunk), and `vm_push_tagged` is retired (an element is pushed at its
site's static kind; cell-tag gate **14 -> 13**). **The VM unboxing is
COMPLETE for every value a checked program can hold, except one language
question:** the unconstrained empty literal's (`[]`, `{}`, `set()`) bottom
element was still the checker's `TY_ANY`, so `for v in []` bound an ANY
cell -- retired by #797 (above) with the rejection rule (§R13). The `CT_ANY` -> `CT_SUM` rename landed (#798); left as named residue:
the body-less shells' `ret_kind`.

**What was still 16 bytes** (`velo_lang_value_t`) after the S4d flip, before
S5 (below): the cell itself (`{tag, obj}`, inline on the stack over
two slots and minted in a container's arena), the child result and
generator yield VALUE VIEWS, and the boundary APIs -- the native-call ABI
(`native.h`), the macro bridge (`vm.h`, `astvalue.c`, `exportvalue.c`) and
`@extern` marshalling (`extern_ffi.c`) -- each converting at its edge by a
static kind (DEC-72-S4-10). The operand stack, frame locals and the constant
pool are 8-byte slots; closure captures are the layout's slots (#567).

**Measured tag reads (§R1): 113 at this round, 74 after S3a, 51 after
S3b, 45 after S3c, 41 after S3d**, all through the accessor (gate green).
The round's breakdown (89 at S0; the growth is the macro bridge +20 and
#412's Debug store checks +4): macro bridge 32, `==`/`in` 23, tensor
guards 21, debugger 7, error-union/result 5, scalar coercion 5,
render/print 5, `@extern` handle 4, native-call overloads 4, Debug store
checks 4, untyped-copy fallbacks 3. **74 of the 113 read a tag the static
type already fixes, retirable without a layout change.**

**Baseline and spike (§R4).** 16 B per value; 1 KiB of operand stack per
VM task; ~155 B per frame of scalar recursion. **The S4-spike (§R4 "S4-spike measured") measures the slot width
alone at -32% `hot_int` and -42% `hot_float` wall clock (against a same-code
16-byte control; -35%/-46% against master), median of 9 interleaved runs;
`d_900k` peak RSS -35%, fan-out RSS -5.8%. DEC-72-R1's time leg (>= 15%)
PASSES: S4 is unblocked.**

**Re-scoped ladder (§R3, §R5).** S3a-S3d retire the static-fixable reads
with no representation change: they are corpus-identical, Opus, and pay off
even if S4 never lands. S3e is the macro bridge. **S4 is the flip** (operand
stack, locals and consts become 8-byte slots, through the same codec). It
is spike-gated: it lands only past DEC-72-R1's threshold. S4 is the ONE
Fable lane, because a misread slot is a silent VM/native divergence that
neither ASan nor the corpus sees. S5 (formerly S9) drops `.kind`; the cell
gets its own tag.

**DECs (§R6) RULED by the user 2026-10-16: every recommendation.** R1 (b)
spike first, land S4 only past the time threshold; R2 (b) two-slot wide
cells; R3 (b) bridge stays residue, (a) to file; R4 (a) STORE bitmap (landed
in S3c, unconditional: no measurable cost); R5 yes (done in S3a); R6 S2
CLOSED by #560 S3.

**S4a-S4c SHIPPED (2026-10-22, §R7): the kind contract, checkable before
the flip.** Every mover the compiler owns has a static slot kind (typed
temporaries, `velo_local_entry_t::slot_kind`, a `const_kinds` column, the
sparse result-kind rows `rkinds`); the Debug bytecode KIND WALKER
(`vm_kinds.c`, every opcode row, every edge incl. the landings) runs at the
end of every compile and aborts on a disagreement; the Debug SHADOW-KIND
LANE compares every live operand slot's tag against the walker's per-pc map
before every instruction, plus the touched locals. Both bite: 15 plants (3
compiler columns, 12 VM movers) caught, 8 unit pins. The corpus walk found
and the compiler fixed NINE real kind disagreements the tag was hiding
(§R7 "outcome"); the VM is byte-identical on the corpus. One new opcode
(`UNREACHABLE`, a total match's fall-through) and one codec widening
(every pointer stamp admits NONE: the zero slot, DEC-72-S4-4). The tag-read
count is **41 -> 46**: the five are the lane's oracle reads (§R1 row 10's
successors), Debug-only. (Historical: at S4c the VM was not yet flipped;
S4d-S4f, the next paragraph, flipped it.)

**S4d-S4f SHIPPED (2026-10-23, §R7 "S4d-S4f: the outcome"): THE VM IS
FLIPPED.** The operand stack, every frame's locals and the constant pool
are `int64_t` slots in slot.h's codec (DEC-72-S4-6); a cell kind is the
inline two-slot `{tag, obj}` pair (DEC-72-R2 (b)) moved by the `_W`
opcodes, `WIDEN` / `NARROW` at the typed positions; every arm reads by its
opcode's kind; the Debug lane's oracle is the per-push STAMP (DEC-72-S4-9);
the boundaries are value views (DEC-72-S4-10, as landed). Measured
(Release, 3 rounds vs master): `hot_int` **-32.1%**, `hot_float`
**-34.4%** wall; `d_900k` RSS **-34.3%** (~64 B/frame); `f_10000` RSS
-5.4% (~450 B/child). 35 plants (6 walker, 13 lane, 5 deferred, 11 width),
34 caught, D5 unreachable by construction. Two review-found misreads fixed
before landing (a dunder's protocol-typed `other`, the fused chain's
scalars). Two checker holes fixed (protocol
slot parameter types, synthesized dunder call types). Rows: bench 32/33,
`tests/rss/frame_depth` / `fan_out`. The tag-read count is **46 -> 45**:
the lane's five oracle reads are gone (the stamp replaced the tag), and four
reads arrived (`vm_push_tagged` -- a push whose kind is DATA, an Array
element / reduction by its dtype; `vm_render_run`'s `self` kind for a
parameter-less render chunk; NARROW's bool payload arm; NARROW's Debug-only
payload-tag check, the lane's one data check). **Remaining 16
bytes:** the value views at the boundaries and the cell's own `{tag, obj}`
(S5 drops `.kind`). **Post-landing fix (gitea #716):** the channel
movers baked the element's TYPE kind, not its SLOT kind, so an `@extern`
handle element moved one slot of its two (§R7 outcome, last bullet).
**Next (then):** S3e (the bridge ruling), S5 -- both done (§R8).
**Post-landing fix (gitea #769):** a retype back to an earlier kind minted
a second row of that class, read on paths that never wrote it; one row per
(name, class) now (DEC-72-S4-8's amendment).
**Post-landing fix (gitea #774):** a CELL row absorbed a bare retype (`v = 4`,
`v = mk_shape()`, `v = 5` stored the 5 into the sum's row; the int read saw
the stale 4). A binding now takes the type the checker stamps on the target
(DEC-72-S4-8's second amendment), so a cell row takes only a cell binding.
**Walker gains a definitely-written analysis (gitea #778):** every
reached `LOAD` / `LOAD_W` / `COW_LOCAL` must read a slot STOREd on every
path into it (a forward must-analysis on the kinds worklist; meet =
intersection; entry = the `param_slots` leading rows, the only contract
exemption -- parameters and a lambda's captures). Corpus: one finding, a
CFG artifact (a timeout-less `select`'s SELECT_WAIT edge to `end`, now
aimed at its re-poll); the #769 plant is caught statically in all seven
29_retype_restore rows.

**History.** §0-§8 are the 2026-09-11 round. §1's census, §4's container
half and §6's S3-S9 bullets are SUPERSEDED (DEC-72-1/-4/-5) by this header
and §R1-§R6; §2-§3, DEC-72-2/-6/-7 and §7 (the risk) still hold.

---

## R1. Today's tag reads, classified (master `338ec36c`)

**Method.** `tools/check_value_tag_reads.sh <root>` is the ctest case
`value_tag_reads` (`tests/system/system_gates.cmake`). It passes: no bare
read exists. The COUNT is every `VELO_LANG_VALUE_TAG_READ(` in
`src/`, `include/` and `bench/`, minus comments and the `#define`. The same
command at `c74f44b5` (S0) gives 89, at `f1f6526f` (#560 round) 110, at
`62095f3b` (#560 done) 113, and at HEAD 113. (S0's "~81" and #560 §5.2's
"86" were counted differently. This doc uses this count throughout.)
A static-type `->kind`/`type.kind` read is not a tag read and is not counted.

| # | Purpose | Sites (file:line) | n | Static type fixes it? | Retires in |
|---|---|---|---|---|---|
| 1 | Macro bridge: shape guards on `ast` values crossing the macro sub-VM | `astvalue.c` 2369-3916 (24 sites), `exportvalue.c` 326, 329, 371, 497, 615, 1104, 1163, `ast_roundtrip.c:796` | 32 | No, today: the `ast` layouts are UNTYPED (every field an ANY cell), so the tag is the cell's | DEC-72-R3 |
| 2 | Structural `==` / `in`, element-wise by each element's tag | `value_equal` `vm.c:2521-2541` (11), `list_contains` `vm.c:2479-2495` (10), `velo_lang_list_scalar_contains` `list.c:271`, `in_container_tag` fallback `vm.c:1466` | 23 | Yes: the container's stamp and the operand's `rtype` | S3b (DONE) |
| 3 | Tensor ops: int shape/index args read as "INT, else 0" (defensive), an optional slice bound or step read as "INT, else absent" (`:239`, `:248`, `:251`), and `Array` guards on statically Array operands | `vm_ops_tensor.inc` 40, 107, 147, 199, 239, 248, 251, 400 (int) and 110, 151, 203, 218, 245, 276, 277, 312, 340, 360, 375, 393, 427 (Array) | 21 | Yes: the args are statically int/Array, and whether a slice bound is present is visible in the AST, so it can ride the opcode arg | S3a |
| 4 | Debugger / DAP local inspection | `vm.c` 6044 (the "defined" term), 6057, 6064, 6071, 6078, 6089, 6113 | 7 | 6 of 7: `chunk->locals[i].type` is already there; 6044 is not (DEC-72-R4) | S3c (DONE: 7 -> 1, the cell arm stays) |
| 5 | Error-union and task-result discriminants | `lang_value_is_struct` `vm.c:1725` (S1's predicate); the error-union arm of the child-result copy switch `vm.c:1532`; moved-Socket results `vm.c:2259`, `:5485`; IoError arg int-vs-str `vm_ops_call.inc:106` | 5 | 1725: NO when the ok half is not a struct; it is real data. The other four: yes, but 1532/2259/5485 only through 1725's predicate for an error-union return (is-struct means borrows / is the error; else the static ok-half kind), and `vm_ops_call.inc:106` by the static arg kind | 1725 stays (cell); the rest S3a |
| 6 | Scalar coercion | `velo_lang_normalize_bool` `value.h:298`; `value_as_double`/`_int` `array.c:146`, `:165`; `velo_lang_dict_key_ok` `dict.c:111-112` | 5 | Yes. A bool in a slot is already 0/1, so normalize is the identity there | S3a / S4 |
| 7 | Render/print fallbacks | `conv_tag` `string.c:494`, `:695`, `:733` (the tag is read eagerly; `conv_tag` falls back to it for every compound static kind, not only ANY); `main.c:922` (the `VELO_LT_ANY` arm of `print_lang_value`, which the checker rejects for an entry return); `bench_lang_eval.c:214` (an int result in the harness) | 5 | Yes, mostly: pass the static kind and read the tag lazily, only in a genuine cell arm; main.c's arm is unreachable on the checked path; bench's result is a static int | string.c S3a; main.c, bench S3d (DONE) |
| 8 | `@extern` handle tests | `lang_value_owner_k` `vm.c:1301`, deepcopy `:1805`, CoW `:2299`, pointee read `vm_ops_call.inc:307` | 4 | The compiler stamps an extern struct ANY (`slot.h`), so it is a cell; `struct_is_extern` makes it static at the site | S3a |
| 9 | Native-call overloads and defensive floors | `class_apply` `native.c:950` (str vs char); `nat_join` `:1016`, `:1017`, `:1033` | 4 | Yes: `native_arg_kinds`, and the static arg type (`List[str]`) at the call site for `:1033`, which is exactly the no-stamp path | S3a |
| 10 | Debug-only store checks (`#ifndef NDEBUG`) | `slot.c:211`, `:215`; `list.c:315`; `struct.c:434` | 4 | They check the tag against the stamp, so they ARE the teeth | S4: a Debug shadow-kind lane (§R3) |
| 11 | Untyped-copy fallbacks (`type == NULL`) | deepcopy `vm.c:1832`; conduit test `:2078`, `:2079` | 3 | 2078/2079: yes (thread the type). 1832 has two intentional entries (its comment): `lang_vm_child_run` passes NULL for an error-union result that `lang_eu_classify` calls is_err (threadable: the error type), and a struct field whose `layout->ftypes[i]` is NULL (an untyped `ast` layout, a type parameter inside a tuple's position vector), which stays a cell read under DEC-72-R3 (b) | 2078/2079 S3d (DONE); 1832 narrowed by S3d (DONE), stays |

**Totals (113).** 74 retire with no layout change: rows 2, 3, 6, 7, 8
and 9, four of row 5, six of row 4, and `:2078`/`:2079` of row 11. Three of
row 5 retire INTO 1725's predicate, so they stop being separate reads. 32
are the macro bridge, which reads untyped-layout cells (DEC-72-R3). 2 are a
CELL's own discriminant (`vm.c:1725`, and `vm.c:1832` for an untyped-layout
field); they become reads of the cell's tag field, never of a uniform slot
tag (§3's remove/keep line, unchanged). 1 is the debugger's "defined" term
(DEC-72-R4). 4 are Debug-only teeth.

**S3a outcome (gitea #72 S3a, 2026-10-16): 113 -> 74, 39 retired.** Every
row-3 tensor read (21: an int operand is `.as.i`, an Array `.as.array`, the
"internal: non-Array" belts test the pointer for NULL, a slice step's
presence was already the opcode arg); row 5's `vm_ops_call.inc:106` (the
baked `native_arg_kinds`), `vm.c:1532` (the error-union arm now recurses on
the ok half's static type behind `lang_value_is_struct`, so the compound set
is one list), `vm.c:5485` (`lang_result_is_socket`, the static return type);
row 6's `array.c` pair (the stored value's static kind rides
`VELO_STORE_ARG` on SET_INDEX for an Array base and on TENSOR_INDEX_SET) and
`dict.c`'s pair (`velo_lang_dict_key_kind_ok` asks the container's stamp);
row 7's `string.c` three (`conv_tag` is total over static kinds); all four of
row 8 (`velo_lang_type_is_extern_handle`, one copy shared with
`velo_lang_slot_kind_of_type`; EXTERN_VIEW tests the NULL handle); all four
of row 9 (`nat_arg_is`). **Three deviations from the plan.** (1)
`value.h:298` (`velo_lang_normalize_bool`) STAYS: its callers include S3b's
`==`/`in` sites and the keyed codec, and with 8-byte slots it is the identity
(S4). (2) `conv_tag` keeps ONE lazy read, in its cell arm (ANY/VAR/error
union), where the tag is real data: 3 sites became 1. (3) `vm.c:2259`
(`result_holder_adopt`) asks WHICH HOLDER the future owns
(`velo_lang_socket_future_holds_moved`, over a new
`velo_future_owned_storage_is`), not a static kind: AWAIT, SELECT_TRY and
CHAN_ASK carry no result type, and the holder is exactly what the move left.
**One DESIGNED change (review):** the checker admits a BOOL tensor int
operand (bool-is-int). The old INT-else-0 test read `m[True, 2]` as row 0,
`Array[F32](True)` as length 0 and faulted on `sum(axis=True)`; native read
1 every time. The compiler now B2I-converts such an operand
(`compile_tensor_int`), so `.as.i` is sound and the VM agrees with native
(case `array_bool_operands_widened_store`). The corpus has no such operand:
it stays VM-output-identical; `--dump-bytecode` differs only in the
`VELO_STORE_ARG` bits of SET_INDEX (Array base) and TENSOR_INDEX_SET.

**S3b outcome (gitea #72 S3b, 2026-10-16): 74 -> 51, all 23 of row 2
retired, no deviation.** Container `==` (EQ_VALUE) walks an EQUALITY
DESCRIPTOR: render.h's `velo_lang_render_desc_t` shape built at compile
time by `eq_desc_of` (compiler.c) from the operands' one type (the checker
admits `==` only between two of the same `value_eq_ok` type), with every
generic `[T]` level resolved through the specialization (`cc_resolve_tvar`;
a clone's `List[T]` keeps its VAR element otherwise). It rides a new chunk
table, `eq_descs` (`VELO_EQ_VALUE_ARG(offset, negate)`), NOT `print_types`:
an `==` inside a `print()` argument would split the argument run OP_PRINT
reads (the first draft did exactly that and segfaulted the render). A level
left unresolved reads the enclosing container's STAMP (`eq_kind_of`); the
corpus never takes that edge. Scalars compare by static kind in one helper
(`eq_scalar`): int-like exact (the `[2**53]` trap), a float on either side
widens (DEC-548-3), NaN unequal, str/bytes by bytes; a bool's payload is
`.as.b` by kind. `in`'s list arm compares against the KEY's static kind,
packed into OP_IN's arg (`VELO_IN_ARG(flag, key kind, container kind)`),
and `velo_lang_list_scalar_contains` takes it as a parameter; the
element-wise floor reads each slot's stamp, and in a checked program only
the `[]` literal's `any` stamp (an empty list) reaches it. `in_container_tag`
lost its tag fallback: the compiler now refuses an unrecorded container
kind ("no typed opcode"), as the typed arithmetic does. `normalize_bool`
(value.h) is unchanged and still S4's. Corpus (5688 files: every `@case`,
examples incl. import dirs, apps-velo, modules, bench): VM output
identical, `--emit-c` identical, `--dump-bytecode` differs only in
EQ_VALUE's and IN's args. Pins: `eq_by_static_kind`,
`in_by_static_key_kind` (codegen parity); each planted wrong kind is caught.

**S3c outcome (gitea #72 S3c, 2026-10-16): 51 -> 45, row 4.** The
"defined" term (`:6044`) asks a per-frame WRITTEN bitmap (DEC-72-R4 (a)):
one bit per local, set by OP_STORE, carved in FRONT of the locals in the
same arena block (`frame_locals_alloc`), so STORE reaches its word from
`locals` alone (`frame_written_word`). A parameter or capture (row 0) is
written by the caller and needs no bit. `velo_lang_debug_local_kind`
answers NONE for an unwritten slot, else the tag the slot's STATIC kind
fixes (`velo_lang_slot_bare_tag`, slot.c: the one kind-to-tag map, which
`velo_lang_slot_admits` now reads too), with a struct slot's null payload
as None. The five value readers (int/float/bool/str/array stats) ask that
kind instead of the tag. **One deviation:** the kind keeps ONE read, in its
cell arm (a sum/protocol/error-union/ANY slot, and a slot the checker
records no type on: a comprehension binder, a `select` capture), where the
tag is the value's own data, as `conv_tag`'s did in S3a: 7 sites became 1.
The same arm serves a name REBOUND at another kind (the VM accepts one,
native declines it): the row keeps its first binding's type, so
`local_define` marks it (`velo_local_entry_t.mixed_kinds`) and the kind is
the value's (review finding: reading such an int slot by its first `str`
type segfaulted the string reader; pin
`test_debug_a_local_rebound_at_another_kind_reads_its_value`, and dropping
the mark segfaults it).
**One designed change:** a local bound to None inside a loop body is now
"defined" on the next turn (the old term asked "the slot is not None").
STORE cost, Release, loaded box (load ~15), 5 interleaved runs:
`hot_int` 805 -> 818 ms median (+1.6%), `hot_float` 976 -> 967 ms (noise),
so the bit is unconditional; the S4 spike re-measures it on an idle box
and moves it to a debug-session STORE variant if it shows. Pins:
`test_debug_a_local_bound_to_none_in_a_loop_is_defined` (new; the old term
fails it, and its sum local pins the cell arm) and the existing back-edge
case. Each of six planted faults fails a debugger test: the old term,
STORE setting no bit, no null-payload arm, a wrong static kind, a kind
that ignores the bitmap, and a cell arm answering NONE.

**S3d outcome (gitea #72 S3d, 2026-10-16): 45 -> 41, rows 7 and 11.**
`main.c`'s `print_lang_value` lost its runtime-tag default arm: the checker
admits only a by-value scalar entry result (an error union reports its ok
half), every CLI run is checked, so any other static kind is now refused
loudly by its kind. `bench_lang_eval.c` asks `velo_lang_vm_run` for main's
static result kind (int, enum or char is `.as.i`). In
`lang_value_deepcopy`, the conduit test reads the `vk` already taken (for
a NULL type it IS the cell's tag), so `:2078`/`:2079` are no second read.
`:1832` is narrowed to one entry: `lang_vm_child_run` now hands the
error-union TYPE itself, and deepcopy's new ERRUNION arm classifies it by
`lang_eu_classify` (row 5's predicate): a struct-shaped value takes the
struct arm, any other ok value recurses by the ok type. Only the
untyped-layout field (DEC-72-R3 (b)) still reaches the tag read.
Equivalent by construction for the child result (the old NULL path read
the same STRUCT tag). One reachability note: a CHAN_ASK reply or channel
element typed as an error union would also take the arm, where it used to
copy by value; the checker admits neither today. Plants: dropping the
ERRUNION arm is a heap-use-after-free under ASan on an awaited failing
child (VM probe); a wrong bench result kind prints 26 VM/native result
mismatches. The `main.c` arm and the untyped-layout conduit test have no
reachable input (that is the point), so no plant can bite.

**Gate gap (DEC-72-R5), CLOSED by S3a.** The gate scans a fixed list. `list.c`, `slot.c`,
`struct.c`, `ast_roundtrip.c` and `include/velo/lang/value.h` read the
tag (through the macro), but are not on it, so a bare read there would pass.
A hand sweep of every file holding `velo_lang_value_t` found no bare
read today. The only hits were `compiler.c` (exit/cancel-plan
obligations) and `typecheck_macro.c` (`TY_*` kinds), both other structs.

**Tests.** About 67 value `.kind` reads remain across 8 test files:
`tests/unit/test_lang_{vm,eval,astvalue,parity}.c` (about 22/9/8/2;
`test_lang_vm.c:3036`'s `rows[r].kind` is not a value), plus
`tests/integration/test_lang_astexport.c` (~16),
`tests/unit/lang_codegen_harness.c` (6),
`tests/unit/test_lang_codegen_entry_extern_eval.c` (~4) and
`tests/unit/test_lang_codegen_bytes_async_tls.c:4193` (1). S5 touches every
one.

## R2. S5-S8 (storage): done by the #412 family

| Old slice | Status | Landed by | What is left |
|---|---|---|---|
| S5 list | DONE | #412 S3a `b039ec4f` (accessors + stamps), S3b `cf1cefa9` (tuple kind descriptors), S3c-1 `4d48fbc9` (shared codec `slot.h` + list core), S3c-2 `dee59a51` (the flip: `velo_list_i64 body`) | An unconstrained `[]` and an ANY element are cells: real data, the C backend's cgproto. Nothing else. |
| S6 dict | DONE | #412 S1 `67495d28` (keyed index over 8-byte slots), S2a `59538f4e`, S2b `f07c37fc` (value column = slots, cells for sum/ANY) | Nothing. The str-key record follow-up is #533 §3.9, not boxing. |
| S7 set | DONE | #412 S1 `67495d28` (struct-keyed sets on `cgkeyed.h` over `velo_list_i64`), S2a `59538f4e` (int-keyed) | Nothing. |
| S8 struct | DONE | #560 S1 `e211746b` … S3 `7c447e52` (`slots[]`, inline cells), S4 `23814677` (arena), S6 `62095f3b` (memcpy crossings) | Nothing for storage. `CALL_METHOD`'s by-name method scan is not boxing (#560 §5.1 item 5). |
| (str, not in the old ladder) | DONE | #533 S2 `be1ed6cd` (embeds `velo_cgstr`), S4 `8a9061ac` (one allocation, interned literals) | Nothing for boxing. |
| (closure captures) | OPEN, elsewhere | #567 (S0 `3f934e8a` landed; S1+ make the env a #560 layout with `slots[]`) | `closure.h:26`'s 16-B capture goes with #567, not here. |

**What changed in the argument.** In 2026-09, DEC-72-4 rated (4a), the
container de-box, as "the bulk of the work", and that is why DEC-72-5
said HOLD. #412 did that bulk for convergence reasons and measured the win:
`l8` 134 -> 72 MB, `struct_slots_1m` 103 -> 49 MB, 500k strings
118.8 -> 67.6 MB. The old S3, "decouple the operand slot from the container
element", is DONE as a side effect. The box/unbox boundary it asked for IS
the slot codec (`velo_lang_slot_load`/`_store`), and every container
access already crosses it once.

## R3. Re-scoped S3, S4 and S9

**S3 (was: introduce the boundary): what remains is retiring reads, not
building a boundary.** Split by row of §R1. Each sub-slice reads a static
kind the compiler already has (a node's `rtype`, `native_arg_kinds`, a
container stamp, `chunk->locals[i].type`, `param_types`, `ret_kind`), and
the bytecode carries it in an opcode arg or a side table, the way
`VELO_DICT_ARG` packs a kind today. Corpus-identical by construction.

- **S3a, static-fixable singletons** (rows 3, 5 minus 1725, 6, 8, 9,
  and row 7's `string.c`): 41 reads.
- **S3b (DONE, §R1 "S3b outcome"), structural equality and membership by
  static descriptor** (row 2, 23 reads). `value_equal` and `list_contains` become a walk of
  the static type over slots, in render.h's shape (`velo_lang_render_desc_t`,
  #547 S1 `f85068a4`). One `eq` walker over slots could also serve
  `codegen_eq.c`'s rule: a K4 convergence (`docs/convergence-root-cause-design.md`),
  but sharing it is optional for #72.
- **S3c, debugger** (row 4): read by `chunk->locals[i].type`. A temporary
  has no type and is shown untyped. The "defined" term (`vm.c:6044`) needs
  DEC-72-R4.
- **S3d, untyped fallbacks** (row 11, plus row 7's `main.c`/bench): thread
  the static type into the conduit test (`:2078`/`:2079`) and the error type
  at `lang_vm_child_run` (narrowing `vm.c:1832`), and make the checker-rejected
  ANY print arm (`main.c:922`) and the bench harness read static kinds. Under
  DEC-72-R3 (b), 1832's untyped-layout entry stays a cell-tag read. The
  checker-less compile is still alive (17 mentions in `compiler.c`),
  including the macro sub-VM.
- **S3e, macro bridge** (row 1, 32 reads): DEC-72-R3.

**S4 (was: de-box scalars), now THE flip.** The operand stack, locals and
consts become `int64_t` slots through the ONE codec (`slot.h`), so a
container LOAD/STORE becomes an 8-byte copy for every bare kind. What
the compiler must know is the static kind of every value it pushes. It has
that per AST node (`rtype`, the #323 contract, `docs/lang/resolved-ast.md`,
enforced by `ast_verify`). It does not yet have it per bytecode stack
position. Opcodes are type-specialized, but kind-agnostic stack movers
(LOAD/STORE of temporaries with NULL `type`, DUP/POP/SWAP, CALL args,
RETURN, GEN yield, spawn arguments (the child's param copies), `select`
arm bindings, channel and future results) never needed a kind,
because the tag rode along. S4's real work:

1. **A per-slot static kind, everywhere a value is MOVED**, not only
   where it is operated on: type every compiler temporary
   (`velo_local_entry_t.type`, NULL today), and give the consts pool a
   kinds column.
2. **A bytecode-side contract like #323's**: a Debug walker
   (the `include/velo/lang/vm_ops_*.spec` rows declare pops/pushes in
   VALUES, some arities VAR, so under DEC-72-R2 (b) it also tracks width) that
   abstract-interprets each chunk and proves every consuming opcode's
   kind matches its producer's.
3. **The teeth: a Debug-only SHADOW KIND lane** (`uint8_t` per stack and
   locals slot, written at every push from the static kind, checked by
   `velo_lang_slot_admits` at every read). This is §R1 row 10's checks
   moved onto the stack. Release carries no lane.
4. **Cell-kinded values on the stack** need DEC-72-R2.
5. **The seams:** the shared PLANS (`exit_plan`, `fault_plan`,
   `capture_plan`, `cancel_plan`) read types, never representations
   (`convergence-root-cause-design.md` §6), so S4 does not touch them.
   `capture_plan`'s per-capture type IS the slot kind #567 needs.
   `render.h` already walks slots, so the VM adapter's
   `render_slot_of_value` (`native.c:290`) becomes the identity.
   `crossing.c` names COPY/MOVE/SHARE per static type: S3a replaces the
   result-copy switch (`vm.c:1532`) with that table, so S4 inherits a
   static answer. The native-call ABI (`native.h:259`), `@extern`
   (`extern_ffi.c`), the macro bridge and the debugger API
   (`velo_lang_debug_local_kind`) are value-typed boundaries. S4 gives
   each a `(slot, kind)` pair or keeps a value view at the boundary,
   decided per API and named in the slice.

**S9 (renumbered S5): drop `.kind`.** After S4 nothing pushes a tagged
value. What blocks deleting the field is: (i) the cell, whose tag is real
data, so it gets its own type (`{int32 tag; obj}`, `velo_cgproto`'s
shape), so DEC-412-S2b-1's "the cell is a `velo_lang_value_t` copy"
ends; (ii) any boundary API S4 kept value-typed; (iii) the ~67 test-side
reads; (iv) the macro bridge, whose reads become cell-tag reads under DEC-72-R3 (b). The gate then becomes
"no reader of a uniform tag exists", and the gate script and its selftest
retire, or narrow to the cell.

## R4. Baseline the slices must beat (measured 2026-10-16)

Release build of `338ec36c` (`build-rel/`, `velo --quiet`), 32-thread
desktop, other lanes running (load avg ~13). Every run was caged
(`systemd-run --user --scope -p MemoryMax=4G -p MemorySwapMax=0`) and
timed with `/usr/bin/time` (wall clock, max RSS). There is no bench rung
(CLAUDE.md), so these are hand numbers to re-take on an idle box. Probes
live in `/var/tmp/velo-scratch/probe-72r/` and are not checked in.
S4 turns them into `bench_*` / `tests/rss/` rows (the spike deferred this;
see "S4-spike measured").

| Probe | What | 3 runs | Note |
|---|---|---|---|
| `sizeof(velo_lang_value_t)` | operand stack / locals / consts slot | 16 B | `VELO_VM_STACK_INIT` 64, so 1 KiB per VM task before growth (`vm.c:218`, `:1241`) |
| `hot_int` | `while i < 20M: s = (s + i*3) % 1000003` | 0.80 / 0.80 / 0.81 s | 40 ns/iter, RSS 10 MB. An earlier set under load ~18: 0.83-1.17 s |
| `hot_float` | float recurrence + compare + accumulate, 20M | 0.98 / 0.98 / 0.99 s | 49 ns/iter |
| `d_900k` | `walk(n, a: int, b: float)` with 7 scalar locals, 900k deep | 149.8 / 150.2 / 150.1 MB, 0.98-1.19 s | (150 - 10) MB / 900k ≈ 155 B per frame. 7 locals × 16 B = 112 B of it, so 8-byte slots save ≥ 56 B (≥ 36%) |
| `f_10000` / `f_50000` | N children each parked in `time.sleep(1)` inside one Domain | 80.2 / 81.3 / 80.3 MB; 362.0 / 362.7 / 362.4 MB | ≈ 7.0 KB per live child. The 1 KiB stack is 15% of it; 8-byte slots save 512 B (≈ 7%). 100k children are refused (registry full) |

**What this says about the win.** Memory: real for frame-heavy recursion
(about a third), small per task (7%). The heap, where the large wins were,
is already done (§R2). Time: unknown. The hot loops already run
type-specialized opcodes, so S4 saves 8 B of copy per push and pop, plus
the tag write. That could be anywhere from a few percent to ~20%.
**DEC-72-R1 makes S4 a measured spike before a commitment.**

### S4-spike measured (2026-10-16)

**Verdict: DEC-72-R1's time leg PASSES by a wide margin, so S4 is
unblocked (it re-takes these probes on its own branch before it lands).**
`hot_int` -35.1% and `hot_float` -46.4% wall clock (threshold 15%).

**The prototype** (local branch `spike-proto`, `7a1bbfb5` on `a1173aed`;
never for master). It adds a second, small dispatch loop, `spike_run` in
`vm.c`. That loop runs a SCALAR-ONLY chunk on an operand stack and locals of
`spike_slot_t`, with consts pre-converted to an 8-byte table. A chunk is
scalar-only when every const, param, local and the return are
int/float/bool/None, and every opcode is in `spike_op_ok`: the scalar ops,
LOAD/STORE/CONST/POP/DUP, jumps, SCOPE_MARK/REWIND, CALL to a scalar-only
callee, RETURN/HALT, and PRINT to the stream. The loop is entered from the
CALL arm and from a pc-0 entry frame. Its per-instruction work mirrors the
main loop's: the headroom test, the end-of-chunk test, the macro-fuel test,
one `switch`, and STORE's written-bitmap OR. It converts at entry and exit
only. Three Release builds of the one source (`-DVELO_TENSOR_ACCEL=OFF`,
switch dispatcher, `-j4`):

- **base**: master `a1173aed`, untouched.
- **spike**: `spike_slot_t` is an 8-byte union. It is built with
  `-DVELO_SPIKE_HALF_STACK=1` (initial operand stack 32 x 16 B = 512 B, the
  byte size of S4's 64 x 8 B) so the fan-out probe sees S4's per-task stack.
  Nothing else reads that knob.
- **wide (the CONTROL)**: `-DVELO_SPIKE_WIDE=1`, the SAME `spike_run` with
  `spike_slot_t = velo_lang_value_t`, so every push writes the tag as the
  main loop does. Base vs wide is the cost of the giant dispatch function.
  Wide vs spike is the slot width alone.

Each build's output was byte-identical to base on all four probes (`5490`,
`9999384413.571087`, `900003`, and an empty line for `f_10000`). gdb
confirmed that both spike builds enter `spike_run`.

**Method.** The probes are §R4's (`/var/tmp/velo-scratch/probe-72r/`). Each
round ran base, spike and wide back to back per probe, for 9 rounds. Every
run was caged (`systemd-run --user --scope -p MemoryMax=4G -p
MemorySwapMax=0`) and measured with `/usr/bin/time -f "%e %M"`. The
1-minute load was read before each probe's triple and the triple waited
while it exceeded 4. On the 32-thread desktop the load read before each triple was 1.69-2.6
(one `f_10000` triple at 3.83). That is not R1's "idle box" (the other
lanes were running); it substitutes 9 interleaved paired rounds for R1's
median of 3, and the worst paired round still clears the threshold twice
over. `perf` is unavailable
(`perf_event_paranoid` = 4), so there are no cycle or instruction counts.
Wall clock has 10 ms resolution.

| Probe | base (median [range]) | spike | wide (control) | spike vs base (paired median [range]) | spike vs wide |
|---|---|---|---|---|---|
| `hot_int` wall | 0.77 s [0.76-0.78] | 0.50 s [0.49-0.51] | 0.74 s [0.74-0.79] | **-35.1%** [-32.9..-37.2] | -32.4% |
| `hot_float` wall | 0.97 s [0.96-1.70] | 0.52 s [0.51-0.71] | 0.89 s [0.89-1.37] | **-46.4%** [-43.3..-58.2] | -42.2% |
| `d_900k` wall | 1.00 s [0.87-1.27] | 0.63 s [0.58-0.76] | 0.90 s [0.88-1.00] | -38.0% [-14.6..-46.5] | -31.5% |
| `d_900k` max RSS | 157.5 MiB | 102.9 MiB | 157.7 MiB | **-34.7%** (~64 B per frame) | |
| `f_10000` max RSS | 76.4 MiB | 72.0 MiB | 77.0 MiB | **-5.8%** (~460 B per child) | |

**Confidence.** High. The smallest paired saving in 9 rounds is 32.9%
(`hot_int`) and 43.3% (`hot_float`), so a single outlier cannot carry the
verdict. The spreads are tight except for one `hot_float` round (round 9) that
slowed all three builds (base 1.70 s, wide 1.37 s, spike 0.71 s), although
the 1-minute load read before it was the lowest of the run (1.69). It was a
transient the load gate cannot see, and the paired comparison absorbs it.
`d_900k`'s wall clock is noisy (paired range -14.6..-46.5%) and is not a
verdict input. The control rules out the obvious
confound. The same small loop with 16-byte slots is only 4-10% faster than
base, so about 32-42 percentage points come from the slot width itself. That
fits the code: with the source unchanged, `spike_run` is 935 instructions
narrow and 1431 wide, because every push in the wide build is a 16-byte
store plus the tag. The memory numbers match §R4's projection: 56 B of
locals per frame projected, ~64 B measured (the bitmap prefix shrinks too),
and 512 B per child projected, ~460 B measured.

**What a full S4 adds or loses beyond the prototype.** None of these
threatens a margin this wide, but each should be re-measured at the S4
landing:

- **Loses (costs the prototype skipped).** Boundary conversions at
  `native.h`, `@extern`, the macro bridge and the debugger. The prototype
  converts only at chunk entry and exit. Two-slot WIDE cells (DEC-72-R2 (b))
  make some movers width-aware, which costs non-scalar chunks, not these
  loops. The Debug shadow-kind lane is Debug only and costs Release nothing.
- **Adds.** Every chunk gets the narrow stack, not only scalar-only ones.
  A container LOAD/STORE becomes an 8-byte copy through `slot.h`, with no
  `value <-> slot` codec at the boundary. The main loop's other arms shrink
  too, so the giant function's register pressure should drop (the base vs
  wide gap of 4-10% is that function's cost today).
- **Unknown.** Whether the gain holds in the ~150-arm main loop as it does
  in a loop admitting 37 opcodes. The control says the width effect is independent of loop size
  here. S4 should re-take these four probes on its own branch, against this
  table, before it lands.

**Reproducibility.** The prototype (a local branch in a lane clone), the
probes (`probe-72r/`) and the harness (`notes/72spike-bench/run.sh`,
`analyze.py`) are scratch-only and will be garbage-collected; the probe
sources are §R4's table, and S4 re-creates them as checked-in rows.

**Probes as checked-in rows: deferred to S4.** There is no timing gate (no
bench rung), so `hot_int`/`hot_float` can only become `bench_lang_eval`
kernels, which report and never gate. `d_900k` and `f_10000` fit
`scoped_pools_rss` (`tests/rss/` + `tools/rss_pin.sh`), but a ceiling taken
now would be re-pinned by S4 at once. S4 adds both: a `tests/rss/`
frame-depth row and a fan-out row at its new ceilings, plus the two hot
loops as `bench_lang_eval` kernels.

## R5. Slice plan (one lane each)

Every slice is corpus-identical (VM stdout and exit, plus `--emit-c`, over
the full corpus the #560 slices used: examples incl. import dirs,
apps-velo, modules, bench, every `@case`), until a slice states
a designed change, and none here does. Each reports the §R1 count and its
expected delta as a pin.

| Slice | Content | Reads retired | Model | Why that model |
|---|---|---|---|---|
| S3-gate | Add `list.c`, `slot.c`, `struct.c`, `ast_roundtrip.c`, `value.h` to the gate list; teeth = a planted bare read in each | 0 (hygiene) | Opus (fold into S3a) | Mechanical |
| S3a (DONE) | Static-fixable singletons: tensor slice-bound presence + int/Array guards; result kinds through 1725's predicate + the static ok-half kind; IoError arg kind; `@extern` via `struct_is_extern`; native overloads via `native_arg_kinds` / static arg types; dict key_ok / array coercion by static kind; `conv_tag` by static kind with a lazy cell arm; widen the gate file list (DEC-72-R5) and pin the count | 41 planned, **39 landed** (113 -> 74; `normalize_bool` left to S4, `conv_tag`'s cell arm keeps 1; §R1 "S3a outcome") | Opus | Each read is replaced by a kind the compiler already computes; parity + plants per site |
| S3b (DONE) | `==` / `in` by static descriptor over slots: EQ_VALUE walks a compile-time equality descriptor (`eq_descs`), OP_IN packs the key's static kind | 23, **landed** (74 -> 51; §R1 "S3b outcome") | Opus | One walker with a clear oracle (the C backend's `codegen_eq.c`); exact-int vs double is the known trap (the `[2**53]` pin exists) |
| S3c (DONE) | Debugger reads by `locals[i].type`; the "defined" bit per DEC-72-R4 | 6-7, **6 landed** (51 -> 45; the cell arm keeps 1; §R1 "S3c outcome") | Opus | DAP tests pin it; no VM semantics change |
| S3d (DONE) | NULL-type fallbacks closed (thread the type; the checker-rejected ANY print arm and the bench harness read static kinds) | 4 (+ 1832 narrowed), **landed** (45 -> 41; §R1 "S3d outcome") | Opus | Small; each fallback has a named reachability question |
| S3e | Macro bridge per DEC-72-R3: a ruling under (b), a slice under (a) | 0 (b) / up to 32 (a) | Opus | Compile-time only; the bridge has its own round-trip tests (`ast_roundtrip`) |
| **S4-spike (DONE)** | Throwaway-copy prototype: an 8-byte operand stack + locals for scalar-only chunks; measure `hot_int`/`hot_float`/`d_900k`/fan-out against §R4. **Measured: -35% / -46% wall clock, R1 PASSES** (§R4 "S4-spike measured") | 0 | Opus | A measurement, not a landing |
| **S4a-S4c (DONE)** | The kind contract before the flip (§R7): typed movers and the kinds columns, the Debug kind walker, the Debug shadow-kind lane; nine compiler kind disagreements fixed; `UNREACHABLE`; DEC-72-S4-1..5 | 0 (+5 lane oracle reads, Debug: 41 -> 46) | **Fable** | The walker's every-opcode rules and the lane's every-slot check are the invariant S4d rests on |
| **S4d-S4f (DONE)** | The flip, past R1's threshold: 8-byte stack / locals / consts and every arm by its kind (the lane's per-push stamp replaces the tag oracle); cells per DEC-72-R2 (b) (the narrowing rows of §R7 are the unwrap sites); boundary APIs; the `bench_lang_eval` kernels and `tests/rss/` rows; the probes re-taken. **Landed 2026-10-23 (§R7 "S4d-S4f: the outcome"): -32.1% / -34.4% wall, -34.3% / -5.4% RSS; 35 plants, 34 caught; two checker holes + two review-found VM misreads fixed** | the remaining stack-side reads | **Fable (the one Fable lane)** | Soundness-critical, see below |
| **S5 (was S9) (DONE)** | Drop `.kind`; the cell gets its own `{tag, obj}` type; ~67 test reads migrate; the gate retires or narrows. **Landed 2026-10-23 (§R8 "S5: the outcome"): 8-byte value, 16-byte cell, the gate narrowed to 45 cell reads, corpus-identical** | all but the cell's (45 -> 45, every one now a cell read) | Opus | Mechanical once S4 holds; the compiler finds every site |

**Why S4 alone is Fable.** A slot read with the wrong kind is not a crash.
A float's IEEE bits read as an int, or a cell pointer read as a struct, is
a WRONG VALUE: the silent VM/native divergence the memory calls the
costliest defect class. ASan does not see it, and parity sees it only
when the corpus has the shape. The work is a whole-VM invariant (every
mover, every boundary) that a contained diff cannot show, and the shadow
lane and walker must be designed so that they bite (planted). Every other
slice replaces one read with one already-computed kind and has a local
oracle. Order: S3a, then S3b-S3e in any order (they touch different
files); S4-spike after S3a; S4 after the spike and R1; S5 last.
S3a-S3e pay off even if R1 says stop.

## R6. DEC list (rule each; recommendation attached)

**RULED by the user 2026-10-16: every recommendation below**, as written:
R1 (b) with the stated time threshold, R2 (b), R3 (b) with (a) filed as its
own issue, R4 (a), R5 yes (landed in S3a), R6 S2 CLOSED by #560 S3.

- **DEC-72-R1: is S4 worth landing?** (a) Land S4 after S3*. (b) Spike
  first, and land only if a threshold is met. (c) Stop after S3* and keep
  the 16-B stack as documented residue. *Recommend (b), with the TIME leg
  as the decision: ≥ 15% wall clock on `hot_int` or `hot_float`, Release,
  idle box, median of 3. The memory leg is expected to pass: §R4 projects
  about 36% of frame memory on `d_900k`, but that is a synthetic recursion
  built to expose frame size, so alone it does not justify the Fable lane.
  If the time leg fails, (c) applies unless a realistic workload (a bench or
  apps-velo program's peak RSS) also shows ≥ 25%. Under (c), #72 closes at
  S3e with the 16-B stack named as residue.*
- **DEC-72-R2: how a cell-kinded value (error union with a non-struct ok
  half, ANY, an `@extern` handle) rides an 8-byte stack.** (a) A pointer to
  a cell minted in a frame or task arena, so every value is one slot and
  stack-to-container is a plain copy. This adds a mint per such value and
  a cell LIFETIME across RETURN/AWAIT. (b) A static two-slot WIDE value
  `{tag, obj}` for cell kinds only, native's by-value
  `velo_cgproto`/`velo_cgeu` temps. The compiler knows the width
  statically; container stores keep minting cells as today; the cost is
  width-aware stack movers. (c) Sums and protocols as the bare struct
  pointer (the variant is `layout->decl`), with cells only for error
  unions with a non-struct ok half and ANY. *Recommend (b), with (c)'s
  observation as an optimization inside it. (b) adds no allocation and no
  new lifetime (the defect class #560 S6's plants hit), and it mirrors
  native one-for-one, so parity reasoning stays "the VM slot holds what
  the C temp holds".*
- **DEC-72-R3: the macro bridge (32 reads).** The bridge's `ast` structs
  use UNTYPED layouts: every field is an ANY cell
  (`velo_lang_struct_layouts_intern_untyped`, `struct.h:148`), because
  under `--ast-roundtrip` the `ast` decls' field `rtype`s may already be
  freed (#560 S1 finding). So today (superseded by §R10, gitea #635:
  the layouts are typed) these reads are cell discriminants,
  and they are correct. (a) Type the bridge: intern the `ast` layouts from
  types that outlive the round-trip, and read fields by `kinds[]`. (b) Keep
  the untyped layouts as documented residue: the cells are real data, the
  bridge is compile-time only, and it never reaches a backend as code.
  *Recommend (b) for #72, so S3e is only a ruling, and file (a) as its own
  issue so the residue is tracked, not just named. (a) is a macro-layer
  change with its own lifetime question, and it buys nothing at run time.
  With (b), S5 keeps these reads as reads of the cell's tag field.*
- **DEC-72-R4: the debugger's "is this local defined" term (`vm.c:6044`).**
  It tests "slot is not None", which an 8-byte int slot cannot say.
  (a) A per-frame written bitmap set by STORE. The debugger stops by
  BREAK patching and has no per-STORE hook today, so this is one bit-OR per
  STORE; if the spike measures that cost, the bitmap goes in a STORE variant
  compiled only for a debug session. (b) Drop the term and answer
  from `first_defined_at` plus a back-edge rule. (c) Answer "defined" for
  every slot past `first_defined_at`. *Recommend (a). The term exists for
  a measured loop-back-edge bug (the comment above `vm.c:6044`), and (b)
  re-derives control flow the bitmap observes directly.*
- **DEC-72-R5: widen the gate's file list now.** *Recommend yes, in S3a
  (§R1 "Gate gap").*
- **DEC-72-R6: S2 (erased-generic residue).** *Recommend: rule it CLOSED
  by #560 S3. A generic reached behind a protocol copies by the object's
  layout, not the static type at the use site (`vm.c:1832`'s doc). The
  remaining NULL-type fallbacks are S3d's.*

**Standing DECs.** DEC-72-2 (an 8-byte opcode-typed slot, cells for real
discriminants), DEC-72-6 (the gate) and DEC-72-7 (parity + ASan + a
`_Static_assert` per slice) still hold. DEC-72-1/-4/-5 are superseded by
§R2 once DEC-72-R1 is ruled. DEC-72-3's line is unchanged and is §R1's "stays (cell)".

## R7. S4 slicing (the plan, written before the code; 2026-10-22)

**The order is forced by the mitigation, not by convenience: the walker
and the lane must exist and BITE before any slot changes width.** Each
sub-commit lands on a green tree and is corpus-identical (no runtime
behaviour changes until S4d).

| Sub | Content | Proof it bites |
|---|---|---|
| **S4a** | A static kind on every mover the COMPILER owns: every `local_temp` is typed (`velo_local_entry_t` gains `kind`, the SLOT kind -- `velo_lang_slot_kind_of_type(type)`, or the VM-only `VELO_VM_KIND_GEN` for a generator-handle temporary, which no `velo_lang_type_t` names); the consts pool gets a parallel `const_kinds` column written by the one `add_const`; a chunk-level RESULT-KIND side table (`rkinds`, sorted `{at, kind}` rows) records the pushed kind at the ~20 emit sites whose kind the opcode does NOT fix (INDEX's element, FOR_ITER's element, AWAIT's result, CALL_METHOD's / CALL_VALUE's / CALL_NATIVE's / EXTERN_CALL's return, the fallible socket/TLS results, FOR_VAL, DICT_GET, LIST_POP, TENSOR_INDEX/PEEK/SUM/MEAN, SELECT_TRY's binding) | S4b reads every column; a wrong one is a walker finding |
| **S4b** | The Debug bytecode-kind WALKER (`vm_kinds.c`): an abstract interpretation of each chunk over a stack of SLOT KINDS and a flow-sensitive locals vector, worklist over the successor graph (fall-through, the TARGET args, FOR_ITER's exit edge, GEN_NEXT's three edges, SELECT_*'s two, CHAN_FOR_NEXT's two, the cancel/close LANDINGS seeded from their park's resume state). Per opcode: the kinds it CONSUMES (checked with the admissibility column, `velo_lang_slot_admits`, extended to the VM-only codes) and the kind it PRODUCES (fixed by the opcode, a chunk table by `arg`, the callee's `param_types`/`ret_kind`, a layout's `kinds[]`, or S4a's `rkinds`). Runs at the end of `velo_lang_compile_program` and `velo_lang_compile_task` in Debug; a finding is printed and ABORTS. Exposed as `velo_lang_vm_kinds_verify` so a unit test can corrupt a column and read the finding in Release too | A unit test that corrupts each column (const kind, temp kind, rkind, a local's row type) and expects the finding; plants per mover class in a scratch copy |
| **S4c** | The Debug SHADOW-KIND LANE: the walker leaves each chunk its per-pc stack map (`kind_map`: the abstract depth and kinds at every reached pc; `NULL` in Release, nothing reads it there); the dispatch loop's top compares, before EVERY instruction, the frame's live operand span against the map (depth equal; each slot's runtime TAG admitted by the map's static kind) and, at LOAD/STORE and a frame's first instruction, the touched locals against their rows (the written bitmap says which). A mismatch prints the chunk, pc, opcode and slot and ABORTS (`VELO_VM_KINDS_LANE=report` counts instead, for the unit pin). Release carries no check | The unit pin (a planted wrong tag counted in report mode); plants per mover class: a VM arm pushing the wrong tag, a wrong CALL/spawn arg, a wrong RETURN / yield / channel / select value -- each caught at the next dispatch |
| S4d | THE FLIP: `velo_lang_value_t *` stack, locals and consts become `int64_t` slots; every arm reads by its opcode's kind (`stack[sp].i`, a pointer cast by kind), a container LOAD/STORE is an 8-byte copy for a bare kind; the lane's oracle (the tag) is gone, so every rewritten push site STAMPS the lane byte it now owns and the loop-top compares the stamp to the map | parity + parity-asan + parity-ubsan on the corpus; the lane; the probes re-taken (§R4) |
| S4e | Cells per DEC-72-R2 (b): a cell-kinded stack value is a two-slot WIDE `{tag, obj}`; width-aware DUP/POP/SWAP/STORE/LOAD/CALL args/RETURN/yield/spawn copies; the walker tracks width | the walker's width column; plants |
| S4f | The boundaries (native.h call ABI, `@extern`, the macro bridge, the debugger API, `render_slot_of_value`), each a named `(slot, kind)` pair or a value view (§R3 item 5); the `bench_lang_eval` kernels and `tests/rss/` rows; the Current state header | the two reviews |

**This lane lands S4a-S4c** (the doc's own stopping point: "walker + shadow
lane + typed temporaries"). S4d-S4f are the next Fable lane; S4d is not
half-landed.

**DEC-72-S4-1: how the lane is written (RULED here by the lane, the
reviewer asked to check it).** §R3 item 3 says "written at every push from
the static kind, checked at every read". Before the flip the lane's content
is the WALKER'S MAP (the static kind the compiler and the walker agree every
slot holds at every pc) and the oracle is the value's TAG, compared at
EVERY dispatch for EVERY live slot -- not only the slot the instruction
reads. That is strictly broader than a per-read check, and it needs no edit
in any of the ~380 push sites (each of which S4d rewrites anyway: the
per-push STAMP becomes necessary only when the tag is gone, and S4d adds it
to the sites it is already rewriting). The map is the same bytes a per-push
lane would hold; only who writes them differs. A per-push stamp written
today from the arm's own idea of its kind would test the arm against the
arm.

**DEC-72-S4-2: the result-kind side table is unconditional, sparse and
sorted.** One `{at, kind}` row per instruction whose pushed kind the opcode
does not fix, appended in emission order (so binary-searchable like
`positions`), 8 bytes a row, a few hundred rows on the largest chunk. A
Debug-only column would make `velo_chunk_t` differ by build type (a trap for
a Release library under a Debug consumer); a per-instruction byte column
would be larger and almost all zeros.

**DEC-72-S4-3: the walker's domain is `velo_vm_kind_t`: a
`velo_lang_type_kind_t` plus two VM-only codes.** `VELO_VM_KIND_GEN` (a
live generator instance: `VELO_LANG_GEN` has no type kind, and it rides a
temporary since gitea #571) and `VELO_VM_KIND_MIXED` (the join of two bare
classes at a merge point, which only a CELL consumer may read -- a bare
read of it is the finding). `VELO_LT_ANY` is top: a checker-less chunk
(every macro sub-VM body, the single-task API) is walked and nothing in it
is checked. Compatibility is the slot codec's admissibility column: equal
bare tag (ENUM/CHAR are INT, TUPLE is LIST, BYTES is STRING), a STRUCT
consumer admits NONE, a cell consumer admits everything. `EQ_REF`/`NE_REF`
consume the REFERENCE class (STRUCT, NONE, SUM, PROTOCOL).

**DEC-72-S4-4: a LOCAL / operand slot of every POINTER kind admits NONE as
its zero (`velo_lang_slot_admits_zero`, one predicate
`velo_lang_slot_bare_admits_none`); container and field stores stay
strict.** The store half of slot.h's load rule "SLOT 0 LOADS AS None for
every POINTER kind": a value-less `mut x: T` stores its kind's zero, a
nullable struct's None was already admitted, and a NULL pointer IS None
after the flip. The cost, named: a None in a non-nullable pointer local (a
list, a str, a func) is not a finding of the walker or the lane -- the
checker forbids it, and under S4d it is a NULL dereference, not a silent
wrong value.

**DEC-72-S4-5: a total match's fall-through is the `UNREACHABLE` opcode.**
The checker's `velo_ast_match_is_total` is a claim the VM never checked; the
new opcode faults if reached (the park-count check's posture: assert the
predicate, then fail loudly) and is the walker's terminal, which keeps a
diverting arm's rebinding out of the join after the match. Native's
fall-through is unreachable for the same matches (codegen_stmt.c); no
backend divergence.

**A note for S4e's width column.** `kind_join` lets a cell kind absorb a
kind it admits (`STRUCT ⊔ SUM = SUM`, `NONE ⊔ SUM = SUM`), so "SUM" at a
merge point means "a cell OR a bare variant arrived here", not "every path
stored a cell". Harmless while a value carries its tag; S4e must not read a
joined cell kind as "two slots wide on every path" -- the narrowing rebinds
are exactly the paths that stored one.

**What the walker cannot prove, named.** (i) A `CALL_METHOD`'s arguments
(dynamic dispatch: the callee is a runtime choice) and a `CALL_VALUE`'s are
consumed as ANY; the LANE checks them at the callee's first instruction
against its parameter rows. (ii) The checker-less path is unchecked. (iii)
`GEN_JUMP_IF_FAILED` is walked as a pass-through and `GEN_NEXT`'s failed
edge goes straight to the guard's target: the flag is set only by that edge
and consumed only by that guard, so the pair is one construct to the walker
(the two edges arrive at different depths, vm_ops_gen.inc's own comment).
(iv) `CHAN_FOR_NEXT` is walked with its following `JUMP_IF_FALSE_BOOL`: the
delivered edge leaves `[chan, elem]`, the closed edge `[]`, and the bool's
value decides which -- the pair is one construct. (v) The lane compares
"admitted by", not "equal to": int/enum/char, list/tuple, str/bytes and
None-into-a-pointer-kind (DEC-72-S4-4) collapse; a MIXED or cell slot is
admitted by the lane unconditionally (the walker alone checks their
consumers); the span is unchecked at a GUARD or LANDING row and in a chunk
whose operand depth reaches 253 (no map: a literal of that many elements).
(vi) The lane's locals check sees LOAD / STORE and a frame's parameters;
an arm that reads a local directly (GEN_NEXT, GEN_COLLECT and CALL through
a loop's hidden `gen_slot`) is checked by neither, and a BREAK-patched
LOAD / STORE skips it (the lane reads the patched opcode). (viii) The
landings are walked at a relative depth, every park sharing a landing
merged to a fixpoint, but their span is unchecked by the lane; a
`mixed_kinds` row inside a defer-on-cancel body has only the walker. (ix)
ANY is top: a checker-less chunk (the macro sub-VM) and an unrecorded type
are unchecked, COUNTED (`velo_lang_vm_kinds_unchecked`, printed per
program under `VELO_VM_KINDS=stats`) but not budgeted -- a budget pin is
S4d's to add once the corpus count is stable. (x) The narrowing rows are
not proved dominated by their tests statically; the lane checks them at
run time. (xi) `UNREACHABLE` is VM-only: native's total-match fall-through
is silent (unreachable by the same claim); a native trap is a follow-up. (vii) The lane runs at
the loop top: under the computed-goto dispatcher a Debug build takes
`continue` at every `VM_NEXT` (vm.c) so the check is before every
instruction there too.

**S4a-S4c outcome (2026-10-22).** The walk over the whole corpus (every
unit test's program, `examples/` incl. `imports/`, `apps-velo/`,
`modules/`, `bench/`, every `@case`) found these kind DISAGREEMENTS between
the compiler's static kinds and what the VM actually moved, each hidden by
the tag riding along, each fixed at the compiler (corpus output unchanged):

1. A cell read back BARE with no opcode: the `!` operator's ok value (the
   same slot re-LOADed after the variant tests), a pattern CAPTURE's LOAD
   and a struct pattern's LOAD before GET_FIELD. Now NARROWING ROWS (an
   rkind row on the LOAD; the walker admits the narrowing only on a cell
   slot). **These rows are S4e's unwrap-site list.**
2. A lambda chunk's `ret_type` was its FUNC type (`ret_kind` FUNC); its
   RETURN is checked against the FUNC's `elem` (the return type) now.
3. `native_arg_kinds` and the `append`/`add` COW type were the node's kind,
   not the PUSHED kind: an int the checker widened for a float list arrives
   as a float while the baked kind said int. A disagreement only the walker
   could see -- the natives it reaches (`append`, `add`, the COW) store by
   the container's stamp and never read the baked kind, so no output
   changed and no case pins a wrong value; `pushed_value_kind` is what the
   bake reads now, because S4d's native reads the slot the kind names.
4. `GEN_COLLECT` of a fallible generator pushes `List[T] ! E`, a cell; the
   call site's row says so (it pushed as LIST before).
5. A reassignment that RETYPES an inferred local (`x = 10; x = x / 2`, the
   checker's retypable rule) did not mark the row `mixed_kinds`, because the
   checker stamps the target with its old type; the rebind check reads the
   stored value's type now.
6. A `select` case binding was UNTYPED (the checker binds the name but
   stamps no node): typed from the awaited future's element
   (`select_case_type`), so the arm's STORE and its rkind row are checked.
7. A value-less `mut x: T` stored a NONE into a typed slot -- the one store
   no row admitted. It stores the kind's ZERO now (0 / 0.0 / False, None for
   a pointer or cell kind), and **DEC-72-S4-4**: a LOCAL slot of every
   POINTER kind admits NONE as its zero (`velo_lang_slot_admits_zero`, one
   predicate `velo_lang_slot_bare_admits_none` the walker and the lane
   ask) -- the store half of slot.h's "SLOT 0 LOADS AS None for every
   POINTER kind". A CONTAINER or struct-field store keeps the strict
   `velo_lang_slot_admits` (a None element in a `List[str]` is still a
   Debug abort). The cost: a None in a non-nullable pointer LOCAL is not a
   finding (the checker forbids it; S4d's NULL pointer is the same bits).
8. A total `match` (the checker's `velo_ast_match_is_total`) fell through
   its last arm's failed test into the join after the match, where a
   DIVERTING arm's rebinding still held its pre-match kind -- unreachable,
   but the walker cannot know totality. **DEC-72-S4-5**: the compiler emits
   the new `UNREACHABLE` opcode there (faults if reached, the loud belt
   under the checker's claim), the walker's terminal. Opcode count 150 ->
   151, BREAK 149 -> 150.
9. The comprehension binder had no type (the checker records its element
   type on no node): its slot kind is derived from the iterable
   (`iter_elem_kind`, the VM twin of codegen's `binding_ctype`), as is
   FOR_ITER's element row.
10. **A LIVE VM/NATIVE DIVERGENCE** (the soundness review's probe, found by
    the DICT_GET rule once it consumed the default at the result's kind):
    `d.get("b", 2)` on a `Dict[str, float]` taking the MISSING-key path
    handed the int default back un-widened, so `x + 0.5` read the int's
    bits as a double -- the VM printed `0.5`, native `2.5`. The checker now
    `mark_widen`s the default like every other float-slot store; pinned by
    `native_dict_get_int_default_float_missing` (codegen parity) and the
    kinds unit test.
11. Nested structural sub-patterns (a sequence inside a struct pattern, a
    `_`) have no recorded type: their temps and INDEX / GET_FIELD rows were
    ANY, unchecked. Typed from the SUBJECT now: the matched layout's field
    (`layout_for`), a tuple's position, a list's element, a dict's value
    (`pattern_elem_type`).
12. A lambda's unannotated parameters had no type and its chunk no
    `param_types`: typed from the FUNC signature's `elems`, and the chunk's
    `param_types` filled (captures first), so a CALL_VALUE's arguments and
    the lane's pc-0 sweep check them.
13. The timed `TLS_STEP` had no result-kind row (the untimed one did).
14. **(FIXED by gitea #690: the checker now refuses the retype; the walker
    pin became a checker pin.) A LANGUAGE HOLE the shared-landing plant
    exposed:** a `defer` body is checked where it is declared, so `mut x = 1;
    defer: print(x + 1); ... x = x / 2` (the checker's retypable inferred
    local) leaves an `ADD_INT` in the landing that, on a cancel at a park
    after the retype, reads a float's bits as an int on the VM (native
    declines the rebind). The walker reports it (every park sharing the
    landing is merged, `int ⊔ float = MIXED`, a bare read); the checker's
    fix is to refuse retyping a local a declared defer reads. Pinned as a
    walker finding in `test_lang_vm_kinds` until the checker fix lands.

Walker rules that had to be taught by the corpus (not compiler bugs): the
INT/FLOAT_EU_STR natives return a union only for a str argument (no
cross-check); the index / slice / key arms normalise a bool to its int
(`K_INTLIKE`); the landings run at a RELATIVE depth after the body's HALT;
the GEN_NEXT failed edge and CHAN_FOR_NEXT's flag branch are two-shape
GUARD rows (the walk proves both continuations, the lane skips the span
there).

**Plants (mitigation (b)), each in a scratch copy via `tools/teeth_run.sh
-d`, each caught (exit 134 + the named message):** W1 a match subject
temporary typed int (walker), W2 the bool const column claiming int
(walker), W3 an INDEX result row claiming str (walker); L1 ADD_INT pushing
a float, L2 a CALL argument copied as None, L3 RETURN handing back None, L4
a generator yield latched as 0, L5 a spawn argument bound as None, L6 a
select binding pushed as None, L7 a channel receive pushed as 0, L8 an
AWAIT result pushed as None, L9 a native result pushed as None, L10 DUP
copying None, L11 CONST pushing None, L12 STORE writing None (all lane).
Unit pins: `tests/unit/test_lang_vm_kinds.c` (a corrupted const kind, local
row kind, result row and parameter column each a finding; the lane's map
corrupted and the mismatch counted in report mode; the clean program silent).

**Measurements (Release, §R4's probes, master `661897d4` vs this
landing, 3 interleaved rounds, caged, `/usr/bin/time`; load 6.3-7.1 with
other lanes running, so not R1's idle box).** The point of the row is
that S4a-S4c cost Release NOTHING: the walker and the lane exist in Debug
only, and the compiler's new columns are a few bytes per chunk.

| Probe | master (3 runs) | this landing (3 runs) | Note |
|---|---|---|---|
| `hot_int` wall | 0.80 / 0.79 / 0.79 s | 0.80 / 0.78 / 0.79 s | identical |
| `hot_float` wall | 0.98 / 0.97 / 0.98 s | 0.99 / 0.97 / 0.98 s | identical |
| `d_900k` wall, max RSS | 0.96 / 0.95 / 0.91 s, 159.4 MiB | 0.92 / 1.13 / 0.96 s, 160.1 MiB | noise (one 1.13 s outlier under load); RSS equal (+0.4%) |
| `f_10000` wall, max RSS | 0.09 s, 78.8 MiB | 0.09-0.10 s, 79.2 MiB | identical |

The S4d flip re-takes these against §R4's spike table on an idle box
before it lands; the `bench_lang_eval` kernels and the `tests/rss/` rows
(§R4 "Probes as checked-in rows") are S4f's, with the flip's ceilings.

**Corpus identity (master vs this landing, every program with a `main`
in `examples/` incl. `imports/`, `apps-velo/`, `modules/`, `bench/` and
every `@case` of `tests/lang_cases/`: VM stdout + exit, and `--emit-c`):**
5606 programs, 10881 runs byte-identical, ONE run differs --
`native_dict_get_int_default_float_missing`, the designed change of
outcome 10 (master prints `0.5`, this landing `2.5`, which is what native
prints on both). Debug-build Lane and walker: every ctest case green
(230/230, `tools/verify.sh` ALL GREEN) with zero findings.

### S4d-S4f: the flip (the plan, written before the code; 2026-10-22)

**The sub-commits, in order.** Each lands green; 1 is corpus-identical
and is itself the "complete prefix" the brief allows (the width discipline
proved by the walker while every slot is still a 16-byte value); 2 is the
flip proper and cannot be split (the VM must compile).

| Sub | Content | Proof |
|---|---|---|
| **S4d-1 width discipline** (no runtime change) | The WIDTH-AWARE movers are OPCODES (DEC-72-S4-7): `LOAD_W`/`STORE_W`/`POP_W`/`DUP_W`/`RETURN_W`, `WIDEN` (a bare value becomes the `{tag, obj}` pair of a cell kind; `arg` packs the bare kind it reads and the cell kind it makes) and `NARROW` (the pair's payload read back as a bare kind: §R7 item 1's narrowing rows become `LOAD_W` + `NARROW`), `MATCH_TYPE`'s wide flag, `DICT_GET`'s and `AWAIT`'s result kind in `arg`, `CALL_VALUE`'s argument SLOT count, `mcalls[].argslots`, `velo_chunk_t::param_slots` / `ret_wide`. A cell-kinded LOCAL ROW is two rows (its `HI` twin, `VELO_VM_KIND_HI`); a rebind at a kind the row does not mutually admit is a NEW ROW (DEC-72-S4-8; `mixed_kinds` retired). The compiler funnels every value into a typed position through `compile_expr_to(node, target kind)`, which emits the `WIDEN`. The walker's abstract stack is per SLOT (a cell is `[kind, HI]`), `velo_lang_vm_kind_admits` is strict on width (a bare into a cell consumer is "missing WIDEN"; ANY is no longer top but the ANY CELL, so a missing result row is a FINDING, not an unchecked read), and the width-only pseudo-kinds `K_BARE` / `K_WIDE` serve the consumers the lane checks instead (a dynamic call's arguments). The VM gains trivial arms for the new opcodes over `velo_lang_value_t` (`WIDEN`/`NARROW` are the identity on a tagged value). | The walk over the corpus (0 findings, 0 unchecked = the budget pin); corpus-identical (`72s4-ident-v2.sh`); the lane still bites (the 15 plants) |
| **S4d-2 THE FLIP** | `int64_t` operand stack, locals and consts, in the codec's representation (DEC-72-S4-6): an int/enum/char its integer, a bool 0/1, a float its bits (`velo_cg_f64_to_slot`), a str its `velo_cgstr` BODY pointer, every other object its pointer (0 = None), a cell kind the 16-byte `{tag, obj}` pair IN PLACE over two slots (`velo_lang_slot_load_inline` / `_store_inline`, the inline-cell codec) -- so a container LOAD/STORE of a bare kind is the 8-byte copy. Every arm reads by its opcode's kind through one set of push/pop macros (`VM_PUSH_INT` .. `VM_POP_STR`, `VM_PUSH_VALUE(kind, v)` for a boundary value: the codec's Debug-checked bare arm or the pair); argument spans copy `param_slots` slots; `RETURN` carries one or two slots; the yield latch, the child result and the future payload stay value views. THE LANE'S ORACLE becomes the per-push STAMP (DEC-72-S4-9): a `uint8_t` beside every stack and local slot, written by every push macro from the ARM's kind (`VELO_VM_KIND_CELL` + `HI` for a pair), copied by the movers, compared to the walker's map at every loop top and to the rows at LOAD / STORE / pc 0; a boundary value stamps the kind the codec admitted it under. Boundaries (DEC-72-S4-10): the native-call ABI, `@extern`, the macro bridge (`velo_lang_macro_run` args / result), the debugger API and `velo_lang_vm_run`'s result are VALUE VIEWS converted at the edge by a static kind (a native's by `native_arg_kinds` + its row's `ret_kind`, an extern's by the descriptor's ctypes, the others by the entry's param / return types and the local's row); channels keep `velo_lang_chan_pack` by kind; `render_slot_of_value` becomes the identity. | Builds; the lane and the 15 plants + the deferred ones + a WIDTH plant per wide mover; corpus-identical; parity / -asan / -ubsan; LSan |
| **S4d-3 the sweeps and pins** | The plants (b); `test_lang_vm_kinds` pins the stamp lane and the budget; LLP64 (`build-win` + the wine gates) | the ladder |
| **S4f rows + measurements** | `bench_lang_eval` kernels `hot_int` / `hot_float` (report-only); `tests/rss/` rows `frame_depth` (d_900k) / `fan_out` (f_10000) at the new ceilings; the four probes re-taken vs master, 3 interleaved load-gated rounds; the header, §R4/§R5/§R7, NEWS | the two reviews |

**DEC-72-S4-6: the slot representation IS the codec's (slot.h), stack
and container alike.** A str slot is the body pointer, as in a list; the
arms that need the object use `velo_lang_string_of_body` (pointer
arithmetic). A cell on the stack is the inline pair, NOT a pointer to a
minted cell: no allocation, no lifetime, native's by-value `velo_cgproto`
(DEC-72-R2 (b)). `velo_lang_value_t`'s layout (`as` at offset 8, asserted)
is what makes the pair two slots.

**DEC-72-S4-7: width is in the OPCODE, never read from a table on the hot
path.** `LOAD`/`STORE`/`POP`/`DUP`/`RETURN` keep their one-slot meaning and
their cost; the `_W` twins move two. A VAR-arity mover (CALL, SPAWN,
GEN_MAKE, MAKE_*, PRINT, CALL_NATIVE, EXTERN_CALL) walks its operand span
by the static kinds it already carries (the callee's `param_slots`, the
layout's `kinds[]`, `print_types`, `native_arg_kinds`, the descriptor's
ctypes). The one runtime side-table read is `velo_chunk_rkind` at
`SELECT_TRY` (a binary search per select pass; its TARGET arg stays a
target).

**DEC-72-S4-8: a name rebound at a kind its row does not mutually admit
gets a NEW ROW (a fresh slot), the way native has a C variable per (name,
identity) (gitea #31).** `local_get` resolves a name to its NEWEST row, the
checker's own source-order retyping rule (an inferred local is retyped by
assignment, and a use reached by two types is already rejected: "has no
single type here"). The debugger reads every row by its one static kind
and HIDES a row shadowed at the frame's pc; `velo_local_entry_t::
mixed_kinds` and the walker's flow-sensitive local kinds are retired. A
cell row's HI twin is a nameless row of kind `VELO_VM_KIND_HI`.
**Amended (gitea #769): ONE ROW PER (name, class).** A rebind whose newest
row does not admit it first reuses an OLDER row of its own class
(`local_get_class`, the lookup a use resolves through too), so a retype
back to an earlier kind (`v = 4`, `v = "s"`, `v = 3`) writes the int row
again -- native's `cg_alloc_bind` reuse rule. A second row of one class was
read by every later use of that kind, on paths that never wrote it (the
other `if` arm, a `continue` / `break` out of the arm, the next iteration
above it): Debug aborted in the lane, Release read a zero. The debugger's
hidden-row rule follows: the row answering a name is the one with the
latest binding SITE (a `STORE` of it) before the pc, not the newest row.
**Amended again (gitea #774): A BINDING'S KIND IS ITS STAMPED TYPE, and a
CELL row takes only a cell binding.** The checker stamps every plain `=`
target with the type the name is bound at AFTER the store (an annotated
local's declared type; an inferred local's retype the value's own; a None
into a slot that holds None keeps the slot's), and the compiler's ASSIGN
arm and codegen's `binding_ctype` both bind by that stamp. A cell row used
to absorb ANY binding (widening a bare value into it), so `v = 4`,
`v = mk_shape()`, `v = 5` stored the 5 into the sum's row while the int read
resolved to the int row's 4; native kept a `Circle` binding in the sum's
`velo_cgproto` and emitted `->r` on it. A read at None of a row of another
kind is the None constant (a None-typed name holds only None).

**DEC-72-S4-9: the lane after the flip.** The map (the walker's claim)
stays; the oracle is the STAMP lane (the arm's claim), Debug-only, one
byte per slot: a typed arm stamps its own kind, a mover copies the stamp
with the slot, a boundary push stamps the kind the codec's Debug
admissibility check (`slot_store_bare`) just admitted the tagged value
under, a pair stamps `CELL`, `HI`. A disagreement between the arm and the
compiler -- the wrong value an 8-byte slot would carry silently -- is the
abort. An unwritten slot's stamp is 0 (ANY = unchecked), as before.

**DEC-72-S4-10: the boundaries, named.** Value views (a `velo_lang_value_t`
built at the edge from the slot(s) by a static kind, or stored from one):
the native-call ABI (`native.h`, unchanged), `@extern` (`extern_ffi.c`,
unchanged: the arm builds the argument values by the descriptor's ctypes
and the complex-runtime park keeps them in `vm_state_t::extern_args`), the
macro bridge (`velo_lang_macro_run` binds its argument values by the
entry's parameter kinds and `_result` reads the result slots by its return
kind; DEC-72-R3 (b): the `ast` layouts stay untyped cells), the debugger
(`velo_lang_debug_local_*` read the row's slot(s) by the row's kind),
`velo_lang_vm_run` / `velo_lang_vm_exec` (the entry's return kind), the
child result future and the generator yield latch (a value copied by its
static type, as today), channels (`velo_lang_chan_pack` by kind, as today).
`(slot, kind)` pairs: every container and struct-field codec call (already
so), closure captures (already so).

### S4d-S4f: the outcome (landed 2026-10-23, lane-72s4d)

**Sub-commits, plan vs landed.** S4d-1 (the width discipline over 16-byte
values) landed as planned and was corpus-identical. S4d-2 (THE FLIP) landed
as planned in one piece. S4d-3 and S4f landed together (the plants, the rows,
the measurements). The lane's WIP commits were squashed into ONE landing
commit (the S4d-1 prefix has no separately verified tree once the flip's
checker fixes exist; `d2de9ee8` on the lane branch is that prefix for the
record). **The VM is flipped: no 16-byte value is left on the
operand stack, in a frame's locals or in a constant pool.** What stays a
`velo_lang_value_t` is exactly DEC-72-S4-10's list of value views.

**What the plan did not foresee (each a decision, named):**

- **A container ELEMENT is read at the SITE's width, not the container's
  (`vm_push_elem`, vm.c).** A list / dict body stores a cell element as a
  POINTER to its minted cell (list.h), the stack holds a cell INLINE; and a
  literal's runtime stamp may be narrower than its binding's static type
  (`[Circle(1)]` bound to `List[Shape]`). So the reader's width must come
  from the compiler: `INDEX` packs the element's site kind beside the base's
  (`VELO_INDEX_ARG`, bits 8..15), `FOR_ITER` packs the element's WIDTH in
  its top bit (`VELO_FOR_ITER_WIDE`; the target keeps its 24 bits, the kind
  7), `FOR_VAL` packs the value's site kind, `LIST_POP`'s arg IS the site
  kind. Same width, both bare: the slot is copied verbatim and stamped with
  the runtime kind (the lane admits it under the site's). Otherwise the
  value round-trips through the codec at the site's width. The walker
  cross-checks each packed kind against its result row (a disagreement is a
  finding). Keyed bodies (a set element, a dict key) are the stack's bare
  representation and copy verbatim (`vm_push_keyed`).
- **DEC-72-S4-7 amended: the runtime `velo_chunk_rkind` reads are the
  BOUNDARY arms, all cold.** `SELECT_TRY` as planned, plus `CALL_NATIVE`'s
  overload-dependent rows (SAME_NUM, the int()/float() unions, the parking
  rows; a fixed `ret_kind` row never searches), `EXTERN_CALL`, `CHAN_ASK`
  (the reply kind), and the socket / TLS results take fixed kinds or the
  row. No hot container read or scalar op searches a table.
- **`TENSOR_BINOP_SCALAR` carries the scalar's CLASS** (`VELO_TENSOR_SCALAR_
  FLOAT`, bit 1; the op moved to bits 2..): the broadcast scalar is one slot
  whose decoding needs a kind the arg did not have. The fused chain's
  scalars follow the first leaf's dtype class (the compiler widened them).
- **The constant pool is slots** (`int64_t *consts` by `const_kinds[i]`;
  `add_const` stores through the codec, the dump decodes by the column).
- **Boundaries, as landed (DEC-72-S4-10 confirmed):** a native takes
  `velo_lang_value_t` args built from the slots by `native_arg_kinds` and
  pushes by its fixed `ret_kind` or its row; an `@extern` builds its args by
  the descriptor's kinds on EVERY pass (a complex-runtime park keeps the
  operands on the stack and rebuilds the same values on the resume -- the
  job holds its own marshalled copies, so no `vm_state_t::extern_args`
  field was needed); `EXTERN_VIEW` pops a two-slot handle; the macro bridge
  stores each argument by the entry's parameter kind (a cell parameter
  stamps `CELL` + `HI`) and reads the result by the return kind; the
  debugger decodes a row's slot(s) by the row's kind and hides shadowed
  rows; `velo_lang_vm_run`'s result is decoded by the entry's return kind
  (a wide return by `ANY`, a generator's by `STRUCT`); the child future, the
  generator yield latch (`gen_yield[2]`, decoded by `elem_kind`) and
  `velo_lang_chan_pack` stay value views; `PRINT` builds its value array by
  `print_types`; `TLS_STEP` builds its operands by `velo_lang_vm_tls_step_
  shape`, the ONE shape table the walker and the arm share.
- **The lane's reach after the flip, stated plainly.** The stamp oracle
  proves that every arm's CLAIMED kind and width agree with the compiler's
  map; it cannot see a wrong VALUE under a right stamp (a mover copying the
  wrong slot with the right stamp). The S4 plants L2/L5 ("an argument bound
  as None") were of that second class and are re-planted as width shifts
  (below). Value integrity is parity's and the corpus identity's job, as it
  always was; the lane's job is the kind contract.
- **Two checker holes the flip exposed and fixed (both backends identical
  before, the VM width-wrong after):** a PROTOCOL slot's parameters had no
  recorded type (`record_node_type` only ran for struct / enum method
  bodies), so a call through the protocol widened every argument to a cell
  and the implementor's frame read one slot too many -- every HTTP handler
  dispatch; recorded at the protocol pass now (typecheck.c). A synthesized
  dunder CALL (`obj[i] = v` -> `__setitem__`) had no recorded type, so an
  expression statement popped its `-> None` as two slots; `build_dunder_call`
  records every desugar's type now (typecheck_sig.c).
- **`CHAN_FOR_NEXT`'s flag branch is lane-checked** (the one GUARD row with
  a known top: the flag must be stamped bool on both edges), closing the
  S4c review's deferred D3; pinned by `test_lane_checks_chan_for_next_flag`,
  the width check by `test_lane_counts_a_width_mismatch`.
- **NARROW carries the lane's ONE data check (Debug):** the cell's payload
  tag must be admitted by the target kind (the arm's own admissions: an
  `@extern` handle narrowed to STRUCT, None under a pointer kind, the
  int-like bool / int pair). A misplaced NARROW on a boundary cell (a native
  / extern result, an await / select / channel payload) would otherwise be a
  correctly STAMPED wrong value the map and the stamps cannot see
  (soundness review S2). It is a tag read (the count is 45, below).
- **Two review-found misreads fixed before landing:** (B1) `vm_call_dunder`
  bound a dunder's `other` as a bare struct pointer whatever its parameter
  kind, so a hand-written `__eq__(self, other: <protocol or sum>)` read the
  pointer bits as the cell's tag -- `3 False` for a three-element set in
  Release, the lane's abort in Debug; it binds at the parameter's kind now
  (pinned by `eq_protocol_other_matched`; native cannot compile that shape
  at all, to file). (S1) the fused tensor chain's broadcast scalars were
  decoded by the FIRST LEAF's runtime dtype and walked as bare: a dropped
  `I2F` passed both; the recipe's cached `is_float` is the one class now,
  read by the arm and the walker alike (plant W5 below). (B2) the
  computed-goto fast path kept the old 2-slot headroom when the loop top
  went to 3 (`CHAN_FOR_NEXT` over a cell channel pushes 3): one
  `VM_STACK_HEADROOM` serves both dispatchers.
- **Post-landing (gitea #716): a channel element is moved at its SLOT
  kind.** Every channel mover's arg (CHAN_SEND / _RECV / _RECV_CALL /
  _FOR_NEXT / _ASK / _REPLY) carried the element type's raw kind, while
  every other column reads `velo_lang_slot_kind_of_type`; the two differ
  only for an `@extern` handle (STRUCT vs ANY, the cell), so a handle
  channel element was popped / pushed as one slot of its two (the walker
  aborted in Debug, Release segfaulted). The compiler's `chan_slot_kind`
  is now the one source for every site, and a two-slot cell that is not
  a COPY cell rides the envelope (`velo_lang_chan_elem_rides_envelope`,
  chan.h: a 16-byte pair fits no raw 64-bit slot; the envelope's typed copy
  shares the handle) rather than `velo_lang_chan_pack`, which would keep
  the pointer and drop the EXTERN tag. A reply rides the call's future, a
  value view, so CHAN_REPLY needs no envelope. Pins:
  `lang_extern_handle_chan_movers` (every mover, VM) and
  `lang_extern_view_chan_elem_runs`; sweep regression coverage of the
  already-correct cell shapes: `lang_chan_cell_elem_movers` (sum /
  protocol / a handle in a tuple, VM + parity) and `chan_for_cell_elems`
  (vm.velo); 12 plants, 11 caught (the 5 compiler
  sites -- send, recv + the request recv, ask, reply, for -- by the walker;
  the 5 VM arms and the shared predicate by the lane's NARROW tag check or a
  segfault; the type bake for a handle is uncaught: the envelope copy of a
  handle is by value under any type).
- **The debugger's `mixed_kinds` and the walker's MIXED merges are gone in
  practice:** a retype is a NEW ROW (DEC-72-S4-8), so `kind_join`'s MIXED
  arm is defensive and no program reaches it (plant D5 below is uncaught by
  construction, not by a gap). `DUP_W` had no reachable program either; it
  was retired with its last emitter when every comparison came to chain
  (gitea #1266).

**Plants (mitigation (b)), each in a scratch copy via `tools/teeth_run.sh
-d`, exit 134 + the named message unless stated (`notes/72s4d-plant.sh`,
`72s4d-plant2.sh`, `72s4d-plant3.sh`):**

| Plant | What was broken | Caught by |
|---|---|---|
| W1 | a match subject temporary typed int (`local_temp_kind`) | walker (`vm kinds:`) |
| W2 | the bool const column claiming int | walker |
| W3 | an INDEX result row claiming str | walker (row vs arg cross-check) |
| W4 | INDEX's packed element kind claiming str | walker |
| L1 | ADD_INT pushing a float stamp | lane (`vm kinds lane:`) |
| L2 | CALL copying the arguments one slot short (a cell parameter) | lane, callee pc 0 |
| L3 | RETURN handing back a None stamp | lane |
| L4 | a generator yield pushed as int | lane |
| L5 | SPAWN copying the arguments one slot short | lane |
| L6 | a select binding pushed as None | lane |
| L7 | a channel receive pushed as int | lane |
| L8 | an AWAIT result pushed as None | lane |
| L9 | a native result pushed as None | lane |
| L10 | DUP stamping None | lane |
| L11 | CONST stamping None | lane |
| L12 | STORE stamping None | lane (at the LOAD) |
| D1 (deferred) | CALL_METHOD copying the arguments one slot short | lane, callee pc 0 |
| D2 (deferred) | GEN_NEXT's failed edge pushing an int | lane |
| D3 (deferred) | CHAN_FOR_NEXT's closed edge pushing None | lane (the flag check) |
| D4 (deferred) | STORE not setting the written bit | `test_lang_debug` FAIL |
| D5 (deferred) | `kind_join` never answering MIXED | NOT CAUGHT -- unreachable (DEC-72-S4-8), see above |
| X1-X8 (width) | POP_W / STORE_W / LOAD_W / RETURN_W / WIDEN / NARROW / MATCH_TYPE (wide) / GET_FIELD (cell) moving one slot instead of two | lane (depth) |
| X9-X11 (width) | a select binding / an AWAIT result / a channel receive pushing a sum as one bare slot | lane (depth) |
| W5 (review S1) | the fused chain's scalar `I2F` dropped (an int scalar on a float chain) | walker (the scalar's class) |
| W6 | the method receiver NARROWed to int instead of struct | walker (CALL_METHOD's receiver) |
| N1 (review S2) | a native's `int ! ValueError` result pushed with a FLOAT payload, then narrowed by `!` to int (the walker and the stamps see a well-formed cell) | NARROW's Debug tag check (`vm kinds lane:`) |

A None pushed where a pointer kind is expected is NOT a finding (DEC-72-S4-4:
None is every pointer kind's zero), so the None-class plants were aimed at
scalar / str sites; a plant of a None into a pointer slot is a legal value.

**Measurements (Release, §R4's probes, master `b4ce799b` vs this landing,
3 interleaved rounds, caged, `/usr/bin/time`, load 3.4-4.0 before each
round -- a reviewer building beside; medians, with the spike's projection
beside them). A first round taken before the review, with the Release
build still evaluating each stamp's `if (stamps != NULL)` (review nit 10),
read -29.5% / -33.0%; compiling the stamps out is worth the 1-3 points
below.**

| Probe | master (3 runs) | this landing (3 runs) | change | spike projection (§R4) |
|---|---|---|---|---|
| `hot_int` wall | 0.79 / 0.78 / 0.77 s | 0.54 / 0.53 / 0.53 s | **-32.1%** | -35.1% |
| `hot_float` wall | 0.98 / 0.96 / 0.96 s | 0.63 / 0.63 / 0.63 s | **-34.4%** | -46.4% |
| `d_900k` wall | 0.95 / 0.90 / 0.92 s | 0.64 / 0.76 / 0.63 s | -30% (noisy, as in the spike) | -38.0% |
| `d_900k` max RSS | 164.3 / 163.9 / 164.4 MB | 107.6 / 107.9 / 108.1 MB | **-34.3%** (~64 B per frame) | -34.7% |
| `f_10000` max RSS | 80.5 / 80.8 / 81.2 MB | 76.5 / 75.8 / 76.4 MB | **-5.4%** (~450 B per child) | -5.8% |

**#704: the float conversion is already free (2026-10-23).** The 12-point
`hot_float` gap to the spike is NOT the slot codec. `objdump -d` of the
Release `vm.o` shows the codec (one union, `cgkeyed.h`) folded to nothing:

| Arm | Release instructions (before = after; no change was needed) |
|---|---|
| `ADD_FLOAT` | `sub sp,1; movsxd rdx,sp; movsd xmm0,[stack+rdx*8]; addsd xmm0,[stack+rdx*8-8]; mov [sp_slot],edx; movsd [stack+rdx*8-8],xmm0` |
| `MUL_FLOAT` | the same with `mulsd` |
| `SUB_FLOAT` | `movsd xmm0,[rcx+rdx*8-8]; subsd xmm0,[rcx+rdx*8]; movsd [rcx+rdx*8-8],xmm0` |
| `GT_FLOAT`..`GE_FLOAT` | `comisd xmm0,[stack+rdx*8]` (memory operand), no `movq` |
| `LOAD` / `STORE` of a float local | the generic 8-byte slot move (no float arm exists) |

No `movq xmm,r64` / `cvtsi2sd` sits on any float arm (the 35 `movq` in `vm.o`
are cold paths and constant setup). Its true cause is the one the table
above names: the spike's loop admitted 37 opcodes with `sp` in a register,
the landed ~160-arm dispatch keeps `sp`/`stack` in memory (`[rbp-0x26b0]`),
which costs int and float alike; float pays more because its recurrence is
a serial store-to-load-forwarding chain through the stack slots (the float
loop dispatches 28 ops per iteration; `--dump-bytecode`). Re-taken on this build (Release, 5
rounds, 20M iterations, load 20): `hot_int` 0.70 s, `hot_float` 0.90 s
medians -- unchanged from the landing. Decisions: `DUP_W` was kept then
(retired since, gitea #1266); `kind_join`'s MIXED arm is documented as defensive.

DEC-72-R1's time leg (>= 15%) holds on the landing: -32.1% / -34.4%. The
memory legs land on the spike's projections (the frame's 7 scalar locals x
8 B plus the narrower written-bitmap prefix; the 1 KiB operand stack's
512 B per child). The wall-clock legs land UNDER the spike's by 3 / 12
points: the spike's loop admitted 37 opcodes and converted nothing at its
edges; the landed loop is the ~160-arm dispatch with the headroom check
(`VM_STACK_HEADROOM`), and every float op converts through
`velo_cg_f64_to_slot` / `_slot_to_f64` (a `memcpy` pair the compiler folds
to a move; the float gap is the larger one and is the first place to look
if the loop is ever tuned). The lane and its stamps are Debug-only: Release
compiles every `VM_STAMP_AT` away (`vm_state_t::stamps` is never allocated
there), so the lane costs the shipping VM nothing. **Tag reads 46 -> 45**
(`check_value_tag_reads.sh` re-pinned): the lane's five oracle reads retired
with the tag oracle; four reads arrived -- `vm_push_tagged` (a push whose
kind is DATA: an Array element or reduction by its dtype, stamped by its
tag), `vm_render_run`'s `self` kind for a parameter-less render chunk,
NARROW's bool payload arm (`as.b` vs `as.i`), and NARROW's Debug-only tag
check (the lane's one data check, above).

**Rows (S4f).** `bench_lang_eval` rows 32 (`hot int loop`) / 33 (`hot float
loop`): the probes at 2M iterations with their results checked, report-only
(the gate reads the exit status). `tests/rss/frame_depth.velo` (d_900k;
Debug peak 122 MB, was 164 MB; cap 140 000 KB, so the 16-byte frame fails
it) and `tests/rss/fan_out.velo` (f_10000; Debug peak 77.6 MB, was 81.4 MB;
cap 90 000 KB -- the per-child ceiling, since the slot width's 4.7% share is
below what an absolute cap tells apart from noise; the row says so).

**Corpus identity (master `b4ce799b` vs this landing, the §R5 corpus:
every program with a `main` in `examples/` incl. `imports/`, `apps-velo/`,
`modules/`, `bench/` and every `@case` of `tests/lang_cases/`; VM stdout +
exit, and `--emit-c`; `notes/72s4d-ident.sh`, every run caged at 2 GiB in
its own scratch dir):** 5646 programs, 11291 runs byte-identical (10959 the
script compared, plus the 332 whose exit status is >= 124 on both sides --
a `main` returning a large int -- re-compared by hand: 0 differences), ONE
run differs: `pwd` (it prints its working directory, which is a per-run
scratch dir; benign). The reviewer's independent differential (207
examples + 5649 cases, timestamps normalised) found 0 VM and 0 emit-C
differences too. The Debug lane and walker: every ctest case green with
zero findings; `codegen_parity_asan` / `_ubsan` and `apps_velo_codegen_
parity` green over the flipped VM (the sanitizer trees rebuilt at the
landing).

**To file (the orchestrator's numbers):** (1) the `defer`/retype hole of
S4c's outcome 14 (unchanged: the checker should refuse retyping a local a
declared defer reads); (1b) native cannot compile a hand-written
`__eq__(self, other: <protocol>)` used by a Set (conflicting prototypes for
the dunder; pre-existing, which is why no parity gate saw B1); (2) [DONE, #704: the conversion is free, see the measurement note above]; (3) `DUP_W` is
unreachable from the checker's language today -- [DONE, #1266: retired with
its last emitter].

## R8. S5: drop `.kind` (the plan, written before the code; 2026-10-23)

**The shape after S5.** Two types where there was one:

- `velo_lang_value_t` is the BARE value view: 8 bytes, the payload union
  (`as`) and nothing else. It means nothing without a static kind beside it
  (an opcode's, a column's, a row's, a layout's). Every `velo_lang_*_value()`
  constructor stays; none of them writes a tag any more.
- `velo_lang_cell_t` is the CELL: `{velo_lang_value_kind_t tag; as}`, 16
  bytes, the layout of `velo_cgproto` (`tag` at 0, the object word at 8). It
  is the only type in the VM with a runtime tag, and it is used only where the
  static kind is a CELL kind (`velo_lang_slot_is_cell`: sum, protocol, error
  union, ANY, VAR, the VM-only GEN). Its tag is read through
  `VELO_LANG_CELL_TAG_READ` (`velo_lang_cell_tag_read`, the gate's one accessor).

**The codec splits by width, and the compiler finds the callers.** The
generic `velo_lang_slot_load` / `_store` / `_load_inline` / `_store_inline`
(which copied a whole tagged value into a cell) become a bare half (a
Debug abort on a cell kind) and a cell half (`velo_lang_cell_load` /
`velo_lang_cell_store` / `_inline`). The WIDEN of a bare value into a cell is
ONE function, `velo_lang_cell_of(bare kind, value)` (its tag is
`velo_lang_slot_bare_tag` of the static kind, as the `WIDEN` opcode's), and
the NARROW of a cell's payload is `velo_lang_cell_payload`. The container,
struct and channel accessors follow the same split (`velo_lang_list_get` /
`_get_cell`, `velo_lang_struct_get` / `_get_cell`, ...), so every caller
that relied on the tag riding along is a compile error until it names its
width.

**DEC-72-S5-1: a cell-kinded value VIEW is a borrowed pointer to its cell.**
Where an API carries "a value of static kind K" for any K (the native-call
ABI's argument array, the generic store-by-kind helpers), a cell-kinded K's
view is a pointer (`velo_lang_cell_view` / `velo_lang_view_cell`, carried in the payload's pointer word) to the `velo_lang_cell_t` that holds it, the
same meaning a cell kind's 8-byte container slot already has (slot.h: "a
pointer to a {tag, obj} cell"). The view borrows: it is valid while the
cell's storage is not written; anything that keeps it copies the cell. A
value that must OWN its cell is a `velo_lang_cell_t` by value.

**The boundaries (DEC-72-S5-2, one row each; S4's DEC-72-S4-10 named them
value views, S5 says which view):**

| Boundary | After S5 |
|---|---|
| native-call ABI (`native.h`) | arguments are bare views by `native_arg_kinds`; a cell-kinded argument is a view (a pointer) into a per-call cell array the arm fills from the stack pair (DEC-72-S5-1); the result is always BARE: a fallible row's ok half is widened by the VM by the row's ok kind, its error half is a cell the VM builds |
| `@extern` (`extern_ffi.c`) | arguments and results are bare views by the descriptor's ctypes; a handle (slot kind ANY) is narrowed to its foreign pointer on the way in and pushed as the cell `{EXTERN, handle}` on the way out |
| macro bridge (`vm.h` `velo_lang_macro_run`, `astvalue.c`, `exportvalue.c`, `ast_roundtrip.c`) | CELLS: every `ast` layout field is an ANY cell (DEC-72-R3 (b)), so the bridge's values are `velo_lang_cell_t` and its 32 reads are cell-tag reads |
| debugger (`velo_lang_debug_local_*`) | a row is read by its kind: a bare row through the bare codec, a cell row as its cell |
| `velo_lang_vm_run` / `_exec` / the task entry result | a CELL: the host has no static kind, so the result is the entry's value widened by its static return kind (`velo_lang_cell_of`), a cell return as itself |
| child result, future payload, result holder, channel envelope | CELLS (DEC-72-S5-3): `vm_state_t::result`, a future's payload, a `result_holder_t` copy and a by-reference channel envelope hold a `velo_lang_cell_t`, widened by the producer's static kind and narrowed (Debug-checked) by the consumer's |
| generator yield latch | slots verbatim (`gen_yield[2]`, the stack's own representation by the yield kind) |
| channels | bare scalars through `velo_lang_chan_pack`; every cell or by-reference element rides the envelope (#716), whose value is a cell |
| `render_slot_of_value` | a bare kind's slot; a cell kind's view pointer (the walker reads the pair through it) |

**DEC-72-S5-3: a value crossing a TASK boundary rides as a CELL.** A child's
result, an awaited / selected / asked future's payload, the holder a
by-reference result is copied into, and a channel envelope carry a value of
ANY static type across tasks; their copy (the deep copy's cell entry,
`lang_cell_deepcopy`) and their consumer read it by its static type. Each
is a per-crossing cost (one widen at the producer, one narrow at the
consumer), never per element or per operation, and the cell is exactly the
tagged value the 16-byte payload held before: the payload size is unchanged.
The alternative, raw slots plus a kind threaded through every consumer,
would have touched every crossing helper for no measurable gain.

**Sub-commits (WIP, squashed at the end):** S5-1 the two types + the codec
split + the containers / structs / channels (the library builds); S5-2 the
VM arms (stack pushes and pops by width, the boundaries above); S5-3 the
macro bridge as cells; S5-4 the tests (the ~67 reads become cell-tag reads
of a result cell, or a static-kind assertion), the gate narrowed to cell-tag
reads; S5-5 the corpus identity, the plants, the measurements, the doc and
NEWS.

### S5: the outcome (landed 2026-10-23, lane-72s5)

**`.kind` is gone.** `sizeof(velo_lang_value_t)` is **8** (was 16): the
payload union and nothing else. `sizeof(velo_lang_cell_t)` is **16**, the
`{tag, as}` pair the old value was, now used only for a cell kind. The
compiler is the gate: no `velo_lang_value_t` has a tag to read, and every
`VELO_LANG_CELL_TAG_READ` is a cell's (45, pinned, incl. vm_push_cell_as's Debug check the soundness review asked for; the macro bridge's 32 are
cell reads under DEC-72-R3 (b)).

**What the plan did not foresee (each a decision, named):**

- **The task-boundary crossings are cells, not slots** (DEC-72-S5-3 above;
  the plan's table first said "slots" for the child result and the future
  payload). The yield latch stays slots and the GEN_NEXT arm copies it
  verbatim.
- **The array accessors return cells** (`velo_lang_array_get`, `_sum`,
  `_mean`): an element's kind is the dtype class, data the VM pushes by
  (`vm_push_tagged`), which is exactly what a cell is.
- **The bare store APIs lost their Debug admissibility check** (a bare value
  has no tag to check); the cell halves keep it (the list / struct / dict
  `_cell` stores strictly, `velo_lang_cell_store_as` admitting the zero
  slot), and the VM's boundary pushes (`vm_push_cell_as`) check strictly, as
  master's bare push did. The bare APIs abort a Debug build on a cell kind
  instead (`slot_bare_only`), which is how every remaining cell flow through
  a bare path was found: the VM's error-struct builders (IoError /
  ValueError / TlsError layouts take their fields as cells), and two unit
  tests' unstamped dicts.
- **Payload readers for a reader whose static kind fixes the meaning**
  (`velo_lang_list_get_payload`, `velo_lang_dict_value_payload_at`): `join`,
  `bytes(...)`, an `@extern` `List[str]` / `List[U8]` argument, structural
  `==` / `in` -- an unconstrained `[]` stamped ANY holds cells.
- **The bare codec has no generic entry point**: `velo_lang_slot_value` /
  `_of` (bare) and `velo_lang_cell_*` (cell); the old
  `velo_lang_slot_load` / `_store` / `_inline` names are gone, so every
  caller was revisited.

**Proofs.** Corpus identity vs master `86241ab5` (Debug both sides; VM stdout +
exit, `--emit-c`, `--dump-bytecode`; every run caged at 2 GiB in its own
scratch dir; `notes/72s5-ident.sh`): 5846 programs, **17538 runs, 17536
byte-identical**; the two that differ are `http_response` (its `Date:` header
is the wall clock) and `pwd` (its working directory is the per-run scratch
dir), both benign; 7 runs time out identically on both sides. Re-taken
after the reviews (VM, Debug): 5845 / 5846 identical (`pwd`); the soundness
review's own Release VM run: 5845 / 5846 (`pwd`), plus ten adversarial
probes (error-union results, sums through every crossing, generators,
untyped `Box[T]` tuple fields, `@extern` handles in containers) identical on
both builds. The plants
(`notes/72s5-plant.sh`, `72s5-plant-s.sh`): the 35 S4 plants re-run against the
new arms, **34 caught**, D5 unreachable by construction as before; four S5
plants -- the widen's tag (S1), the narrow's int-like arm (S3), the cell load
(S2), the dict's cell store (S5) -- caught (S1 / S3 by the probe's wrong value,
the class only parity sees, DEC-72-S4-9; S2 / S5 by `test_lang_keyed_counts`);
a fifth, a native's cell argument passed as its payload (S4), went uncaught by
the suite and is pinned by the new system row `lang_native_cell_args` (append
of a sum / protocol local, a `Dict[str, Shape]`'s `values()`, a `List[Shape]`
through a spawned child; VM and codegen-parity). The full Debug ladder,
`codegen_parity_asan` / `_ubsan`, `apps_velo_codegen_parity`,
`asan_runtime_tier`, the wine gates: green. Two reviews (general,
soundness): no blocker; their fixes landed (the dead `velo_lang_cell_narrow`
removed, the gate's list made drift-proof -- every file naming the cell API
must be scanned --, codec and native-view unit rows, `vm_native_ok_kind`
names every row it answers, the strict Debug check on `vm_push_cell_as`,
SET_FIELD / LIST_POP same-width fast paths). To file: `print(xs)` of a
`List[<@extern handle>]` segfaults on master too (the walker reads a cell
pointer as a struct; the checker refuses a bare handle, not a list of
them). Measurements (Release, master vs lane, 5
interleaved rounds, caged, load 10.9-11.4 -- other lanes running): `hot_int`
0.59 / 0.58 s, `hot_float` 0.71 / 0.71 s, `d_900k` 0.62 / 0.67 s (re-taken, 10
rounds: 0.645 / 0.645 s medians) and 107.4 / 107.8 MB, `f_10000` 0.10 / 0.10 s
and 75.9 / 76.0 MB: no regression, as designed (the hot loop never touched a
`velo_lang_value_t` after S4d).

## R9. Unboxing census after S5 (gitea #742; 2026-10-23, lane-any)

**The question.** After S5 the uniform value has no tag and the cell is the
only tagged type. What still produces an ANY (untyped) cell, what still reads
a cell's tag where the program's static types already say what the tag would,
and which of those is a legitimate cell? Census of master `84fe4118`, with a
verdict per site: **(a)** fixable now (the static type exists at that point),
**(b)** a legitimate cell or a sentinel that is not a value (document),
**(c)** dead (remove, or removable with the checker-less tier), **(d)** the
macro bridge (#635, listed only, NOT changed).

**Method (so the numbers can be repeated).**
1. *Static.* Every `VELO_LT_ANY` code line (85 at `84fe4118`, 83 after this
   lane), every checker `TY_ANY` (449 code lines), every codegen `CT_ANY`
   (62-63 non-comment lines), every `VELO_NAT_ARG_ANY` (20 lines, 18 of them `native.c` rows) and every
   `VELO_LANG_CELL_TAG_READ` (45) read in place.
2. *Dynamic.* Throwaway probes (not committed): a once-per-site print at the
   41 places that PRODUCE a `VELO_LT_ANY` value; a walk of every compiled
   chunk printing each ANY local row, result-kind row, tuple kind,
   native-argument kind and `ret_kind`; gdb for the callers of the one
   high-volume site. Corpus: **6005 programs** (5788 extracted
   `tests/lang_cases` + 217 examples / apps-velo / modules), each as `--quiet` and
   `--emit-c`, caged at 2 GiB in its own scratch dir (3 sweeps, ~35k runs).
3. *Planted aborts* on the two edges the corpus never reached, then the WHOLE
   ctest suite (232 tests): both stayed silent (all green), which is what
   licenses removing them below.
Blind spot: the probes see the corpus and the suite, not a checker-less unit
test's compile (those are the (c) "checker-less tier" rows).

### R9.1 The census, by family

(`file:line` citations are at the lane base `84fe4118` + this lane's edits; `vm.c` lines drift with every rebase, so use the function names there.)

| Family | Where | Static type there? | Verdict |
|---|---|---|---|
| **Checker `TY_ANY`** (449 lines, `typecheck_*.c`) | the inference lattice's "unknown / poisoned" element: a forward-referenced unannotated task, a conflicting join, an unannotated `*args` element, the provisional first pass of `check_task_body` | n/a: it is not a runtime value | **(b)**. `check_expr` rejects a residual `TY_ANY` on every value expression of the recording pass (`typecheck_expr.c`, the "fully-static invariant"), so none reaches a backend: no compiler site that reads a node's kind ever saw `ANY` in 6005 programs. `project_kind(TY_ANY)` fired in 258 programs, all in the provisional pass (gdb: `check_task_body` -> `check_expr` -> `record_node_type`). Nothing to remove without removing the lattice |
| **Codegen `CT_ANY`** (62 lines) | `codegen_ctype.c:358` maps `VELO_LT_ANY` and `VELO_LT_SUM` to one ctype | the type is a SUM | **(b)**, a NAME residue: in a checked program `CT_ANY` IS the sum (`velo_cgproto`). Its comment said "every other use boxes" (stale; a gate DECLINES, never boxes): corrected here. A rename `CT_ANY` -> `CT_SUM` is mechanical and is the one thing to file |
| **Native arg rows** `VELO_NAT_ARG_ANY` (20) | `native.c:3202-3660` | the call site's static kinds ride `native_arg_kinds` | **(b)**: 18 rows: 11 are polymorphic over a type the checker's special form fixes (`append`, `add`, `remove`, `join`, the socket family); 7 are zero-argument rows where the field is a placeholder (`stdin`, `cwd_get`, `is_windows`, `version`, ...). No arm reads a runtime tag (`native.c` has none) |
| **`@extern` / `@native` handles** | `extern_ffi.c:500,955`, `slot.c:61`, `native.c:312`, `vm_kinds.c:682-698,1378,1447`, 230 programs with an ANY local row (`ctx`, `tc`, `sess`, `conn`, `db`), 78 with an `EXTERN_CALL` ANY row, 9 with an `INDEX`, one `CALL_METHOD`, one tuple position | a foreign pointer: slot.h makes an extern struct's slot kind ANY, the cell `{EXTERN, ptr}` | **(b)**, the legitimate remaining ANY cell. It is not a sum: the value is opaque by design. (The `print(List[<handle>])` crash of the S5 report is refused by #739.) |
| **Unconstrained `[]`** | `native_empty_list`: `for v in []` has an ANY `FOR_ITER` row | the literal has no element: its element type is the bottom type | **(b)**: iterates zero times; a `Never` element kind would retire it. Not worth a type |
| **Sentinels that are not values** | `compiler.c:8410` (`gen_elem_kind` on a non-generator, 4458 programs), `list.c:142` (a tuple's "no uniform element", 109), `compiler.c:3808` (an `in` on an unrecorded container: already a loud `co_fail`), `typecheck_place.c:147,635`, `typecheck_defer.c:235`, `cancel_plan.c:310`, `escape.c:203,323` ("no type": the callers are conservative), `vm.c:1161` (`EXTERN` / `GEN` have no bare kind), the `case VELO_LT_ANY:` labels in `native.c`, `cgstruct.h`, `render.h`, `crossing.c`, `typecheck_annot.c`, `capture_plan.c`, `codegen_struct.c` initialisers | | **(b)** |
| **The compiler's lookup default** | `slot.c:61` for a NULL type: **7886 of 7886 hits in `examples/` come from one place**, `compiler.c` `node_slot_kind(callee)` as the "newest row" key of `local_get_kind` for a call to a task name (a callee with no recorded type) | the callee is not a value | **(b)**: ANY is "any row", not a cell; no slot is minted with it |
| **Body-less decl shells** | `compiler.c:8304`: 373 distinct stdlib `@native` / `@extern` decls (`tanh`, `read_tls`, ...) get `ret_kind` ANY because the checker records no rtype on a body-less decl | the annotation names it, but the chunk is never run (the call lowers to the native / libffi) | **(c)**: no executed reader. Left as is (the walker reads it only to agree with itself) |
| **Checker-less tier** | `compiler.c:1649,1931,2072,2500,2522,2575,2596,2647,6995`, `vm.c:2955`, `vm_ops_async.inc:381`, `struct.c:41`, `native.c:391`, `native.h:255`, `dict.c:121`, `codegen_render.c:261`, `render.h:647`, `vm_kinds.c:495,506,761,1008,1114,1218,1407` (the walker's "column absent" defaults) | each is `type != NULL ? type->kind : ANY`; reachable only by a unit test that compiles WITHOUT the recording checker (`velo_lang_compile_task`, a bare `velo_lang_vm_run`) | **(c)**: **0 firings in 6005 programs** (VM and C). Every production entry (`main.c`, `velo_lang_run_vm`, the macro expander) checks first. They go away with the tier: file "require recorded types in `velo_lang_compile_task`", a test migration |
| **Unreachable defaults** | `typecheck.c:1889` (classless dtype), `codegen_struct.c:1716` (`derived_field_kind` filtered), `vm.c:3200,3202` (see R9.3) | | **(c)** |
| **Macro bridge** (#635) | `exportvalue.c:727`, `struct.c:347` (the untyped `ast` layouts: 270 programs), `vm.c:5822` (macro-run arguments beyond the params), `vm.c:1172` `vm_push_tagged` (an ANY-stamped list from the bridge read at a bare site), `vm.c` `lang_cell_deepcopy`'s NULL-type arm, plus 32 of the 45 cell-tag reads | untyped by design (DEC-72-R3 (b)) | **(d)**, listed only |
| **`vm_kinds.c` walker** (25) | the kind lattice's join of two cells (`:246`), error-path returns (`:477,732,849`), cell-handle pops (`:682-698,1378,1447`), `native_ret_kind`'s "the row decides" (`:670`), wide-unknown pushes (`:787,827`) | | **(b)** (the walker is the checker of the other sites; its defaults only matter when it is already failing) |

**Counts (the 85 `VELO_LT_ANY` code lines at master): (a) fixed 3 lines (the
comprehension placeholder, the unstamped dict, the equality stamp's call
site), plus `eq_kind_of`'s fallback now an assertion: 83 remain, of which
(b) 51, (c) 29, (d) 3 (+ the bridge's 32 tag reads).** TY_ANY / CT_ANY / NAT_ARG_ANY are families, not
sites: all (b), one rename to file.

### R9.2 The 45 pinned cell-tag reads, re-classified

| # | Reads | Verdict |
|---|---|---|
| 32 | the macro bridge: `astvalue.c` 24, `exportvalue.c` 7, `ast_roundtrip.c` 1 | **(d)** |
| 6 | Debug-only admissibility checks (`#ifndef NDEBUG`): `list.c`, `dict.c`, `struct.c`, `slot.c` `cell_store_as`, `vm.c` `vm_push_cell_as`, `vm_ops_scalar.inc` NARROW | **(b)**: they read the tag to prove no OTHER reader has to |
| 5 | `slot.c` NARROW's int-like pair arm (`as.b` vs `as.i`), `string.c` `conv_tag` (a CELL operand of `str()` / `int()`), `vm.c` `lang_value_is_struct` (the error-union discriminant), `lang_cell_deepcopy` (a sum / protocol / error-union cell), the debugger's cell row | **(b)**: the value's static kind IS a cell kind, the tag is the data |
| 1 | `vm.c` `vm_push_tagged`: a cell element read at a bare site | **(d)**: only an ANY-stamped list from the bridge gets here, now that the Array arms are fixed |
| 1 | `vm.c` `vm_render_run`'s `self` kind | **(a) FIXED**, below |

**45 -> 44**, pinned in `tools/check_value_tag_reads.sh`.

### R9.3 What this lane fixed (one commit per family, corpus-identical)

- **F1, comprehension `append` / `add` baked placeholder ANY kinds**
  (`compiler.c`, `store_native_arg_kinds`): the generated call has no source
  argument nodes, so the kinds were stored as ANY and overwritten two lines
  later. The function now takes the kinds (`items` XOR `kinds`), so no
  native argument is ever baked unrecorded.
- **F2, `velo_lang_dict_new` left every dict ANY-stamped until the caller
  stamped it** (`dict.c`, 2 callers + 5 tests): both stamps are parameters,
  so no dict exists unstamped.
- **F3, the Array element / reduction pushes read the cell's tag**
  (`vm_ops_tensor.inc`, `vm_ops_list.inc`, 5 sites): `velo_lang_array_get`,
  `_sum`, `_mean` returned a cell tagged by the dtype class and the VM pushed
  by that tag. They now return the BARE value and
  `velo_lang_array_elem_kind(a)` names its kind (float or int by class); the
  VM pushes with `VM_PUSH_BARE`. Array no longer returns a tagged type.
  (The compiler's result-kind row also carries the kind; the dtype class was
  chosen because it is free, where `velo_chunk_rkind` is a binary search per
  element.)
- **F4, `eq_kind_of`'s stamp fallback** (`vm.c`, `value_equal`): an
  unresolved equality-descriptor level fell back to the enclosing container's
  stamp. Planted as an abort, the whole suite (232 tests) and the corpus
  never reach it: removed (the `stamp` parameter goes; an unresolved level is
  a Debug assertion).
- **F5, `vm_render_run`'s `self`** (`vm.c`): the first parameter's kind was
  taken from the parameter type, with a fallback that read the cell's tag for
  a parameter-less chunk. Planted as an abort: the whole suite never reaches
  it. Both callers know the kind (a struct pointer, an enum's int): `self` is
  now a bare value plus its kind (one cell-tag read less, 45 -> 44).
- **Comment:** `codegen_ctype.c`'s "every other use boxes" (stale since the
  boxing ban) now says the gates decline.

**Proofs.** Corpus identity vs master `84fe4118` (Debug both sides; VM stdout +
exit, `--emit-c`, `--dump-bytecode`; every run caged at 2 GiB in its own
scratch dir): **5914 programs, 17742 runs, 17741 byte-identical**; the one
difference is `pwd` (its working directory is the per-run scratch dir), 7 runs
time out identically on both sides. Plants (each
caught): F1 the comprehension element kind forced to INT (`test_lang_vm`,
`test_lang_parity`, `system_tests`); F2 `dict_new` ignores the value kind
(`test_lang_keyed_counts`, `test_lang_pool_rewind`, `test_lang_vm`,
`test_lang_parity`); F3 `velo_lang_array_elem_kind` always INT
(`test_lang_vm`, `system_tests`); F5 the struct caller passes INT (the
parameter-kind assertion, `test_lang_vm` / `test_lang_parity`). F4 is a
removal of a measured-dead edge; its proof is the abort run.

### R9.4 What remains besides #635, and what to file

1. **`CT_ANY` -> `CT_SUM`** rename (62 lines, mechanical; a sum is the only
   thing it names in a checked program).
2. **Require recorded types in `velo_lang_compile_task` / bare `vm_run`
   tests** and drop the checker-less defaults (29 (c) lines above). A test
   migration, not a compiler change.
3. **The `@extern` handle cell** is the one legitimate ANY: a dedicated
   `VELO_LT_HANDLE` kind (an opaque pointer, one slot, NOT a cell) would end
   ANY as a kind entirely. It touches `slot.h`, `extern_ffi.c`, the walker and
   the crossing table.
4. (`print(List[<handle>])`: refused by #739 upstream, no longer open.)
5. Optional: a `Never` element kind for the unconstrained `[]` literal, a
   bottom type; and `compiler.c:8304` body-less shells' `ret_kind` from the
   annotation (never read).

## R10. The macro bridge typed (gitea #635; the plan, written before the code; 2026-10-23)

**Supersedes DEC-72-R3 (b) for 0.1.2** (user, 2026-10-23: complete the known
unboxing). The `ast` structs are fixed, curated decls; today
`velo_astvalue_decls_collect` interns them UNTYPED (every field an ANY cell),
so the bridge (`astvalue.c`, `exportvalue.c`, `ast_roundtrip.c`) reads cell
tags as runtime type info. After #635 they are TYPED like every other struct
(#560): a `str` field is a bare string pointer, `int` / an enum an integer,
`bool` a bool, `List[...]` a list pointer, `Type` / `Pattern` a struct
pointer, and only a SUM field (`Expr`, `Stmt`) a cell -- a sum is a
legitimate cell.

**The lifetime question (DEC-72-R3 (a)'s), answered by not asking it.** The
decls' FIELD rtypes are not reliable at collect time: `--ast-roundtrip`'s
harness was checked by `lang_front_end`, which frees its typeinfo (dangling
stamps, the #560 S1 finding), and the unit / integration harnesses load
through `velo_lang_load_file` without a check (no stamps at all). So the
kinds are resolved from each field's ANNOTATION SYNTAX against a CLOSED
vocabulary, total and loud on drift (DEC-635-1): a scalar name (`str`,
`int`, `float`, `bool`), `List[...]`, or a name the same program declares at
top level -- a STRUCT_DECL (STRUCT), an ENUM_DECL (ENUM), a sum alias (SUM).
Anything else fails the collect ("astvalue.c and ast.velo have drifted").
The layout is interned with these kinds through a new
`velo_lang_struct_layouts_intern_kinds` (typed, `ftypes` NULL -- the deep
copy then dispatches each field on its bare kind, the list's own stamp
carrying the element, exactly what it did for the untyped cells; an enum
field renders as its integer, as before). The untyped
`velo_lang_struct_layouts_intern_untyped` goes. **The pin that the syntax
rule agrees with the checker's** (one rule, two derivations): a Debug
cross-check where the macro layer HAS live types (`typecheck_macro.c`, after
the sub-program compiled: every curated decl's kinds against the compiled
program's own typed layout) and a unit row comparing them over a checked
harness.

**The bridge reads by kind (DEC-635-2).** `astvalue.c`'s `field_get` /
`field_set` become typed accessors (`fget_str`, `fget_int`, `fget_bool`,
`fget_list`, `fget_struct`, `fget_sum` and their setters), each asserting
the layout's kind in a Debug build (the wrong-kind plant). A reflected
`Expr` / `Stmt` stays a cell (the sum); everything else the reflectors build
is bare. A sum cell is dispatched by its payload's struct decl (None is the
NULL payload, "the obj is the test", #33d2062), so even the sum's tag need
not be read. `exportvalue.c` reads a struct field and a list element by its
static kind (layout / stamp); only a CELL-kinded slot (a sum, or a
checker-less ANY layout in a unit test) reads its tag, in one helper.

**The entry points (DEC-635-3).** A macro run's result is a cell widened by
the entry's static return kind (DEC-72-S5-2); `vm.h` gains
`velo_lang_macro_run_result_kind`, so a caller reads a bare result by kind
(`task_to_source`'s `str`, an item macro's `List[TaskDecl]`) and only an
ERROR-UNION result (`Expr ! MacroError`, `List[TaskDecl] ! MacroError`)
reads its discriminant -- a genuine cell read. The VM's width-mismatch arms
in GET_FIELD / SET_FIELD (an untyped layout under a typed site) are no longer
reached by the bridge.

**Sub-commits (WIP, squashed):** P0 this plan; P1 the kinds resolver + the
typed intern + the cross-check pin; P2 `astvalue.c` by kind; P3
`exportvalue.c` + `ast_roundtrip.c` + the entry kind; P4 the gate pin, the
plants, the corpus identity, the doc and NEWS.

### R10: the outcome (landed 2026-10-23, lane-635)

**Shipped as planned**, with two changes the reviews forced:

- **DEC-635-1 resolves against a CLOSED TABLE, not the program.** The plan
  resolved a non-scalar field type by a name search of the program; in the
  macro sub-program every clone's module id is zeroed, so a user's own `type
  Type` / `enum Pattern` / `enum UnOp` was found first and the bridge laid
  `Let.type_ann` out as the user's kind (the soundness review's probe;
  Debug aborted at the cross-check, Release misread or refused the
  expansion). The vocabulary is now a table in `astvalue.c` (the scalars,
  `List`, the `ast` enums `BinOp` / `UnOp` / `AssignOp` / `PatKind` -> ENUM,
  `Expr` / `Stmt` -> SUM) plus the curated struct names -> STRUCT; pinned by
  the codegen-parity case `macro_bridge_user_shadows_ast_names`.
- **The curated decls come from the `ast` module only.** The collect took the
  last same-named STRUCT_DECL of the program, so an imported module's own
  `struct Ident` became the curated one (pre-existing, harmless while every
  field was an ANY cell, a mis-kinded write once typed).
  `velo_astvalue_ast_module` names the module declaring every curated name;
  the macro sub-program records the clones of that module's declarations
  before their ids are zeroed (`macro_build_subprogram`) and collects from
  those (`velo_astvalue_decls_collect_from`). Pinned by the system row
  `macro_bridge_module_shadow` (a Debug build of the pre-fix lane aborts).
- **The cross-check runs in every build** and fails the expansion
  ("internal error: the macro bridge's ast layouts disagree with the
  checker") instead of a Debug-only abort.

**API.** `velo_lang_struct_layouts_intern_kinds` replaces `_intern_untyped`;
`velo_lang_macro_run_result_kind`; `velo_astvalue_reify_decl_list` takes the
bare list; `velo_astvalue_macro_error_msg` takes the result kind;
`velo_astvalue_decls_kinds_agree`, `_ast_module`, `_decls_collect_from`.
`velo_lang_macro_run` refuses an argument past the parameter list (the ANY
arm is gone); `exportvalue.c`'s list stamp refuses an unknown element kind
(its ANY default is gone).

**Proofs.** The tag-read gate **44 -> 14**: the bridge's 32 reads -> 2 (a
macro result's error-union discriminant, `exportvalue.c`'s cell-kinded
slot). Plants (Debug, each caught): A a `SourcePos.line` read as bool, B
`Binary.lhs` (a sum) read bare, C the resolver laying `Expr` out as STRUCT --
all three abort in the accessor's kind check / the cross-check
(`test_lang_astvalue` and `examples/macro_procedural.velo`). Corpus identity
vs the base (master + the #742 commits): 5996 programs, 23984 runs (VM stdout + exit, `--emit-c`, `--dump-bytecode`, and `--ast-roundtrip --ast-print-roundtrip` with its census; Debug both sides, each run caged at 2 GiB in its own scratch dir, `notes/635-ident.sh`), **23979 byte-identical**; the five that differ are benign -- `pwd` (the per-run cwd), `http_response` (its `Date:` header) and three `--ast-roundtrip` reify-depth refusals whose log line names the source file:line of the message -- and 7 runs time out identically on both sides. The soundness
review's 12 adversarial probes (`[]`-built lists, `Expr ! MacroError`,
hand-built Type / Pattern / MatchArm / With / Slice / DictLit, item macros,
varargs) match the base on VM output and `--emit-c`.

## R11. The `@extern` handle kind (gitea #752; landed 2026-10-23, lane-752)

**The change.** `velo_lang_slot_kind_of_type` (slot.c, the one mapping) maps
an extern struct type to `VELO_LT_HANDLE`, appended to
`velo_lang_type_kind_t` as a SLOT kind only (no type descriptor carries it;
the checker and the C backend keep the STRUCT type and
`struct_is_extern_handle`). The codec: bare (`velo_lang_slot_is_cell`
false), bare tag EXTERN, load / store the pointer, NULL = None (a HANDLE
stamp admits NONE like STRUCT). Every stamp follows from the one mapping
(local rows, result rows, container columns, struct layouts, channel
elements, `ret_kind`); the descriptor columns name it directly
(`velo_lang_extern_arg_kinds`, the `Out[T]` tuple kinds, the TLS step
shape); the arms that popped the ANY cell (EXTERN_VIEW,
SELECT_READABLE_TLS, EXTERN_CALL's arguments and result, TLS_STEP) read the
bare slot. The walker: the name `handle`, `K_REF` admits HANDLE (`h ==
None` needs no NARROW any more), and an EXTERN_CALL result row that is a cell
kind is a finding (an extern produces no cell). NARROW's Debug admission of
an EXTERN cell narrowed to STRUCT is gone: a handle inside a cell (an error
union's ok half) narrows to HANDLE, its own tag.

**What the flip found.** `ret_kind` was the RAW type kind (STRUCT for a
handle) where every other column was the slot kind: an awaited / selected
handle result was minted into a cell tagged STRUCT (a Debug abort on the
`extern_handle_chan_*` rows the moment the handle went bare). It is the slot
kind now (`compile_one`, the lambda twin, the fallible entry's ok kind).
**The debugger** answered a handle local by its STATIC type's tag (STRUCT,
the kind whose readers treat the payload as a velo struct); it answers by
the slot kind now: EXTERN, None for a NULL handle.

**Decisions.** A handle row in the crossing table (`velo_lang_cross_row_of`)
is its static type's STRUCT row, the row the checker and native ask: its
COPY cells move the pointer by value (the deep copy's static-type arm), so a
`Chan[Handle]` element still rides the envelope -- unchanged transport (a
raw-slot transport would save an allocation per send; not needed). The C
backend is unchanged (`--emit-c` byte-identical over the corpus).

**Proofs.** Corpus identity vs master `9d613895` (Debug both sides; VM
stdout + exit, `--emit-c`, `--dump-bytecode`; each run caged at 2 GiB in its
own scratch dir, `notes/752-ident.sh`): **6136 programs, 18408 runs, 18186
byte-identical**; VM: 2 differ, both benign (`pwd`'s per-run cwd,
`http_response`'s `Date:`); `--emit-c`: 0 differ; `--dump-bytecode`: 220
differ, **exactly the 220 programs whose base dump has an ANY row** (each
lane dump names `handle`; one, a None passed to a handle parameter, only
loses its WIDEN). 7 runs time out identically on both sides. Plants (each
caught): the handle's slot kind back to ANY, or STRUCT (the walker aborts
the pins and `extern_handle_chan_*`; the new `test_lang_vm_kinds` row);
`ret_kind` raw (Debug abort, chan pin); the debugger by `t->kind`
(`test_lang_debug`); `K_REF` without HANDLE (walker); the `Out[T]` tuple /
extern argument kind ANY (`test_lang_vm` rows -- the argument column is read
by the compiler, the walker and the arm alike, so only a unit row can see
it); the derived-eq HANDLE arm dropped (`extern_abi_handle_slot_derive_eq`).
Pins: `extern_abi_handle_slot_{list,struct,chan,errunion,derive_eq}`
(distinct pointers, absolute output, parity + parity-asan clean).

**Measured residue.** `vm_push_tagged` (a cell element read at a bare site)
is unreached by the whole suite with a planted abort -- its producers (the
untyped bridge, the ANY-celled handle) are both gone; it is checker-less-tier
residue for #753 (retiring it needs the site's static kind at each
`vm_push_elem` caller). A `const T *` handle as a channel element fails to
COMPILE natively (`-Wdiscarded-qualifiers`, pre-existing on master; filed
from this lane).

## R12. The checker-less tier retired (gitea #753; landed 2026-10-24, lane-753)

**Measured first.** A throwaway probe at every unrecorded-type default
(the census's (c) rows, by function: the compiler's local / list / iterable
/ node kind lookups, the value-less declaration's zero, the native print's
descriptor, the spawn crossing's parameter type, the COW's type, a struct
layout's field, `velo_lang_native_arg_kind`'s column, the walker's absent
columns, `vm_push_tagged`, and `compile_one` itself on an unstamped decl),
then the whole lang unit + integration suite and the corpus (6174 programs,
VM and `--emit-c`, caged). **Suite:** three `test_lang_vm` tests compiled an
unchecked program (`test_vm_run_unknown_entry`,
`test_vm_task_info_doxygen`, `test_vm_module_info_and_inheritance`), and
`struct.c`'s field default fired in the codegen / parity suites (below).
**Corpus:** no unchecked compile at all; the only firing default is the
empty literal's bottom element (three programs).

**What the requirement found.** The ambient error structs (`IoError`,
`ValueError`, `RefineError`, `ambient_error_decl`) are minted in the body
pass, after `check_struct_fields` stamped every other struct's FIELDS, so on
a program's FIRST recording check their fields carried no type and the VM
laid them out as ANY cells. The CLI never saw it (the loader checks, then
`velo_lang_run_vm` re-checks and the second pass stamps them); every
`assert_codegen` case runs `velo_lang_run_vm` over a fresh parse and did.
The decl now records its field types where it is minted. Also: two
`test_lang_astexport` bridge tests interned the layouts of a LOADED program
(the loader does not check) while their comment said "typed".

**The change.** `compile_one` refuses a task / method decl with no recorded
type (the checker stamps every one it accepts): `assert` in Debug,
`VELO_ERROR_INVALID_ARGUMENT` with a diagnostic in Release. `.checked` is
`program != NULL` (the single-task entry has no declarations to resolve).
The defaults above are assertions; the walker's absent kind columns
(CONST, MAKE_TUPLE, COW_VALUE, MAKE_CLOSURE, CALL_NATIVE) are findings; the
chunk's `unchecked` flag and the walker's skip of such chunks are gone, so
the walker now proves `velo_lang_compile_task`'s chunks too. Migrated: the
three `test_lang_vm` tests and the two `test_lang_astexport` tests
type-check first; `test_lang_keyed_counts` drops its no-kinds native
context. **`vm_push_tagged` retired** (#752's note: a planted abort left
the suite silent): `vm_push_elem` takes the SITE's static kind and narrows
a cell element to it (`vm_push_cell_as`) instead of reading the cell's tag;
INDEX and the keyed arms already carry the kind (`VELO_INDEX_ELEM`, the
dict value kind); FOR_ITER's arg holds only the width bit, so on a width
change -- the dead edge -- it reads the loop variable's kind from the
site's result row (the hot path is unchanged). Cell-tag gate **14 -> 13**.

**Kept, and why** (each is a (b) of §R9.1, not checker-less): the
unconstrained empty literal's bottom element -- `node_dict_key_kind` /
`node_elem_kind` / `dict_value_kind` stamp ANY for `{}` / `set()` / `[]`
(the container holds nothing), and `dict.c`'s key rule and
`vm_keyed_operand` admit that ANY key; `slot.c`'s NULL lookup key (not a
value); the walker's `fn_param_kind` (fires in a checked program:
`test_written_exempts_parameters_and_captures`); `list_elem_kind`'s
heterogeneous tuple; `iter_elem_kind`'s non-container default; the C
backend's `codegen_render.c` decline switch and `render.h`'s NULL
descriptor (the shared renderer's inert placeholder). The compiler's
loud "no recorded static type" `co_fail`s stay as Release backstops.

**The one ANY row left, and the DEC it needs (item 3, STOPPED).** `for v
in []` (and `for k in {}`, `[x for x in []]`, `{k: 1 for k in []}`) binds
the literal's bottom element: the checker types an unconstrained empty
literal `List[any]` / `Dict[any, any]` and does not reject a VALUE of that
element on the binder, so the binder's row is ANY. There is no declared
element type to use (`for` has no annotation). Retiring it is a language
decision: (a) a `Never` / bottom type (a new type: the element of an
empty literal, assignable to everything, its binder unreachable), or (b)
reject iterating an unconstrained empty literal exactly as `xs = []`
already is ("an empty list needs a type annotation"). The hole is real,
not cosmetic -- on base and lane alike: `for v in []: y = v + 1` is a VM
compile error ("no typed opcode"), `for v in []: s: str = v` and
`print({k: 1 for k in []})` abort a Debug build in the kind walker. Filed.
**RESOLVED by #797 (§R13): the user ruled (b).**

**Proofs.** Corpus identity vs base `a9db1218` (Debug both sides; VM stdout
+ exit, `--emit-c`, `--dump-bytecode`; each run caged at 2 GiB in its own
scratch dir, `notes/753-ident.sh`): **6174 programs, 18522 runs, 18520
byte-identical**; the two differences are VM runs of `modules/date` and
`modules/pwd` (the clock, the per-run cwd); `--emit-c` and
`--dump-bytecode` 0 differ (no row changed: the retired defaults and the
tag-read push were unreached); 7 runs time out identically on both sides. Plants (each caught):
an unchecked compile (the migration reverted) and a checker that stops
stamping a task's return type -- `compile_one`'s assertion
(`test_lang_vm`); the ambient decl's field stamp dropped -- `struct.c`'s
assertion (`test_lang_codegen_*`, `test_lang_parity`); the `d.get` site
narrowed to int -- the new pin `elem_site_kind_sum_reads`
(`32_elem_site_kind.velo`; the suite was silent before it). FOR_ITER's row
lookup forced on every element: `test_lang_vm` / `test_lang_parity` green
(every list loop has the row).

---

## R13. Iterating an unconstrained empty literal is refused (gitea #797; 2026-10-24)

DEC-753-1 ruled (b). `fail_unnamed_empty_iterable` (`typecheck_stmt.c`) is
called at the head of `iter_elem_via_dunder`, which every `for` and every
comprehension (list, dict, set) passes; it refuses an iterable that is itself
an empty `[]` / `{}` / `set()` literal (and `iter_elem_via_dunder` the same by type), with `xs = []`'s wording family. A
literal typed by context (annotated binding, typed parameter) never reaches
it as a literal-with-no-type, so it stays legal. The empty tuple is not read.
`iter_elem_kind` (`compiler.c`) now asserts the element is present. Census
before / after (`tools/checker_verdict_census.sh`): only the added pin rows
differ; the two corpus programs that iterated `[]` (`vm.velo#for_in_empty_list`,
`codegen/01_scalars_containers.velo#native_empty_list`) were annotated first.
**Not removable:** the NULL-key / NULL-element ANY stamps, because `print({})`,
`print(set())` and `len([])` still compile a bare empty literal; they stamp a
container that holds nothing (no value of the kind can exist), and no
value row is ANY.

---

## History: the 2026-09-11 round as written (superseded where §R says so)

*(The 2026-09-11 STATUS block, census correction, §0-§8 and their S0/S1 amendments follow verbatim. Read §R1-§R6 above for what is current; §2, §3, §7 and DEC-72-2/-6/-7 still hold.)*

**STATUS: S0 SHIPPED (`c74f44b5`, 2026-09-11); S1 SHIPPED (2026-09-11); ISSUE
STAYS OPEN, work continuing incrementally.** The user first ruled the small
close (S0–S2); S0 (the tag-read deadness gate) landed and produced a census
CORRECTION (below) that made the small-close's own goal ("prove the tag dead")
unreachable, so the user ruled a stop at S0 — but then, the same day,
**PIVOTED: don't close/stop #72, take another angle and INCREMENTALLY REDUCE
the boxing, easiest corners first** (§6's ladder, unchanged in shape). S1 (the
exception/error-union discriminant) is the first such corner and has now
shipped: see the S1 status note appended to §6 below. §2/§3's original
"~10 read sites" framing is superseded by the corrected census next, and §6's
S1 bullet's "RAISE/EXC paths" and "a catch that distinguishes..." language
describes the OLD try/except surface — see the S1 status note for how this
mapped onto the current errors-as-values model (`docs/lang/error-model.md`
slice 4 already removed `raise`/`except`/`try` by the time S1 shipped).

**THE CORRECTED CENSUS (S0's finding — supersedes §2/§3's "~10 read sites"):**
the value tag is read at **~81 sites, not ~10**. The "~10" counted only the
load-bearing class-A DISCRIMINANTS; the design round MISSED that the tag is also
read for legitimate runtime-type purposes the census never mentioned —
marshalling (`astvalue.c`), printing (`main.c`, `string.c`), and container ops
(`array.c`, `dict.c`). Those read the tag AS RUNTIME TYPE INFO, which is what a
boxed value's tag is *for*. **So the tag is NOT dead — it is load-bearing.** The
small-close's goal ("prove the tag dead → a defensible terminal state") is
therefore NOT reachable by S1/S2 alone: even after them the tag stays read ~78×
for real purposes. **That finding does not block incremental reduction** — it
only means #72 cannot terminate at "the tag is dead"; the tag is genuinely
needed at ~78 sites and a real de-box (S3–S9) replaces them with static type
info, a larger deliberate effort pursued one contained slice at a time. S0
remains a genuine hygiene win on its own (the true read-set is now routed
through one accessor and FROZEN by a gate + selftest); S1 is the first slice
that also changes a small piece of the runtime's shape (an explicit
discriminant at the error-union boundary) rather than only relabeling existing
reads.

Cross-references: `docs/backlog.md` (the shipped VM de-box epic note, ~line
127, and the "deliberately NOT pursued" note, ~line 142); the boxing census in
memory; `docs/lowering-gaps-design.md` (the `velo_cgproto {tag,obj}` cell) and
`docs/json-lowering-design.md` (its self-recursive extension); `docs/lang/
README.md`'s Backend section (which twice calls the VM's values "boxed":
README ~1917, ~2097); `include/velo/lang/array.h` (the ALREADY-unboxed
`Array[T]` path — the existing proof-of-concept this whole design generalizes).

---

## 0. The headline, up front

**The operational de-box already shipped (2026-07-12). What #72 names as "a
boxed VM" is now a REPRESENTATIONAL residue, not a dispatch problem — and the
honest recommendation is that closing the last of it is a large, low-leverage
rewrite the maintainer already reasoned about and partially declined. This
plan lays out how it WOULD be done and recommends doing only the two small,
high-value residue-closing slices now (or nothing), and HOLDING the container/
slot-shrink rewrite.**

Two things are true at once and the design must hold both:

1. **The tag is off the hot path.** The bytecode VM's operators, conditions,
   iteration, indexing, printing, native calls, deep-copy and match are all
   **type-specialized from the checker's `rtype`** — there is no generic
   tag-dispatched opcode left (`bytecode.h:128-137`: "There is no generic
   tag-dispatched binary op … the VM never inspects a runtime tag to apply an
   operator"). The compiler bakes the static type into the opcode or a side
   table (`VELO_CONTAINER_ARG`, `VELO_PRINT_ARG`, `native_arg_kinds`,
   `print_types`, `ret_kind`, `param_types` — all in `bytecode.h` / the
   `velo_chunk_t`). So for a concrete-typed program the value **tag is
   written but almost never read**.

2. **The representation is still boxed.** `velo_lang_value_t`
   (`include/velo/lang/value.h:120-145`) is a **16-byte tagged union**
   (`velo_lang_value_kind_t kind` + an 8-byte `union as`). Every VM value slot
   is this type: the operand stack (`vm.c:202`), locals (`vm.c:159`), the
   constant pool (`bytecode.h:659`), and — the real cost — **every container
   element**: a list is `velo_lang_value_t *items` (`list.h:34`), a set is
   `velo_lang_value_t *elems` (`set.h:32`), a dict entry is two
   `velo_lang_value_t` (`dict.h:33-34`). The C backend stores the same data
   in **raw 64-bit slots** (`velo_list_i64`, `cgobj.h:168-172`). So a
   `List[int]` is 16 bytes/element on the VM and 8 bytes/element (an actual
   `int64_t`, no tag) natively.

The tag being *written 121 times* in `vm.c` and *read* in a handful of
places is the shape of the problem: the box is paid for on every construction
and carried in every container, but consulted almost nowhere. #72 is
therefore "stop paying for a tag we no longer read," not "remove a dynamic
dispatch."

---

## 1. Census — what the VM boxes today (file:line)

### 1.1 The value type and where it lives

- `velo_lang_value_t` = `{ velo_lang_value_kind_t kind; union { int64_t i;
  double f; bool b; <13 borrowed pointers>; void *handle; } as; }`
  — `value.h:120-145`. `sizeof == 16` (an 8-byte enum-slot-plus-padding + an
  8-byte union). The 17-arm tag enum is `value.h:25-57`.
- **Operand stack**: `velo_lang_value_t *stack` — `vm.c:202` (growable).
- **Locals**: `velo_lang_value_t *locals` — `vm.c:159` (arena-allocated per
  frame; `frame_locals_alloc` `vm.c:460`).
- **Constant pool**: `velo_lang_value_t *consts` — `bytecode.h:659`.
- **List elements**: `velo_lang_value_t *items` — `list.h:34`.
- **Set elements**: `velo_lang_value_t *elems` — `set.h:32`.
- **Dict entries**: `velo_lang_value_t key; velo_lang_value_t value;` —
  `dict.h:33-34`.
- **Struct fields**: `velo_lang_value_t fields[]` (struct.h — same shape).
- (Already UNBOXED, and the model for the rest: `Array[T]` stores raw dtype
  bytes, "NEVER velo_lang_value_t" — `array.h:48-50`, `value.h:48-50`.)

### 1.2 Tag WRITES (the construction cost)

The `velo_lang_int/_float/_bool/_none/_*_value()` constructors (`value.h:147-
247`) each stamp `.kind`. Call-site counts: **`vm.c` 121, `compiler.c` 24**
(constant folding); **≈366 write sites tree-wide** across `src/velo/lang/*.c`
(top: `velo_lang_int` ×142, `velo_lang_bool` ×63, `velo_lang_none` ×42,
`velo_lang_string_value` ×32, plus ~11 brace-literal `.kind =` writes). Every
push of a scalar or a freshly built compound writes a tag that is then, on the
concrete-typed happy path, never read.

### 1.3 Tag READS (the 51 in `vm.c`, classified)

There are 51 reads of a **runtime value's** `.kind` in `vm.c` (i.e.
`v.kind == VELO_LANG_*` / `switch (v.kind)`), distinct from the ~30
reads of the **static** type kind (`type->kind == VELO_LT_*`), which are not
boxing and stay. Classified into the three classes the task asks for:

**(A) LOAD-BEARING dynamic discriminant — REAL DATA, not boxing (~10 sites,
four families).** These stay in *some* form (as an explicit `{tag,obj}`-style
cell, exactly as the C backend keeps `velo_cgproto`):

- **The `@extern` escape hatch** (4 sites): a foreign pointer whose static type
  is a struct but whose runtime shape is a bare unmanaged pointer; the tag is
  the honest "this STRUCT is really a handle" test — `lang_value_owner_k`
  (`vm.c:823`), `lang_value_deepcopy` guard (`vm.c:1266`), `lang_cow_value`
  guard (`vm.c:1651`), the pointee-field read's EXTERN-vs-None guard
  (`vm.c:4624`).
- **Error-union / generator "the value is its own discriminant"** (3 sites):
  the fallible-child result's error-struct-vs-ok-value (`vm.c:982-987`,
  comment says exactly this), the fallible generator sub-result None-vs-error
  (`vm.c:2089`), the generator-child finish None-vs-collected/failure
  (`vm.c:6728`). This is the **exception sum** (`struct | string`) — a genuine
  sum, the C backend's `velo_cgeu_*`.
- **Union / protocol match and nullable dispatch** (2 sites):
  `OP_MATCH_STRUCT`'s scalar-ok-or-error-struct subject guard (`vm.c:4467`),
  and `id()`'s None-vs-struct on a nullable-struct arg (`native.c:1353`).
- **Erased-generic conduit fallback** (1 site): the FUTURE/CHAN test taken via
  the runtime tag *only* when the static type was erased at a generic
  boundary (`vm.c:1513-1514`) — the same erasure as residue #2 below.
- (Plus 3 `any`/`var`-only fallback reads in `string.c` `conv_tag` — `:333`,
  `:405`, `:434` — de-boxed on every concrete type, tag-read only for the
  unresolved-type fallback.)

**(B) DEAD / REDUNDANT — the static type is already known; specializable
away.** These are the ones the operational epic already mostly eliminated; a
handful survive as fallbacks:

- Deep-copy's `type != NULL ? cow_value_kind(type->kind) : src.kind`
  (`vm.c:1294-1295`) — the static type drives it; `src.kind` is the fallback
  for the below-checker path and the erased-generic residue below.
- The generic-struct-behind-a-protocol field copy (`vm.c:1281-1293`): a
  `Box[int]` seen through `Sized` has had its `int` erased at the protocol
  boundary, so the field copy falls back to the tag. **0 corpus hits**; a
  genuine type-erasure point (see DEC-3).

**(C) STORAGE / REPRESENTATION — read only because the element is a boxed
value.** These are the bulk, and they disappear only when the *container*
de-boxes:

- `vm_value_eq` structural equality (`vm.c:1823-1836`, `switch (a.kind)` at
  `:1836`): `==`/`!=` on containers walks elements comparing by their runtime
  kind, purely because each element is a boxed `velo_lang_value_t`. With a
  monomorphized element store driven by the container's stamped `elem_kind`,
  this specializes.
- `OP_IN` membership (`vm.c:4511`, `switch (c.kind)`): dispatches on the
  container's runtime kind; the checker already knows the container type.
- The container-element reads inside INDEX/SET_INDEX/FOR_ITER/slice/tensor
  paths that pull an element out as a `velo_lang_value_t` and immediately read
  its `.kind` (e.g. `vm.c:2718`, `:2773`, `:2853` shape/index extraction;
  `:3489`, `:3914`, `:3932`, `:3981` string/list arms; `:4185` print arms).
  Each is a per-access box of a value that is about to become an operand — the
  exact cost `array.h:41-46` names: "the VM's operand stack is tagged — that is
  the VM's cost, not the array's … a per-ACCESS box … never a per-ELEMENT box
  in storage." The generalization of #72 is to remove the per-ELEMENT box for
  list/dict/set too, leaving (eventually) only the per-access operand shape.

**Bottom line of the census.** Of ~48 value-tag read sites, only **~10 encode
data the static type genuinely does not fix** (class A), and they cluster
entirely in four families — the `@extern` escape hatch, error-union/generator
"value-is-its-own-discriminant," union-match/nullable dispatch, and the
erased-generic fallback — **all of which the C backend also carries** (as a
by-value pointer, `velo_cgeu_*`, and `velo_cgproto`). The remaining ~38 are
dead/redundant (class B: ~24 — `OP_IN` dispatch, tensor int/array guards,
defensive native/dict/reflection guards) or pure storage (class C: ~14 —
`value_equal` + element scans `vm.c:1823+`/`:4553`, array-element unboxing
`array.c:108,127`, `nat_join` list-element read, debug-local accessors). The
prior epic's claim — "tag mostly UNREAD, slot deliberately kept" — checks out.
**There is no load-bearing per-slot tag left to justify the 16-byte union;**
every class-A tag is a discriminant that would become an explicit cell, not a
uniform slot field.

> **S0 AMENDMENT (implementation finding, gitea #72 slice S0 commit):** this
> census's ~48-site count is scoped to `vm.c` (plus the 3 `conv_tag` reads
> named separately in string.c and the one `native.c:1353` id() site) — it
> does not mention `astvalue.c` at all. S0's implementation swept the whole
> tree and found the macro sub-VM's reflect/reify layer
> (`src/velo/lang/astvalue.c`) carries **12 more genuine tag reads** — the
> same class of guard as the sites already named here (a struct/list-tagged
> value's shape check before walking it), not a new dispatch mechanism, so
> the deadness verdict above still holds. It also found **two sites entirely
> outside `src/velo/lang/`**: `src/velo/main.c`'s `print_lang_value`
> (the top-level-result printer's `any`/`var` residue fallback — the same
> erased-generic family as the `vm.c:1513-1514` site above) and
> `bench/bench_lang_eval.c` (the eval benchmark harness). All 15 were routed
> through `VELO_LANG_VALUE_TAG_READ()` and are covered by
> `tools/check_value_tag_reads.sh`'s scanned file list. **Also present, and
> deliberately NOT routed**: ~47 further `.kind` reads across
> `tests/unit/test_lang_{vm,eval,codegen,parity,astvalue}.c` — test-side
> assertions on a constructed value's tag, not runtime dispatch. They are
> fine to leave for S0 (the gate does not scan `tests/`), but a slice that
> actually shrinks or removes the field (S3+) will touch every one of them
> and should plan for that up front rather than discover it mid-slice.

---

## 2. The target — how the C backend represents a statically-typed value

(From the codegen census; file:line current-tree.) This is the shape a
de-boxed VM should converge toward.

- One enum `cg_ctype_t` (`codegen_internal.h`) computed from a node's `rtype`
  by `ctype_of_type` (`codegen.c:3385`) / `ctype_of(node)` (`codegen.c:3671`,
  reads `n->rtype` at `:3689`); emitted as a concrete C type by
  `emit_native_type` (`codegen.c:5699`). int/char → `int64_t`; float →
  `double`; bool → `bool`; str → `velo_cgstr *`; struct → `velo_user_<S> *`;
  containers → pointer to a monomorphized runtime object; tuple/errunion/
  range/closure/enum → by-value C structs. **No universal boxed value type
  exists in generated C.**
- **Containers are one monomorphized 64-bit-slot type.** `velo_list_i64
  { int64_t *items; len; cap; }` (`cgobj.h:168-172`) — no per-element tag, no
  size field. int/bool/enum stored directly; **float bit-reinterpreted** into
  the slot (`velo_cg_f64_to_slot`, `codegen.c:3865`); struct/str/list/dict
  stored as the raw pointer cast `(int64_t)`; the element's velo-type is
  re-derived on demand from `rtype` at each use (no `CT_LIST_STRUCT` family).
  Sets reuse list storage; dicts mirror it (`velo_cgdict`/`velo_cgdict_ii`).
- **The one legitimate discriminant: `velo_cgproto { int32_t tag; void *obj; }`**
  (`codegen.c:24862`), a 16-byte by-value pair used for **both** sum (`CT_SUM`)
  and protocol (`CT_PROTOCOL`) values — `ct_is_cgproto` = `CT_SUM ||
  CT_PROTOCOL` (`codegen.c:3707`). `obj == NULL` is None. Method dispatch is
  `switch (self.tag)`. As a container ELEMENT it rides the 64-bit slot **as a
  pointer to an arena-minted immutable copy of the pair**
  (`velo_cgproto_cell` `codegen.c:24877`, `_slot_get` `:24898`) — the
  lowering-gaps precedent (LG-S2, `docs/lowering-gaps-design.md`), which is
  explicitly modeled on the heterogeneous-tuple cell and **adds no boxing**.

**The crux fact:** even the fully de-boxed C backend keeps a `{tag,obj}` cell
where the value is a sum/protocol — because there the tag is *real data*. The
de-box target is not "zero tags"; it is "the tag appears **only** where it is
a discriminant, never as a uniform per-slot field."

**The VM already has the input it needs.** `rtype` is persisted on every node
by `velo_lang_typecheck_types` (`ast.h:605-612`) and read by BOTH backends;
`compiler.c` reads it 73 times (`compiler.c:623, 1073, 1100, 1288…`). The VM's
compiler specializes *opcodes* from it today; it does not specialize
*storage*. That is the entire gap.

---

## 3. The remove-vs-keep line (question 3)

| Thing | Verdict | Why |
|---|---|---|
| The uniform per-slot `.kind` on `velo_lang_value_t` | **REMOVE** (the goal) | It exists only because the slot is a tagged union; the checker fixed every static type, and opcodes already carry it. |
| Per-element tags in list/dict/set storage | **REMOVE** | Same reason, generalized to the heap. `Array[T]` already proves it (`array.h`). The container carries the static `elem_kind` (dict/set already stamp it via `VELO_CONTAINER_ARG`; list would too). |
| The **sum variant tag** (exception `struct\|string`; any future user sum on the VM) | **KEEP — as an explicit `{tag,obj}` cell**, not the uniform slot tag | Real data. Mirror `velo_cgproto`. |
| The **protocol `{tag,obj}`** discriminant | **KEEP — as an explicit cell** | Real data (dynamic dispatch target). |
| The **`@extern` handle** by-value copy | **KEEP** | Unmanaged foreign pointer; the "is this struct actually a handle" test is honest and isolated (`vm.c:1266`). |
| The generic-struct-behind-protocol erased-instantiation fallback | **KEEP as documented residue** (0 hits) | Closing it means stamping per-value instantiation metadata — a parallel type layer the language deliberately refuses (`vm.c:1286-1290`). |

The line is exactly the C backend's line: a tag survives **only** as a
sum/protocol discriminant cell, never as a uniform slot field.

---

## 4. The core representation DEC (question 2 — the crux)

**Options weighed** for how a stackless bytecode VM carries statically-typed
heterogeneous values without a uniform tagged slot:

- **(a) Uniform 8-byte untyped slot; the opcode knows the type.** The slot is
  a raw `union { int64_t i; double f; void *p; }` (8 bytes, no tag). Every
  opcode already carries or derives the static type (this is the state
  reached by the 2026-07-12 epic). Sum/protocol/exception values are a pointer
  to a `{tag,obj}` cell (reuse `velo_cgproto`'s shape). Containers store raw
  8-byte slots driven by their stamped `elem_kind` — floats bit-reinterpreted,
  exactly as `velo_list_i64` does. **This is precisely what the C backend
  does.**
- **(b) Type-specialized / monomorphized bytecode with typed operand
  regions.** Heavier: separate int-stack / float-stack / ref-stack. More
  invasive to the dispatch loop and the suspend/resume machinery (all
  execution state is heap-resident and must be saved across a park —
  `bytecode.h:9-14`), for no gain over (a) since (a)'s single 8-byte slot
  already holds any scalar or pointer.
- **(c) A typed operand stack (parallel tag array).** Keeps a tag but moves it
  out-of-band. Strictly worse than (a): same 16 bytes of traffic, more
  bookkeeping.
- **(d) Keep the uniform slot, drop only the tag.** This IS option (a) — a
  64-bit slot interpreted by the opcode, which is what codegen's list slot
  already is.

**RECOMMENDATION: option (a).** It is the only representation that (i) matches
the C backend one-for-one (so parity reasoning is "the VM slot now holds what
the C temp holds"), (ii) reuses the shipped `velo_cgproto` precedent for the
single legitimate discriminant with no new boxing, and (iii) is reachable
incrementally because the compiler already computes the per-node static type
that drives it. Sum/protocol/exception values become a pointer to a `{tag,obj}`
cell; every other value is a raw scalar or a borrowed pointer in an 8-byte
slot.

**Is it feasible incrementally while staying parity-green? Yes — but in a
specific order, because the operand-slot type and the container-element type
are the SAME type today.** You cannot shrink the scalar slot without also
shrinking the container element, since a list is `velo_lang_value_t *items`.
The lever that makes it incremental: **decouple the operand-stack slot type
from the container-element type first** (a thin box/unbox at the container↔
stack boundary, exactly the "boundary box, once" that `array.h:41-46` already
does for `Array[T]`), then de-box each container category behind that boundary
one at a time. Each step keeps `test_lang_parity` green because it changes
representation, never the computed value.

---

## 5. DEC list (rule each; recommendations attached)

**DEC-72-1 — Reframe the issue.** #72's title ("VM boxing removal") predates
the 2026-07-12 operational epic. Ruling needed: does #72 now mean
**(1a)** close the two documented residues + prove the tag dead (small), or
**(1b)** also shrink the value slot to 8 bytes and de-box containers (large),
or **(1c)** the full rewrite AND drop `.kind` everywhere?
*Recommendation: **(1a) now, (1b) only as a deferred epic, (1c) not.*** The
16-byte slot is already off the hot path; the win of (1b/1c) is memory/cache
(≈2× on container-heavy VM programs), not correctness or dispatch speed, and
the VM is the *non*-shipping backend (native C is the product surface).

**DEC-72-2 — Core representation** (question 2). *Recommendation: option (a)
— an 8-byte untyped slot, opcode-typed, with sum/protocol/exception as a
pointer to a `{tag,obj}` cell reusing the `velo_cgproto` shape.* (See §4.)

**DEC-72-3 — The remove/keep line** (question 3). *Recommendation: adopt §3
verbatim — remove the uniform per-slot tag and per-element container tags;
keep the sum/protocol/extern/erased-generic discriminants as explicit cells
or documented residues.*

**DEC-72-4 — Container element representation.** Two sub-options:
**(4a)** monomorphize container storage to raw 8-byte slots driven by the
stamped `elem_kind` (the C backend's `velo_list_i64` approach), or **(4b)**
leave containers 16-byte boxed and shrink only the operand stack/locals/consts.
*Recommendation: **(4a) if #72 proceeds to (1b)**, because (4b) leaves the
dominant cost (per-element boxing in the heap) unpaid and adds a permanent
box/unbox at every container access for no memory win. But (4a) is the bulk of
the work.*

**DEC-72-5 — Do it now, or hold?** *Recommendation: **HOLD the (1b) rewrite;
optionally do the (1a) residue-closing slices now.*** Rationale, stated
honestly so the user can overrule: (i) the maintainer already ruled the
16-byte slot stays "by design" and documented why (`backlog.md:142-157`); (ii)
the tag is already unread on the hot path, so this buys memory/cache, not
semantics; (iii) it is a large, pervasive rewrite (121 constructor sites +
every container op + the deep-copy/equality/`IN`/render walkers) whose only
consumer is the non-shipping backend; (iv) single-lane queue cadence — a
multi-slice VM rewrite would monopolize the lane. **A plan that says "bigger
than it's worth, and mostly already done" is a valid outcome, and this is
that plan** — subject to the user valuing the memory win or wanting the
north-star literally closed.

**DEC-72-6 — Deadness gate.** If (1a) proceeds: add a build-time/debug gate
that a value's `.kind` is read ONLY at the sanctioned discriminant sites
(a `VELO_LANG_VALUE_TAG_READ()` accessor macro + a grep/tidy gate, or a
Debug-only poisoned tag). This converts "the tag is dead" from a claim into a
pinned invariant before anyone removes the field. *Recommendation: yes — this
is the teeth for the whole effort.*

**DEC-72-7 — Teeth/parity policy.** Every slice keeps `test_lang_parity`
(`tests/unit/test_lang_parity.c` over `tests/lang_cases/parity.velo`) and the
`codegen_parity` system cases green, AND runs the VM under ASan (a de-box that
mis-sizes a slot or mis-reinterprets a float is a memory bug, not a wrong
number). *Recommendation: adopt; add a slot-size `_Static_assert` per slice so
a representation regression is a compile error.*

---

## 6. Incremental slice ladder (parity-green at every step)

Ordered smallest-first; each is independently shippable and reversible.

- **S0 — Deadness census gate (DEC-72-6).** Route every value-tag read through
  one accessor; add the gate. No representation change. Proves the current
  claim ("the tag is read in only class-A/erased sites") and freezes it. This
  is the smallest slice that produces durable value and is a prerequisite for
  everything below. *Teeth: plant a stray `.kind` read → gate fails.*

- **S1 — Make the exception discriminant explicit. SHIPPED 2026-09-11.** This
  bullet's original wording ("RAISE/EXC paths"; teeth phrased as "a catch that
  distinguishes a user error struct from a built-in error message") describes
  the OLD try/except surface — by the time S1 shipped,
  `docs/lang/error-model.md` slice 4 had already removed `raise`/`except`/
  `try` entirely (they are parse errors); the only remaining catch/error-union
  boundary is the errors-as-values model (`fail`, postfix `!`, `match` over a
  `T ! E`), and there is no "built-in error message" class to distinguish —
  built-in faults are task-fatal, not catchable, so the ACTUAL discriminant is
  "is this `T ! E` result its error-struct half or its ok half", not
  struct-vs-string. What shipped, scoped down from the bullet's literal ask
  (a persisted `{tag,obj}` cell threaded through RETURN/CALL/AWAIT for every
  fallible-typed value, mirroring `velo_cgeu_*` structurally — investigated
  and found NOT containable: the C backend's wrapping is pervasive, changing
  the very C function signature of every fallible task, and doing the same on
  the VM would ripple through RETURN/FAIL/CALL/AWAIT/GEN compilation for every
  fallible function, well past "the exception path"): a transient, computed
  `lang_eu_view_t { bool is_err; struct velo_lang_struct *err; }` +
  `lang_eu_classify()` (vm.c), the ONE named place the three genuine
  "value is its own discriminant" reads (a fallible generator's completion
  check, a fallible spawned child's result-copy type selection) now go
  through, replacing inline `.kind` comparisons duplicated across them — plus
  a `lang_value_is_struct`/`lang_value_struct_is` pair doing the same for the
  DECL-matching test `VELO_OP_MATCH_TYPE` uses (shared by `!`'s propagation
  and `match`'s struct-pattern arms; general, non-error-union sum/protocol
  matching is untouched, deliberately deferred with "any future user sum" in
  the table above). This still reads `VELO_LANG_VALUE_TAG_READ` internally —
  the VM keeps no representation separate from the payload without the larger
  rewrite above — so S1 is a NAMED-PREDICATE consolidation (CLAUDE.md's own
  "a condition read at 2+ sites becomes a named predicate" rule) plus one real
  precision fix (a fallible child's compound OK half now deep-copies through
  its real static type, `crt->elem`, instead of the blind runtime-tag
  fallback), not the full off-the-tag rewrite the original bullet imagined.
  *Teeth: VM==native on `examples/errors.velo` (a `match` distinguishing two
  error structs from the ok value); a mis-kind plant (`lang_eu_classify`
  forced to never report `is_err`) reproduced real test failures + a
  segfault, then cleanly reverted — proving the discriminant load-bearing.*

- **S2 — Document/pin the erased-generic residue (0-hit).** No code change if
  the user accepts it as permanent residue (recommended); otherwise design a
  per-value instantiation cell (NOT recommended — parallel type layer). This
  slice is a ruling, not a rewrite. NOT YET DONE as of S1.

> **The "if DEC-72-5 rules HOLD, stop here" framing below is SUPERSEDED by the
> 2026-09-11 pivot** (see the STATUS block at the top): the user chose
> incremental reduction over stopping, so S3+ remain live, contained-slice-at-
> -a-time work rather than a rejected large rewrite. The paragraph is kept for
> its own reasoning (the honest "tag stays load-bearing at ~78 sites either
> way" argument still holds), not as the ruling in force.

- **S3 — Decouple operand-slot type from container-element type.** Introduce a
  `velo_lang_slot_t` (8-byte untyped union) as the operand-stack/locals/consts
  type, with a box/unbox at the container↔stack boundary (the `array.h`
  "boundary box, once" pattern, generalized). Containers still hold 16-byte
  `velo_lang_value_t`. This is the enabling refactor; representation of stored
  data is unchanged, so parity is trivially preserved. *Teeth: full corpus,
  ASan; slot `_Static_assert(sizeof==8)`.*

- **S4 — De-box scalars end-to-end.** Operand stack/locals/consts become
  `velo_lang_slot_t`; scalar constructors stop writing a tag; float
  bit-reinterpret helper shared with codegen (`velo_cg_f64_to_slot` precedent).
  Containers still boxed behind the S3 boundary. *This is the first slice that
  removes real per-value boxing on the hot path.*

- **S5 — De-box list storage** (raw 8-byte slots + stamped `elem_kind`;
  specialize `vm_value_eq`/`OP_IN`/INDEX/FOR_ITER off `elem_kind`). Then
  **S6 — dict**, **S7 — set**, **S8 — struct fields**, each the same shape,
  each behind the boundary so the others stay green meanwhile.

- **S9 — Retire the boundary + drop `.kind`.** Once every store is a slot and
  every discriminant is an explicit cell, `velo_lang_value_t` collapses to
  `velo_lang_slot_t`; the box/unbox boundary is deleted; `.kind` is gone.
  `_Static_assert(sizeof(velo_lang_value_t) == 8)`.

**Smallest first slice that removes real boxing:** S4 (scalars), gated by the
one-refactor S3. **Smallest slice with durable value regardless of whether the
epic proceeds:** S0 (the deadness gate) — it is worth doing even under a HOLD
ruling, because it converts the maintainer's "the tag is unread" comment into
an enforced invariant.

---

## 7. The single biggest risk

**A de-boxed slot turns a class-C tag read that was silently correct into a
silent VM/native DIVERGENCE, and the parity suite cannot see a shape it does
not exercise.** The costliest defect class in this project is a VM/native
disagreement that fails no test (memory: *backend divergence*). Concretely:
float-in-a-slot bit-reinterpretation, a container whose `elem_kind` stamp is
wrong for a mixed int→float widened element (the VM widens container elements
today — `bytecode.h:174-178` notes statically-float values are FLOAT-tagged
"proven by a corpus-wide assert"; removing the tag removes that assert's
subject), and None-as-NULL-vs-None-as-tag confusion at a sum slot. Each is a
value bug, not a crash, so ASan does not catch it and parity catches it only
if `parity.velo` contains the shape.

Mitigations, in order: (1) the S0 deadness gate makes every surviving tag read
explicit and auditable *before* any removal; (2) reuse the C backend's exact
helpers (`velo_cg_f64_to_slot`, the `velo_cgproto` cell) so the two backends
compute float/None/sum representation with **one** piece of code, not two that
can drift; (3) treat the corpus as incomplete — extend `parity.velo` with the
mixed-int/float-container, None-in-sum-slot, and empty-container shapes as part
of each de-box slice, and run `tools/parity.sh` + `parity-asan.sh` over the
whole of `examples/` per slice; (4) the per-slice slot-size `_Static_assert`
so a representation regression is a compile error, not a runtime surprise.

---

## 8. Recommendation summary

- The operational de-box is **done**; #72's residue is representational.
- The **only coherent representation** is the C backend's: an 8-byte
  opcode-typed slot with sum/protocol/exception as a `{tag,obj}` cell
  (`velo_cgproto` shape). It **is** feasible incrementally and parity-green,
  via the S3 boundary that decouples the operand slot from the container
  element.
- But the win is **memory/cache on the non-shipping backend**, not
  correctness or dispatch — so the recommended action is **S0–S2 now (or
  nothing), HOLD S3–S9** until the memory win is actually wanted or the
  north-star is to be literally closed. The maintainer's standing "16 bytes by
  design" ruling (`backlog.md:142`) is compatible with S0–S2 and is the
  reason S3–S9 are a deferred epic rather than queue work.
