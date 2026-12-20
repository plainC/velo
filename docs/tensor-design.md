<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Tensor — a typed, unboxed array layer for velo (gitea #49)

## Current state (2026-10-10): COMPLETE -- #49 epic T1..T7 closed; post-epic items recorded

Status: the gitea #49 Tensor epic is CLOSED (see "The #49 Tensor epic --
CLOSED" in the doc). The doc is long (about 4900 lines): the T-phase sections
are the original plan with "as shipped" notes inline; the appended sections
after the epic-close (dynamic shapes, division/broadcast, singleton-axis
broadcast, run-time views, transcendentals) are classifier-epic (#109)
widenings, each marked SHIPPED in its heading.

Landed (short hashes from git log):
- Design: 7fc2c9d1; T6 design + DEC-T6-* ruled e3b32ed3; T7 design + DEC-T7-*
  ruled 3445831e
- T1 const generics (tasks only, DEC-49-T1-SPLIT): dc8ace9a
- T2 dtypes 11b8cefc; T2b fault positions 272cccd9
- T3 Array[T] raw block 64-aligned: c496e7e8
- T4 Tensor[T,[dims]] + views: 2d9efb9e; T4b symbolic dims 02848ce6
- T5 kernels + fusion: 949d8fcd; VM F32 divergence fix 3879878c
- T6 device story: T6-1 f45b396b, T6-2 2a218f0d, T6-3 0bc72e67, T6-4 99cce766
  (rulings 2de564af; pool pin 59d3d1e3; auto-detect 2a73b504)
- T7 autograd: T7-1 797a1b63, T7-2 3bdd457e, T7-3 85bb6807, T7-4 b680241f;
  T7-5 (C @grad retired in favour of the macro) 622855eb -- see
  tensor-macro-design
- Widening (fixed-shape into dynamic spelling, DEC-49-WIDEN): f12f0033
- Classifier-driven: Array/Tensor crossing #111 bfe97d73, 94f4e144;
  dyn shapes >rank 1 #112 f492bd11; `/` + scalar broadcast #116 dfa58b0d;
  singleton-axis broadcast #174 1b12299b; run-time row views #119 fc5d33c0;
  transcendentals #117 971ecb2d; mean/axis reductions #118 24f4357b
- Neural-network kernels (gitea #956 K1, #1706; docs/bible-app-design.md
  section 5): `erf`/`gelu` join the transcendentals' opcode and fusion step;
  `softmax` and the later row kernels live in tensorkern_nn.h
- Elementwise libm rows (gitea #1889, docs/tensor-surface-census.md T1-1):
  `sqrt log2 log10 log1p expm1 exp2 sin cos`, the same opcode and step
- Rank-1 onto rank-2 broadcast (K1 G6, DEC-TC-5 (a)): numpy's rule, gated to
  that rank pair in check_tensor_binary until #1900
- Binary rows (gitea #1892, docs/tensor-surface-census.md T1-4): `**` (float
  only), `//`, `%`, `maximum`, `minimum` ride the elementwise binary opcodes
  (`velo_tensor_op_t` grows POW/MAX/MIN/FLOORDIV/MOD, `velo_tensor_chk_f` /
  `_chk_i` carry the zero-divisor flag: `//` is DIVZERO, `%` the new MODZERO);
  never fused
- More libm rows (gitea #1890, docs/tensor-surface-census.md T1-2):
  `tan asin acos atan sinh cosh floor ceil trunc`, the same opcode and step;
  `floor ceil trunc` keep the float format
- Elementwise rows III (gitea #1891, docs/tensor-surface-census.md T1-3):
  `rsqrt square sign round silu softplus`, the same opcode and step

Open / residue:
- Post-epic (recorded, not built, per doc): loops in @grad bodies by
  unrolling (later superseded by VJPs-as-loops, #113 4f8862f3), graph
  CSE/DCE (CSE since done as @tensor_opt, #204 d72b96ee), cross-task
  gradients, higher-order gradients. Exact current status unverified.
- "Open questions": value-parameter defaults, bool/enum value params,
  per-block destructor, quantized storage (T6 DEC-T6-7: its own phase),
  and whether an accelerated kernel may answer differently (DEC-T6-3).
- No open DEC items in this doc; all DEC-T6-*, DEC-T7-1..6, DEC-T-DYN/DIV/VIEW ruled.
- Device MEMORY (T6's deferred half) is a later design (gitea #1829).

**Next slice reads:** the section for the phase touched (e.g. "T5 --
compute kernels + elementwise fusion", "T6 -- the device story", "T7 --
autograd"), "The #49 Tensor epic -- CLOSED" (post-epic list), "Constraints
that hold across every phase", and "Open questions". For classifier-era
changes read the matching widening section ("Dynamic shapes above rank 1",
"Division and the broadcast scalar", "Singleton-axis broadcasting",
"Run-time views"). Skip T1/T2 text unless touching const generics/dtypes.


The design step for the Tensor epic (user-approved, 2026-08-28). It absorbs
backlog **#73** ("refinement types, motivated by the array work"), whose own
conclusion was that *const-generic dimension parameters would give shape
agreement without a general refinement solver* — so this epic starts there
rather than at a solver, and #73 is closed by T1–T4 rather than implemented.

This is a design document with a phase plan, not a commitment log. Each phase
re-censuses before it starts: the recorded rule of this project is that a
widening un-masks the next constraint, and every one of the phases below
widens something.

The AI-language work AROUND the tensor type (gitea #50 — symbolic
dimensions, the numerical-guards/debugger D-track, elementwise fusion, the
device story, and the recorded declines) is planned in
`docs/ai-language-design.md`, which interleaves its slices into this
ladder rather than standing beside it.

## What is being built, and what it is for

A `Tensor` type an AI workload can actually use: dense numeric storage with a
**type-level shape**, so that the shape agreement of a matrix multiply —
`matmul(A: Tensor[F32, [M, K]], B: Tensor[F32, [K, N]])` — is a **compile
error** when it does not hold, not a runtime surprise. That is the case #73
identified as the one that pays: the constraint relates two ARGUMENTS, it is
statically known for the shapes that matter, and violating it is a
memory-safety bug rather than a wrong number.

Two properties of this project decide almost every question below, and they
are not negotiable inside the epic:

- **Both backends or neither.** A shape check enforced by the VM and erased
  natively is the silent-divergence class this project pays most for. Every
  rule here exists in `compiler.c`+`vm.c` *and* in `codegen.c`, or it does not
  exist.
- **No boxing.** A tensor element must reach the metal as a raw scalar. The
  VM's `velo_lang_value_t` is still a tagged union, and this epic is the first
  place where that tag is a *measurable* cost rather than an architectural
  wart — which is why T3 is written as the de-box pilot rather than as one more
  boxed container.

And one rule inherited from gitea #44 (the struct-invariant arc) settles the
error model in advance: **a violation is a compile error where the compiler can
see it, and a FAULT where it cannot** (the `DEC-4-FAULT-SEAM` precedent). No
third option — no unsound "trust the annotation", no `T!E` return-signature
change forced on every indexing expression.

## Phases

### T1 — const generics *(SHIPPED, TASKS ONLY — see DEC-49-T1-SPLIT below)*

Purely the value-parameter machinery. **No Tensor, no Array, no dtypes.**

A generic parameter list may carry VALUE parameters beside type parameters. On a
TASK this ships; on a STRUCT it is refused with a diagnostic naming
DEC-49-T1-SPLIT (below):

```velo
task matmul[M: int, N: int, K: int](...) -> ...   # ships
task fill[T, N: int](...) -> ...                  # ships (mixed)
struct Buf[N: int]: ...                           # REFUSED (T1b / T3)
struct Pair[T, N: int]: ...                       # REFUSED
```

The discriminator is the annotation: a bare name is a type parameter (the
existing form), `name: int` is a value parameter. `int` is the only value-param
type in v1 — `bool` and enums are cheap follow-ons, and `usize` does not exist
in velo, so it is not a candidate. There is no `<>` syntax; the language has
one compile-time bracket and this rides it.

Instantiation is **explicit**: `matmul[8, 4, 2](a, b)` at a call. AS SHIPPED
the explicit list is the WHOLE parameter list in declaration order — a type at
each type-parameter position and a constant int at each value one
(`fill[int, 8](x)`) — and a task with only TYPE parameters takes no bracket at
all, because inference remains their only mechanism. A values-only list is
refused, so admitting one later stays compatible. Each value argument must fold
to a compile-time constant int through the **one constant evaluator**
(`try_fold_int`, reached through the thin `fold_generic_value_arg` wrapper
beside `fold_meta_int`); a non-constant argument is a compile error naming the
parameter. There is no inference of value arguments in T1 — that arrives with
T4's shaped types, where a tensor's shape is what makes inference worth having
— and no defaults on value parameters (deferred; a default is a second folding
context and wants its own slice).

Clone identity keys on the **folded value**, so `Buf[8]` and `Buf[4 + 4]` are
one clone and `Buf[3]` and `Buf[4]` are two. Inside a clone the value parameter
is a `const` of type `int`: usable in expressions, usable in nested type
positions (`Buf[N]` inside a `Pair[T, N: int]` method), and foldable — so
`@compile_assert(N > 0, …)` works per clone, exactly the way `@typeof` already
does.

**The growth hazard is the whole risk of the phase.** `task f[N: int]()`
calling `f[N - 1]()` is reachable and terminates only if the author wrote a
base case; without a ceiling, a typo is an unbounded clone explosion in the
front end — the OOM class this box has already paid for twice. T1 therefore
ships an instantiation ceiling with a named diagnostic, pinned and
teeth-checked. AS SHIPPED the ceiling is the EXISTING distinct-instantiation
count cap (`TC_MAX_TASK_INSTS`, 64) rather than a new one, and the new code is
`value_steps` — the const-generic twin of `growth_steps`, which exists purely
to pick the DIAGNOSTIC. The type-growth chain deliberately scores a changed
value as *no* growth (`tuple_grows`): a bounded unroll is the same shape as a
runaway, so scoring it as growth would reject a legitimate 12-round unroll at
`TC_MAX_GROWTH_STEPS` (8).

Monomorphization is a **front-end** pass, so the backends see ordinary cloned
declarations and the backend delta is at or near zero. Clone names do reach
emitted symbols, which is why the codegen-parity cases pin absolute values
rather than "it compiled".

#### T1 census (2026-08-28) — the existing machinery is TYPE-ONLY, load-bearingly

The implementation attempt stopped at the census rather than improvising a
parallel clone mechanism. Three findings, each measured against the tree at
`f6f4ff36`, and the first is the one that decides the shape of the slice.

**(1) A generic struct's arguments ride `elem`/`key` on the recorded type
descriptor, which is PUBLIC and has no slot for a value.** A struct's type
arguments are not stored as a tuple at all: argument 0 goes into
`velo_lang_type_t.elem` and argument 1 into `.key` — literally the
list-element and dict-key slots, reused. That is why the checker calls
`validate_type_params(tc, sd, 2)` with the comment *"struct args live in
elem/key"*, and why a three-parameter struct is refused outright (measured:
`'Tri' has too many type parameters (at most 2 supported)`).

`repoint_rtype` (`typecheck.c:15073`) — the last leg of struct
monomorphization, which moves every recorded type from the generic decl to the
clone it binds — reconstructs each instantiation's tuple *from those two slots*
and requires a **unique** clone match. `Buf[4]` and `Buf[8]` would both present
as `{VELO_LT_STRUCT, sdecl=Buf, elem=NULL, key=NULL}`, so the walk would find
two clones and take its hard `"internal: no unique specialization"` arm.

This is not a prediction. The project has already met this exact class once —
two instantiations differing only inside a function type's signature, which a
descriptor also does not keep — and wrote a hand-crafted rejection for it,
reproduced here verbatim:

```
error: generic struct 'Holder' is instantiated at two types that differ only
in a function type's signature; its recorded types cannot tell these
instantiations apart
```

Carrying a value argument therefore means extending `velo_lang_type_t` — a
public header both backends navigate by — and then teaching
`velo_lang_type_eq` (the ONE definition of type identity for every consumer),
`project_type`, `type_from_rtype`, `rtype_concrete`, `desc_type_same`,
`normalize_inst_type` and `repoint_rtype`, plus codegen's ~13 live
struct-specialization sites, `compiler.c`'s `cc_bind_struct_tvars` /
`cc_scan_insts` / `cc_collect_insts`, and `vm.c`'s `subst_field_rtype`. A
value-generic **struct** is a descriptor change, not a checker change.

**(2) There is no explicit call-site instantiation syntax, and a value
argument cannot be inferred.** Task type arguments are *always* inferred from
the argument types (`docs/lang/README.md`: "The type argument is inferred at
the use site"); `f[int](x)` parses as a subscript and is refused (measured:
`generic task 'ident' cannot be used as a value`), and the multi-argument form
does not parse at all (measured: `expected ']' but got COMMA`). A value
parameter appears in no argument type in T1, so there is nothing to infer
from — explicit syntax is *mandatory* for the task form, and the parser cannot
tell `f[8](x)` from a subscript without a checker-level decision.

**(3) The binding path is `type_t`-valued end to end.**
`tvar_binding_t {var; type_t bound;}` feeds `unify` / `subst` / `inst_tuple`
into a `type_t tuple[]` on four table structs, deduped by `inst_type_same`,
named by `mangle_type`, and bounded by
`growth_steps` / `tuple_grows` / `type_contains` / `type_depth`. And
`subst_tparams` substitutes **only `VELO_AST_TYPE` nodes** — deliberately never
an `IDENT` — so `N` used in an *expression* has no substitution arm to extend.

**What is already right, and should be reused rather than rebuilt:**

- **The recursion ceiling exists in the right shape.** `growth_steps` walks the
  instantiation ancestry through `tc_mono_ref_t.parent`, and
  `TC_MAX_TASK_INSTS` (64 — which MUST equal codegen's `VELO_CG_MAX_INSTS`)
  caps distinct instantiations. A value-generic `f[N]` calling `f[N - 1]`
  produces one distinct instantiation per round, so the count cap *would* fire
  and the front end *would* terminate. What it needs is a value-ancestry arm
  (the TYPE never grows, so `growth_steps` scores 0) and a diagnostic that
  names const-generic recursion instead of "more than 64 distinct types".
- **The generic fences are already uniform and would cover value params for
  free.** Every one of the fifteen is the same predicate,
  `decl->c != NULL && decl->c->items.count > 0` — including #44 slice 4b-1's
  *"a generic struct may not carry an invariant yet"* and the fallible-task
  fence. A value-generic or mixed decl satisfies it identically.
- **Clone naming extends cleanly.** Names are byte-appended around
  `VELO_MANGLE_JOINT_GENERIC` (`___G___`), so embedding a folded value is one
  arm in `mangle_type`, and folded-argument canonicalization falls out of
  keying the clone cache on the folded value.

**The consequence for slicing.** Value-generic **tasks** avoid finding (1)
entirely: a task clone is selected by retargeting the CALL NODE
(`tc_call_site_t` → `retarget_calls`), never by matching a recorded
descriptor, and generic tasks are fully erased before either backend. So a
tasks-only T1 is bounded by findings (2) and (3). Value-generic and mixed
**structs** — which `Tensor[T, [dims]]` ultimately needs — require the
descriptor work in (1) first, and that is its own slice: call it **T1a
(descriptor value arguments)** ahead of **T1b (the surface)**. Deciding that
split is a queue decision, not an implementation one.

#### What T1 actually shipped (2026-08-28)

The census's three findings held. Finding (1) never applied, exactly as
predicted, because a task clone is selected by retargeting the CALL NODE. The
work was (2) and (3), and the shapes chosen for each:

- **(2) the call-site syntax.** The bracket is parsed as an ordinary
  postfix subscript, widened to accept a comma-separated list (`VELO_AST_INDEX`
  now carries the EXTRA arguments in `items`, empty for every ordinary
  subscript). Which of the two a bracket IS stays a CHECKER decision, taken at
  the last moment before the function-value arm of `check_call`: a local of the
  same name shadows (so `fs[0](3)` keeps its meaning) and the base must name a
  GENERIC TASK, which is a hard error in every program that compiles today
  ("generic task 'f' cannot be used as a value"). `retarget_calls` then
  COLLAPSES the bracket onto the plain clone name, so no backend ever meets one;
  a multi-argument bracket that is *not* an instantiation is refused by the
  checker's index arm.
- **(3) the binding path.** A task's instantiation tuple became `tc_garg_t` —
  one slot that is either a `type_t` or a folded `int64_t` — rather than a
  parallel value array, because the tuple's POSITIONS index the decl's `[…]`
  list and `subst_tparams` walks the two against each other. ONE comparator
  (`garg_same`) and ONE mangle spelling (`mangle_garg`, `n8` / `nm3` after the
  generic joint) read it. STRUCT tables stay `type_t`-valued and are adapted
  into the garg view at the two shared walks. `subst_tparams` gained an IDENT
  arm that splices the folded literal, which is sound only because the value
  parameter's NAME IS RESERVED inside its task: a whitelist scan
  (`check_value_tparam_name_free`) refuses the name under any node kind but a
  bare expression IDENT, which closes every re-binding construct at once —
  including the ones a later slice adds.

**DECIDED (DEC-49-T1-SPLIT, 2026-08-28): T1 is TASKS-ONLY.** `task
matmul[M: int, N: int, K: int]` ships with explicit call-site instantiation;
`struct Buf[N: int]` / `struct Pair[T, N: int]` are REFUSED with a diagnostic
naming this decision. The descriptor value slot is deferred INTO T3's design,
where its real consumer lives — the builtin `Array[T, N]` needs one narrow
descriptor field, not the full user-struct clone surgery — per the project's
add-the-capability-when-its-consumer-exists rule. User-struct value-generics
(T1b) are not on the epic's critical path and land only if something needs
them.

### T2 — dtypes as STORAGE-ONLY element types *(SHIPPED — see below)*

`F32`, `F16`, `BF16`, `FP8`, `INT4` and friends are **storage formats, not
scalar types**. A read widens to velo's existing `float` / `int`; a write
narrows back. There is no new arithmetic, no new literal syntax, no new
promotion lattice — and above all **no new scalar type in the type system**,
because a new scalar is a change to every operator table, both backends' value
model, and the boxing invariant, for a feature whose whole point is the shape
of the *storage*.

Convert-on-access is what makes the exotic formats affordable: `INT4` is a
packing rule, `BF16` is a rounding rule, and both live entirely in the
element accessor. The cost is explicit — a kernel that wants to compute *in*
F16 does not get to, in T2 — and that is the right trade for a phase whose job
is to make storage cheap without making the language bigger.

#### What T2 shipped (2026-08-28)

**ZERO user-visible surface.** No new syntax, no new type, no reserved name, no
`docs/lang/README.md` section — nothing a program can write changed. T2 lands
the conversion machinery *standalone*, one phase ahead of its consumer, because
its arithmetic is the subtle part of the epic and it is far cheaper to pin
bit-exactly on its own than underneath `Array[T]`.

- **`include/velo/lang/dtype.h`** — a leaf header on the `int_ops.h` /
  `bitops.h` model: `static inline` only, `<stdbool.h> <stddef.h> <stdint.h>
  <string.h>`, belongs to no layer, and written to be included VERBATIM by the C
  the backend emits. It carries the enum, ONE table row per dtype (name, width,
  class), the conversions, and the element accessors (`velo_dtype_load_f64` /
  `_load_i64` / `_store_f64` / `_store_i64`, indexed in ELEMENTS).
- **`velo_lang_dtype_from_name` + `velo_lang_dtype_compute_kind`**
  (`include/velo/lang/typecheck.h`, `src/velo/lang/typecheck.c`) — the
  checker's half: surface spelling → dtype id → the velo compute type it widens
  to (`VELO_LT_FLOAT` / `VELO_LT_INT`, `VELO_LT_ANY` for a reserved id). Both
  are questions only the COMPILER asks — generated code embeds a dtype id as a
  constant and never spells one — so they sit on this side of the seam and
  every emitted translation unit is spared a `strcmp` loop and a
  `velo_lang_type_kind_t`. Neither keeps a second list of dtypes; both read the
  leaf's one table. **Not `type.h`**: a review measured that placing them there
  took `type.h` from 307 to 1168 preprocessed lines across the fifteen headers
  and sources that include it, for zero consumers. No consumer yet; T3 wires
  them.

  **Naming is NOT settled** — the `F32`/`BF16` spelling is recorded as
  **R12 (PROPOSED)** in `docs/lang/naming.md` and needs the maintainer's
  ruling. It is still free: T2 ships no user-visible surface, so a different
  answer is one table, one lang case and this document.

**The v1 set and the deferrals.** `F64 F32 F16 BF16` (ids 0-3) and
`I64 I32 I16 I8 U8` (ids 8-12), in a **banded enum with reserved gaps**: floats
[0, 8), integers [8, 16). The headroom is not cosmetic — a dtype id is a
compile-time constant T3's emitted C will embed, so renumbering would put a velo
binary out of step with C an earlier one emitted. Two deferrals, each for a
reason that is not "one more row":

- **FP8** (ids 4-7 reserved). There are **two** incompatible formats in
  production use, `e4m3` and `e5m2`, and `e4m3` has vendor variants that
  disagree about whether the all-ones exponent is Inf or an extra finite binade.
  Picking one silently would bake a wrong answer into stored data; carrying both
  is a *surface* decision, not a conversion one.
- **INT4** (ids 13-15 reserved, with the unsigned widths). Sub-byte, so it
  changes the **block layout** rather than the accessor: `velo_dtype_size` stops
  being expressible in whole bytes, and every stride, offset and allocation in
  T3 would have to learn about nibble packing. It belongs in the phase that owns
  the block.

**The design calls, each recorded here because a later phase will want to know
they were decided rather than defaulted:**

- **Narrowing rounds to nearest, ties to even, in ONE step from the binary64
  input.** Not via `float`: narrowing through binary32 first would round twice,
  and a double rounding disagrees with the correctly-rounded answer for exactly
  the inputs near a tie. That single-step requirement is why the kernel is
  *parameterised* by `(exp_bits, mant_bits)` instead of written once per format.
- **BF16 narrowing is therefore NOT a truncation of the top 16 bits.** The
  shortcut is common and it is a different function — biased toward zero, half
  an ulp worse on average. The familiar "top 16 bits of an f32, rounded to
  nearest even" rule is the special case of ours for values already exactly
  representable in binary32. `test_dtype_bf16_is_not_a_truncation` pins the
  discriminating value on its own.
- **Integer narrowing WRAPS (two's complement), totally and silently.** Same
  call `int_ops.h` already made for velo's `int` arithmetic, so the language
  does not answer "what does overflow do?" two ways. The reason this layer may
  be total is that the design puts the check at the CALLER: a write that breaks
  a declared range is a compile error where the compiler can see it and a FAULT
  where it cannot (the #44 `DEC-4-FAULT-SEAM` precedent). A saturating or
  faulting store *here* would either pre-empt that decision or duplicate it.
- **Every accessor is TOTAL** — an invalid or reserved id, and a mismatched
  accessor family (`load_i64` on `F32`), have defined answers (0 / no-op) rather
  than a precondition. bitops.h's posture: a wrapper whose contract is "must
  not be X" pushes the hazard onto every caller.
- **Widening is EXACT** for every finite value and infinity — that is the
  contract T3 relies on: `load` then `store` at the same dtype is the identity
  on the ENCODING, so a read-modify-write that changes nothing changes nothing.
  A NaN keeps its leading payload bits and is QUIETED (IEEE `convertFormat`), in
  both directions; narrowing additionally forces the payload non-zero, so a NaN
  can never narrow into an Inf.
- **The dispatch has exactly ONE axis: F32.** The compiler's own `(float)` /
  `(double)` conversions are correctly rounded and one instruction, so F32 uses
  them and `VELO_DTYPE_FORCE_SOFTWARE` selects the portable kernel instead —
  the `VELO_BITOPS_FORCE_SOFTWARE` discipline, second TU and all. That switch is
  not a tuning knob; it is what makes the software kernel testable against an
  **independent oracle**, since the arm the differential validates is the same
  code F16 and BF16 run with different parameters. **F16 and BF16 have no fast
  arm**, deliberately: `_Float16` / `__fp16` / `__bf16` differ per compiler and
  per target, the emitted C is compiled by a compiler we do not choose, and
  element-at-a-time is the wrong place to buy speed for these anyway — T5 owns
  the kernels, and a vectorised conversion is a property of the LOOP.
- **`F32`, `BF16`, … RESERVE NOTHING in user scope.** They will be recognised
  contextually inside the `Array[...]` / `Tensor[...]` bracket, the way `where`
  is contextual (#44 slice 1). `tests/lang_cases/typecheck.velo`'s
  `dtype_names_free` pins a program that names a struct, an enum, a field, a
  method and a local after dtypes, so the day T3 introduces the bracket a
  lexer-level shortcut turns a case red instead of somebody's program.

**How the arithmetic is pinned** (`tests/unit/test_dtype.c`, 16 cases): vectors
whose expected encodings come from an independent Python oracle (exhaustive
`Fraction` search, cross-checked for F16 against CPython's `struct.pack('>e')`,
generator reproduced in the file); an **exhaustive** widen/narrow round trip
over all 65536 F16 and all 65536 BF16 encodings; and the F32 differential
against the compiler. Plus `dtype_header_emitted_c_flags`, a ctest case that
compiles the header under `tools/codegen_parity.cflags` — **delete it in T3**,
when generated C includes the header and the parity suite covers it for free.

### T2b — runtime fault positions *(SHIPPED)*

A seam slice, and it is sequenced here rather than bolted on later for one
reason: **T3's dynamic bounds checks and T4's dynamic shape checks multiply the
number of runtime-fault sites in a program by an order of magnitude**, and
today neither backend can say *where* a fault happened. MEASURED 2026-08-28, an
out-of-range list index under the VM:

```
velo: error: index out of range
```

— no file, no line, no column, where every *compile-time* diagnostic in this
project carries `path:line:col`. The native backend is no better placed: its
`velo_cgfault_*` variants carry a code (`velo_cgfault_code`) and nothing else.
Adding positions after a thousand new fault sites exist is a retrofit; adding
them first means every tensor fault is born with a location.

Two halves, one per backend, and they must agree on what a position IS. What
shipped, and where it differs from the sketch above:

- **VM** — a **per-chunk position side table** (`velo_chunk_t.positions`), a row
  per `path:line:col` appended by the ONE `emit()` chokepoint whenever the
  position changes. The bytecode format is untouched — `velo_instr_t` is still
  two fields — and the table is read at exactly one place, the `done:` epilogue,
  which every `goto done` fault site in the dispatch loop already passes
  through. So all of them were positioned by one lookup rather than one edit
  each.
- **Native** — a **per-TU fault-site table** (`velo__sites[]`) plus a
  `velo_cg_fault_site()` accessor emitted at the tail of the unit, and a
  thread-local site slot the emitter latches from each statement's existing
  fault edge. NOT a `velo_cgfault_code` variant, and that is the census's
  finding: the high-frequency fault classes (every index, key, and checked
  division) are raised INSIDE the fixed `static inline` runtime in `cgrt.h` /
  `cgobj.h`, which is handed the error word and nothing else — a site-carrying
  fault call would have covered ~15 emitted sites and missed the ~35 that
  matter. Recording where the latch is OBSERVED covers every class at once, and
  costs nothing on the happy path (the store is inside the fault branch).
  The slot is thread-local rather than per-task because an emitted HELPER
  function has only the error pointer; a per-task slot would have positioned a
  fault inside an imported helper at its caller's line.

**The agreed granularity is the STATEMENT**, which is a cross-backend decision
rather than either backend's limit: the VM could name the instruction, but a
finer VM position would disagree with the C backend's guard, and a fault prints
nothing to stdout on either side — a divergence there is invisible to every
output diff.

This is deliberately not a tensor feature. It is the reason the tensor faults
in T3 and T4 can be specified as "faults *at this line*" rather than "faults".
The ASYNC family is covered by the same seam and needed no hunt: the ~20 async
fault edges are handed the TASK declaration and never the statement, so a
`cur_fault_site` cursor on `cg_t` — set by the two async statement loops and by
`lower_native_stmt`, read by `emit_fault_bail_goto`, the async walker's ONE
mandatory leave — positions all of them at once. An awaited child's failure is
reported at the `await`, matching the VM.

The residue is named in `docs/lang/README.md`: a fault raised in a `return`
expression is attributed to the call statement natively (the two `return` /
`fail` statements are exempt from the fault edge), and a fault relayed out of a
sub-VM (a `__str__` render, a native builtin) carries the calling statement's
position on the VM.

### T3 — the raw block, and `Array[T]` / `Array[T, N]` *(SHIPPED — see below)*

A 64-byte-aligned raw storage block plus a 1-D array type over it. Host memory
only; no strides, no views, no gradient. **Raw unboxed element storage on both
backends** — this is the de-box pilot, and it is deliberately the smallest
shape that forces the question: a VM list stores tagged `velo_lang_value_t`
today, and an `Array[F32, 1024]` that did the same would be 16× the memory and
a tag test per element.

`Array[T, N]` takes its length from T1's const generics and is statically
bounds-checkable; `Array[T]` is dynamic and bounds-checks at run time, faulting
on violation. Both spellings, one type — which is the seam the checker needs
anyway, since T4 unifies `Array` into `Tensor` at exactly this joint.

The alignment groundwork already exists: `@align[64]` and
`velo_arena_alloc_aligned` are in the tree, so T3 spends its budget on the
element accessor and the VM's storage path, not on allocator work.

#### What T3 shipped (2026-08-28)

The user surface is `docs/lang/README.md`'s Array section; what follows is the
part that is not surface. Native examples 163 -> 164.

**The VM object is the de-box PRECEDENT, and it is written to be copied.**
`include/velo/lang/array.h` carries the reasoning at length; the three
properties, in short:

1. **The element type is STATIC, so no tag is stored.** The tag on
   `velo_lang_value_t` answers a question the type system already answered. A
   container whose element type is *not* static cannot be de-boxed this way,
   and must not be de-boxed some other way.
2. **The accessor is SELECTED FROM `velo_dtype_class`, never chosen by a
   caller.** There are exactly three sites that read the class — the checker's
   `array_elem_type` (which types `a[i]`), the VM's
   `velo_lang_array_get`/`_set`, and the emitter's `array_accessor` — and each
   reads it once. A float-class dtype therefore cannot reach an integer
   accessor: the pair is nowhere spelled independently, so the mismatch is
   *unrepresentable* rather than checked. This is the T2 design note acted on.
3. **Boxing happens at the BOUNDARY, once, and only in the VM.** Reading an
   element hands back a `velo_lang_value_t` because the VM's operand stack is
   tagged — a per-ACCESS box of something that immediately becomes an operand,
   not a per-ELEMENT box in storage. The C backend has no such boundary and
   reads the raw element straight into a `double` / `int64_t`.

**The descriptor value slot (census obligation 2).** `velo_lang_type_t` gains
two fields read ONLY under `kind == VELO_LT_ARRAY`: `alen` (the element count,
or `VELO_LT_ARRAY_DYNAMIC = -1`) and `dtype` (a `velo_dtype_t` id held as a
plain integer, so `type.h` needs no `dtype.h` dependency — the same measured
header-weight call T2 made). `velo_lang_type_eq` gains an arm comparing both,
so `Array[F32, 8]`, `Array[F32, 9]` and `Array[F32]` are three descriptors;
assignability is STRICT in both directions. (`velo_lang_type_eq` still is —
DEC-49-WIDEN relaxed ASSIGNABILITY one-directionally and left IDENTITY alone.
See *The fixed -> dynamic widening* under T4.)

**This does NOT reopen the T1 census's user-struct problem, and the reason is
structural rather than careful.** T1 finding (1) was that a generic STRUCT's
type arguments ride `elem`/`key` — the list-element and dict-key slots, reused
— and that `repoint_rtype` reconstructs an instantiation's argument tuple FROM
those two slots, requiring a unique clone match. Every reader that would be
confused by a value argument is a reader of `elem`/`key` on a STRUCT
descriptor. `Array` is a BUILTIN: no struct-specialization site reads the two
new fields, no reader of `elem`/`key` changes meaning, and the checker never
clones anything for an Array. The slot is narrow in exactly the dimension the
census said mattered. (User-struct value generics — T1b — are still the
descriptor rewrite that census described; nothing here made them cheaper.)

**The allocator consolidation (census obligation 1, gitea #45 item 2): NOTHING
TO CONSOLIDATE, and a real gap beside it.** Both implementations were read.
`struct velo_region` (`src/velo/core/region.c`) is *literally* `velo_arena_t
arena` plus one `velo_region_state_t` — the "region = arena + ownership state
machine" shape is not a target state, it is the current code. `region.c` is 139
lines of which the allocation logic is five one-line delegations to
`velo_arena_*`; every chunk-chain, fit, grow, reset and rewind mechanic exists
once, in `arena.c`. There is no duplicated bump allocator and therefore no
drift risk to close.

Flattening the region type further was considered and DECLINED: its opacity is
load-bearing (`include/velo/region.h` says so), the one function that hands out
the raw arena does it behind a `BUILDING` assert that every emitted deep-copy
site passes through, and the two allocators have opposite lifetime models —
merging their headers would put `velo_arena_reset`/`_rewind` in reach of a
SEALED region, which is a use-after-free with no assert to catch it.

**What the census DID find is the reason T3's crossing fence is not
arbitrary:** `velo_region_alloc` has no over-aligned entry point. It hardcodes
`velo_arena_alloc` at `VELO_ARENA_ALIGN`, so a region cannot produce a
64-byte-aligned block at all. The crossing slice therefore begins with
`velo_region_alloc_aligned` (a small, mechanical addition mirroring
`velo_arena_alloc_aligned`), not with emitter work. That is a prerequisite for
the crossing, not for T3 — which is why T3 fences instead. **That slice has
since landed in two slices — see *The crossing slice* and *The container
element and the `!` ok half* below.**

**The v1 fence takes TWO mechanisms, and finding out why is the most valuable
thing this phase learned.** `array_fence` in `typecheck.c` refuses an Array as
a container element, a dict key/value, a tuple position, a struct field, a
channel element, a spawn parameter and a spawned result — a CHECKER refusal
rather than a native gate decline, because a decline would leave the VM running
a program the C backend cannot lower.

But a fence is a **whitelist of POSITIONS**, and it can only refuse a position
somebody listed. Seven were missed, none by carelessness: four wrappers found
by probing (the table above), and then — found in review, under ASan — every
container type that is INFERRED rather than annotated. `return [a]` from a task
with no return annotation, and the tuple / dict / comprehension variants,
presented a LIST to the spawn fence, crossed, and **heap-use-after-freed** when
the child's pool released the block under the parent.

So the GUARANTEE is `lang_value_deepcopy`'s `VELO_LANG_ARRAY` arm, beside the
File / Socket / Func refusals: it refuses the COPY rather than enumerating the
routes to one, and `cow_value_kind` already routes an Array to it. The fence
remains, and the inference sites were added to it, because a program that gets
a message naming the position is better served than one that gets a runtime
failure — but the arm is what makes the property TRUE.

The general form, for the next phase that fences a type: **enumerating the ways
a value can travel is a diagnostic; refusing the operation it travels by is a
guarantee.** Ship both, and do not let the first one's comment claim the
second one's property.

**FOUR POSITIONS THE FENCE MISSED ON ITS FIRST WRITING**, all found by probing
the tree rather than by argument, and all recorded here because they share one
shape a later phase will meet again. The spawn fence reads the callee's
DECLARED parameter and return types, so any construct that WRAPS an Array in
something else presents the wrapper to it and passes:

| wrapper | what it really is | closed where |
|---|---|---|
| `*args: Array[F32]` | a `List[Array[F32]]` | the variadic's signature build |
| `**kwargs: Array[F32]` | a `Dict[str, Array[F32]]` | ditto |
| `Box[Array[F32]]` | a struct whose field type is a type VARIABLE at the declaration | BOTH points where a type argument becomes concrete — the annotation and the constructor |
| `-> Array[F32] ! IoError` | a union whose ok half travels as the bare T | the `T ! E` annotation arm |

The first and third were MEASURED crossing: `spawn` of a variadic task and of a
generic-struct-at-Array both ran, handing a child a borrowed pointer into the
parent's pool. Each is now closed where the wrapper is FORMED, which is the
only place the concrete argument exists. A fifth, `type A = Array[F32] where
…`, is refused for a different reason — it is a cross-product with #44 slice
4a, whose rule is that a by-reference base's predicate may only test `self`
against None, and an Array is never None.

Iteration and `print` are fenced separately, each for its own reason: every
other iterable feeds ONE indexed protocol whose element arrives as a 64-bit
slot, which a widened Array element does not; and a whole-block render would
have to agree element-for-element across two independent float formatters over
a block that may hold 2^28 of them. Both messages carry the one-line rewrite.

**One ergonomic consequence of STRICT assignability, recorded rather than
fixed.** `Array[F32, 8]` does not pass to a parameter of type `Array[F32]`, so
a helper that works for any length must take the dynamic spelling and a fixed
Array cannot be handed to one. The relaxation — a one-directional fixed-to-
dynamic widening, which is runtime-identical and only *forgets* the length —
is sound and compatible (widening a relation cannot break a program that
compiles), but it is a coercion, and this phase shipped the strict rule the
plan asked for. **Open for the maintainer.** — **RULED 2026-08-29
(DEC-49-WIDEN): the widening ships.** The consequence recorded here is the one
that was fixed; see *The fixed -> dynamic widening* under T4.

**Deleted, as T2 promised:** `dtype_header_emitted_c_flags`. Generated C now
includes `velo/lang/dtype.h` through `cgarray.h`, so the codegen-parity suite
compiles the header under the real flags on every Array case.

**Still deferred inside T3:** FP8 and INT4 (T2's reserved ids — INT4 changes
the block layout, which is now `velo_array_bytes`'s single copy in `dtype.h`),
a from-list constructor, slicing, and `Array` as a generic type argument (it
has no annotation spelling to substitute, so `ty_spelling` refuses it with an
existing diagnostic).

#### The crossing slice (gitea #111, SHIPPED — `bfe97d73`)

**THE FENCE-LIFT FINDING IS THAT THERE WERE NO COMPILE ERRORS**, and it is the
most useful thing this slice learned. The discipline says to delete the fence
in a throwaway copy, build, and read the diagnostics — they name the emitter
arms you owe. Here the lift (checker `array_fence` off, `CT_ARRAY` admitted at
the spawn-arg funnel, the await gate, the struct-field copyability walk, the
container-element rule and `eu_cname_buf`) produced **six probes that all
emitted, all compiled, and four of which printed the RIGHT ANSWER**. A
`velo_cgarray *` is a pointer, so every crossing site already had an arm for
it: the *shallow* one. What the probes actually returned was `1.4013e-45` where
`2` was meant, a `5.96046e-08` F16 read, and — on the VM side — a refusal and
one SIGSEGV. In other words the fence was not protecting against an unlowerable
construct; it was protecting against a **use-after-free that prints the right
number until the arena is reused**. A slice that had reasoned from compile
errors alone would have shipped nothing and believed it was done.

**What shipped.**

| layer | what |
|---|---|
| core | `velo_region_alloc_aligned` (region.h/.c) — the over-aligned entry point the census named, plus `tests/unit/test_region_aligned.c` (alignment holds across a chunk boundary and for an oversized allocation, which is where a hand-rolled one goes wrong) |
| shared | `velo_tensor_pack` (dtype.h) — THE ONE materialization rule, called by both backends; and `velo_array_block_aligned`, the one predicate both block minters assert on |
| VM | `velo_lang_array_copy` (array.h/.c); `lang_value_deepcopy`'s ARRAY arm now COPIES instead of refusing; `value_pools_t` gained its seventh pool; the spawn-site snapshot copies a non-pfor Array argument |
| native | `velo_cgarray_copy` (cgarray.h) — the one crossing copy, its doc listing every emission site; `ARG_COPY_ARRAY`; arms in the struct-field copy, the spawn-arg snapshot and the child's result fulfill |
| gates | `type_crosses_by_aligned_copy` — the ONE predicate every site that used to refuse now asks |
| checker | `array_fence` removed at the struct field and at the spawn parameter/result |

**THE COPY IS NOW THE GUARANTEE, WHICH IS THE SAME MECHANISM TURNED AROUND.**
T3's lesson was that *enumerating the ways a value can travel is a diagnostic;
refusing the operation it travels by is a guarantee* — and the guarantee was
`lang_value_deepcopy`'s ARRAY arm refusing the copy. That arm now performs one.
The property is unchanged in the direction that matters: it is still keyed on
the value REACHING a copy rather than on a list of positions, so a position the
fence forgets is deep-copied rather than dangling. Seven misses cost an ASan
heap-use-after-free last time; the same seven would now be slow, not unsound.

**A VIEW IS MATERIALIZED**, and this is the load-bearing detail of
`velo_tensor_pack`. A view's descriptor records the view's own extents and
nothing about the base, so "copy the underlying block" is not expressible from
it; and copying the descriptor hands the consumer a borrowed pointer into
memory the producer is about to free — the worse half T3's own fence note
predicted. So the copy is a fresh compact row-major base of the VIEW's shape.
Unobservable through the surface (every read is defined by shape and the index
rule; nothing reports a stride), and it makes the copy a legal `reshape` source
where a transposed original is not.

**THE PARALLEL-FOR SHARE SURVIVES, and it needed a second marker.** gitea #79's
child takes its result buffer BY POINTER. Before this slice, "the argument is
an Array" was a sufficient test for that, because every other Array crossing
was refused; now it is not. The `pfor_spawn` flag (ast.h) is therefore set at
BOTH ends of the edge — on the SPAWN (read by the checker, the native
spawn-arg gate, and the VM through a new `VELO_SPAWN_PFOR_BIT` in the opcode,
since the AST marker does not survive compilation) and on each synthesized
child PARAM (read by `param_arg_copy_kind`, whose single answer drives all four
region sites at once). One flag, one rule, two readers that cannot disagree.

**THE ALIGNMENT NEEDED AN ASSERT OF ITS OWN.** Nothing in the tree catches a
block that has lost `VELO_ARRAY_ALIGN`: the accel arm's `accel_base` tests the
ELEMENT size — 4 or 8 bytes — so a 16-byte-aligned block passes it and the
failure becomes a slower kernel here and a fault on a stricter ISA elsewhere,
with no trace back to the allocation. Planting the plain allocation proved it
(green), so `velo_array_block_aligned` was added and asserted at both minters;
re-planting then aborted 6 of the 8 crossing cases.

**FIVE THINGS THE REVIEW CORRECTED, all of them claims rather than code.** The
slice's own comments asserted properties that were not true, which is this
project's recorded failure mode rather than a new one: `velo_cgarray_copy`'s
reader list named two sites that do not exist (a `!` ok half; a
`velo_cglist_array_dup` that is nowhere in the tree) and omitted the real
spawn-argument emitter; `type_crosses_by_aligned_copy`'s doc named five
readers of which three read nothing, while the two sites the predicate exists
to de-duplicate still used inline `ctype` tests (now routed through it);
`chan_holder_t`'s new pool was called dead when a `Chan[W]` whose `W` holds an
Array mints into it (measured); `velo_region_alloc_aligned` was called "the
root fix" when the emitted C reaches the same memory through
`velo_region_arena` + the arena's aligned allocation, so it has **no
production caller** and exists to close the hole in the region's *own* entry
point; and the compaction was called unobservable one sentence before the doc
named the observation — **a crossed view IS reshapeable where the original is
not**, because `reshape` refuses a non-contiguous source. That last one is a
language-visible consequence and is now stated in `docs/lang/README.md` and
pinned. The review also found the `ARG_COPY_ARRAY` arm in
`push_region_copy_expr` to be **dead** — it is the CHANNEL send, not the spawn
argument, and a `Chan[Array]` is checker-refused — proven by planting an
`abort()` that left the suite green; it is now a loud `cg_fail` guard, because
an unreachable emitter arm cannot be pinned and reads as working support.

**A SECOND REVIEW PASS caught the gap the example was supposed to close.**
`examples/array_cross_region.velo` exists because `codegen_parity_asan` globs
`examples/` and not `tests/lang_cases/`, and five of the eight position cases
were measured to catch a shallow copy only under a sanitizer. Its `select` arm
originally captured an `int`, so the one case whose whole point is the LOSING
arm's never-adopted region stayed outside the gated corpus anyway — the emitted
C has four `velo_cgarray_copy` sites and none was in the select. The arm now
awaits an Array-returning child. The lesson is the one this project keeps
paying for: a gate added to cover a path is a claim until you check the path is
actually in it.

**Residue after C1a** — each a named checker refusal with the position in the
message, and each the same shape: a position where the block would have to
travel inside SOMETHING ELSE's copy, written for a 64-bit slot or a single
memcpy'able pointer. Two of them — the container element and the fallible ok
half — are closed by C1b below; the rest stand.

#### The container element and the `!` ok half (gitea #111, SHIPPED — `94f4e144`, C1b)

The two positions C1a named as its own follow-up. `List[Array[F32]]` is what
`datasets.velo` wants (the epic's §1.1) and a bare `-> Array[F32] ! E` is the
fallible-loader shape a struct ok half only covers when the array is wrapped.

**FENCE-LIFT FINDINGS.** Lifted in a throwaway copy first, as the discipline
requires, and unlike C1a's this one *did* return a diagnostic — one, and it was
the wrong-looking half of the answer:

- Five ctype-level admissions made every probe emit: `ctype_of_type`'s ERRUNION
  ok-half switch (the only one the compiler asked for — without it the fallible
  task declined with *"the return type is not a native ctype"*), `ct_is_ptr`
  (so an array slot is storable), `ct_token_buf`'s array token, `eu_cname_buf`'s
  whitelist, and `container_crosses_boundary_ok_rec`'s List/Dict arms.
- With those, everything compiled and **the answers were wrong or fatal**: the
  bare `!` ok half printed `700` where `752` was meant natively and SIGSEGV'd on
  the VM; `List[Array[F32]]` SIGSEGV'd natively; `Dict[str, Tensor]` and a
  `List[Array]` struct field printed the RIGHT answers, on memory that had not
  been reused yet. Reading the emitted C is what named the defect: there was no
  `velo_cgarray_copy` anywhere in the union's fulfill, and the containers were
  crossing through `velo_cglist_i64_dup` / `velo_cgdict_si_dup` — **the RAW SLOT
  dup**, which is right for an `int` element and hands the consumer N dangling
  descriptors for a by-reference one. Exactly the shape LG-S6 found for a
  sum/protocol element.
- A nested `List[List[Array[F32]]]` declines, and not because of arrays: a
  List-of-List was already outside `container_crosses_boundary_ok`. Named, not
  silent.

**WHAT SHIPPED, by layer:**

- **native runtime** — three `static inline` dups in `cgarray.h`:
  `velo_cglist_array_dup`, `velo_cgdict_si_array_dup`,
  `velo_cgdict_ii_array_dup`, each calling `velo_cgarray_copy` once per
  element/value. They are in that header rather than emitted (the
  `velo_cglist_proto_dup` route) because nothing about them is
  program-specific: unlike a cgproto copy, an array copy needs no tag dispatch
  and no `velo__seen` map.
- **the dtype argument** — an array copy needs the element format, which
  neither the descriptor nor the list carries. `container_dup_dtype_name` is
  the ONE owner of that decision, read at exactly the four sites
  `container_dup_fn` is: the struct-field copy, the spawn-argument snapshot,
  the child fulfill and the channel send. A site that writes the dup's name and
  forgets the argument does not compile.
- **the ok half** — `eu_cname_buf` became **reader seven** of
  `type_crosses_by_aligned_copy`, and `lower_child_future_fulfill`'s error-union
  arm gained a `velo_cgarray_copy` beside its str and struct arms, under the
  same `is_err` guard (so the zeroed other half is never walked).
  `container_crosses_boundary_ok_rec` is **reader eight**.
- **VM** — one tag. `result_borrows_pool`'s ERRUNION arm is a nine-way list of
  runtime tags that borrow a pool, and `VELO_LANG_ARRAY` was not in it, so the
  union was fulfilled RAW and the awaiting parent read the child's freed array
  pool. That is precisely the hole review B1 found for File/Socket/Func handles
  one slice earlier, in the same list. The VM needed nothing else: its container
  deep copy already recurses per element into `lang_value_deepcopy`'s ARRAY arm,
  which C1a taught to copy.
- **checker** — `array_fence` removed at the list element (annotated, literal
  and comprehension forms), the dict VALUE (annotated, literal and
  dict-comprehension forms) and the `!` ok half. The dict KEY call site is
  unchanged, so `Dict[Array[F32], int]` still refuses.
- **include scan** — `node_has_array` now asks `type_mentions_array`, which
  walks `elem`/`key`. A task whose only array is a container ELEMENT still
  emits `velo_cgarray` calls and still needs `cgarray.h` in scope; testing
  `kind == VELO_LT_ARRAY` on the recorded type alone would have missed it.

**A SET AND A DICT KEY ARE REFUSED FOR A DIFFERENT REASON, and keeping the two
arguments apart matters.** Every other residual position is waiting on a copy
helper. A set element and a dict key are waiting on a DECISION about array
value-equality: a set dedups and a dict key looks up by value, through `__eq__`
and `__hash__` from one source (the struct-set rule), and an array has neither.
Element-wise equality over a float dtype has the ±0/NaN problem the
`CT_SET_I64` note already records, and hashing a mutable block would let a
stored key change out from under its bucket. A raw slot compare would dedup by
IDENTITY, which is exactly what a set here refuses to do. So this one does not
become free when the next copy helper is written.

**Residue after C1b** — a **set element** and a **dict KEY** (above), a
**channel element** (a bare `Chan[Array[…]]`; a `Chan[List[Array]]` IS admitted
and rides the same per-element dup), a **tuple position** (the per-shape
by-value `velo_cgtup_*` copy would need an arm of its own), a **generic
struct's type argument** (`Box[Array[F32]]`) and a **refinement base**, both
unchanged from C1a.

### T4 — `Tensor[T, [dims]]` *(SHIPPED — see below)*

Type-level shape **lists**: `Tensor[F32, [M, K]]`. `reshape`, `transpose` and
`slice` are **zero-copy views** — aliases by design, which is the honest model
for a numeric library and the one every user of one already expects. Shape
checks are static where the dimensions are const-generic and a runtime fault
otherwise, per the DEC-4-FAULT precedent.

`Array` is then **unified as a checker-level rank-1 host no-grad Tensor**. One
optimizer path, one set of kernels, one place where a bug can live — the Mojo
argument, and the reason `Array` is specified in T3 with a shape that can
absorb it rather than as a type that would later need deleting.

This is where #73's canonical case closes: `matmul(A: Tensor[F32, [M, K]], B:
Tensor[F32, [K, N]])` type-checks the shared `K` by ordinary generic-parameter
unification, with no solver, because T1 made `K` a value a clone can key on.

**T4 promotes the invariant-fault builtin rather than minting a sibling.**
gitea #44 left a hidden internal builtin — the mutation check that faults when
a struct invariant is broken — whose call kind exists precisely because a fault
needs a code the backends both recognise. A dynamic shape check is the *second*
consumer of that shape, which is the condition this project's
generalize-only-when-a-second-consumer-exists rule was waiting for. So T4 turns
it into a parameterized internal `fault(code, name)` and routes both consumers
through it, instead of adding a shape-shaped copy beside an invariant-shaped
one — the two-inline-copies-on-two-axes defect class, in the one place where a
drift between them would be a memory-safety bug. It composes with T2b: the
site index rides the same call.

#### What T4 shipped (2026-08-29)

The user surface is `docs/lang/README.md`'s Tensor section. Native examples
165 -> 166 (`examples/tensor_views.velo`). What follows is the part that is not
surface: the two census outcomes the phase was gated on, the unification's
concrete meaning, and where a later ruling would touch this work.

**THE PLAN SAID "STATIC WHERE CONST-GENERIC, A RUNTIME FAULT OTHERWISE"; WHAT
SHIPPED IS ALL-STATIC.** Every extent in T4 folds through the one constant
evaluator, so every shape agreement — a reshape's element count, a slice's
range, an index's rank, a constant index's bound — is a COMPILE error. A shape
known only at run time is refused, with a diagnostic that named T4b until T4b
shipped and now says what the offending spelling actually is. That is not a
retreat from the plan: the runtime half arrives with the dimensions that need
it, and shipping a runtime shape check now would have meant designing the
diagnostic for a shape the language cannot yet spell. T4b did not change this
— a dimension VARIABLE is a compile-time fact too, resolved per instantiation
before any code is generated. **One** condition is a
runtime fault, and it is the one no shape could ever have expressed — see
contiguity below.

##### Census 1 — the descriptor: an ARENA-OWNED `dims` vector, `alen` deleted

T3 added two narrow fields read only under `kind == VELO_LT_ARRAY`: `alen` (one
extent) and `dtype`. A dims LIST needs more, and the T1 census's warning is
binding — nothing may confuse the `elem`/`key` struct-argument readers or
reopen user-struct value generics. Four options were censused:

| option | cost | verdict |
|---|---|---|
| inline `dims[MAX_RANK]` in BOTH descriptors | the rank constant lives in the `dtype.h` leaf, and T2 MEASURED that pulling that leaf into `type.h` takes it from 307 to 1168 preprocessed lines across fifteen files | refused on the public descriptor |
| **arena-owned `const int64_t *dims` + `uint8_t ndim`** on the public descriptor; INLINE in the checker's by-value `type_t` | one pointer + one byte, exactly the existing `elems`/`nelems` shape, freed by the same typeinfo arena | **TAKEN** |
| — its one cost, paid: `project_type` can fail that allocation and degrade to an `ndim == 0` array descriptor, so EVERY reader must treat rank 0 as "not an array". The review found the one that did not (the native reshape emitter, which would have written an empty C compound literal); both backends now refuse it in the same place. | | |
| an interned shape table + a `shape_id` | `velo_lang_type_eq(a, b)` takes two descriptors and NOTHING else, so it could not decode an id; and both backends re-check from the PROGRAM node alone by contract, so a side table could never reach them | refused — the same shape as the loader-side-table finding in CLAUDE.md |
| keep `alen` as dim 0 AND add `dims`/`ndim` | two spellings of one fact | refused — the drift class this project names explicitly |

`alen` is therefore **deleted**, not kept beside the new field: rank-1 reads
`dims[0]`, and there is no second spelling of an extent to drift. It was 15
sites across five files. The asymmetry between the two descriptors is
deliberate and each side gets what fits it: the checker's `type_t` is passed BY
VALUE through several hundred signatures and lives in the one TU that already
includes the leaf, so an inline vector there buys a pure `tensor_of` with no
pool and no OOM path; the public descriptor is heap-allocated per node in a
header fifteen files include.

**IT DOES NOT REOPEN THE T1 CENSUS'S PROBLEM, for T3's structural reason.** T1
finding (1) was that a generic STRUCT's type arguments ride `elem`/`key`, and
that `repoint_rtype` reconstructs an instantiation's argument tuple from those
two slots. Every reader that a value argument would confuse is a reader of
`elem`/`key` on a STRUCT descriptor. `Array`/`Tensor` are BUILTINS: no
struct-specialization site reads `dims`/`ndim`, no reader of `elem`/`key`
changes meaning, and the checker clones nothing for them. **No public-descriptor
surgery beyond narrow additions was needed**, which was the phase's stated
stop-and-report condition.

`VELO_TENSOR_MAX_RANK` is **8**, chosen rather than defaulted: it covers NCHW
(4), a 3-D convolution weight (5) and attention scores with batch and head axes
(4-5) with headroom, and it is small enough that the shape and stride vectors
are INLINE in every struct that carries them — which is what removes a second
ownership pool from the two runtime objects. Rank 0 is not in the language: a
zero-rank tensor would be a second spelling of `float`/`int`.

##### Census 2 — multi-argument brackets: the refusal became TYPE-DIRECTED

T1 widened `VELO_AST_INDEX` to carry extra arguments in `items` and REFUSED
them everywhere, through one named predicate (`reject_multi_arg_bracket`)
called from both evaluating arms — the expression arm and the assignment-target
arm, the second of which was T1's review Blocker. Tensor indexing needs
`t[i, j]` in both.

The admission is **inside that one predicate**, keyed on the BASE's type: a
multi-argument subscript is admitted on `TY_ARRAY` and refused on everything
else. Both arms therefore now type the base BEFORE asking, which is safe
because the base is an expression they were going to check anyway. The ARITY is
not checked here — it is checked against the RANK by
`tensor_static_index_ok`, so "how many indices" has one answer and it comes
from the type. Every T1 pin for the refused shapes still passes verbatim
(`xs[0, 1]` on a list, `xs[0, nosuchname] = 5`, the augmented form, the dict
target, and the trailing-comma parse error).

##### The unification, concretely

**ONE KIND, ONE DESCRIPTOR, ONE RUNTIME OBJECT.** `Array[F32, 8]` and
`Tensor[F32, [8]]` are not related, not assignable, not convertible: they are
the SAME type. Both spellings produce `{VELO_LT_ARRAY, dtype F32, ndim 1,
dims {8}}`, so `velo_lang_type_eq` answers true and there is no coercion to
write, no second optimizer path, and no place for a rule to hold on one
spelling and not the other. Concretely:

- **Assignability is unchanged and still STRICT** — same dtype, same rank, same
  every extent (T3's rule with the shape compared whole). A value of either
  spelling passes where the other is declared *because they are one type*, not
  because a relation was added.
- **Diagnostics pick the spelling from the RANK**: `Array[…]` at rank 1,
  `Tensor[…]` above it. Every T3 message stays byte-identical, and a program
  that wrote `Tensor[F32, [8]]` is told `Array[F32, 8]` — which is true rather
  than merely convenient.
- **Everything T3 fenced covers T4 for free**, and by construction rather than
  by diligence: `array_fence`, `lang_value_deepcopy`'s ARRAY arm, the iteration
  and `print` refusals, and the refinement-base refusal are all keyed on the
  KIND. Two lang cases measure it rather than assert it
  (`tensor_fence_list_element`, `tensor_fence_spawn_param`).
- **The shipped Array surface did not change.** No spelling, constructor,
  strictness or diagnostic moved. `Array` gained the three view methods, which
  is an addition.

##### The fixed -> dynamic widening *(DEC-49-WIDEN — RULED 2026-08-29)*

**`Array[F32, 8]` IS ASSIGNABLE TO `Array[F32]`; THE REVERSE IS NOT; THE DTYPE
MUST MATCH EXACTLY.** The length is forgotten, nothing else moves. It holds in
every value position an array may occupy — argument, assignment, return — and
`Tensor[F32, [8]]` widens for the same reason `Array[F32, 8]` does: they are
one type.

**THE gitea #44 ARGUMENT, VERBATIM.** A refined value flows OUT freely because
it genuinely *is* a value of its base; what must be refused is the way IN,
because a plain value does not satisfy a predicate. A fixed-length block
genuinely *is* a rank-1 block of run-time length, so the subset flows out and
loses only a compile-time fact. The way in needs a check that **does not
exist** — there is no `Array.of(n)` for shapes, no narrowing pattern, and no
run-time site at which a length could be tested and the fixed type *earned*.
Refusing the reverse is the absence of a mechanism, not conservatism. The
parallel is exact enough that the two rules should stay together the day
either one is revisited.

**WHAT IT COSTS: ONE STATIC BOUND, AND NOTHING ELSE.** `f[10]` on an
`Array[I32, 4]` is a compile error; the same block seen as `Array[I32]` gets
the run-time fault every dynamic array already gets. Safety is unchanged — the
bounds check lives in the accessor, not in the type — and the loss is exactly
what the programmer asked for by writing the dynamic spelling. It costs
**nothing at run time**: both spellings are one object carrying its own shape
(`velo_lang_array` / `velo_cgarray`), so a widening emits no conversion, no
copy and no code. That is also why the DTYPE does not widen — F32 -> F64 would
have to copy a block, the cost this type family exists to make visible.

**EXTENT: RANK 1 ONLY, BECAUSE THAT IS ALL THAT CAN BE SPELLED.**
`VELO_LT_ARRAY_DYNAMIC` is legal at a rank-1 array's single axis; a `Tensor[…]`
spelling folds every extent to a constant, so there is no dynamically-shaped
higher-rank target to widen into. The rule is nonetheless written **per axis**
— each `to` extent is either equal or dynamic, at whatever rank — so the day
such a target can be spelled it inherits this with no edit. Rank itself never
widens.

**IDENTITY DID NOT MOVE, AND THAT IS THE LOAD-BEARING HALF.** `tensor_same`,
`type_invariant_eq`, `type_same` and `velo_lang_type_eq` are all unchanged: a
widening is a question about a VALUE flowing into a SLOT, and those four are
asked where two TYPES must be the same — a generic binding conflict, a C-token
dedup, a local's identity, the inference fixpoint's "did this change". An
element position therefore stays **invariant**: a `List[Array[F32, 8]]` is not
a `List[Array[F32]]`, because a store through the widened alias would put a
wrong-length block in the fixed list. Today that is belt over braces —
`array_fence` refuses an array in every element position — but it is written
the sound way so the fence stays the only thing to re-decide if it lifts.

**T4b IS UNTOUCHED.** A dimension variable is an extent `<= -2` and is NOT the
dynamic sentinel: it *fixes* the axis, to whatever the instantiation binds. A
fixed argument still binds `N`; a dynamic one — including one that has already
widened — still binds nothing, with T4b's own message from
`resolve_value_gargs`. `tensor_widens_to` is the one reader in the file that
asks `== VELO_LT_ARRAY_DYNAMIC` rather than the house `< 0`, precisely because
its subject is *which* negative this is; `type.h` records that exception at the
sentinel.

**THE THREE PREDICTED SITES WERE ONE.** T4 wrote down that the ruling would
touch `assignable()`'s array arm, `codegen_gate.c`'s ARRAY_NEW arm and
`tensor_static_index_ok`. Only the first needed an edit, and reading why is
worth more than the edit:

- **`codegen_gate.c`'s ARRAY_NEW arm** reads `n->rtype->dims[0] < 0` on the
  CONSTRUCTION node, and a construction's type comes from its own bracket —
  never from the slot it initialises. `d: Array[I32] = Array[I32, 4]()` still
  emits `INT64_C(4)`. The gate and the emitter read the same node, so they
  could not drift here either.
- **`tensor_static_index_ok`** already `continue`s on a negative extent as
  "the runtime half's business". Losing a static bound through a widening is
  therefore not a case it has to learn; it is the case it was written for.

The prediction was made by reasoning about which sites READ a static extent.
What it missed is that both of those read an extent belonging to the
EXPRESSION, and a widening only ever changes what a SLOT accepts. The twin the
sweep did find was documentary rather than behavioural: `velo_lang_type_eq`'s
comment claimed strictness "in both directions ... so nothing here is
one-directional the way assignable() is", a sentence the ruling falsified while
leaving the code correct.

The view operations are unaffected: they already refuse a dynamic source
explicitly, so a widened value simply cannot be resharded — `slice needs a
statically shaped source`. The T5 kernels are unaffected in the other
direction: `.sum()` / `.relu()` over an `Array[F32]` receiver work, and now
accept a widened fixed block.

**ONE CONSEQUENCE RECORDED RATHER THAN FIXED: an UNANNOTATED return whose
branches mix the two spellings is ORDER-DEPENDENT.** `type_join`'s
same-kind arm ends in `default: return a` — whichever side came first — so a
task with no return annotation that returns `Array[F32](3)` and then
`Array[F32, 4]` infers the dynamic type and accepts both, while the same two
returns in the other order infer `Array[F32, 4]` and refuse the dynamic one.
Before the ruling both orders were errors, so this is strictly more programs
accepted, and an ANNOTATED `-> Array[F32]` is symmetric and is the spelling to
use. It is left alone deliberately: the least upper bound of `Array[F32, 4]`
and `Array[F32, 8]` under this relation is `Array[F32]`, so teaching
`type_join` the widening would make a task that returns two DIFFERENT fixed
lengths silently infer the dynamic type — a decision DEC-49-WIDEN did not
make, and one that belongs to whoever wants it, with its own pin. (The other
`type_join` consumers cannot reach an array at all: `array_fence` refuses one
in every container literal.)

Pins: `array_widens_to_dynamic` (all three positions accepted) and four
refusals it must not drag along — `array_widen_reverse_param`,
`array_widen_dtype_is_exact`, `array_widen_does_not_cross_rank`,
`array_widen_not_in_element_position` — plus `array_widen_binds_no_dimension`
for the T4b interaction, and the cross-backend `array_widen_to_dynamic`, whose
third field is the aliasing half: a widening that copied would still print a
plausible number for the first two.

##### Views and strides

A view is a fresh object with the base's `data` pointer and its own shape,
strides and offset. Strides are in **ELEMENTS**, never bytes — the dtype
accessors are indexed in elements, and a byte stride would stop being
expressible the day a sub-byte format lands.

- `reshape[…]()` — row-major strides over the same run of elements.
- `transpose()` — every axis reversed, shape and strides permuted together.
  Total at any rank; rank 1 is the identity, because the general rule already
  says what it means and a special case would be a second rule.
- `slice[lo, hi]()` — `offset += lo * strides[0]`, `shape[0] = hi - lo`,
  strides untouched. So a slice of a slice composes by addition and a slice of
  a transposed view stays transposed.

**THE ONE RUNTIME FAULT IS CONTIGUITY.** A reshape reinterprets a RUN of
elements, and no stride vector describes the result of transposing first — and
contiguity is not in the type. Copying instead would make a "view" sometimes
alias and sometimes not, which is a worse answer than a positioned fault, so
`t.transpose().reshape[6]()` faults at its line on both backends. It is
reachable only through a transpose; slicing and reshaping preserve contiguity.

**ALIASING IS THE DESIGN, AND NO INVARIANT MAY EVER ATTACH TO THIS STORAGE.**
gitea #44 slice 4a's rule — that a proven refinement can be invalidated by a
mutable alias — is exactly why the T3 fences are load-bearing here rather than
merely conservative: a tensor cannot be a struct field and cannot be a
refinement's base, so there is no construct in which a predicate could be
proved about one name and broken through another. That is not a T4 addition; it
is a T3 refusal whose value T4 raises, and it must not be relaxed without
re-deciding this.

##### Two defects the review found, both invisible to a green ladder

Recorded because each is a general shape rather than a T4 accident.

**A READ-MODIFY-WRITE MUST EVALUATE ITS TARGET ONCE, AND THE TWO BACKENDS HAD
DIFFERENT IDEAS.** The first VM arm for `t[i, j] += v` re-pushed the array and
every index before the read, because `DUP2` copies exactly two stack slots and
a rank-n target is `n + 1`. The C backend spills the whole multi-index into one
`int64_t[]` temp and reads it twice, so it evaluated once. `t[bump(1), 0] += 3`
printed "bump" twice on the VM and once natively — a silent divergence in the
class this project pays most for. The fix is `VELO_OP_TENSOR_INDEX_PEEK`, the
rank-n analogue of `DUP2`: it reads through the operands already on the stack
and leaves them for the store. **The pin the rank-3 case was supposed to be
could not see it** — every index in it is a literal, so a double evaluation is
unobservable. `tensor_augmented_index_evaluated_once` makes each index PRINT,
which is what turns "evaluates once" into something a stdout diff can decide.

**A METHOD IS NAMESPACED BY ITS RECEIVER'S TYPE ONLY IF THE RECEIVER'S TYPE IS
WHAT SELECTS IT.** The bracketed-view arm first keyed on the METHOD NAME —
cheap, and it avoided typing the receiver twice — and then failed if the
receiver was not an array. That captured `reshape` / `transpose` / `slice` as
GLOBAL names in the `x.name[…](…)` position: a struct with a field named
`slice` holding function values compiled at master and stopped compiling. The
whole argument for making the views methods rather than free functions was that
they reserve nothing, so the arm was quietly falsifying the reason it existed.
It now types the receiver first and FALLS THROUGH on anything but an array.
`tensor_view_names_free` and `tensor_view_names_are_not_global` are the two
halves of the pin. A third consequence surfaced only from the loader suite: the
ATTR's base may be a MODULE (`m.rep[int, 5](1)`), which is not an expression at
all, so `attr_base_is_module` guards the type-check that decides.

##### The shared core, and what it bought

`velo/lang/dtype.h` — the leaf both backends and the emitted C already include
— gained `velo_tensor_elems`, `velo_tensor_row_major_strides`,
`velo_tensor_contiguous` and **`velo_tensor_offset`**, the ONE index rule. The
VM's `velo_lang_array_get`/`_set` and the emitted C's `velo_cgarray_get_*`/
`_set_*` both call it and neither spells the arithmetic itself, which is the
discipline `velo_array_bytes` established for the block layout. A divergence
there would be an out-of-bounds write on one side and a correct program on the
other — this project's costliest defect class, in its worst form.

Natively, the multi-index reaches the accessor as a **C11 compound literal**
(`(int64_t[]){i, j}`), which is what lets rank 1 and rank n share ONE accessor
family instead of a per-rank overload. Rank 1 goes through the same code path
as rank n on both backends, so there is no fast path to keep in step.

**Still deferred inside T4:** a shape ACCESSOR (`len` gives axis 0; every other
extent is a literal the program already wrote, and an accessor earns its cost
at T4b when extents stop being literals); rank-reducing indexing (`t[0]` for a
row — `slice` keeps the rank, and a second view rule wants its own decision);
a step in a slice; per-axis slicing; and arithmetic of any kind, which is T5.

### T4b — symbolic dimensions *(SHIPPED — see below)*

`task matmul[M: int, K: int, N: int](a: Tensor[F32, [M, K]], b: Tensor[F32,
[K, N]]) -> Tensor[F32, [M, N]]`. The #73 headline case and gitea #50's N1,
de-mystified: **unification over dimension variables**, no solver, no
arithmetic on dimensions. It rides T1's parameter machinery and cashes in the
extent reservation T4 wrote down.

#### What T4b shipped (2026-08-29)

The user surface is `docs/lang/README.md`'s *Symbolic dimensions* section.
Native examples 166 -> 167 (`examples/matmul.velo`). What follows is the part
that is not surface.

**THE ENCODING IS THE RESERVATION T4 MADE, USED AS WRITTEN.** A dimension
variable is the extent `VELO_LT_DIM_VAR(i) = -2 - i`, where `i` is the value
parameter's POSITION in the declaring task's `[…]` list — so it rides the
`int64_t` shape vector both descriptors already carry, and there is no second
array to keep in step with `ndim`. `VELO_LT_ARRAY_DYNAMIC` (-1) and the ordinary
positive extents are untouched, and T4's rule that **every reader asks
`dims[i] < 0`** is what made the addition free: `tensor_static_elems`,
`tensor_static_index_ok`, the slice guard and both backends' ARRAY_NEW arms
already treat a symbolic extent as "not statically known" without a line
changed.

The checker's by-value `type_t` gains ONE field beside the shape: `dimvars`,
the `[…]` list node those extents index. It exists so `tn()` can render
`Tensor[F32, [M, K]]` **by the variable's name** — the phase's whole subject is
which `K` is meant, and a diagnostic printing `Tensor[F32, [?, ?]]` (or the raw
`-2`) would throw away the interesting half. It is carried on the TYPE rather
than looked up from a checker cursor because `tn` takes a type and nothing else,
and a signature's parameter types are read at every call site long after the
declaration was resolved. `subst_dims` clears it the moment the extents become
constants, so "has a non-NULL `dimvars`" and "has a symbolic extent" cannot
disagree.

**ONE RESOLUTION FUNCTION, AND THE COLLAPSE WAS THE POINT.**
`resolve_value_gargs` decides every const-generic value argument — explicit,
inferred, or in conflict. The argument loop only RECORDS occurrences ("`[…]`
position 1 was seen as extent 4, in axis 1 of parameter `a`"); nothing decides
anything until one function can see them all, which is also the only way the
headline message can name *both* sides of a disagreement. Before this the
explicit path copied the caller's tuple verbatim into the instantiation record
while inference built its own — two spellings of one fact, the resolve-vs-bind
shape that has cost this project twice — so `inst_tuple` became the ONLY tuple
builder for both spellings. That is not tidiness: it is what makes
`matmul(a, b)` and `matmul[3, 2, 4](a, b)` provably ONE clone, since the mangled
name is a function of the tuple and there is now one tuple.

`unify` was deliberately NOT extended. It solves TYPE variables into a
`type_t`-valued binding table; a dimension resolves to an `int64_t`, and the two
have different rules — a repeated type variable is first-binding-wins, a
repeated dimension variable is an ERROR. Two walks that answer two questions,
rather than one walk with a mode.

**THE INFERENCE RULE'S EXACT BOUNDARIES.** A dimension variable may appear in a
`Tensor`/`Array` shape in the **signature** — parameters and return — of the
task that declares it, and nowhere else; `tc_t.dimvar_scope` is set only around
`build_task_sig`'s annotation resolution, which is a distinct cursor from
`tparam_scope` precisely because that one is also live while the body is
checked. Inference is per VARIABLE and the bracket stays ALL-OR-NOTHING: a value
parameter no argument shape names still requires the whole list (T1's rule,
loosened exactly as far as the shapes reach). A DYNAMIC `Array[F32]` argument
binds nothing and gets its own message — pointing at the bracket there would be
wrong, since a fixed parameter accepts no dynamic argument under any spelling.

**`assignable` gained a symbolic clause, and it is sound for a structural
reason.** A dimension variable in the TARGET matches any extent, because the
extent is decided by `resolve_value_gargs` rather than here; the literal axes of
a mixed shape (`Tensor[F32, [M, 3]]`) are still compared, so a wrong constant
still gets the ordinary argument message. This is safe only because a symbolic
extent cannot escape the front end: `shape_extent` mints one only under
`dimvar_scope`, and monomorphization erases every one of them.

**THE BELT, AND WHY IT NEEDED A PLANT.** A symbolic extent reaching a backend is
a FRONT-END BUG, not a program error, so both backends assert on it and decline:
`ctype_of_type`'s ARRAY arm in the C backend (its ONE funnel — every gate,
emitter, mangler and type-namer asks there) and `shape_reached_backend_symbolic`
at the VM compiler's two shape readers (the VM has no equivalent funnel).
**Assert FIRST on a saved predicate, then fail** — the park-count guard's
recorded mistake, where writing it the other way round makes the assert dead.
No `.velo` program reaches either arm, which is the point, so the pin is a
plant: forcing `project_type` to stamp `VELO_LT_DIM_VAR(0)` onto every array
descriptor makes Debug abort at each backend's assert with its own message, and
Release decline (`the C backend cannot natively compile this program`, with zero
`INT64_C(-2)` in the output) and fail loudly on the VM rather than pushing a
negative length.

**A PRE-EXISTING DEFECT THIS SLICE HAD TO CLOSE: one type with two rules.**
T1's reserved-name whitelist refuses a value parameter's name under any node
kind but a bare expression IDENT — which is what keeps the literal splice sound.
A `Tensor[F32, [N, 2]]` shape LIST is parsed as an expression, so its extents
are IDENTs the whitelist admits, and it compiled at 2d9efb9e both in a signature
and in a body. An `Array` bracket's length CAN begin a type and arrives as a
bare `VELO_AST_TYPE`, so `Array[F32, N]` was refused (MEASURED: *"'N' is a
const-generic value parameter of 'f' (an int), not a type"*) — the identical
dimension in the identical position, accepted at every rank but one. Since T4's
whole claim is that `Array[F32, N]` and `Tensor[F32, [N]]` are the SAME type,
that had to become one rule, so the whitelist admits a direct item of an
`Array`/`Tensor` bracket and `subst_tparams` splices the folded literal over a
bare TYPE node as well as an IDENT. It is a strict widening — no program that
compiled stops — and it is what lets rank-1 inference exist at all.

**NO "ONLY IN THE SIGNATURE" DIAGNOSTIC, deliberately.** The natural fourth
message — "a value parameter is not a dimension here" — would be dead code: in a
clone every occurrence of the name is already a literal, and the generic
declaration's own body is walked only by the quiet return-inference pre-pass,
where `tc_fail` is a no-op. A message nothing can print reads as a rule the
compiler enforces, so it was removed rather than written.

**THE DEFECT THE RESERVED RANGE INVITES, AND WHY THE FIX IS PROVENANCE.** A
dimension variable IS a reserved negative extent, and a negative extent is
something a program can WRITE: `Array[F32, -2]` folds to exactly the encoding of
dimension variable 0. The first version range-checked with
`if (!VELO_LT_DIM_IS_VAR(n) && (n <= 0 || …))` — asking the RESULT what it was —
and a folded constant and a minted variable arrive through the same `int64_t`,
so it could not tell them apart. Review MEASURED the consequences: `Array[F32,
-2]` skipped the length refusal and aborted both backends' belts; and worse,
`task f(a: Array[F32, -5])` — a NON-GENERIC task — made `type_has_dim_var` true
for its parameter, so `assignable`'s dimension clause accepted an argument of
ANY length, and the program compiled and ran. The clause's own soundness
argument, "shape_extent mints one only under dimvar_scope", was true of the MINT
and false of the TEST.

The fix is a `bool *symbolic` out-param that only the mint branch sets, so the
range check reads PROVENANCE and never the number. The general form, for the
next phase that reserves a range in a value domain: **a sentinel range makes the
values ambiguous, so the discriminator has to be carried, not recomputed.**
Four lang cases pin it, each asserting master's exact wording — the whole claim
is that nothing about those programs changed.

**Still deferred inside T4b:** arithmetic on dimensions (`Tensor[F32, [M + 1]]`
is not spellable, and proving `M + 1 == N` is the solver #50 DECLINES);
dimension variables on a STRUCT (DEC-49-T1-SPLIT still holds); and RUNTIME
symbolic dimensions, which belong to dynamic shapes — nothing here is designed
against them, but every extent T4b reasons about is a compile-time fact.

### T5 — compute kernels + elementwise fusion *(SHIPPED — see below)*

Kernels arrive as `@native` rows over **one portable-C core** — the shape the
`bits` module established (gitea #12), where a body-less task binds to the
builtin registry and both backends call the same C. That is not a convenience:
it is the only structure in which a kernel cannot compute two different answers
on two backends.

Delegation to OpenBLAS / GGML is **optional**, under `--link-libs`, with a
pure-C fallback and skip-77 ctest gates when the library is absent — the
posture gitea #37 (sqlite3) already proved. The pure-C path is the
specification; the accelerated path must agree with it.

#### What T5 shipped (2026-08-29)

The user surface is `docs/lang/README.md`'s *Arithmetic* and *Elementwise
fusion* sections. Native examples 167 -> 168
(`examples/tensor_kernels.velo`). What follows is the part that is not
surface: the census that moved the kernels off `@native`, the shared core's
shape, the fusion pass, and the interaction that decided its design.

##### Census — `@native` CANNOT express these kernels, on three axes

The plan said "kernels arrive as `@native` rows in a `tensor` stdlib module".
The census (measured at `d3259877`) found the mechanism refuses all three of
what a tensor kernel needs, and each refusal is deliberate where it stands:

| what a kernel needs | what `@native` does | where |
|---|---|---|
| `matmul`'s shape signature, i.e. const generics | refuses a generic decl: *"cannot be generic: it binds one C function"* | `check_native_task`, typecheck.c |
| a tensor parameter and a tensor return | `arg_kind`/`ret_kind` is a SCALAR vocabulary (INT/BOOL/NUMBER/STRING; INT/FLOAT/BOOL/STR/NONE), and its `default:` arm refuses anything unvalidated by design | ditto |
| the ARENA it allocates its result from, and the ERROR WORD it faults through | emits `cname(args…)` — user arguments only, no prefix | codegen.c's native-call arm |

Three widenings for a mechanism's first consumer, one of them (cloning a
body-less generic declaration) unexplored. Against that, T4's **view methods**
— `reshape` / `transpose` / `slice` — are a shipped seam that needs none of
them: a checker arm that records a call kind, one opcode per operation on the
VM, one `cgarray.h` call natively. **The kernels are methods on that seam.**
`a.matmul(b)`, `t.relu()`, `t.sum()`.

Two consequences worth stating rather than discovering:

- **There is no `tensor` stdlib module**, so nothing is imported and nothing is
  reserved. `sum` in particular stays a name a program may take, which the
  method form gives for free and a module-level free function could not.
  `tensor_kernel_names_free` pins it.
- **matmul's inner-dimension check does not ride T4b's unification.** It
  compares two extents off the argument types directly, which is strictly
  simpler and gives a message naming both sides. T4b's symbolic dimensions are
  unaffected and `examples/matmul.velo` — the user-written loop that
  demonstrates them — is untouched; the kernel got its own example.

The `@native`-in-a-`tensor`-module route is recorded as follow-up for the day
those three widenings have a second consumer between them.

##### The core: `include/velo/lang/tensorkern.h`, a static-inline leaf

`dtype.h`'s sibling and written to the same rules: `static inline` only,
no layer, included VERBATIM by the emitted C. `dtype.h` owns the block layout
and the index rule; this one owns what happens to the numbers, and **neither
backend spells a loop**. The VM's `velo_lang_array_binop`/`_relu`/`_matmul`/
`_sum` (array.c) and the emitted C's `velo_cgtensor_*` (cgarray.h) are the same
three steps — build a ref, mint the result, call the core.

A compiled `.c` would have worked too (the census confirmed the emitted program
links every `libvelo_*.a`, and `pathlang.c` is the precedent), and the header
was chosen because the kernels are arithmetic the C compiler should be free to
inline and vectorise in the user's own translation unit.

**`velo_tensor_ref_t` is the indirection, and it is not incidental.** The two
runtime objects are different structs — `velo_lang_array` carries a pool owner
and the allocation it must free, `velo_cgarray` carries neither — and neither
may become the other. A ref is a borrowed description of storage: three
assignments to build, nothing to own. Allocation and FAULTING stay with the
caller, because the two sides allocate from different places (a run-long object
pool vs the task's arena) and report differently (a hard
`VELO_ERROR_OUT_OF_MEMORY` vs a latched sentinel).

**THE ACCUMULATION ORDER IS PART OF THE CONTRACT, not an implementation
detail**, because floating-point addition is not associative and the storage
formats make the difference observable:

- `sum` adds in row-major logical order, position 0 first, into ONE binary64
  starting at `+0.0`, narrowing nothing.
- `matmul` accumulates `k = 0 … K-1` in one binary64 and narrows ONCE, at the
  store, writing output elements in row-major order.

Both are pinned by cases that would fail if the order changed:
`test_tensorkern_matmul_f16_rounds_once` picks a K where per-step rounding
gives 2048 and round-once gives 2052; `test_tensorkern_sum_order` picks a
vector whose sum is 0.0 forwards and 1.0 backwards.

**`relu` PROPAGATES A NaN**, spelled `!(x <= 0.0) ? x : 0.0` rather than
`x > 0.0 ? x : 0.0`. An unordered comparison is false either way, so the naive
form would turn a NaN into 0.0 and DELETE the value the numerical guard exists
to catch. `-Inf` does clamp to `+0.0` — that is what clamping at zero means —
and it costs the guard nothing, because the unfused path stores the `-Inf`
intermediate and traps before `relu` ever sees it.

##### Fusion, and the interaction that decided its design

`(a * b + c).relu()` fuses into ONE loop, automatically, with **zero new
surface** — no `@fused` attribute. The plan's attribute becomes the escape
hatch for when automatic fusion is wrong, added when a case demands it
(recorded in `docs/ai-language-design.md`'s N3). **Native EMITS the fused
loop as C text; the VM CHOOSES the same fused-vs-unfused arm and evaluates a
compiled "recipe" instead (gitea #50 tensor-fp fix, `fuse.h`) — the DECISION
is shared, only the EXECUTION MECHANISM differs.** Before that fix the VM had
no fused arm at all and always materialised, which was a silent VM/native
rounding divergence invisible to every fusion case existing at the time (see
the CORRECTION note further down this section).

The pass is STATEMENT-level: a binding (a `LET`, or a plain-`=` `ASSIGN` to a
name — both, because which one a program writes is a `mut` away) whose value is
a chain of `+ - *` and `relu()` over **named** tensors, at least two operators
deep. Leaves are restricted to bare IDENTs because the emitted condition and
the shape expression read each leaf several times, and a name is the one tensor
expression that re-reads for free with no side effect. Everything else lowers
ordinarily — never a wrong answer, only a missed optimisation.

Two run-time conditions, evaluated once per statement:

- **every operand is CONTIGUOUS** (`velo_cgtensor_flat` / `_fuse_ok`, which
  also compares the shapes and so covers the dynamic-length disagreement the
  compiler could not see). A fused loop walks one flat index, which describes a
  view only when it is contiguous — and contiguity is not in the type, which is
  T4's one runtime fault saying so.
- **the numerical guard is DISARMED.**

**THAT SECOND CONDITION IS A SEMANTICS REQUIREMENT, NOT A TUNING KNOB.** D1's
guard traps values stored into a tensor. WHILE THE GUARD IS ARMED, the VM does
not fuse either, so its `a * b` materialises a block and its guarded store
traps on a non-finite product **even when the chain's final value is finite**
— `relu(-Inf)` is `+0.0`. A fused loop that stored only the final value would
not trap: a silent backend divergence in exactly the feature that exists to
catch silent numerical wrongness. So an ARMED guard runs the unfused arm on
both backends, which for the VM is not an approximation of the emitter's
semantics but literally the code the unfused compile produces (`compile_expr`
re-run over the original chain, compiler.c's `compile_fused_bind`) — and for
native, literally the code the unfused emitter produces.

**The alternative — checking each intermediate inside the fused loop — was
considered and REFUSED, for two reasons.** It changes WHICH non-finite value is
found first: the VM finishes every element of `a * b` before starting `+ c`,
while a fused loop interleaves them, so a chain whose product is a NaN at
element 3 and whose sum is an Inf at element 0 reports NaN on the VM and Inf
natively. (A per-level accumulator would reproduce the VM's op-major order and
was the third option; it costs a second loop body for a property the chosen
design gets by construction.) And it would put a relaxed atomic load inside the
loop per element per intermediate — the thing the vectoriser stumbles on, which
is the reason to fuse at all.

**THE POSITION QUESTION WAS MEASURED, NOT REASONED.** Before designing the
armed path, two probes asked what position each backend reports for a fault in
a sub-expression: `x: float = a[0] + b[n]` and `x: float = a[n] + b[0]` both
report the STATEMENT's `line:col` (9:5), on the VM and natively alike. So T2b's
"the agreed granularity is the STATEMENT" holds for an intermediate too, and
matching it needed no new machinery — which is why the armed arm's fault lands
at the binding line with `VELO_ERROR_TRAP_NUMERIC` on both sides with nothing
written to make it.

##### Evidence, and the one thing parity cannot supply

The shared-kernel caveat is binding and it is the reason the test plan looks the way it
does: both backends call ONE implementation, so a codegen-parity case runs it
twice and diffs it against itself — every wrong answer it could have is wrong
identically on both sides and diffs clean. Parity still earns its place (it
proves the two backends REACH the core the same way, through four opcodes on
one side and `cgarray.h` on the other), but the ANSWERS are pinned elsewhere:

- **`tests/unit/test_tensorkern.c`** (11 cases) — hand-computed values, exact
  by bit pattern, including the two accumulation-order pins, the NaN
  propagation, the trap's stop-at-the-first-element rule, and a strided
  (transposed) operand.
- **`examples/tensor_kernels.velo`** computes the SAME matmul twice — once by
  the kernel, once by a velo triple loop sharing not one line with it — and
  prints whether they agree. Two implementations, one answer.
- Absolute values in every codegen-parity case, plus the fault positions and
  the error-code agreement.

**Two teeth checks, both run in a scratch copy** (everything was uncommitted,
so a revert-to-HEAD tool could not isolate a term):

- fusion pass off (`lower_fused_bind` returns NULL): the emitted-C pin fails
  and **every value assertion still passes** — which is the pin's whole reason
  to exist, since the fused and unfused forms are value-identical by
  construction.
- the armed-guard condition removed (always fuse): the fusion-trap case's fault
  position reports `Expected 'P 29 5 …' Was 'OK'` and the error-code agreement
  reports `Expected 'S 1800' Was 'OK'` — the VM faults, the native binary
  returns success. The divergence, exactly.

Measured fusion payoff, by hand on an idle box under the memory cage, `-O2`,
a 1024x1024 `F32` `(a*b + c).relu()` run 30 times: **0.05-0.06 s / 137 MB peak
RSS fused, against 0.32-0.34 s / 383 MB written one statement at a time** —
5.5x faster, 2.8x less memory. No gate reads these numbers (the perf_smoke
posture).

**CORRECTION (gitea #50 tensor-fp fix): the fusion payoff above ALSO used to be
a silent rounding divergence, which this section's own "both backends sharing
one C core so they cannot disagree" line (repeated in the #49 epic's CLOSED
summary further down) got wrong.** Native's fused loop computes a whole chain
in one double accumulator, narrowed to the storage format exactly ONCE; the VM
lowered the identical chain to nested `TENSOR_BINOP`s, each MATERIALISING its
own intermediate array — narrowed to the storage format, widened back, then
narrowed AGAIN at the next op. Two roundings instead of one is a different
answer whenever the intermediate's rounding error is large enough to flip the
final round — found by an exhaustive float32 search, not by any existing test
(the fusion cases' own hand-picked integers round exactly at every step either
way, so they never exercised this class). The fix teaches the VM's compiler
the identical fusion detection (shared with codegen.c: `velo_ast_fuse_node_ok`
/ `_collect_leaves`, ast.h) and gives it a way to run it — a compile-time
postfix "recipe" (`include/velo/lang/fuse.h`) walked once per element at run
time (`array.c`'s `velo_lang_array_fused_eval`), one accumulator, narrowed
once, chosen at run time by the SAME guard native's own emitted `if` reads
(`velo_lang_trap_numeric_enabled()` + every leaf flat and shape-agreeing).
Affects every float-class dtype narrower than `double` (F32, F16, BF16); F64
is unaffected (it IS the compute type, so narrowing it is a no-op either way)
and so is every integer dtype (two's-complement wraparound is a ring
homomorphism — reducing an intermediate mod 2^n never changes the final
answer mod 2^n, verified over an exhaustive I8 sweep). New pins:
`tensor_fusion_rounding_exact` / `_f16` / `_f64_unaffected`
(`tests/lang_cases/codegen/`).

**Still deferred inside T5**, each for its own reason rather than for lack of
time:

- ~~**Division.**~~ SHIPPED in gitea #116 (classifier slice C3) — see
  "Division and the broadcast scalar" below. The semantics question was
  answered the way this note implies: a zero divisor FAULTS, exactly as the
  scalar operator does (DEC-T-DIV-1).
- **Intrinsics.** v1 is scalar loops the C compiler may vectorise. An explicit
  SIMD arm wants `bitops.h`'s dispatch discipline (a runtime check plus a build
  option that lets the compiler assume the instruction) and a measured case
  that demands it.
- **GGML / OpenBLAS delegation.** DEC-50-GPU's delegation-first posture is
  recorded and unchanged; it is T6-adjacent work, under `--link-libs` with
  skip-77 gates, and the pure-C core above is its specification.
- **`@fused`.** Automatic fusion covers the payoff case with no surface, so the
  attribute is the escape hatch for when it chooses wrong.
- ~~**An axis argument to `sum`.**~~ SHIPPED in gitea #118 (classifier slice
  C5) — see "`mean()` and the axis reductions" below.
- **Dtype promotion, batched matmul, and fusing a chain whose leaves are not
  names** (a view, a call). Each is a widening the current rules already
  refuse cleanly. Broadcasting a SCALAR shipped in gitea #116 (below);
  broadcasting a rank-1 across a rank-2 did not, and is refused by name
  there.

### `mean()` and the axis reductions (gitea #118, classifier slice C5)

`sum()` was always a full reduce to one scalar. A per-row loss, a bias
gradient and a confusion count each want an axis instead, and `mean()` had no
kernel at all. Both ship as methods on the SAME receiver `sum`/`relu` already
use, through the SAME one-core discipline: `velo_tensor_mean_f` and
`velo_tensor_reduce_axis` (tensorkern.h) are the only place either answer is
computed, wrapped by `velo_lang_array_mean`/`_reduce_axis` (array.c, the VM)
and `velo_cgtensor_mean_f`/`_reduce_axis` (cgarray.h, native) exactly as every
other kernel here is.

**The surface, decided against three existing precedents rather than
invented:**

- **`t.mean()`** — the full reduce, `sum()/count`, as velo's `float`. FLOAT-
  CLASS ONLY (the same refusal `/` and the four transcendentals already
  have: true division always produces a float, and a tensor arithmetic rule
  never promotes a storage format). It is `velo_tensor_sum_f`'s OWN
  accumulator divided ONCE — not a second call to `sum()` and not a second
  accumulation — so `t.mean()` is bit-identical to `t.sum() / float(n)`
  computed against the same accumulator (`tensor_mean_full_reduce`, both
  test_tensorkern.c and codegen.velo, pin this against a THIRD, hand-rolled
  loop as well).
- **`t.sum(axis=k)` / `t.mean(axis=k)`** — a KEYWORD, not a second positional
  argument. `print(file=f)` is the precedent for a special-form builtin
  taking one keyword beside its ordinary arguments, and reusing it (rather
  than `sum(t, 0)`) is what keeps a stray positional refused by name instead
  of silently misread — `tensor_sum_takes_no_arguments`'s existing case (a
  bare `a.sum(0)`) is untouched by this slice for exactly that reason: a
  positional is still not an axis. RANK-2 ONLY, and a rank-1 receiver
  refuses `axis=` BY NAME ("that is the full reduce, spelled `sum()` with no
  argument") rather than admitting two spellings of one thing — the residue
  note below names higher rank.
- **The result** is a NEW rank-1 tensor of the receiver's own dtype (never
  promoted — `mean(axis=)` is FLOAT-CLASS ONLY for the same reason bare
  `mean()` is, while `sum(axis=)` keeps `sum()`'s own int/float duality) and
  the OTHER axis's extent: `axis=0` reduces the rows, leaving one result per
  COLUMN; `axis=1` reduces the columns, leaving one result per ROW (numpy's
  own convention). A view's strides are walked directly — `velo_tensor_ref_t`
  already carries them — so a transposed or row-viewed source (gitea #119)
  needs no special case at all (`tensor_axis_reduce_of_transpose`).
- **The axis value's own staticness follows gitea #112's existing rule
  verbatim, not a new one**: a LITERAL axis outside `0..rank-1` is a COMPILE
  error (the compiler can see it), and the result's extent is then the
  OTHER axis's own extent — static if that axis is, dynamic if it is (a
  dynamically shaped `Tensor[F32]` input therefore produces a dynamically
  shaped result with no extra work, `tensor_axis_reduce_dynamic_shape`). A
  NON-LITERAL axis cannot be resolved to a single extent at compile time, so
  the result is recorded `VELO_LT_ARRAY_DYNAMIC` regardless of the input's
  own staticness — the exact machinery `check_tensor_view`'s run-time reshape
  arm already established, reused rather than re-invented. At RUN TIME an
  out-of-range axis is then the reachable `VELO_TENSOR_KERN_SHAPE` fault
  (`tensor_axis_reduce_bad_axis_faults`), on the SAME "position, not merely
  faulting" posture the view surface's own faults take. **This is the
  answer to whether the axis rule needed machinery beyond C2/C6's**: it did
  not — every piece (the dynamic-extent marker, a kernel deriving its own
  output shape from a possibly-run-time input extent the way `matmul`
  already does, a run-time value read from the stack/an emitted C
  expression the way `reshape`'s dynamic extents already are) already
  existed for a different construct.
- **The accumulation order is part of the contract**, `sum()`'s own rule
  applied per output element: for a fixed kept-axis position, the reduced
  axis is walked 0, 1, … extent-1 into ONE binary64 (or one wrapping
  `int64_t`), narrowed to the storage format exactly once at the store;
  `mean(axis=)` divides that SAME accumulator by the reduced axis's extent,
  once, before that one store. `tensor_axis_reduce_f16_order` (F16, both the
  unit and the language level) is the pin an order change or a per-step
  narrowing would fail — measured against the SAME `2048, 1, 1, 1 -> 2052`
  values `test_tensorkern_matmul_f16_rounds_once` already uses for the inner
  product, since both are the same claim ("round once, at the store")
  applied to a different reduction shape.
- **Fusion**: an axis reduction is NOT absorbed as a chain leaf.
  `velo_ast_fuse_node_ok`'s CALL arm only widens for `relu()` and the four
  transcendentals (`velo_ast_call_is_tensor_unaryfn`); `sum(axis=)` and
  `mean(axis=)` are simply never added to that condition, so a chain like
  `sum(t, axis=0) * 2.0` falls through to `return false` and the whole
  statement takes the ordinary UNFUSED path — materializing the axis
  result, then broadcasting the scalar over it exactly as any other
  tensor-scalar chain does (`tensor_axis_reduce_not_fused`).
- **`@grad`/`@autograd`'s op set stays closed to all three** (bare `mean()`
  and both axis forms) — the C9 pattern this item's own instructions name.
  An axis reduction's adjoint is a BROADCAST along that axis, which is
  real follow-up work this slice deliberately does not add; today a bare
  `mean()` is refused by name ("may not call another task or method", an
  unrecognized method name) and both axis forms are refused by the SAME
  catch-all a keyword argument in that position already hits (`@grad`'s
  curated `ast.Call` reflection has no shape for a keyword argument, so a
  call written with one is not even classified as a `Call` — the SAME
  reason `sum(axis=)`'s own pre-existing refusal predates this slice).
  Pinned in `tests/lang_cases/meta.velo`'s three `autograd_body_*_refused`
  cases.

**Residue, named rather than worked around:** a rank above 2 has no axis
kernel (refused by name, "rank-2 only"); an axis reduction over MORE than
one axis at once (`axis=(0, 1)`, numpy's own tuple form) does not exist —
the full reduce already covers reducing every axis; and the adjoint
`@grad`/`@autograd` would need for either form is unbuilt, named above.

### A reduction the DEBUGGER added, and where it will live when the language wants it

`velo_lang_array_stats` (`include/velo/lang/array.h`, gitea #50 D2 slice 4)
describes a block — dtype, shape, `count`, `min`, `max`, `mean`, `nan_count` —
in ONE strided pass over `velo_tensor_lin`, allocating nothing and parking
nowhere. It is here rather than in the debugger because it is an operation on
the TYPE: a debugger that walked the storage itself would be a second copy of
the odometer, keyed on a different axis from this one.

**It is deliberately NOT a `tensorkern.h` kernel, and the line is the one that
file draws.** That header holds the C the EMITTED PROGRAM runs, so a wrong
answer cannot exist on only one backend; nothing emitted computes this — the
debugger reads a VM task's `velo_lang_array` objects on either backend, through
one `velo_debuglang_*` core. The day an `Array.min()` / `.max()` / `.mean()`
surface gives the emitter something to lower, the loop moves into tensorkern.h
and `velo_lang_array_stats` wraps it exactly as `velo_lang_array_sum` already
does. Two rules it fixes now, so that surface inherits them rather than
inventing them:

- **NaNs are excluded from `min`/`max`/`mean` and counted beside**, numpy's
  `nanmin` posture. An all-NaN block reports `nan` in all three — there is no
  element to answer about — and an integer-class dtype reports 0 NaNs as a
  statement about the ENCODING, keyed at the one class switch array.h property
  (2) is about. An **infinity** is NOT excluded: it is an ordering extreme.
- **The mean accumulates in row-major logical order into ONE binary64 and
  divides once**, `velo_tensor_sum_f`'s contract. Two views over one element
  set in DIFFERENT orders may therefore differ in the last bits; that is a
  property of float addition, not of the walk.

### T6 — the device story: delegation, and the device tag *(COMPLETE 2026-09-04 — T6-1/2/3 shipped, T6-4 measured, all DEC-T6-4-\* ruled, T6-5 out of scope by design)*

**The plan of record was two sentences and they are both still true**, so they
open this section unchanged: *a type-level device tag defaulting to host; any
other device is a clean compile error naming the gap, not a stub that silently
runs on the CPU. A CUDA runtime is out of scope for this epic; what is in scope
is that the type system has the slot, so adding one later is a phase and not a
redesign.* `docs/ai-language-design.md`'s N4 adds the framing — *a device is a
region kind* — and DEC-50-GPU adds the execution posture: **delegation-first**,
GGML-class libraries under `--link-libs` with a pure-C fallback and skip-77
gates, the gitea #37 (sqlite3) posture, with native CUDA emission recorded
far-horizon.

**It stays in this file rather than becoming `docs/device-memory.md`.** The
material is phase material: it re-censuses the same descriptor, the same two
runtime objects and the same one kernel core that T2–T5 censused, and every
argument below is a consequence of a rule those phases fixed (the block layout,
the fence, the accumulation contract, the one-core posture). A separate doc
would have to restate all four to be readable, and the restatement is the thing
that drifts. `ai-language-design.md`'s N4 keeps its paragraph and gains a
pointer here, the same split T5/N3 already uses. If T6 ever grows a real device
BACKEND — an allocator, a stream, a synchronisation model — that backend gets
its own doc, because it will be a subsystem rather than a phase.

Four things the census changed, and the first two are the ones that move work.

#### Census 1 — a region is an arena plus a state, and a tensor never enters one

The N4 phrase *"a device is a region kind"* does not survive contact with the
code, on three independent counts. Recorded at length because the phrase is
load-bearing in the umbrella doc and the correction has to be as durable as it.

**(1) A region is not an allocator family; it is `velo_arena_t` plus a
three-state field.** `struct velo_region` is literally
`{ velo_arena_t arena; velo_region_state_t state; }`
(`src/velo/core/region.c:37-40`), and `velo_region_alloc` is one delegation to
`velo_arena_alloc` behind a `BUILDING` assert (`region.c:63-71`). T3's census
already recorded this — *"region = arena + ownership state machine is not a
target state, it is the current code"*. So there is no `kind` axis to add a
member to: adding one means adding a second allocator behind the same opaque
handle, which is a parallel value model rather than a variant.

**(2) The arena's bookkeeping is INTERLEAVED WITH ITS PAYLOAD, so an arena over
device memory is not a small change.** `chunk_create` mallocs
`header + payload` as ONE block and points `cur`/`end` into it
(`src/velo/core/arena.c:31,36-37`). Every bump therefore reads and writes
host-side fields that live inside the same allocation the caller's bytes come
from. A device arena would need the header split from the payload — core-layer
surgery on the allocator every scheduler, every crossing and every emitted
program uses, for a benefit nothing else in the tree wants.

**(3) Regions are a NATIVE-BACKEND MECHANISM, and a tensor cannot enter one on
either backend.** `region_pool.h:44-46` states the first half — *"The VM adopts
no regions at all (they are a native-backend mechanism)"* — so a device
expressed as a region kind would exist on one backend and not the other, which
is the *both backends or neither* rule the epic opens with. The second half is
stronger: `lang_value_deepcopy`'s `VELO_LANG_ARRAY` arm refuses the copy
outright (`src/velo/lang/vm.c:1413`), and the checker's `array_fence`
(`src/velo/lang/typecheck.c:3027`, called from 20 positions) refuses an array as a
spawn parameter, a spawned result, a channel element, a struct field, a
container element, a tuple position, a dict key or value, a variadic element and
the ok half of a `T ! E`. **A tensor has no route into a crossing at all**, so
the region machinery — `param_needs_arg_region` (`codegen_async.c:1359`, the
four-site predicate), `binding_value_escapes` (`codegen_gate.c:5706`), the
option-B slot, the extern-reach decline — is *entirely untouched by anything
T6 could do*. There is no interaction to design.

**So the correct model is that DEVICE IS A PROPERTY OF THE BLOCK, not of a
region.** The block is `velo_lang_array.block` / `.data` (`array.h:104,116`) on
the VM and `velo_cgarray.velo__data` (`cgarray.h:73`) natively, and those two
pointers are the whole of what a device would change. That relocation also
exposes the real cost, which the region framing hid: **neither allocator has a
per-object destructor.** The VM `calloc`s the block and frees it in one pool
sweep (`array.c:72,78`; `velo_lang_array_pool_free`, `array.c:294`); natively the
block is a bump allocation in the task arena with no free at all
(`cgarray.h:114-115` through `velo_cgalloc_aligned`, `cgobj.h:109`). Device
memory cannot be reclaimed by a bulk arena reset — every device allocator in
existence hands back a handle that must be released individually — so a device
block needs a destructor hook that neither backend has today. That, not the type
tag, is T6's expensive half.

#### Census 2 — every site that touches storage BYTES

The #60 axis lesson applied: when a widening changes an axis, sweep every hit.
The axis here is *"the bytes are host-addressable"*, and every row below asserts
it. **Two facts make the sweep finish rather than sprawl**: the raw pointer is
reached through exactly four dtype accessors, and every kernel takes a
`velo_tensor_ref_t` whose `data` is an `unsigned char *`
(`tensorkern.h:75-83`) — a borrowed host pointer, three assignments to build.

| # | category | site | what it does with the bytes |
|---|---|---|---|
| a1 | allocate (VM) | `velo_lang_array_new`, `array.c:63-98` | `calloc(bytes + ALIGN)`, carves the aligned base by address |
| a2 | allocate (native) | `velo_cgarray_new`, `cgarray.h:99-119` | `velo_cgalloc_aligned` off the task arena, then `memset` |
| b1 | load/store | `velo_dtype_load_f64` / `_store_f64` / `_load_i64` / `_store_i64`, `dtype.h:751,783,814,854` | `memcpy` at `base + index * size` — **the only four functions that dereference the block**, and therefore the only four a device would have to virtualise |
| b2 | VM element access | `velo_lang_array_get` / `_set`, `array.c:152-218` (loads at 163/167, stores at 207/211) | calls b1 after `velo_tensor_offset` |
| b3 | native element access | `velo_cgarray_get_f64` / `_get_i64` / `_set_f64` / `_set_i64`, `cgarray.h:154,168,197,216` | ditto, emitted at every `t[i, j]` |
| c1 | kernels | `velo_tensor_binop` / `_relu` / `_matmul` / `_sum_f` / `_sum_i`, `tensorkern.h:299,344,395,468,483` | whole-block strided walks through b1; 18 direct `->data` reads |
| c2 | kernel callers (VM) | `velo_lang_array_binop` / `_relu` / `_matmul` / `_sum`, `array.c:341,361,378,407`; opcode arms `vm.c:2776,2777,2804,2831` (the element ones at `vm.c:2650-2652`) | build a ref (`array.c:325`), mint the out block, call c1 |
| c3 | kernel callers (native) | `velo_cgtensor_binop` / `_relu` / `_matmul` / `_sum_f` / `_sum_i`, `cgarray.h:406,430,450,480,488`, ref built at `cgarray.h:372-375` | ditto |
| c4 | the FUSED loop | emitted by `lower_fused_bind`, `codegen.c:17023`; loads at `codegen.c:16974`, store at `codegen.c:17116`; guarded by `velo_cgtensor_flat` / `_fuse_ok`, `cgarray.h:500,512` | emits `velo_dtype_load_*` / `_store_*` **inline into the user's TU** — the one site where the emitted program spells a byte access itself |
| d | views / offsets | `velo_tensor_offset` / `_contiguous` / `_row_major_strides`, `dtype.h:434,375,352`; `velo_tensor_lin`, `tensorkern.h:206`; view minting `array.c:57,220-292`, `cgarray.h:247-330` | compute an ELEMENT index; **touch no bytes** — a view copies the `data` pointer and nothing else (`array.c:57`, `cgarray.h:230`) |
| e | debugger | `velo_lang_array_stats`, `array.c:434-566` (loads at 499,538,553) via `vm.c:6782-6793` and `debuglang.c:606-707` | ONE strided host read of every element for min/max/mean/NaN count |
| f | print / render | **refused in the checker**, `typecheck.c:9655-9668`; iteration refused at `typecheck.c:5027` | there is no whole-block renderer to break |
| g | crossings | **refused**: `lang_value_deepcopy` ARRAY arm, `vm.c:1413`; `array_fence`, `typecheck.c:3027` | no site copies array bytes between tasks or into a region |
| h | free | pool sweep `array.c:294`; natively **nothing** (arena bulk reset) | no per-block destructor exists on either side |

Read the table for what it does NOT contain and the design falls out. Rows f
and g are already refusals, so a device tensor inherits its two hardest fences
for free — exactly the way T4 inherited T3's, by KIND rather than by diligence.
Row d touches no bytes, so views over device memory are free. Rows b1 and c1
are the whole surface: **four accessors and five kernels**, all reached through
one `velo_tensor_ref_t`. And row h is the gap: a device block has an owner
nothing in the tree can express.

#### Census 3 — the delegation seam that already exists, and the one row it lacks

The sqlite3 posture is real and reusable, and it is smaller than it looks.

- **Detection is CMake-only and never links anything into velo**:
  `find_library(SQLITE3_LIBRARY …)` + `find_path` set
  `VELO_HAVE_SQLITE3` as an INTERNAL cache variable
  (`src/CMakeLists.txt:197-214`), whose comment states the posture in one
  sentence — *"Detected ONLY so the test suites can SKIP the cases that need
  it: a machine without sqlite3 is a supported configuration."* `libpq`
  (`src/CMakeLists.txt:216-230`) is the same block a second time.
- **The flag reaches the suites as a runner argument**, `--have-sqlite3=…`
  from `tests/system/CMakeLists.txt`, and the ctest cases carry
  `SKIP_RETURN_CODE 77` (the `tests/system/system_*.cmake` files).
- **The link line is DERIVED FROM THE PROGRAM.** `run_link_libs`
  (`src/velo/main.c:1288-1340`) walks the merged program's body-less task
  declarations, reads each `@extern`'s `lib=`, keeps only values that
  `velo_dynlib_lib_candidates` recognises as an ALIAS, and prints one `-l` per
  alias. Four harnesses ask it — `tools/parity.sh:369`,
  `tools/parity-asan.sh:294`, `tools/perf_smoke_run.sh:127`,
  `tests/system/run_tests.py:2750,2932` — and `tools/parity.sh:375-390` then
  PROBES each `-l` with a trivial link and reports a missing one as a **SKIP,
  counted**, not a failure.
- **There is no pure-velo fallback for sqlite3 and there was never meant to
  be** (`src/velo/lang/stdlib/sqlite3.velo:1-9`): without the library the
  module's programs do not run, and that is the whole reason its gates skip.

**The row the seam lacks is the one T6 needs.** `--link-libs` is derived from
the PROGRAM's `@extern` aliases, and a delegated tensor kernel has no `@extern`
row — the T5 census (above) recorded why the kernels are methods rather than
`@native`/`@extern` at all: `@native` refuses a generic declaration, its
`arg_kind`/`ret_kind` vocabulary is scalars only, and it cannot be handed the
arena or the error word. Nothing about that changed. So a delegate living
inside velo's own C is invisible to every one of the four harnesses above, and
the emitted program's final link fails with an undefined `cblas_sgemm` /
`ggml_*` and no tool able to say why. That gap is DEC-T6-5.

#### Census 4 — the numerics wall, which is where the phase actually gets hard

**T5 made the accumulation order part of the contract, and a delegated matmul
cannot honour it.** `matmul` accumulates `k = 0 … K-1` in ONE binary64 and
narrows ONCE at the store; `sum` adds in row-major logical order into one
binary64 from `+0.0` (`tensorkern.h:395-446,468`, and the paragraph under *The
core* above). Both are pinned by tests chosen so a changed order FAILS:
`test_tensorkern_matmul_f16_rounds_once` (`tests/unit/test_tensorkern.c:275`)
picks a K where per-step rounding gives 2048 and round-once gives 2052, and
`test_tensorkern_sum_order` (`:309`) picks a vector whose sum is 0.0 forwards
and 1.0 backwards. Every BLAS and every GGML kernel worth calling blocks,
tiles and vectorises the reduction — that IS the speedup — so it reassociates,
and reassociation is a different answer in the low bits by definition.

**Contrast T5's fusion, which is the precedent everyone will reach for and does
not apply.** Fusion is value-identical *by construction*: the fused loop inlines
the same named scalar rules the unfused kernels call
(`velo_tensor_scalar_f` / `_i`, `tensorkern.h:117-120`), and elementwise work
has no accumulation to reassociate. That is why it needed no surface and no
ruling — 5.5x faster and 2.8x less memory with the answer unchanged to the bit.
A delegated matmul is the opposite shape: the payoff and the numerical change
have the same cause.

Two consequences follow, and both are rulings rather than engineering:

- **A BUILD OPTION MUST NEVER CHANGE A PROGRAM'S ANSWERS.** If installing
  OpenBLAS silently rerouted `a.matmul(b)`, then the same source would print
  different low bits on two machines, `test_tensorkern_matmul_f16_rounds_once`
  would fail on the box that HAS the library, and the ladder's own meaning
  would depend on the environment. `VELO_ARCH_POPCNT` is the tree's precedent
  for what a build option may do: change the instruction, never the answer.
- **The kernels split into two delegation classes, and only one of them is
  free.** Elementwise `+ - *` and `relu` are per-element with no
  accumulation, so ANY correct implementation produces bit-identical results
  and the shipped exact-value pins carry over unchanged. `matmul` and `sum`
  reduce, so they cannot. **The bit-exact class is the proof slice** — it
  proves dispatch, detection, link flags and gates against pins that already
  exist — and it is worth almost nothing in wall clock, which is precisely
  what a proof slice should cost.

#### What v1 REFUSES, and WHERE

Following #44's `DEC-4-FAULT-SEAM` (static where the compiler can see it, a
FAULT where it cannot), **T6 v1 needs no runtime fault at all**, and the reason
is structural: a device tag is a compile-time bracket argument with no runtime
value, so every question about it is answered in the checker.

| refusal | where | why there |
|---|---|---|
| a non-host device with no backend built in | checker, at the bracket (`array_from_bracket`, `typecheck.c:4059`, and the `Tensor` twin) | the plan's "clean compile error naming the gap" |
| host code indexing a device tensor (`t[i, j]`) | checker, at the index arm — the device is in the type | static by construction; a device pointer must never reach `dtype.h`'s four accessors |
| a device tensor crossing a task boundary | **already refused** for every tensor: `vm.c:1413`, `typecheck.c:3027` | inherited by KIND, the T4 pattern |
| printing / iterating a device tensor | **already refused**: `typecheck.c:9655,5027` | ditto |
| a device tensor as a struct field or a refinement base | **already refused** (`array_fence`; the 4a rule) | ditto |
| a run-time device SELECTION (`t.to(dev)` where `dev` is a value) | checker — the bracket takes a constant only | admitting it later is a widening; admitting it now would need a dynamic tag, i.e. the boxing the epic forbids |

The one operation a device tag ADDS is the transfer, and the argument for its
shape is already in the shipped surface: *"the storage format never widens —
`Array[F32, 8]` does not pass where `Array[F64]` is declared, because that
conversion would have to copy the whole block, and a silent copy is the cost
this type exists to make visible"* (`docs/lang/README.md`, the Array section).
A host↔device move is the same cost with a bigger constant, so it takes the
same answer: **no assignability between devices in either direction, and an
explicit method that returns a NEW tensor of the other device type.**

#### The ordering argument: delegation first, and the tag is not the blocker

The brief asks which half proves more. The census answers it.

**Device memory first cannot be built, and cannot be honestly faked.** There is
no device backend in the tree, no per-block destructor on either side
(census 2, row h), and the plan's own text forbids the shortcut — *"not a stub
that silently runs on the CPU"* — which rules out a loopback device that is
host memory under another name. A device-memory slice with no device is a
diagnostic and a struct field; it proves the *type* story and nothing else,
and it risks fixing the shape of a tag before the thing it tags exists.

**Delegation first can be built today, has a measurable answer, and walks
straight into the question that actually decides T6** — the numerics contract.
It also exercises the seam the sqlite3 posture already standardised, so most of
the slice is wiring that has a precedent to copy rather than a design to
invent.

So: **delegation first (T6-2, T6-3), the type-level tag beside it as the
smallest possible slice (T6-1), and device MEMORY out of T6 entirely** — it
reopens when a device backend is chosen, and it gets the doc census 1 says it
will need. This is not a retreat from DEC-50-GPU; it is DEC-50-GPU's
"delegation-first" read literally.

#### The slice ladder

Small, independently shippable, each with its own evidence — the #50 delivery
principle (never a package).

- **T6-1 — the device slot in the type, and nothing else.** A `uint8_t device`
  beside `dtype` on `velo_lang_type_t` (`type.h:204` is the row it copies, for
  the same measured header-weight reason), the inline twin on the checker's
  by-value `type_t`, one arm in `velo_lang_type_eq` (`type.c:39-74`), and one
  spelling site in the bracket (`typecheck.c:4059`, plus the `count > 2`
  refusals at `typecheck.c:4485,4502` that make a third argument a clean error
  today). Every non-host value is a compile error naming the gap. **No backend
  change at all** — neither backend can be handed a non-host tensor, so neither
  learns the field. Pins: the host spelling produces a descriptor identical to
  the untagged one; a non-host spelling is refused with the named diagnostic; a
  `dtype_names_free`-shaped case proving the device vocabulary reserves nothing
  (R12's precedent). Blocked on DEC-T6-6 and DEC-T6-8.

  **AS LANDED.** Built as designed, with one census finding the sketch had not
  anticipated and one measurement that changed a diagnostic.

  *The descriptor and the equality* went exactly where the sketch said: a
  `uint8_t device` beside `dtype` on `velo_lang_type_t` (landing in existing
  padding — the struct does not grow), its inline twin on the checker's
  by-value `type_t`, one copy in `project_type` beside the dtype's, and one
  term in `velo_lang_type_eq`'s ARRAY arm. `VELO_LANG_DEVICE_HOST` is **0**, and
  that is what made the "explicit `host` ≡ omitted" identity structural rather
  than a rule: every descriptor in the tree is zero-initialised, so the two
  spellings produce the same bytes without a single existing constructor
  learning the field. Only the two bracket resolvers ever write it. The
  equality term is a dead comparison today and was written anyway, with the
  reason in the code: a descriptor field equality does not consult is what a
  later phase silently inherits. The review then caught that argument applied
  to only ONE of the two twins — the checker's own `tensor_same` (read by
  `type_invariant_eq` / `type_same` / `tensor_widens_to`, hence
  `assignable`) and `assignable`'s dim-var arm had no device term, so once a
  second device existed, `assignable` would have accepted the cross-device
  assignment `velo_lang_type_eq` refuses. Both got the term before landing;
  the lesson is the same one this note's previous sentence states, one twin
  deeper.

  *The deviation: **a bracket keyword did not exist at all**, in either
  spelling.* The census expected the tag to be one "spelling site"; in fact
  `parse_type`'s bracket loop and the postfix `INDEX` loop both parsed only
  types and expressions, so `device=host` was a syntax error before the checker
  ever saw it. The kwarg surface is therefore NEW parser territory, and it was
  kept as small as the tag needs: a `name = value` argument is admitted in
  either bracket **only past position 0** (position 0 is the dtype's, and in an
  `INDEX` bracket it is also the slice grammar's), the value is parsed as an
  expression in both paths so the checker has one node kind to read, and there
  is no `**kwargs` collection, no default, and no ordering rule beyond "the
  keyword comes last". WHICH names take one stays a checker decision, which is
  the layering the value-argument comment in `parse_type` already argued for
  (the parser must not learn the builtin type names) — so a keyword in any
  other bracket parses and is refused with a message rather than being a syntax
  error whose text cannot say what was wrong. Two refusals were added for that:
  one in `ty_from_annotation` (a KWARG in a type slot) and a widened message on
  `check_expr`'s existing KWARG arm (`xs[k=1]`).
  `bracket_split_device` is the one splitter all four bracket sites call, and
  it returns the TRUE positional count so each site still raises **its own**
  `count > 2` message in its own surface's words — the sketch's "the `count > 2`
  refusals stay" read literally.

  *The measurement that changed a diagnostic.* The refusal's first draft named
  the reserved vocabulary — "device backends (cuda/metal/rocm) are future work"
  — and measured **114 bytes** from the built binary for `device=cuda`, but the
  gap-naming half sits AFTER the offending name, so a 59-character device name
  truncated it against diag.h's 160-byte cap (T1's lesson: five diagnostics
  shipped silently truncated). The parenthetical was dropped: **100 bytes** for
  `cuda` (a 96-byte literal), and the boundary was then measured rather than
  derived — a 63-character device name still prints the whole sentence, a
  64-character one is the first to lose its last letter. The half that names
  the gap survives anything plausible.

  *No backend change, measured rather than asserted.* The emitted C for a
  program written with `device=host` throughout and the identical program
  written without it is **byte-identical modulo the file stem**, and
  `tools/parity.sh` agrees on both. The codegen-parity case
  `device_host_tag_lowers_unchanged` runs the tagged spelling through real
  kernel work (binop, matmul, reduce, both index directions, and a tagged
  parameter called with an untagged argument) so that stays true.

  *Mangling: nothing to do, and the reason is not "host-only".* `mangle.c`
  reads no dtype and no shape at all, so the array family's identity-bearing
  parameters have never joined a C symbol name; `inst_type_same` (the generic
  struct instantiation counter) likewise compares neither, and could not see a
  device even if one existed. So the question the brief raised — must the
  device join the mangle? — is not deferred by host-only-ness; it is a question
  the mangle does not ask about any part of an array descriptor. Recorded here
  so T6-5 re-asks it rather than assuming this paragraph settled it.

  *Teeth.* `tools/teeth_run.sh -t test_lang_typecheck -a bracket_split_device`
  over `typecheck.c`, `parser.c`, `type.c`, `type.h`: 171 tests, **exactly one
  failure**, `test_typecheck_device_tag` — the acceptance pin
  (`device_host_is_the_default`) fails 1302 (a parse error) without the slice
  while every other row still passes.
- **T6-2 — the delegation seam, proved with a BIT-EXACT kernel.** The CMake
  detection block (a third copy of `src/CMakeLists.txt:197-214`), the dispatch
  site, the always-present pure-C arm, the link-flag row (DEC-T6-5), and the
  ctest gates that skip 77 without the library. The delegated kernel is
  elementwise `binop`/`relu` — worth ~nothing in wall clock and pinnable by the
  EXACT expectations already in `tests/unit/test_tensorkern.c`, which is the
  point. Teeth: a test-only stub delegate (the `VELO_DTYPE_FORCE_SOFTWARE` /
  `VELO_BITOPS_FORCE_SOFTWARE` precedent) so the dispatch executes on a box with
  no library at all. Blocked on DEC-T6-4, -5, -9, -10.

  **AS LANDED.** Every ruled piece shipped — the dispatch, the always-present
  pure core, the CMake detection, the `--link-libs` row, the stub, the gates —
  and the delegated arm is real rather than dormant. Two measurements moved the
  design, and the second one moved a default.

  *The call site is INSIDE `velo_tensor_binop`, not in either backend's
  caller.* DEC-T6-9(b) says the dispatch lives in a compiled TU called "by both
  `array.c` and `cgarray.h`", and the census found something better than two
  call sites: both backends already funnel through the kernel itself
  (`velo_lang_array_binop` -> `velo_tensor_binop`, and `velo_cgtensor_binop` ->
  the same), so ONE `if` inside the kernel covers both by construction and
  neither backend file changed at all. That is (b)'s ruling honoured with (b)'s
  objection to (a) intact: the *declaration* sits in `tensorkern.h`, which the
  emitted C already includes; the *definition* is `src/velo/lang/tensoraccel.c`,
  which is where `<cblas.h>` may be named. The emitted C names
  `velo_tensor_accel_binop` and no library, and every emitted program already
  links `velo_lang` — `pathlang.c`'s arrangement exactly. The dispatch is
  offered only AFTER the agreement checks, so a shape disagreement is still the
  same total-posture refusal on every build.

  *`?axpy` is the mapping, and MUL has none.* Censused rather than assumed:
  CBLAS has no vector-times-vector routine at all, `?scal` takes a scalar,
  `?dot`/`?asum`/`?nrm2` are reductions (excluded by the numerics rule), and
  `relu` has no BLAS spelling. `?axpy` — `y := alpha*x + y`, single-pass,
  no accumulation — covers ADD at `alpha = +1` and SUB at `alpha = -1`.
  `alpha` is exactly ±1, so even an FMA kernel's product term is exact and its
  sum rounds exactly once, which is the same single rounding the pure core
  performs at the store. Only `binop` got a dispatch entry: `relu` would have
  been a call site nothing can ever answer, and `matmul`/`sum` belong to T6-3.

  *Bit-exactness: MEASURED, then pinned by a gate rather than by an argument.*
  A standalone probe against this box's OpenBLAS 0.3.32 over all 400 ordered
  pairs of 20 discriminating f32 patterns — both signed zeros, denormals at
  both ends, the normal boundary, ±max, ±Inf, a NaN payload — found **0
  mismatches for ADD and 0 for SUB**. But a `find_library` cannot identify the
  vendor, and a library that flushes denormals would differ, so the claim is
  not carried by the probe: `test_tensoraccel_cblas` re-runs that sweep in F32
  and F64 against the pure core reached through a STRIDE-2 operand (which the
  delegate declines), compares BITWISE — `TEST_ASSERT_EQUAL_FLOAT` cannot see a
  flushed denormal or a lost zero sign — and asserts HIT/MISS on both refs
  first, so a delegate that declined everything cannot make the differential
  vacuous. It skips 77 without the library and fails loudly with it.

  *The measurement the census got backwards.* The out-of-place kernel needs a
  copy before the in-place `?axpy`, so the delegate moves 5n bytes where the
  pure loop moves 3n; on traffic it should LOSE, and the slice was very nearly
  argued into shipping the CBLAS wiring dormant on that basis. It wins by
  **11.5x** (MEASURED, F32, n = 4e6 x 50: pure core 0.344 s, `memcpy` +
  `cblas_saxpy` 0.030 s; 0.032 s vs 0.0017 s at n = 1e5, both with a
  read-back sink against dead-code elimination). The reason is that the pure
  core is not a plain loop — every element goes through `velo_dtype_load_f64`'s
  `memcpy` pun and a per-element guard test, which defeats vectorisation — and
  the same 11.5x holds in the NATIVE shape, where the emitter hands the kernel
  a compile-time dtype constant and the switch folds. So this is not a VM
  artefact, and T6-4's honest paragraph now has a much more interesting
  question than "does BLAS help": *the pure core's per-element cost is the
  thing worth attacking, and a delegate is only one way to attack it.*

  *THE DEVIATION, and it needs a ruling: **the delegate is OPT-IN, `OFF` by
  default**.* Not caution — a measurement that the census could not have seen,
  because it is about velo's own process rather than about numbers. A threaded
  OpenBLAS reserves its buffer pool in an **ELF constructor, before `main`**,
  sized to the machine's core count; MEASURED on the 32-thread box, a `velo`
  linked against Debian's libopenblas needs **more than 4 GiB of address
  space** to start (ok at 6144 MB, fails at 4096) and otherwise dies with
  "OpenBLAS error: Memory allocation still failed after 10 retries". It is
  address space, not memory — peak RSS is unchanged at 85 MB — but **every
  harness here caps velo with `ulimit -v`** (RLIMIT_AS), `tools/parity.sh` at
  2048 MB, so an ON-by-default link made **every velo invocation fail under
  the harnesses, including programs with no tensor in them** (measured:
  `--emit-c examples/ack.velo` exits 1 under the cap). This is where the
  sqlite3 posture stops transferring, and DEC-T6-5's census said as much
  without drawing the consequence: sqlite3 is *never linked into velo*, so its
  detection costs the process nothing. A delegate inside velo's own C is a
  different kind of dependency.
  `VELO_ARCH_POPCNT` is the posture that fits — an option whose cost is a
  promise about the environment, hence off by default — and the answers are
  identical either way, which is what the bit-exactness gate exists to
  guarantee.

  **THE ON BUILD IS CORRECT BUT NOT LADDER-CLEAN HERE, and that is the ruling
  this slice needs.** What was verified with `-DVELO_TENSOR_ACCEL=ON`:
  `VELO_PARITY_MEM_MB=8192 tools/parity.sh` reports **2/2 ok** on
  `tensor_kernels` and `tensor_views` (so the delegated answers agree with the
  VM's, end to end, through both backends), `test_tensoraccel_cblas` passes all
  six cases, and 127 of 128 ctest cases pass. The one that does not is
  `test_lang_codegen`, and it cannot be made to: **`cg_cage` hardcodes
  `ulimit -v 2097152` with an explicit "NO ENVIRONMENT KNOB" and a good reason
  for it** (an env-derived number spliced into a `system()` command line is a
  tainted-data finding, and the tidy gate is zero-findings), so every generated
  program it runs gets 2 GiB of address space — below what an OpenBLAS-linked
  binary needs to reach `main` on this box. The failures are the tensor cases
  plus the two debug-module rows, all reporting the cage's own "child exited
  non-zero with no output" line, with OpenBLAS's message beside it.
  So the option is opt-in AND, for now, un-laddered: it is a configuration a
  maintainer can build and check by hand, not one CI can carry.
  **Three candidate resolutions, and the choice is the maintainer's:**
  (1) move the harness cages from `ulimit -v` (address space) to the cgroup's
  `MemoryMax` (RSS) — already this project's stated preference, and it would
  make the reservation free and the whole question moot, but it touches
  `tools/parity.sh`, `tools/parity-asan.sh` and `cg_cage`, i.e. shared
  verification tooling; (2) set `OPENBLAS_NUM_THREADS=1` in the affected tests'
  ctest `ENVIRONMENT` — measured sufficient (velo starts fine under the 2048 MB
  cap with it), costs nothing since `?axpy` is memory-bound and OpenBLAS does
  not thread it anyway, but it is a library-specific workaround in a
  library-agnostic harness and it does nothing for a USER running velo under a
  memory limit; (3) leave it opt-in and un-laddered, which is what shipped.
  None of the three is in this slice, deliberately.

  ***RULED 2026-09-03 (user): candidate 1, done in the CAGE-MIGRATION slice.***
  The harness cages move from `ulimit -v` to the cgroup's `MemoryMax`, and
  `-DVELO_TENSOR_ACCEL=ON` is a configuration the ladder can now carry.
  `VELO_TENSOR_ACCEL` itself stays **OFF by default** — the ruling is about
  making ON *viable*, not about flipping it. Four things that slice found, and
  they are worth reading before touching a cage again:

  - **The census was bigger than this note said.** Not one red case but
    **eleven of 138** under ON, and the twelfth was worse than red:
    `perf_smoke` passed GREEN over 154 programs whose emitter died before
    `main`. Its own arms read a sub-128 exit as a decline — the class it is
    documented to pass through — so the cap turned a timing gate into a gate
    that cannot fail. Two of the eleven were not cage-related at all: the
    `--link-libs` rows assert exact output and had never been told about
    DEC-T6-5(a)'s runtime row, so they failed on the `-lopenblas` they should
    have expected.
  - **`RLIMIT_DATA` is not the cheap escape it looks like.** Linux ≥ 4.7
    counts private anonymous mmap against it, and OpenBLAS's pool is exactly
    that — MEASURED, the same binary needs `ulimit -d` above 4 GiB (fails at
    4096 MB, ok at 8192) while a default build runs at 128 MB. Measured out,
    not reasoned out.
  - **`cg_cage` gets the cgroup only under `VELO_LANG_HAVE_CBLAS`, and that
    split is a measurement.** `test_lang_codegen` is the suite's wall-clock floor and
    spawns ~1750 children; standalone on an idle 32-thread box it runs 52.7 s
    on the `ulimit` arm and **90.4 s on the scope arm** (+37.6 s, +71 %), all
    of it landing on the number the whole ladder is bounded by. The accel build
    pays it and is green; the default build is byte-for-byte unchanged. The
    arm is chosen by a compile-time macro, so `cg_cage` stays knob-less.
  - **The `ulimit` fallback is REFUSED, not merely allowed to fail.** The
    first draft's header claimed an accel build's gates "will fail loudly at
    the cap, which is the honest outcome"; review measured that they do not.
    Three of them read the pre-`main` rc=1 as a DECLINE — `perf_smoke` exited
    **0** over 168 dead emits, `parity.sh` reported exit 3 — and the four that
    do fail, fail with the wrong diagnosis. `velo_memcap_guard_binary` refuses
    that combination at startup with exit 2, in one place, and
    `velo_memcap_run_capped` refuses any caller that never declared, so the
    guard cannot be forgotten by the next gate.
  - **RUN THE ON BUILD'S CTEST AT `-j8`, NOT `-j16`, AND THAT IS MEASURED.**
    The scope arm's cost is not only the 37.6 s: it is ~1750 transient systemd
    scopes, i.e. ~5000 extra short-lived processes and as many dbus
    round-trips, spread across the whole parallel window. MEASURED over five
    full `ctest -j16` runs per configuration: **the default build was clean
    5/5; the ON build was clean 0/5**, with the failures rotating among three
    timing/concurrency cases that this slice touches none of —
    `test_ptrie::test_concurrent_reclaim_bounded` (3/5), `extern_ticks_tooling`
    (2/5) and `asan_runtime_tier` (2/5). At **`-j8` the ON build was clean 2/3
    and the wall clock did not move** (129.2 / 128.2 / 129.4 s vs 127 s at
    `-j16`) — because the run is bounded by `test_lang_codegen`'s 91 s floor,
    not by `-j`, which is the same floor argument CLAUDE.md already makes about
    the default ladder. So half the width is free here too, and it is what the
    ON configuration should be run at. The one case that still flakes at `-j8`,
    `extern_ticks_tooling`, is a pre-existing load-sensitive timing selftest
    that flakes on the DEFAULT build too (4/6 under a 16-way synthetic load, vs
    1/6 on ON — the correlation runs *against* accel).
    *Not chased further, and named rather than buried:* a targeted control ran
    `test_ptrie` 1342 times against the ON codegen test alone and 741 times
    against the OFF one with **zero** failures, so "sustained CPU contention"
    is measured OUT as the mechanism; only the full `-j16` mix reproduces it.
    Whether the remaining `-j16` fragility is the scope traffic or those cases'
    own latent races is unsettled, and it is the ON configuration's problem
    alone — the default ladder is unaffected.
    ***UPDATE (POOL-PINNING SLICE, below the DEC-T6-4-2 ruling): SETTLED,
    mostly.*** With the thread pool pinned, five more `-j16` runs saw
    `test_ptrie::test_concurrent_reclaim_bounded` and `asan_runtime_tier`
    zero times each (down from 3/5 and 2/5) — the pool was their mechanism.
    `extern_ticks_tooling` still flaked once (1/5), which is the
    pool-INDEPENDENT case this same paragraph already named. See the
    "POOL-PINNING SLICE — AS LANDED" block after DEC-T6-4-2's ruling for the
    full five-run tally and the `-j8`-vs-`-j16` re-measurement.
  - **One case KEEPS `ulimit -v` and SKIPS under ON instead**, and that is the
    honest outcome rather than a gap: `run_tests.py`'s arena-OOM fixtures
    assert that `velo_arena_alloc` fails *gracefully* and the fault is
    positioned. A cgroup cap cannot produce that — it lets the allocation
    succeed and SIGKILLs on the touch, which is the `returncode < 0` the case
    exists to call a regression — and the fixture cannot live under a 64 MiB
    RLIMIT_AS with OpenBLAS linked. There is no configuration in which it can
    run there, so it says so and skips.

  *The link row, and the two harnesses the DEC's list did not name.*
  `--link-libs` gained the runtime row (DEC-T6-5(a)) and its doc comment now
  says the flag is no longer purely program-derived; the `-l` spelling comes
  down from CMake's `find_library` rather than being written twice, since
  *which* of `openblas`/`cblas`/`blas` matched is a property of the build
  machine. The four harnesses the DEC names pick it up free, parity.sh's
  missing-library SKIP probe included (verified: `velo --link-libs` prints
  `-lopenblas` under an ON build and nothing under the default). But
  **`tools/cmake_lib_gate.sh` and `tools/emit_link_gate.sh` link generated
  units WITHOUT asking** — they take a `;`-separated list built in
  `tests/system/system_link.cmake` — so the row is spelled there too, beside the
  `m`/`pthread`/`dl` those lists already hardcode for the same reason. It is
  `${VELO_CBLAS_LINK}` and not `${CBLAS_LIBRARY}` because `find_library` leaves
  the latter at `…-NOTFOUND`, which a `;`-joined list cannot tell from a
  library name. A SEVENTH found only by building: `VELO_CG_LIBS` in
  `tests/unit/CMakeLists.txt`, the unit harness's own link set — whose comment
  already described this exact class for `${FFI_LIBRARY}` ("velo_lang's OWN
  system dependency … the archives are handed to the generated program's link
  by PATH, so CMake's usage requirements do not travel with them"). It is the
  same two `debug` module rows that made the libffi row load-bearing, for the
  same reason: `vm.c` -> `array.c` -> `velo_tensor_binop` now reaches
  `tensoraccel.o`. Undefined `cblas_saxpy`/`cblas_daxpy` at link until the row
  was added. `--include-flags` needed no row at all: the emitted C never names
  the library, which is DEC-T6-9(b)'s whole point restated as a measurement.

  ***THE --LINK-LIBS REFINEMENT (2026-09-04), closing the honesty gap
  DEC-T6-4-2 measured.*** The row above shipped UNCONDITIONAL on an ON
  build — every program got `-lopenblas`, tensor or not — and DEC-T6-4-2's
  own numbers said why that was wrong: `velo --link-libs` printed the row for
  a program with no tensor in it at all, so a tensor-free program paid the
  pinned pool's startup cost for a symbol it could never call. DEC-T6-5(a)'s
  text already anticipated the fix ("the flag stops being purely
  program-derived, so its own doc comment must say so") without drawing the
  next conclusion: the flag can be MADE program-derived again, because
  whether the emitted C reaches the delegate at all is exactly as knowable as
  whether it reaches any `@extern` alias — codegen already knows, at the
  sites in `lower_native_expr` where it emits a call into cgarray.h's kernel
  funnel.

  **THE FUNNEL IS NARROWER THAN "ALL THREE NAMED KERNELS" — review caught
  this before it shipped.** The draft set the bit at both the elementwise-
  binop arm AND the shared matmul/relu/sum arm, on the assumption that all
  three named kernels are equally a path to the delegate. Reading
  `tensorkern.h` says otherwise: `velo_tensor_binop` and `velo_tensor_matmul`
  each call a `velo_tensor_accel_*` entry point, but `velo_tensor_relu` and
  `velo_tensor_sum_f`/`_sum_i` call NEITHER — they have no delegate arm at
  all (T6-2's own census only ever wired `binop`; T6-3 added `matmul`; `relu`
  and `sum` were never given one — "Only `binop` got a dispatch entry: `relu`
  would have been a call site nothing can ever answer" is this same file's
  own T6-2 text, and it was still true). Confirmed by hand: a program calling
  only `.relu()`/`.sum()` compiles and runs to completion when linked WITHOUT
  `-lopenblas` at all — the archive never even extracts `tensoraccel.o` for
  it, so the row would have been advice that pulls in nothing, not merely
  advice that is unneeded. So the bit is set at the binop arm
  unconditionally and at the shared matmul/relu/sum arm ONLY inside the
  matmul branch — a relu-only or sum-only program now correctly leaves it
  false. The `@fused` chain needed no separate check: its guarded fallback
  re-enters `lower_native_expr`, which still sets the bit through the
  ordinary binop arm when the fallback fires.

  The one-copy rule ruled out re-deriving that fact by a second AST walk
  (a hand-rolled "does this program call a tensor op" scan would drift from
  the emitter the moment either one grew a shape the other didn't know
  about — the exact class this file's own T5/T6 gate-vs-emitter arguments
  keep warning about). So `cg_t` gained one bit,
  `native_has_tensor_kernel`, set directly at the two emission sites (never
  unconditionally at the second), and `velo_lang_codegen_used_tensor_kernel()`
  surfaces it to the driver after a throwaway `--emit-c` (the text goes to a
  `tmpfile()` sink — the same "only the side effect matters" idiom
  `test_lang_codegen.c` already uses thousands of times — so `run_link_libs`
  pays one extra compile, never an extra process). `run_link_libs` now prints
  the runtime row only when that codegen run both SUCCEEDS and set the bit; a
  program the backend DECLINES gets no row either, which is not a special
  case but the same rule applied honestly — "what does the emitted C need"
  has no answer when there is no emitted C, so declined and tensor-free (and
  now relu/sum-only) fold into the same outcome. The `@extern`-alias walk is
  unaffected either way, exactly as it always was independent of whether the
  program natively compiles.

  Riding along in the same slice (a T6-2 review nit, discretionary then,
  taken now because it touches the same lines): the C-preprocessor macro
  gating the delegate is renamed `VELO_HAVE_CBLAS` -> `VELO_LANG_HAVE_CBLAS`,
  matching the split this tree already uses for `VELO_HAVE_FFI` /
  `VELO_LANG_HAVE_FFI` and `VELO_ARCH_POPCNT` / `VELO_BITOPS_ASSUME_POPCNT` —
  the CMake-side variable (`VELO_HAVE_CBLAS`, `VELO_CBLAS_LINK`,
  `VELO_CBLAS_NAME`) is untouched, only the compiled macro moved. Verified
  after the rename: `tensoraccel_pin_default`/`_explicit` and
  `test_tensoraccel_cblas`'s 6/6 still pass, `cg_cage` still takes the scope
  arm under `-DVELO_TENSOR_ACCEL=ON`, and a tensor-free example under that
  same ON build now emits `--link-libs` with NO `-lopenblas` row at all —
  the tax T6-4-2 measured is now paid only by a program that actually calls
  `binop` or `matmul`. A relu-only/sum-only program gets no row either
  (the funnel-narrowing fix above), and links clean without one.

  *The stub, and why it is a second compile of the TU.* DEC-T6-10(b) as
  written: `tests/unit/test_tensoraccel.c` compiles
  `src/velo/lang/tensoraccel.c` a second time with
  `VELO_TENSOR_ACCEL_TEST_HOOK` defined, the `dtype_software.c` /
  `bitops_software.c` arrangement. The hook is not merely unused in a normal
  build — the setter and its slot are not COMPILED, so there is no symbol to
  call. No duplicate symbol, and it is archive semantics rather than luck: the
  test's own object defines everything `libvelo_lang`'s copy does, so the
  archive member is never extracted — and `velo_lang`'s `array.o` resolves the
  dispatch to THIS copy, which is what lets the same test prove the **VM's
  caller path** reaches the seam and not just the kernel in isolation. The
  stub REPLACES the library arm rather than preceding it, so the three
  properties are pinned identically on a box with CBLAS and a box without;
  preceding it would have made the test prove different things in the two
  configurations, which is the one property a test of an optional dependency
  must not have.

  *Two preconditions the seam owes the contract, both pinned.* An **armed
  numerical guard reaches no delegate at all** — the pure core stops at the
  FIRST element that comes out NaN or Inf and leaves the rest unwritten, which
  is the semantics that lets the emitter run the unfused form under an armed
  guard, and a whole-vector delegate cannot report which element offended. The
  flag is tested BEFORE the hook, so a stub cannot be written that violates it
  either. And the delegate refuses an `out` that shares a block with either
  operand, since the `memcpy` assumes otherwise; both backends mint a fresh
  block, so no caller can reach it, but a silently wrong answer is the worst
  failure available and one comparison closes it.

  *Teeth.* The tool's own documented route for a slice that ADDS files (`-a`
  proves nothing about a file that did not exist at HEAD, and reverting the new
  ones would stop the test compiling): a hand-prepared copy under
  `tools/scratch_copy.sh` with the ONE call site deleted from
  `velo_tensor_binop` and everything else intact, run through
  `tools/teeth_run.sh -d … -t test_tensoraccel`. **6 tests, exactly 3
  failures** — `dispatch_is_consulted`, `miss_falls_through` and
  `hit_answer_is_used`, the three properties DEC-T6-10(b) names — while
  `armed_guard_declines`, `shape_refusal_precedes_the_seam` and `arm_name`
  still pass, since those hold with or without the call.
- **T6-3 — the delegated matmul, and the numerics ruling applied.** The payoff
  kernel and the only one that needs DEC-T6-2 and DEC-T6-3 settled first: the
  explicit act that selects it, the tolerance-based gate, and a README paragraph
  that says in the user's words that this path answers differently in the low
  bits. The pure path keeps `test_tensorkern_matmul_f16_rounds_once` verbatim.

  **AS LANDED (2026-09-04).** Every ruled piece shipped, and the census
  changed one design choice and confirmed two.

  *The spelling is `a.matmul_accel(b)`, not the sketch's `matmul_fast`.*
  DEC-T6-2(b)'s other candidate, an `accel` MODULE, was already ruled out by
  `naming.md`'s own standing argument (a module needs `@native` rows, and
  `@native` refuses a generic decl, has a scalar-only arg/ret vocabulary, and
  emits a call with neither an arena nor an error word) — so it is a seventh
  Tensor METHOD, receiver-namespaced and reserving nothing, and
  `tensor_kernel_names_free` now uses all seven. `fast` lost on one argument:
  it is the property the name cannot promise. T6-4 exists to measure whether
  delegation buys anything at velo-sized problems and this very ladder says
  T6-3 may be REVERTED if it does not, so a name its own follow-on measurement
  can falsify is the wrong name. `accel` states the MECHANISM instead, which is
  true either way, and it is already the subsystem's single word — `tensoraccel.c`,
  `velo_tensor_accel_binop`, `velo_tensor_accel_arm_name`,
  `VELO_TENSOR_ACCEL`. `matmul_approx` was the opposite error: with no delegate
  the answer is `matmul`'s exactly, and with one it is a different valid
  summation order rather than an approximation. The full argument is the
  `matmul_accel` paragraph in `docs/lang/naming.md`.

  *The seam carried the new op, but NOT as a fourth `velo_tensor_op_t`.* The
  census question was whether the T6-2 dispatch discriminates by op — it does,
  `velo_tensor_accel_binop` takes one — but that enum is the ELEMENTWISE
  vocabulary: `velo_tensor_scalar_f`/`_i` switch on it and the emitter's fused
  loop inlines those same two functions, so a `MATMUL` member would be a value
  every one of those switches must never see. T6-3 adds a second entry point,
  `velo_tensor_accel_matmul`, in the SAME translation unit, under the same
  `velo_tensor_accel_arm_name`, the same `VELO_TENSOR_ACCEL_TEST_HOOK` and the
  same `--link-libs` row. Extended, not paralleled.

  *ONE funnel with a flag.* `velo_tensor_matmul` gained a `bool may_delegate`
  and offers the kernel to the seam only when it is set — one call site, inside
  the kernel both backends already funnel through, exactly as T6-2 placed the
  elementwise one. `matmul` passes false and is byte-for-byte the T5 kernel;
  `matmul_accel` passes true. **No second kernel**, so there is nothing for a
  later phase to drift. The VM carries the flag in `VELO_OP_TENSOR_MATMUL`'s
  `arg` (BINOP's precedent — one opcode, no second arm) and the emitter passes
  a literal to `velo_cgtensor_matmul` (which folds). The CHECKER runs one arm
  for both spellings, carrying only the written name into its diagnostics: the
  identity of the acceptance rules is then true by construction rather than by
  a sweep that could only observe it drifting afterwards. The GATE (
  `codegen_gate.c`) had to learn the new kind too — an over-decline, the quiet
  direction of the drift trap, but a decline of every program that wrote the
  name.

  *The arm is `cblas_sgemm`/`dgemm` at `alpha = 1, beta = 0`.* It admits the
  ROW-MAJOR-with-leading-dimension family (`strides[1] == 1` and
  `strides[0] >= shape[1]`), which is broader than contiguity on purpose: an
  axis-0 slice view is describable by `?gemm`'s `lda` and is what a program
  tiling a matrix actually produces. A TRANSPOSED operand is declined
  (`CblasTrans` is per-operand and `out` has no flag at all — recorded as
  available, not built), as is an aliased result, since `?gemm` reads A and B
  while writing C and an overlap is undefined behaviour in the vendor's kernel
  rather than merely a wrong answer. The armed numerical guard still reaches no
  delegate: the ruling bought a different summation order, not a different
  FAULT model, and a whole-block call cannot say which element offended.

  *The tolerance, and why it is not a relative error.* Measured before it was
  chosen. A relative error against the RESULT is worthless here — cancellation
  makes it unbounded for a perfectly correct kernel, and the same sweep gave
  2.2e-04 in one shape and 1.5e-06 in another purely as a property of the
  inputs. The meaningful denominator is the TERM MAGNITUDE
  `S = sum |a[i][k]| * |b[k][j]|`, which is what both kernels' backward error
  is relative to. Over K from 4 to 1024, entries spanning 1, 1e3 and 1e6
  decades with random signs, single- and multi-threaded OpenBLAS 0.3.32, the
  worst observed `|difference| / S` was **0.82 * K * eps** (F32, K = 4) and
  **0.70 * K * eps** (F64, K = 4), never above 0.05 * K * eps for K >= 64. The
  gate is **`4 * K * eps`** — a 4.9x margin on the worst probe measurement, and
  the test's own fixed draws sit at 0.12 of it. It is a bound rather than a
  fitted number because `K * eps` IS the textbook backward error of a length-K
  dot product; the factor absorbs a vendor's blocking. Not vacuously loose,
  and proved so rather than argued: `tolerance_rejects_a_wrong_answer` plants a
  1e-3 * S perturbation and asserts the comparator refuses it — four orders
  above the largest bound any shape uses, and far below the order-S error a
  transposed operand or a dropped term produces.

  *Pins.* Checker: a seven-row PAIRED sweep (accept, symbolic dims, inner
  mismatch, rank, dtype, arity, element cap), each asserting the message with
  the NEW name so a twin that silently resolved to plain `matmul` fails.
  Parity: `tensor_matmul_accel_agrees` computes both products, returns their
  difference times 1000 plus an absolute hand value, and so catches a
  divergence AND a pair of identically-wrong kernels; its values are small
  exact-in-binary32 integers, which is what makes it honest on a box WITH a
  delegate too. Stub: the three seam properties for the matmul entry, plus the
  two the elementwise entry has no analogue for — that the EXACT spelling
  reaches a hitting delegate not at all, and that the two slots are
  independent. Real CBLAS: the tolerance sweeps, the teeth above, an
  independent hand-computed expectation, and the declined layouts asserted
  explicitly so a HIT cannot quietly become "the pure core answered twice".
  T5's two accumulation pins are untouched — they gained the literal `false`,
  which now says out loud which of the two surface names they are the contract
  for.

  *Teeth.* `tools/teeth_run.sh -t test_lang_typecheck` against a copy with
  `typecheck.c` reverted: `test_typecheck_tensor` fails 1305-for-0 on the
  acceptance row (the checker answers "has no method 'matmul_accel'"). Same
  tool with `codegen_gate.c` ALONE reverted — the sharper of the two native
  readings, since the emitter still compiles: exactly one failure,
  `test_codegen_tensor_kernels`, *"the C backend cannot natively compile this
  program"*. That IS the over-decline the gate paragraph above predicts, caught
  by the parity case and by nothing else.
- **T6-4 — measurement and the honest paragraph.** By hand on an idle box under
  the memory cage, the T5 format: what delegation buys at which shapes, and
  where it buys nothing. No gate reads the numbers (the `perf_smoke` posture).
  If the answer is "nothing at the sizes velo programs write", that is a
  publishable result and T6-3 may be reverted rather than shipped.

  **AS MEASURED (2026-09-04).** The answer is not the one the ladder's escape
  hatch was written for. **KEEP T6-3** — see the recommendation at the end, and
  DEC-T6-4-1. But the measurement found a cost this phase had mislocated, and
  that is the more interesting half.

  *The box, and the discipline.* 32-thread desktop, idle (load 0.08 at start,
  no build overlapping any timing run), gcc 15.2.0, OpenBLAS 0.3.32 (Debian
  `libopenblas0-pthread`). Every run is caged through the repo's own
  `tools/memcap.sh` — `velo_memcap_guard_binary` + `velo_memcap_run_capped`, so
  it takes the **cgroup** arm (`cage=scope` in the logs) rather than the
  `ulimit -v` one the accel binaries cannot start under. **The cage is entered
  ONCE per harness process, outside the timing loop**, so `systemd-run`'s own
  cost is in no sample. Every figure is a **median of 7** timed repetitions
  (each repetition itself averaging enough calls to exceed 50 ms), with the
  min/max spread carried beside it; spreads are under 2 % except where noted.
  `OPENBLAS_NUM_THREADS` is pinned per run and stated on every row — no figure
  below is from an unpinned run. Harness, driver and raw CSVs:
  `bench_t64.c` / `sweep.sh` / `results/*.csv` under the scratch root
  (`/var/tmp/velo-scratch/t64`, transient — `scratch_gc` ages it out, so the
  numbers that matter are transcribed here).

  *What "velo-relevant" honestly means, censused rather than assumed.* Every
  tensor shape any `.velo` in the tree actually writes is **tiny**:
  `examples/tensor_kernels.velo` is `[2, 3] @ [3, 2]`, `examples/matmul.velo`
  is `[3, 2] @ [2, 4]` and `[2, 3] @ [3, 2]`, `examples/tensor_views.velo` is
  `[2, 3]`. That is the entire corpus. But the TYPE SYSTEM caps a tensor at
  `VELO_ARRAY_MAX_LEN` = **2^28 elements** (`dtype.h:260`, enforced at
  `typecheck.c:4161`), so a `Tensor[F32, [16384, 16384]]` is legal today and
  nothing in the language restricts a program to the corpus's sizes. Both facts
  are reported below, because they pull in opposite directions and the ruling
  needs both: the shapes velo programs write TODAY are the ones where
  delegation is a wash, and the shapes velo programs MAY write are the ones
  where it is worth two orders of magnitude.

  *The measurement is at the ONE FUNNEL both backends call* —
  `velo_tensor_matmul(out, a, b, may_delegate)` and `velo_tensor_binop` — so a
  figure here is the figure the VM and the emitted C both get. For matmul the
  pure/accel split is the `may_delegate` flag inside ONE binary, which is the
  cleanest comparison available: same process, same blocks, same everything.
  For elementwise the seam is unconditional, so the split is two binaries, one
  linked against the `ACCEL=ON` `libvelo_lang` and one against the `OFF` one —
  which is also, for free, the MISS measurement (item 3).

  **THE OPTIMISATION AXIS IS A FINDING, NOT A PARAMETER.** The pure core is a
  `static inline` in `tensorkern.h`, so it is compiled at whatever `-O` the
  program embedding it uses — and `tools/codegen_parity.cflags` carries
  **no `-O` flag at all**, i.e. every harness in this repo compiles emitted C at
  `-O0`, while a user shipping a velo program compiles at `-O2`. The pure core
  is 4–8x faster at `-O2` than at `-O0`, so a delegation ratio quoted without
  its `-O` is meaningless. Both are given throughout; `-O2` is the one the
  recommendation is argued from, because it is the configuration that flatters
  the pure core.

  **1. matmul — square, `-O2`, `OPENBLAS_NUM_THREADS=1`** (median s/call;
  speedup = pure / accel):

  | shape | F32 pure | F32 accel | F32 | F64 pure | F64 accel | F64 |
  |---|---|---|---|---|---|---|
  | 2³ | 17.3 ns | 19.7 ns | **0.88x** | 19.3 ns | 19.4 ns | 0.99x |
  | 3³ | 49.7 ns | 16.7 ns | 2.97x | 54.2 ns | 16.7 ns | 3.25x |
  | 4³ | 76.2 ns | 17.6 ns | 4.34x | 83.6 ns | 17.4 ns | 4.80x |
  | 8³ | 402 ns | 25.8 ns | 15.6x | 570 ns | 26.1 ns | 21.9x |
  | 16³ | 2.64 µs | 52.1 ns | 50.6x | 3.65 µs | 66.2 ns | 55.2x |
  | 32³ | 19.5 µs | 217 ns | 89.9x | 31.8 µs | 412 ns | 77.2x |
  | 64³ | 149 µs | 1.55 µs | 96.0x | 234 µs | 3.14 µs | 74.4x |
  | 128³ | 1.25 ms | 15.0 µs | 83.2x | 1.70 ms | 35.7 µs | 47.7x |
  | 256³ | 10.2 ms | 109 µs | 94.0x | 14.0 ms | 264 µs | 52.9x |
  | 512³ | 105 ms | 858 µs | 123x | 180 ms | 1.99 ms | 90.1x |
  | 1024³ | 2.00 s | 6.77 ms | 295x | 1.80 s | 15.5 ms | 116x |
  | 2048³ | *(not run)* | 53.7 ms | — | *(not run)* | 123 ms | — |

  At `-O0` — what every harness in this repo actually compiles — the same
  column runs **5.1x at 2³, 124x at 8³, 1059x at 64³, 1155x at 1024³** (F32).
  The 2048³ pure row was not run: at `-O0` the 1024³ pure call is already
  7.80 s and the scaling is cubic.

  **THE CROSSOVER IS AT 3x3, AND NOTHING BELOW IT LOSES BY MORE THAN 2.4 ns.**
  A 2x2x2 F32 product is 17.3 ns pure against 19.7 ns delegated — the delegate
  is **2.4 ns slower**, one non-inlinable cross-TU call plus `?gemm`'s own
  argument validation; the F64 2³ row is a tie (0.99x, 0.1 ns) and so is the
  corpus's `[2,3] @ [3,2]` in F32 (1.00x). By 3x3 the delegate is already 3x
  ahead and it never looks back.
  There is no band in which delegation is a meaningful loss, and no threshold
  worth implementing: the largest possible saving from a size guard is those
  2.4 ns, on the one shape where the whole operation costs 17 ns.

  **2. matmul — the shapes velo programs actually write, plus skinny**
  (`-O2`, threads=1):

  | shape | dtype | pure | accel | speedup |
  |---|---|---|---|---|
  | `[2,3] @ [3,2]` *(tensor_kernels.velo)* | F32 | 15.8 ns | 15.8 ns | **1.00x** |
  | `[2,3] @ [3,2]` | F64 | 18.7 ns | 15.7 ns | 1.20x |
  | `[3,2] @ [2,4]` *(matmul.velo)* | F32 | 38.3 ns | 16.4 ns | 2.33x |
  | `[3,2] @ [2,4]` | F64 | 48.4 ns | 16.2 ns | 2.99x |
  | `[1,512] @ [512,512]` | F32 | 192 µs | 7.39 µs | 26.0x |
  | `[512,512] @ [512,1]` | F32 | 137 µs | 6.28 µs | 21.9x |
  | `[64,1024] @ [1024,64]` | F32 | 2.34 ms | 32.4 µs | 72.0x |
  | `[1024,64] @ [64,1024]` | F32 | 89.7 ms | 453 µs | 198x |
  | `[1,4096] @ [4096,1]` *(dot)* | F32 | 2.12 µs | 977 ns | 2.17x |

  So **at the corpus's own shapes delegation is a WASH — 1.00x and 2.33x** —
  and that is the honest headline the ladder asked for. It is not, however, an
  argument for reverting, because the wash is a wash and not a loss, and one
  step off the corpus the ratios are 20x–200x.

  **3. elementwise (`?axpy`), and the MISS cost** (`-O2`, threads=1; the OFF
  binary is the pure core, the ON binary is the same source through the seam):

  | n | F32 ADD (HIT) | F64 ADD (HIT) | F32 MUL (MISS) | I32 ADD (MISS) |
  |---|---|---|---|---|
  | 6 | 2.55x | 2.22x | 1.01x | 0.85x |
  | 64 | 15.7x | 18.3x | 1.05x | 0.92x |
  | 1 000 | **76.8x** | 60.3x | 1.06x | 0.95x |
  | 10 000 | 47.8x | 28.8x | 1.06x | 1.03x |
  | 100 000 | 41.4x | 18.1x | 1.06x | 1.00x |
  | 1 000 000 | 33.0x | 18.1x | 1.00x | 1.03x |
  | 4 000 000 | 22.0x | 5.07x | 1.12x | 1.03x |

  **T6-2's 11.5x is confirmed and was CONSERVATIVE.** That figure was taken at
  n = 4e6, which is the least favourable size in the sweep — DRAM-bound, where
  the delegate's extra `memcpy` costs most (F32 22.0x here, F64 5.07x, the
  arithmetic mean of the two close to the 11.5x recorded). At **cache-resident
  sizes the same seam is 40–77x**, and at `-O0` it reaches **251x**. The
  earlier note's reading stands and gets stronger: the pure core's per-element
  cost — a `memcpy` pun and a guard test per element, which defeats
  vectorisation — is the thing being beaten, more than BLAS is the thing
  winning.

  **The MISS columns answer item 3: the seam is not measurable on the path it
  declines.** Across 14 declining configurations at `-O2` the ON/OFF ratio
  spans 0.85x–1.12x with no trend in n, and at `-O0` it is 0.96x–1.01x at every
  single size. The only place a real cost is visible at all is n = 6, where the
  ON binary is **~2 ns slower** on `I32 ADD` (14.8 vs 12.6 ns) — one
  cross-TU call and its early-out tests, at the size where the whole kernel
  costs 13 ns. Everything above n = 64 is inside the run-to-run spread. **The
  not-handled check costs nothing worth a knob.**

  **4. THE COST TO INNOCENTS, AND IT IS THE REAL FINDING.** A program with no
  tensor in it, run by the `ACCEL=ON` binary against the `OFF` one (Release
  builds of the same tree, 60 invocations each, whole-process wall time):

  | configuration | hello-world (VM) | `--emit-c examples/ack.velo` |
  |---|---|---|
  | `ACCEL=OFF` | 0.99–1.11 ms | 70.6 ms |
  | `ACCEL=ON`, `OPENBLAS_NUM_THREADS=1` | 2.05 ms | **70.8 ms** |
  | `ACCEL=ON`, `OPENBLAS_NUM_THREADS=2` | — | 71.3 ms |
  | `ACCEL=ON`, threads unpinned (= 32) | 2.93 ms | **93.6 ms (+33 %)** |

  The startup delta is the link and the ELF constructor: **+1.0 ms** with the
  pool suppressed, **+1.9 ms** with it. Peak RSS on the same hello-world goes
  **4.19 MB -> 8.88 MB**. (This corrects the T6-2 note's "peak RSS is unchanged
  at 85 MB" for the small-program case — for a program that does nothing, the
  accel build's resident set roughly doubles.)

  But the `--emit-c` row is the one that matters, and its `+23 ms` is **not**
  the constructor: at `OPENBLAS_NUM_THREADS=1` the delta is **+0.2 ms, i.e.
  nothing**, and it appears only when the pool exists. It is OpenBLAS's
  **idle worker threads busy-waiting**. Thirty-one spinning threads take a
  third of a single-threaded emit away from it, on a box with nothing else
  running. Under parallelism — the ladder's actual shape — it is worse
  (J concurrent `--emit-c ack.velo`, median wall of 5 reps):

  | J | OFF | ON, threads=1 | ON, threads unpinned |
  |---|---|---|---|
  | 8 | 79.0 ms | 77.5 ms | 159.1 ms (**2.01x**) |
  | 16 | 89.4 ms | 90.7 ms | 199.7 ms (**2.23x**) |

  **`OPENBLAS_NUM_THREADS=1` erases the cost completely** — 77.5 vs 79.0 ms at
  J = 8 is indistinguishable — while the unpinned default **doubles** the wall
  clock of work that contains no tensor at all. This is a mechanism for the
  thing the cage-migration note recorded as unsettled ("whether the remaining
  `-j16` fragility is the scope traffic or those cases' own latent races"):
  every `velo` child in an ON build spawns 31 spinning threads, and
  `test_lang_codegen` spawns ~1750 children. It is not proof that the observed
  flakes were this — that would need the flakes replanted against a
  thread-pinned ON build — but it is a measured, sufficient cause that costs
  one environment variable to remove, and it is why DEC-T6-4-2 recommends
  pinning the pool rather than merely leaving the option off.

  What pinning costs on the payoff side is bounded and small at every shape a
  velo program plausibly writes: threads=32 vs threads=1 is **identical at or
  below 64³**, 1.8x at 128³, 3.8x at 512³ and 10.1x at 2048³ (F32) — and even
  the single-threaded delegate is 123x the pure core at 512³. Multi-threaded
  timings are also far noisier: the 512³ F32 delegate spans 154–463 µs across
  seven trials (3.0x spread) against 0.4 % single-threaded, and one
  `[1024,64] @ [64,1024]` trial landed at 9.0 ms against a 0.15 ms median.

  *An end-to-end confirmation through the real toolchain*, because the tables
  above are kernel-level: a velo program doing twenty 256x256 F32 products,
  emitted with `velo --emit-c`, concatenated with `codegen_driver.c` and
  compiled under `tools/codegen_parity.cflags` — whole-process wall time,
  median of 7:

  | | `a.matmul(b)` | `a.matmul_accel(b)` | ratio |
  |---|---|---|---|
  | `-O0` (the harnesses' flags) | 2093 ms | 7.99 ms | 262x |
  | `-O2` (a user's flags) | 190.6 ms | 5.69 ms | 33.5x |

  The `-O2` end-to-end ratio is lower than the 94x kernel ratio because the
  process time includes startup and the fill loop — which is the honest number
  a user sees. All four binaries printed the **identical** checksum
  (`acc=31641.2`); that is a coincidence of well-scaled inputs and print
  precision, **not** a bit-exactness claim — the tolerance gate
  (`4 * K * eps`) owns that question and T6-3 already settled it.

  *One thing this measurement did NOT do, named rather than buried:* it never
  compares the delegate against a GOOD pure kernel. The pure core reaches
  ~3.3 GFLOP/s at 256³ `-O2` (~1 % of this box's single-core peak) because it
  is a naive triple loop through a `memcpy` pun with a per-element guard, and
  OpenBLAS reaches ~308 GFLOP/s. A blocked, vectorised pure kernel would close
  a large part of that — but it would also be a second matmul implementation,
  which is exactly what T6-3's "no second kernel" paragraph refused, and it
  could not use the widen-to-`double` accumulation the T5 contract pins. So
  "the pure core could be much faster" is true, is recorded, and is not an
  argument against the delegate; it is DEC-T6-4-3.

  **RECOMMENDATION: KEEP T6-3.** The ladder's escape hatch was written for the
  finding "delegation buys nothing at velo sizes", and that finding did not
  occur. What occurred is narrower and does not trigger it: delegation buys
  **nothing at the two shapes the example corpus happens to contain** (1.00x
  and 2.33x) and buys **20x–300x everywhere else**, including at every shape
  the type system permits and at the elementwise sizes T6-2 already shipped a
  delegate for. Reverting T6-3 would remove a 94x-at-256³ capability to avoid
  a 2.4 ns regression at 2x2, while leaving in place the T6-2 elementwise
  delegate whose payoff (2.55x at n = 6) the same corpus argument would also
  have declined. The costs the measurement DID find — the startup delta and
  the spinning pool — belong to `VELO_TENSOR_ACCEL=ON` as a build
  configuration, not to `matmul_accel` as a surface, and are the subject of
  DEC-T6-4-2 rather than a reason to withdraw the kernel.
- **T6-5 — device memory. NOT IN T6.** Reopens with a chosen backend; needs the
  destructor hook (census 2, row h), the transfer methods, the host-access
  refusal, and its own doc.

#### Scope fence

- **T7 autograd stays behind its own design round** and the epic CLOSES at T7,
  not at T6. Nothing above may assume a tape exists — in particular, no
  delegated kernel may record anything.
- **Multi-GPU auto-distribution is DECLINED** (DEC-50-SCOPE item 1) and nothing
  here reopens it.
- **Native CUDA emission is far-horizon and recorded, not planned**
  (DEC-50-GPU).
- **INT4 / quantization is OUT of T6** — see DEC-T6-7. The short reason is that
  GGML's payoff formats are not dtypes: a `Q4_K` element cannot be read without
  its block's scale, so *"a read widens to `float`"* stops being a function of
  the element, and `velo_dtype_size` / `velo_array_bytes` (`dtype.h:197,279`)
  stop being expressible in whole bytes — which is exactly the reason `dtype.h`
  reserved ids 13-15 rather than adding a row (`dtype.h:81-85`). It is a
  storage CLASS, not a format, and it wants the phase that owns the block.

**WHAT T7's DESIGN ROUND INHERITS FROM T6** (written when T6 closed, so the
next round starts from it rather than re-deriving it):

- **The fence itself is unchanged.** T6 shipped no tape, no device backend, no
  quantized storage and no multi-GPU anything, so every bullet above is still
  live exactly as written. `matmul_accel` records nothing, which is the "no
  delegated kernel may record anything" rule honoured rather than tested.
- **A second surface name now exists for one operation**, and autograd has to
  say what it means. `a.matmul(b)` and `a.matmul_accel(b)` are one kernel with
  a flag and differ only in the low bits — so a tape must decide whether a
  recorded `matmul_accel` node replays through the delegate (fast, and its
  backward pass then has the same unspecified summation order) or through the
  pure core. This is a question T7 owns; T6 deliberately did not answer it.
- **The device slot is in the descriptor and is dead** (`device`, always
  `VELO_LANG_DEVICE_HOST` = 0). A tape that keys on a tensor's identity gets
  the field for free and must not assume it stays zero.
- **The measurement baseline is banked** (T6-4 above): the pure core is
  ~3.3 GFLOP/s at 256³ `-O2` and the delegate ~308, the seam costs nothing on a
  declined path, and an ON build's real cost is a spinning thread pool. A T7
  slice proposing to make a kernel faster, or to add one, should cite those
  rather than re-measure — and should read DEC-T6-4-3, which is the one piece
  of production work T6 identified and deliberately did not do.
- **T6-5 (device memory) is the reopening point**, not T7: it needs a chosen
  backend, the destructor hook (census 2, row h), the transfer methods and the
  host-access refusal. T7 must not assume device memory exists.

#### DEC-T6-* — for the maintainer

**DEC-T6-4-1, -4-2 and -4-3: ALL THREE RULED (user, 2026-09-04), each as
its stated recommendation** — (1) T6-3 is KEPT, the escape hatch closed by
measurement; (2) the accel build stays OPT-IN and an ON build PINS
`OPENBLAS_NUM_THREADS=1` at velo startup when the variable is unset (its
own follow-up slice); auto-detect-pinned stays the recorded follow-on,
gated on a pinned ON build running `-j16` clean five times, and the `-j8`
operating rule is re-measured against the pin rather than inherited;
(3) the pure core's per-element cost is a LATER slice, recorded here with
its numbers. **With these, T6 IS COMPLETE.** The option lists after
DEC-T6-10 remain the argument of record.

**POOL-PINNING SLICE — AS LANDED (2026-09-04, DEC-T6-4-2).** The mechanism
question was the whole slice, and the census found the recommendation's own
phrasing ("set `OPENBLAS_NUM_THREADS=1` ... at velo's own startup") too
literal to implement as written.

*Census, in the order the ruling asked for it.* (1) **Constructor-time,
confirmed by measurement, not inferred from the vendor's docs**: a plain C
program linked against this box's `libopenblas.so.0` and calling NO BLAS
symbol at all already shows 32 threads in `/proc/<pid>/status` a few
milliseconds after `exec` — `readelf -d` shows the library's own
`INIT_ARRAY` entry. (2) **`setenv()` at the top of `main()` is too late**,
reproduced directly: a probe that calls it as literally the first statement
of `main()` still starts with 32 threads, because the pool was already
built before `main` was ever reached. (3) **`openblas_set_num_threads(1)`
called after the fact does not help**: `openblas_get_num_threads()` reports
1 afterwards, but the OS threads it already created are never joined or
parked, and an 8-concurrent-`--emit-c` probe with this call inserted timed
the same as fully unpinned (~327 ms vs ~300 ms unpinned, both against
~198 ms OFF) — the REPORTED count changed; the CONTENTION did not. (4) **A
constructor in `tensoraccel.c`, even at the highest legal priority, cannot
run before OpenBLAS's own** — proven with a two-line reproduction outside
this tree (a `.so` with an unprioritised constructor, linked into an
executable whose own constructor is `__attribute__((constructor(101)))`):
the shared library's constructor fires first every time. This is not a
vendor quirk; it is `ld.so`'s dependency-order rule, and priority
attributes only order constructors WITHIN one link unit.

*The mechanism that actually works.* A constructor in `tensoraccel.c` that,
finding `OPENBLAS_NUM_THREADS` unset, sets it and **re-execs the same
binary image** via `execve("/proc/self/exe", argv, environ)`. `execve`
discards every thread the current image has already spun up (POSIX: the
other threads of a multithreaded process do not survive `exec`), so the
fresh image starts with one thread, runs this same constructor again, finds
the variable already set, and returns — one re-exec, never a loop. (The
first working draft passed the constructor's own `envp` parameter to
`execve` instead of the post-`setenv()` `environ`; `setenv()` may reallocate
the environment array, so the stale pointer reintroduced the "unset"
condition in the child and looped forever. Caught by running it, not by
reading it.) `environ`, not `envp`, is the load-bearing line.

*Why this covers both of DEC-T6-4-2's targets with one change.*
`tensoraccel.o` is pulled into a link only when something in that binary
calls a delegated kernel (`velo_tensor_accel_binop` / `_matmul`, called
unconditionally from the pure kernels' one funnel), which is exactly velo
itself (the VM's array path always compiles in) and exactly the emitted
native programs that use a tensor (only those include `cgarray.h`).
Verified directly: compiling `examples/tensor_kernels.velo`'s generated C
against an ON build's archives pulls in `tensoraccel.o` and links
`libopenblas`, and the resulting standalone binary's `strace` shows the
same pattern as velo itself — 31 `clone3` calls from OpenBLAS's own
constructor, then this constructor's `execve`, then **zero** further
`clone3` calls in the re-exec's lifetime. A tensor-free generated program
never links `tensoraccel.o` at all, so it never pays for a pool that would
not otherwise exist — confirmed on `examples/matmul.velo` (a hand-written
loop, no `.matmul()` call), whose generated binary needs no CBLAS.

*The empty case.* `getenv("OPENBLAS_NUM_THREADS") != NULL` is the whole
test, on purpose: a variable set to the empty string is non-NULL and
therefore already "explicit" by this test, so it is left exactly as given.
What OpenBLAS makes of an empty value is a question for whoever set it, not
this seam.

*Linux only.* The mechanism needs `/proc/self/exe`, which has no portable
equivalent; a non-Linux `ON` build (the option is not itself platform-gated)
stays unpinned, honestly, rather than silently — see the constructor's own
"LINUX ONLY" paragraph in `tensoraccel.c`. Nothing about correctness depends
on this: an unpinned build still answers identically, it only keeps paying
the concurrent-startup cost this pin removes.

*This does not touch the `ulimit -v` / cgroup story, and it could not.* The
FIRST exec of every invocation still passes through OpenBLAS's own
constructor at full (unpinned) size — that reservation is what the
cage-migration note (above, and CLAUDE.md's memcap section) moved every
harness off `RLIMIT_AS` for, and this slice's mechanism only gets to run
AFTER that reservation has already happened, since it is itself a
constructor that fires later in the same exec. So an environment with no
`systemd --user` session (the `ulimit -v` fallback) would refuse the FIRST
image before this constructor ever ran, exactly as it refused an
unpinned one — the pin changes what a SUCCESSFULLY STARTED process does
next, not whether `RLIMIT_AS` can start it. Every harness in this tree
already cages via the cgroup for an ON build, so this is not a gap this
slice introduces, only one it does not close.

*Measured: the contention probe, OFF vs ON-pinned vs ON-unpinned (8-core-idle
32-thread box, median of 7, `examples/ack.velo`, a tensor-free program):*

| J | OFF | ON pinned (unset) | ON unpinned (`=32`) |
|---|---|---|---|
| 8  | 198.2 ms | 209.1 ms (+5.5 %) | 311.6 ms (+57 %) |
| 16 | 228.1 ms | 256.1 ms (+12 %)  | 357.3 ms (+57 %) |

The pin does not erase the gap to the noise floor the way an env var set
before `exec` does (single-invocation: OFF 185.3 ms, ON pinned 186.7 ms,
indistinguishable) — under concurrency a small residual remains, matched to
its cause: each invocation still spins 31 threads, discovers the pin, and
re-execs, so J concurrent processes still pay J x (thread-spin-up +
throwaway + one extra `exec`) rather than J x (a live 31-thread pool for
the whole process lifetime). That is a few milliseconds per invocation, not
the sustained per-process contention the unpinned column pays — the gap
shrinks from **+57 %** to **+5.5–12 %**, not to zero.

*THE FIVE-RUN GATE (pinned ON build, full `ctest -j16`, this box idle):*
**4 of 5 clean.** Run 4 failed exactly one case, `extern_ticks_tooling`,
with no other case affected. This is the SAME case the cage-migration note
already named as a **pre-existing, load-sensitive timing selftest that
flakes on the DEFAULT (OFF) build too, with the correlation running AGAINST
accel** (4/6 under synthetic load on OFF vs 1/6 on ON, recorded above) — so
its recurrence here is not new evidence about the pool. What did NOT
recur, across all 5 runs, are the other two cases that rotated through the
PRE-PIN 0/5: `test_ptrie::test_concurrent_reclaim_bounded` (previously
3/5) and `asan_runtime_tier` (previously 2/5). **So the gate is not met to
the letter (4/5, not 5/5), and this slice does not decide the follow-on —
that stays the user's** — but the failure that remains is the one the
cage-migration note had already isolated as accel-independent, and the two
that were plausibly pool-caused did not reoccur. Read together with T6-4's
mechanism argument (idle spinning threads, not the link, cost the
concurrent case), this is the outcome DEC-T6-4-2 predicted for the pool,
short of a clean run this slice cannot manufacture by re-rolling the dice
further than asked.

**RULED (user, 2026-09-04): the gate stays UNMET until it is met to the
letter** — fix the `extern_ticks_tooling` flake first (top of the filler
pool), then re-run the five `-j16` passes for a literal 5/5 before the
auto-detect question opens; and the `-j8` operating carve-out below is
likewise re-measured (not lifted) after that same fix, its original
pool-specific reason being recorded as gone.

*Re-measured: `-j8` vs `-j16` wall clock on the pinned ON build* (this box,
full suite, `--output-on-failure`): `-j8` 94.68 / 94.44 / 95.45 s (3/3
clean); `-j16` 94.19 / 93.82 / 94.36 / 94.38 (the one flake) / 94.63 s.
**The wall clock still does not move between the two widths** — both are
bounded by `test_lang_codegen`'s own floor, exactly the pre-pin finding —
so the "half the width buys nothing" argument is unchanged. What DID move
is the ABSOLUTE number: the pre-pin ON build ran the same suite in
127–129 s; the pinned ON build runs it in ~94–95 s, matching the OFF
build's own floor almost exactly. That is the ~1750-child cost the pin
exists to remove, seen at the whole-ladder scale rather than the
single-invocation one. **Operating-rule update**: the pool-specific reason
for the `-j8` carve-out (two flaking cases correlated with the unpinned
pool) is no longer supported by this evidence — neither recurred in 5
pinned runs — and the one case that did recur is the same class the
DEFAULT ladder already tolerates at its own `nproc/2` width. This slice
therefore does NOT lift the `-j8` carve-out (three runs is too small a
sample to certify it clean at the same confidence as the five-run `-j16`
gate, and lifting an operating rule is exactly the kind of decision this
slice was told to record rather than make) but records that its ORIGINAL,
pool-specific justification is gone; a future slice revisiting
auto-detect-pinned should re-derive the ctest width from the SAME evidence
bar rather than inherit "`-j8` because of the pool" as a still-live reason.

***THE RE-ROLLS, AFTER THE `extern_ticks_tooling` FIX (2026-09-04).*** The
flake was in the selftest (`tools/extern_ticks_selftest.sh`), not the
tool it exercises: its suggestion arm (a deliberately-heavy `usleep(500)`
extern call, `-k 100 -r 3`) was sized, by its own comment, "for ctest
-j2 + tidy" and no heavier, so a single badly-scheduled rep under real
contention could balloon the reps' own min..max spread past the median
delta regardless of rep count — reproduced directly on this box (1/20
failing under a 64-process mixed CPU-spin/fork-exec-churn load) and
fixed by widening the injected signal's margin over that noise (`-k
2000 -r 5`, MEASURED at ~52x the worst-case spread under the same load,
0/20 failing after). A second, previously-undocumented flake surfaced
independently while stress-testing the fix: the NO-CALL floor arm
(`-k 20000 -r 3`, expression `0.5`) false-suggested a ticks value on an
otherwise IDLE box (3/60) — pure process-launch wall-clock noise around
a true delta of ~0 (reproduced identically with the probe expression
changed to the literal `0.0`, ruling out a VM-level asymmetry), not a
real cost to amplify, so the fix there was more reps (`-r 9`, the
tool's own default), which measured 0/60 idle and 0/30 under load. Both
fixes were replant-verified (a planted "always decline"/"never floor"
bug in a scratch copy of `tools/extern_ticks.sh` still fails the
selftest with the new parameters) and the fixed selftest cleared **80/80**
(40x idle, 40x under the same 64-process synthetic load) on the DEFAULT
build, plus three full green `ctest` passes (140/140 each).

**THE 5/5 GATE RE-ROLL (pinned ON build, full `ctest -j16`, this box):**
**5 of 5 clean** — `extern_ticks_tooling` and every other case passed in
all five runs (91.67 / 91.55 / 92.83 / 91.18 / 92.90 s). **The gate is
now MET TO THE LETTER**, so per the 2026-09-04 ruling above the
auto-detect follow-on's gate is satisfied; whether to act on it stays the
user's decision.

**THE `-j8` RULE RE-MEASURE (same ON build, 3 runs each, full suite,
`--output-on-failure`):** `-j8` 111.70 / 92.60 / 92.62 s (3/3 clean; the
first run's outlier is not reproduced by the other two and does not track
a `-j8`-specific cost — likely one-off system noise, mechanism not
established — the other two land exactly where `-j16` does); `-j16` 91.67 / 91.55 /
92.83 s (from the gate re-roll above, 3/3 of those 5 clean). **The wall
clock still does not move between the two widths**, matching every prior
measurement in this note — both remain bounded by `test_lang_codegen`'s
own floor. Combined with the clean 5/5 above (the two cases the carve-out
was ORIGINALLY about did not recur, and this time neither did
`extern_ticks_tooling`, since its own cause is now fixed rather than
merely not rolled), the `-j8` carve-out's evidence is now clean at the
same five-run confidence the ruling asked for. This note still does not
lift it — CLAUDE.md's text is the user's to change — but records the
carve-out as READY to lift on the user's word: nothing in five `-j16`
runs and three `-j8` runs argues for keeping it any longer.

*Measured: the override still buys a large multiple.* A scratch 2048x2048
F32 `a.matmul_accel(b)` (20 calls after one fill, to amortise the O(n^2)
fill loop's own cost; `-O2`, the codegen-parity flags, whole-process wall
time, median of 3): pinned (`OPENBLAS_NUM_THREADS` unset) 1.155 s for 20
calls (57.8 ms/call); explicit `OPENBLAS_NUM_THREADS=32` 0.212 s for 20
(10.6 ms/call) — **5.4x**. Lower than T6-4's isolated-kernel 10.1x at the
same shape (that figure excludes process startup and measures the kernel
alone via the `may_delegate` flag inside one process; this one is
end-to-end through `--emit-c` + a real link, which is the number a user
actually sees), but unambiguous: **an explicit setting is fully respected
in both directions**, and pinning by default costs a user who asks for
threads nothing they do not choose to pay.

*Diff summary.* One file changes the mechanism (`src/velo/lang/
tensoraccel.c`, inside the existing `VELO_LANG_HAVE_CBLAS` guard — a no-library
build is untouched, byte for byte); the unit test and its CMake
registration are the only other changes
(`tests/unit/test_tensoraccel_cblas.c`,
`tests/unit/CMakeLists.txt`). No emitted-C change, no `main.c` change — the
"WHY THIS FILE RATHER THAN main.c" argument in `tensoraccel.c` is the
layering note DEC-T6-4-2's own text asked for: this is a library-interaction
fix scoped to the one translation unit that is already the seam's private
surface (`tensoraccel.h`'s own header comment: "the half NOTHING generated
ever sees"), not a policy the engine or the CLI owns.

*Teeth.* `tools/teeth_run.sh -t test_tensoraccel_cblas -B '<cmake configure
with -DVELO_TENSOR_ACCEL=ON, then build>' -r 'env -u OPENBLAS_NUM_THREADS
VELO_ACCEL_PIN_EXPECT=1 ./build/tests/unit/test_tensoraccel_cblas'
src/velo/lang/tensoraccel.c` — reverting ONLY the fixed file, inside the
scope cage `teeth_run` chose on its own (it already knows to refuse
`ulimit -v` for a `VELO_TENSOR_ACCEL=ON` copy; see its own comment) — fails
exactly as expected without the fix: `Expected 1 Was 32`. The default
(OFF) build's teeth are untouched by construction, since every line changed
sits inside `#if defined(VELO_LANG_HAVE_CBLAS)`.

**BOTH RULINGS EXECUTED (user, 2026-09-04), on the 5/5 gate evidence
recorded just above.** DEC-T6-4-2's option (c) — auto-detect ON *and* pin the
pool — was gated on "a pinned ON build has been run at `-j16` five times
clean"; the re-roll above met that to the letter (5/5, 91.18-92.90s), so both
follow-on questions the gate had deferred are now settled:

1. **`VELO_TENSOR_ACCEL` becomes auto-detect: ON when a CBLAS is found,
   OFF when it is not.** `src/CMakeLists.txt`'s `option(VELO_TENSOR_ACCEL ...)`
   default flips from `OFF` to `ON`; the census before choosing the idiom
   found `VELO_EXTERN` (libffi, the same file) already IS this shape — a
   plain default-`ON` option whose only teeth are `find_library`'s success,
   degrading gracefully to `VELO_HAVE_FFI=0` on a miss — so `VELO_TENSOR_
   ACCEL` now takes that shape verbatim rather than inventing a tri-state
   AUTO/ON/OFF cache variable (considered and rejected: nothing downstream
   needs to tell "auto-detected" apart from "explicitly requested", and nothing
   IN THIS FILE'S OWN PRECEDENT tells them apart either). `sqlite3`'s
   detection (the same file, just above `VELO_EXTERN`) could NOT be the
   template — it is `@extern`-bound and velo never links it, unlike this
   dependency — which is exactly the distinction DEC-T6-4-2(b) itself drew
   ("Auto-detect ON like sqlite3, unpinned" was refused on the OLD, unpinned
   numbers; (c) is the pinned version of the same idea, and the idiom chosen
   here executes it against `VELO_EXTERN`, the closer precedent, rather than
   against sqlite3's un-linked shape). Explicit `-DVELO_TENSOR_ACCEL=OFF`
   remains a fully working opt-out (skips `find_library` entirely — verified
   with `nm`/`ldd`: no CBLAS symbol, no `libopenblas` link); explicit `=ON` is
   unchanged (always just "try"; a miss was always a STATUS line and the
   pure-C core, never a configure failure). **Cache semantics**: `option()`
   only sets a cache variable on a build directory's FIRST configure, so an
   existing `build/` predating this ruling keeps its cached `OFF` until
   `cmake -B build -UVELO_TENSOR_ACCEL` (or a from-scratch reconfigure) lets
   `option()` re-evaluate the new default; CLAUDE.md's Build section carries
   this so it is not rediscovered per clone.
2. **The `-j8` ON-build ctest carve-out (the cage-migration note, and
   CLAUDE.md's `cg_cage` bullet) is LIFTED.** The pinned-pool re-measurement
   above (5/5 clean at `-j16`, three clean `-j8` runs at the same wall clock)
   is exactly the evidence bar the carve-out itself set for lifting it, and
   this ruling acts on it: an ON build (now the default wherever CBLAS is
   present) runs ctest at the ladder's ordinary `nproc/2` width, with no
   second rule to remember. CLAUDE.md's text keeps the original 0/5-at-`-j16`
   finding as dated history (superseded 2026-09-04) rather than deleting it,
   per this repo's own editing convention — the finding was real and explains
   why the rule existed, even though the cause (the unpinned pool) is gone.

**Re-verified on this box after both rulings, against a freshly reconfigured
`build/` (`cmake -B build -UVELO_TENSOR_ACCEL`, which is the real migration
this box now lives with, not a throwaway):** `VELO_TENSOR_ACCEL:BOOL=ON` /
`VELO_HAVE_CBLAS:INTERNAL=1` auto-selected with no flag; `nm -D`/`ldd` on the
resulting `velo` show `libopenblas.so.0` and the `cblas_{s,d}{axpy,gemm}`
symbols; the four `tensoraccel`/pin unit tests pass; a clean-tree
`tools/verify.sh` run is ALL GREEN (140/140 ctest, 168/168 native, zero tidy
findings) at **117.3s wall** — one PRE-EXISTING clang-tidy finding
(`readability-isolate-declaration` on `accel_cblas_matmul`'s multi-variable
declaration, `tensoraccel.c:377`) surfaced for the first time under this
ruling, because tidy only analyses a translation unit's compiled arm, and the
`#if defined(VELO_LANG_HAVE_CBLAS)` branch had never been the DEFAULT
configuration's arm before; fixed by splitting the declaration, no behaviour
change. Three more `nproc/2` (`-j16`) ctest-only runs came back 91.53-92.53s,
matching the pinned-pool figures above. An explicit `-DVELO_TENSOR_ACCEL=OFF`
configure in a scratch build directory confirms the opt-out: no CBLAS
reference in the binary, the three CBLAS-dependent unit tests skip visibly
(`***Skipped`), and 139/139 of the remaining cases pass (the suite's 140th,
`system_tests`, needs to run from inside the git worktree for its embedded
`tools/parity.sh` calls, which an out-of-tree scratch build dir is not — an
artifact of the throwaway location, not of this ruling). `build-accel/`
(gitignored) is now redundant on this box: every ON-specific gate reads
`VELO_HAVE_CBLAS` from whichever build directory's own `CMakeCache.txt` ctest
is pointed at (confirmed by grep across `tools/*.sh`), not from a hardcoded
directory name, so the default `build/` now exercises them with no separate
build tree and no double-registration. The 4-core travel box has no CBLAS
installed as of this writing, so auto-detect resolves to OFF there and this
whole change is a no-op on it — worth re-checking rather than assuming,
since installing any BLAS package would flip it.

**ALL TEN OF THE ORIGINAL ITEMS RULED (user, 2026-09-03): each is decided AS ITS STATED
RECOMMENDATION, including the recommendation's own conditions** — so
DEC-T6-3 is (b) with the recorded escape hatch that the T6-4 measurement
may still argue for (a); DEC-T6-8 is (a) narrowly, contingent on the
refusal being a pinnable user-visible message; DEC-T6-6 is (b) and its
R14 entry is written in `docs/lang/naming.md` under this ruling. The
per-item option lists below are kept as the argument of record.
**DEC-50-GPU** (delegation-first) was already ruled and is assumed
throughout; DEC-T6-4(a) refines it, not reverses it.

**DEC-T6-1 — retire "a device is a region kind"?**
(a) **Retire it**: device is a property of the BLOCK; `ai-language-design.md`'s
N4 paragraph is corrected to say so, and this section is the citation.
(b) Keep it and split the arena's chunk header from its payload
(`arena.c:31`), so an arena can sit over foreign memory. Cost: core-layer
surgery on the allocator every scheduler and every emitted program uses,
benefiting nothing else.
(c) Add a second allocator family behind `velo_region_t`'s opaque handle. Cost:
a parallel value model, the drift the project forbids; and it would exist on
the native backend only (`region_pool.h:44-46`).
**Recommend (a).** The three census findings are independent and each is
sufficient on its own.

**DEC-T6-2 — how does a program ask for an inexact delegated kernel?**
Bit-exact delegation needs no surface at all — T5's fusion rule, *a transform
with no surface must be value-identical* — so this decides only the inexact
half.
(a) A runtime pair `velo.set_accel_enabled(on)` / `accel_enabled()`, R7-shaped,
row for row the `set_trap_numeric_enabled` pair (`trap.h:88-102`). Cheap,
already-proven shape; but a process-global flag that changes numbers is a
sharper thing than one that adds a fault.
(b) A **separate named operation** — `a.matmul_fast(b)`, or an `accel` module —
so the contract-bearing `a.matmul(b)` never changes at all. Most honest, needs
no mode and no flag; costs a second name for one operation.
(c) A decorator `@accel` on the task (R5-shaped, compiler-owned per
DEC-50-META). Scoped rather than global; but a decorator that changes an
answer, not a lowering, is a new kind of decorator here.
**Recommend (b) for v1**, with (a) recorded as the follow-on if a program ever
wants to switch a whole run. It is the option under which no existing program's
output can change for any reason.

**DEC-T6-3 — may a delegated kernel answer differently from the pure core?**
(a) **No** — ship only bit-exact delegations (elementwise, `relu`). T6 then buys
essentially no speed on CPU, and the seam waits for a device.
(b) **Yes, behind DEC-T6-2's explicit act**, documented, with the pure path
keeping its exact pins and the delegated path gated by TOLERANCE rather than by
equality.
(c) Relax the T5 accumulation contract globally so both paths are merely
"unspecified but consistent". **Refused** — it deletes a shipped guarantee and
the two tests written to have teeth against exactly this.
**Recommend (b).** (a) is defensible and cheaper; it is worth taking if the
T6-4 measurement says the payoff is small at velo-sized problems.

**DEC-T6-4 — which library first?**
(a) **CBLAS / OpenBLAS**: `cblas_sgemm` is ONE symbol, the F32 matmul payoff,
packaged everywhere, and detectable with a copy of the sqlite3 block.
(b) **GGML**: DEC-50-GPU's headline. But its value is quantized inference,
which needs storage velo has no dtype for (scope fence, above), and its API is
a context/graph model — `ggml_init` / `ggml_new_tensor` / `ggml_mul_mat` /
`ggml_graph_compute` — i.e. a dozen entry points and a lifetime, against
CBLAS's one call.
(c) Both behind one dispatch from the start.
**Recommend (a) first**, with (b) recorded for the phase that lands quantized
storage. This refines DEC-50-GPU rather than reversing it — that ruling says
"GGML-class libraries", and CBLAS is the smallest member of the class.

**DEC-T6-5 — how does the emitted program learn the link flag?**
`--link-libs` is derived purely from the program's `@extern` aliases
(`main.c:1288-1340`) and a delegate inside velo's own C has no row there.
(a) **`--link-libs` gains a row for the runtime's own optional dependencies**
when velo was built with them. One place to change; all four harnesses
(`parity.sh:369`, `parity-asan.sh:294`, `perf_smoke_run.sh:127`,
`run_tests.py:2750`) pick it up free, including the missing-library SKIP probe
at `parity.sh:375-390`. Cost: the flag stops being purely program-derived, so
its own doc comment must say so.
(b) A new `--runtime-libs` flag. Keeps `--link-libs` pure; costs a second call
in every harness and a second thing to forget.
(c) **`dlopen` the delegate at first use** through the existing `velo_dynlib`
shim, so no link flag and no header are needed at emit time and both backends
take the identical path. Attractive, and it is what the VM already does for
`@extern`; costs a dozen `dlsym`ed symbols, no inlining, and a per-call
indirect.
**Recommend (a).**

**DEC-T6-6 — the device tag's spelling (NAMING FREEZE — needs an R-entry).**
`docs/lang/naming.md` is normative and R12 is the precedent: a new vocabulary
gets its ruling BEFORE it ships.
(a) A third POSITIONAL bracket argument with contextual lowercase names —
`Tensor[F32, [2, 3], host]`. Exactly R12's mechanism (contextual, recognised
only inside the bracket, reserves nothing).
(b) A KWARG — `Tensor[F32, [2, 3], device=host]`. R6 governs it (lowercase
short words); self-describing at the use site, and it leaves the third
positional slot free forever.
(c) A CapWords enum reference — `Device.HOST` (R2 + R4). Reads well but
RESERVES a name and needs the enum in scope, which is the property R12 went out
of its way to avoid for dtypes.
**Recommend (b)**, and it needs a new **R14** entry in `docs/lang/naming.md`
covering the device vocabulary (`host` now; `cuda` / `metal` / `rocm` later) on
the same argument R12 made for dtypes: a device is not a type, it appears only
inside the `Array`/`Tensor` bracket, and the borrowed vocabulary spells these
lowercase. **This is the one R-entry T6 requires; every other name it adds is
an ordinary R3/R5/R7 case.**

**DEC-T6-7 — INT4 / quantization: T6 or later?**
(a) **Later, its own phase.** Sub-byte and block-quantized formats change the
BLOCK LAYOUT (`dtype.h:81-85`), and a block-quantized element is not readable
without its block's scale, so the shipped "widens to `float`" accessor contract
does not describe it at all.
(b) In T6, because it is what GGML is for. Makes T6 a package — against the #50
delivery principle — and forces the stride/offset/allocation rewrite `dtype.h`
deferred.
(c) Admit uniform INT4 only, not block-quantized formats. Still forces the
whole-byte rewrite, and still does not reach the formats a delegate wants.
**Recommend (a)**, with the note that (a) is also what makes DEC-T6-4(a)
right: without quantized storage, GGML's advantage over a plain BLAS is small.

**DEC-T6-8 — ship a device TAG at all, with no device backend?**
(a) **Yes, type-only** (slice T6-1). Costs one descriptor byte and one bracket
arm; buys the promised slot, a real diagnostic a program can hit, and the
naming ruling settled while it is cheap.
(b) **No — defer the tag with the memory.** A type slot with exactly one legal
value is exercised only by its own error message, and designing the tag before
a device exists risks fixing the wrong shape (this is the same argument that
kept `@fused` unbuilt).
(c) Yes, plus a loopback "device" over host memory. **Refused by the plan's own
text** — "not a stub that silently runs on the CPU".
**Recommend (a), narrowly** — it is only worth shipping if the refusal it adds
is a message a user can actually receive and a test can pin. If the answer to
DEC-T6-6 is deferred, defer this with it; (b) is a defensible ruling and the
delegation slices do not depend on it.

**DEC-T6-9 — where does the accel dispatch live?**
(a) In `tensorkern.h`, the static-inline leaf the emitted C includes verbatim.
Then every emitted program's TU needs the delegate's HEADER, on every user's
machine — which would break `codegen_parity` and `examples_lower_natively`'s
downstream compile on any box without it.
(b) **A compiled TU in `velo_lang`** (`src/velo/lang/tensoraccel.c`) called by
both `array.c` and `cgarray.h`, returning "not handled" so the caller falls
through to the inline pure core. The emitted C never names the library; the
header is needed only where velo itself is built. `pathlang.c` is the precedent
for a compiled `.c` the emitted program links.
(c) Two copies, one per backend. Refused — the one-core rule.
**Recommend (b).** The pure path stays inlined in `tensorkern.h` exactly as it
is today; only the delegated call crosses a TU boundary, where a BLAS call was
never going to be inlined anyway.

**DEC-T6-10 — what gates the delegated path, on a box without the library?**
(a) Skip-77 only, the sqlite3 posture. Honest, but the dispatch itself is then
dead code on every box that lacks the library — including, possibly, the
maintainer's.
(b) **Skip-77 gates PLUS a test-only stub delegate** registered through the
same dispatch, so the seam executes with no library present. This is exactly
what `VELO_DTYPE_FORCE_SOFTWARE` and `VELO_BITOPS_FORCE_SOFTWARE` exist for —
"how `test_dtype` executes the software arm, which on every machine this
project builds on would otherwise be dead code" (`dtype.h:39-43`).
(c) Require the library in CI. Against the standing posture that a machine
without an optional library is a supported configuration.
**Recommend (b).**

**DEC-T6-4-1 — keep or revert T6-3, on the T6-4 numbers?** The T6 ladder gave
this slice the authority to revert; the measurement is above.
(a) **Keep `matmul_accel` as shipped.** The corpus's own two shapes are a wash
(1.00x, 2.33x) — but a wash is not a loss, the crossover sits at 3x3, and one
step off the corpus the delegate is 20x–300x, at every shape the 2^28-element
type cap permits. Costs nothing new; the seam, the tolerance gate and the pins
are already in the tree.
(b) Revert T6-3, keep T6-2's elementwise delegate. Consistent only if "the
corpus writes tiny shapes" is the deciding rule — and that rule would have
declined T6-2 as well (2.55x at n = 6), which shipped and is not proposed for
reversal. Costs the removal of a 94x-at-256³ capability plus its tests, to
avoid a **2.4 ns** regression on 2x2 products.
(c) Keep it behind a size threshold — delegate only above some N. The threshold
would recover at most those 2.4 ns on exactly one shape, and it adds a second
place where the two surface names can diverge in behaviour. Measured out, not
reasoned out: there is no band where delegation loses by a margin a branch
could pay for.
**Recommend (a).** DEC-T6-3's recorded escape hatch to (a)-of-that-item ("worth
taking if the T6-4 measurement says the payoff is small at velo-sized
problems") is **not** triggered: the payoff is small at two example shapes and
large everywhere else, which is a different finding from the one the hatch was
written for.

**DEC-T6-4-2 — should `VELO_TENSOR_ACCEL` stay opt-in now that ON is
ladder-viable, and what owns the thread pool?** The cage migration made ON
carry the ladder; the question the T6-2 note deferred is whether it should
therefore become the default, sqlite3-style. The T6-4 measurement changes the
terms: the dominant cost of ON is **not** the link (+1.0 ms of startup) but
OpenBLAS's **idle spinning worker pool**, which makes a `--emit-c` of a
tensor-free program 33 % slower serially and **2.0–2.2x slower at J = 8/16**,
and which `OPENBLAS_NUM_THREADS=1` removes **entirely** (77.5 vs 79.0 ms).
(a) **Stay OFF by default, and pin the pool wherever velo starts one** — set
`OPENBLAS_NUM_THREADS=1` (defensively, only when unset, so a user can still
ask for threads) at velo's own startup in an ON build. The `VELO_ARCH_POPCNT`
posture is unchanged for the option itself; the pin is what makes an ON build a
neighbour the ladder can live with, and it is what would let a future default
be considered on its merits rather than on a 2x tax. Cost: velo's startup
touches a library-specific environment variable — a small layering smell,
mitigated by its being one `setenv` guarded by the same `VELO_LANG_HAVE_CBLAS`
the rest of the arm is.
(b) Auto-detect ON like sqlite3, unpinned. Refused on the numbers: it makes
every velo invocation on a multi-core box pay a doubling on work containing no
tensor, and it hands the ladder ~1750 children x 31 spinning threads — a
measured, sufficient cause for the rotating `-j16` flakes the cage note left
unsettled. An auto-detected default that destabilises the ladder is not free,
and this one is not even cheap.
(c) Auto-detect ON **and** pin the pool. The honest version of (b), and it
becomes arguable once (a) has shipped the pin and a ladder has run green at
`-j16` against a pinned ON build. Still costs every user +1.0 ms of startup,
+4.7 MB of RSS and a hard `-lopenblas` on **every** emitted program (measured:
`velo --link-libs` prints `-lopenblas` for a program with no tensor in it),
which is a real dependency for a feature most programs never call.
(d) Leave everything exactly as it is — OFF, unpinned. Costs nothing today and
leaves a measured 2x trap armed for whoever next builds ON.
**Recommend (a)**, with (c) recorded as the follow-on to reconsider only after
a pinned ON build has been run at `-j16` five times clean — the same evidence
bar the cage note used to move ctest to `-j8`. **If (a) is ruled, the `-j8`
requirement on ON builds should be RE-MEASURED against the pin rather than
inherited**, since the pool is now a named candidate for what made `-j16`
fragile.

**RULED (user, 2026-09-04): (c).** The 5/5-clean-at-`-j16` gate (a)'s own
recommendation text set for reconsidering (c) was met to the letter (see
"THE 5/5 GATE RE-ROLL" above); `VELO_TENSOR_ACCEL` now auto-detects ON, and
the `-j8` re-measurement this ruling also asked for came back clean at the
same wall clock as `-j16`, so the "BOTH RULINGS EXECUTED" note above lifts
the `-j8` carve-out alongside it. See that note for the CMake idiom chosen,
the CACHE-semantics caveat, and the full re-verification.

**DEC-T6-4-3 — the pure core's per-element cost: attack it, or leave it?**
Recorded by T6-2 ("the pure core's per-element cost is the thing worth
attacking, and a delegate is only one way to attack it") and now quantified:
the pure matmul reaches ~3.3 GFLOP/s at 256³ `-O2`, about 1 % of this box's
single-core peak, because every element crosses a `memcpy` pun and a guard
test. That is why the elementwise delegate wins 40–77x at cache-resident sizes
rather than the ~1x a memory-bound argument predicts.
(a) **Leave it, and record why.** The two obvious fixes are both refused by
standing rulings: a blocked/vectorised matmul is a SECOND kernel (T6-3's "no
second kernel"), and it cannot keep the T5 accumulation contract's
widen-to-one-`double`-rounded-once order. Cost: velo's own kernels stay slow
where no delegate is linked, which is the default build.
(b) Specialise the CONTIGUOUS, SAME-DTYPE case inside the existing kernels — no
second kernel and no contract change, just an early branch that lifts the pun
and the guard test out of the inner loop when the guard is disarmed and the
dtype is known. Would likely recover a large multiple on the default build,
where nothing is delegated at all; costs a real emitter-adjacent change and its
own pins, and it is not T6 work.
(c) Treat it as answered by the delegate and close it. Refused: the delegate is
opt-in and OFF by default, so the default build gets none of it.
**Recommend (b) as its own slice in a later phase, (a) until then.** It is
recorded here rather than acted on because T6-4 is a measurement slice and this
is production work; the numbers above are the census a future slice would
otherwise have to re-take.

**One evidence rule that applies to every slice above**, restated because T5
learned it the hard way and T6 inherits the same blind spot: **the
codegen-parity suite cannot see a wrong delegated answer.** Both backends call
one core, so a delegate that is wrong is wrong identically on both sides and
diffs clean (the shared-kernel caveat, `tensorkern.h:18-27`). Parity proves the two
backends REACH the delegate the same way; the ANSWER needs an independent
expectation — `tests/unit/test_tensorkern.c`'s hand-computed values, and
`examples/tensor_kernels.velo`'s velo-written triple loop, which shares not one
line with the kernel. A delegated matmul must be checked against THAT, not
against itself.

### T7 — autograd: COMPLETE (T7-1 through T7-4 all SHIPPED — see T7-4's own entry below for the epic close; T7-5, gitea #50 TM-S7/DEC-TM-9, SHIPPED — RETIRED the C implementation itself in favor of an equivalent stdlib macro — see T7-5's own entry)

`grad` is **tensor-level opt-in** — `Array` never carries it. The stub above
this section used to say the blocking question was that "a tape crossing
share-nothing task boundaries has no obvious owner." **The census dissolved
that question for v1**: `array_fence` (`typecheck.c`, 21 call sites, shared
checker so BOTH backends) refuses a tensor at every crossing — spawn args,
channel payloads, every position — so a tensor cannot leave its task at all,
and neither can anything derived from one. A tape confined to one task has an
obvious owner: the task. The crossing question reopens if and when tensors
learn to cross (T6-5-adjacent territory), and is recorded there, not here.

**THE DESIGN IN ONE SENTENCE: reverse-mode autodiff as a COMPILE-TIME
FRONT-END TRANSFORM — no runtime tape exists, ever.** The three census facts
that make this the velo-shaped answer rather than a preference:

1. **The language is fully static and the kernel set is closed.** Every
   differentiable operation the surface offers — elementwise `+ - *`
   (`velo_tensor_binop`), `matmul`, `relu`, `sum` — is visible to the checker
   at compile time with static dtypes and (mostly) static shapes, and each
   has a textbook VJP. There is nothing a runtime tape would learn that the
   front end cannot already see.
2. **In straight-line code, the tape IS the forward pass's locals.** A
   reverse pass needs the forward's intermediates (relu's mask, matmul's
   operands); in a straight-line body every intermediate is a named local
   still in scope when the synthesized adjoint code runs. No tape storage, no
   node objects, no ownership design — the "tape" is variable bindings, which
   both backends already compile better than any tape they could interpret.
3. **A front-end transform inherits every invariant for free.** Like `@if`
   folding and monomorphization, the transform runs after the type check and
   BEFORE any backend: both backends compile the SAME synthesized AST, so
   backend agreement holds by construction, the no-boxing invariant is
   untouched (no `velo_lang_value_t` tape node ever exists), and the
   codegen-parity suite pins the synthesized code exactly as it pins
   hand-written code. A runtime tape would have failed all three tests at
   once (boxed nodes, per-backend recording, unpinnable laziness).

**The v1 fence: STRAIGHT-LINE bodies only.** The examples corpus's tensor
code uses `while` loops freely, and a static reverse transform over
arbitrary control flow is research territory this epic does not need. A
`@grad`-decorated task whose body contains a loop, a branch, a `match`, a
park, a call to a non-kernel task, or a fallible operation on the
differentiated path is REFUSED with a compile error naming the fence (the
T6-1 refusal discipline: a message a user can receive and a test can pin).
Loops unlock later by unrolling under const-generic bounds — T1's machinery,
recorded as post-epic work, not licensed here. Scalar arithmetic on the loss
path (the `-> float` reduction tail) is admitted — a loss is a scalar.

**The evidence rule, stated before any slice exists** (T5/T6's lesson,
inherited whole): one transform feeds both backends, so parity CANNOT see a
wrong adjoint — a wrong VJP is wrong identically on both sides and diffs
clean. The independent oracle is **finite differences**: every VJP pin
compares the synthesized adjoint against a central-difference numerical
gradient on small tensors, tolerance-gated against term magnitude (the
T6-3 gate's style), plus hand-computed exact cases where binary32-exact
values exist. An FD check shares not one line with the transform, which is
what makes it an oracle.

#### The surface (DEC-T7-2's recommendation, spelled out)

`@grad` — a task-position decorator (`META_POS_TASK` exists; `g_attrs` row +
`meta.c` meaning + the checker half, the standing attribute recipe). Applied
to a task shaped `task loss(w: Tensor[...], ...) -> float`, it synthesizes a
sibling task `loss_grad(...)` returning the loss AND the gradient(s) with
respect to the tensor parameter(s) — the concrete return shape (tuple of
loss + per-parameter gradients) is fixed in slice T7-1's design note. The
decorated task itself is unchanged and still callable; the synthesized
sibling is ordinary velo code by the time any backend sees it. Non-generic
tasks only in v1 (a named fence; generic-clone interplay is real work and
waits). The name `grad` is R5-conformant (lowercase attribute, borrowed ML
vocabulary) and joins the naming inventory when the first slice ships;
the synthesized `_grad` suffix needs its naming-freeze sentence too.

#### DEC-T7-* — for the maintainer

**ALL SIX RULED (user, 2026-09-04): each item is decided AS ITS STATED
RECOMMENDATION** — the compile-time transform, the `@grad` decorator
surface, single-task confinement, adjoint-inherits-the-forward's-spelling,
the shipped-kernel op set, and higher-order declined-and-recorded. The
option lists below are kept as the argument of record; T7-1 is startable.

**DEC-T7-1 — the mechanism.**
(a) **Compile-time reverse-mode front-end transform** (above). No runtime
tape, both backends by construction, the locals ARE the tape.
(b) A runtime tape (PyTorch-shaped). Refused by three invariants at once:
boxed tape nodes, per-backend recording drift, and it answers a dynamism
question this static language never asks.
(c) Forward-mode dual numbers. Cheaper to build, wrong payoff: the epic's
motivating shape is scalar-loss/many-parameters, which is reverse-mode's
home game.
**Recommend (a).**

**DEC-T7-2 — the surface.**
(a) **`@grad` task decorator synthesizing a `_grad` sibling** (above) — the
`@derive` precedent, a closed auditable surface.
(b) An expression-position `@grad(expr, wrt)` invocation. More flexible,
but it puts a whole-program transform inside expression evaluation — the
wrong altitude for the machinery.
(c) A `backward()` method on a tape object. Runtime-tape surface; falls
with DEC-T7-1(b).
**Recommend (a).**

**DEC-T7-3 — task confinement.**
(a) **v1 differentiates within ONE task, by construction** — the fence
census makes this free; the doc records where the question reopens.
(b) Design cross-task gradients now. Builds on a crossing that does not
exist; refused as speculative.
**Recommend (a).**

**DEC-T7-4 — `matmul_accel` on the differentiated path (the inherited
question).**
(a) **The adjoint inherits the forward's spelling**: `matmul` in the body
yields `matmul` in the synthesized adjoint; `matmul_accel` yields
`matmul_accel`. The user's explicit act extends to the derivative they
asked for; spec-follows-spec, accel-follows-accel, and the low-bit caveat
transfers with the name that carries it.
(b) The adjoint always replays through the pure core. Safest, but it makes
the backward pass of an accelerated forward 90x slower than its forward —
a trap for exactly the user who opted in.
(c) Refuse `matmul_accel` under `@grad` in v1. Defensible narrowness.
**Recommend (a).**

**DEC-T7-5 — the v1 op set.** The shipped kernel set (elementwise `+ - *`,
`matmul`, `relu`, `sum`) plus scalar arithmetic on the loss tail; each VJP
pinned against finite differences. Anything else on the differentiated path
refuses by name. **Recommend as stated** — it is the whole surface T5/T6
built, and the fence keeps the claim honest.

**DEC-T7-6 — higher-order gradients.** The transform's output is itself
straight-line tensor code, so `@grad` of a synthesized `_grad` task is
structurally conceivable — and declined for v1 (recorded, not built).
**Recommend decline-and-record.**

#### The T7 slice ladder

- **T7-1 — SHIPPED.** The transform skeleton: the `@grad` row, the
  straight-line fence (every refusal a pinned message), elementwise-only
  VJPs, the synthesized-sibling plumbing through monomorphization-adjacent
  code, the FD oracle harness, parity + FD pins. See "T7-1 — AS LANDED"
  immediately below for the return shape (an out-parameter, not the tuple
  this section originally sketched) and every other deviation the
  implementation found.
- **T7-2 — SHIPPED.** The full kernel set: `matmul`, `sum`, `relu` VJPs
  (relu's mask from the forward local, matmul's transposed-operand adjoints
  riding the existing view machinery — zero-copy transposes make
  `dA = dC @ B^T` cheap by construction), FD-pinned each. See "T7-2 — AS
  LANDED" below for the fence-widening this needed and every deviation the
  implementation found.
- **T7-3 — SHIPPED.** DEC-T7-4 applied (`matmul_accel` adjoint spelling), the
  gradient-descent example (`examples/`, the #50 payoff demo: a tiny
  train loop calling `loss_grad` inside the ordinary `while` the FENCE
  permits — the loop is outside the differentiated body), docs. See
  "T7-3 — AS LANDED" below.
- **T7-4 — SHIPPED.** The fence-hardening census: the "every block context"
  checklist applied to the transform's body walker (what may appear in a
  `@grad` body is a whitelist, keyed on the property, swept across every
  statement kind), diagnostics quality, and the epic-closing docs pass. **The
  epic CLOSES here**; loops-by-unrolling, graph CSE/DCE/rematerialization
  (which become ordinary compile passes once the graph is compile-time), and
  cross-task gradients are recorded as post-epic. See "T7-4 — AS LANDED"
  below — TWO GENUINE GAPS found and fixed (not just diagnostics polish): a
  spliced `VELO_AST_BLOCK` (destructuring assignment / `with <file>`) and
  `await`/`spawn` used as an initializer both used to fall through to a
  generic message that named neither construct.
- **T7-5 — THE C IMPLEMENTATION RETIRED (gitea #50 tensor macro epic
  TM-S5..S7, DEC-TM-9) — SHIPPED.** Everything T7-1..T7-4 above describes
  as "the transform"/"the builtin"/`synthesize_grad_tasks` (`typecheck.c`)
  was DELETED, not merely superseded: the tensor macro epic re-expressed the
  identical mechanism as an ordinary stdlib item macro
  (`stdlib/autograd.velo`), proved it bit-for-bit equivalent to the C
  original on every op the census above names (a three-oracle plan —
  VM==native parity, a central-difference check, and a builtin-vs-macro
  cross-check with no tolerance — DEC-TM-10), and then deleted the C
  transform and handed the macro the `@grad` name it used to occupy. The
  DESIGN this whole T7 section records — the compile-time-transform
  argument, the fence, the VJP shapes, the out-parameter contract — is
  UNCHANGED and still the accurate description of what `@grad` does; only
  the IMPLEMENTATION LANGUAGE moved, from ~1200 lines of hand-written C to
  ordinary velo. The one user-visible surface change is a now-mandatory
  `from autograd import grad` before `@grad`. See `docs/tensor-macro-
  design.md` (the retirement's own design round, DEC-TM-9) and `docs/lang/
  README.md`'s `@grad` section for the current, macro-based description.

#### T7-1 — AS LANDED

**The return shape is an OUT-PARAMETER, not the `(loss, grad)` tuple this
section originally sketched — a genuine finding, not a preference.**
`Tuple[float, Tensor[...]]` type-checks (both types exist independently),
but a Tensor is refused IN a tuple position at all (gitea #49 T3: its
64-aligned storage block has no cross-region copy), so the natural pairing
cannot be RETURNED as one value — measured by building it and reading the
checker's own refusal. The fix follows an idiom the examples corpus already
uses rather than inventing a new calling convention: `fill(mut t:
Tensor[...], ...)` (`examples/tensor_kernels.velo`) already mutates a Tensor
PARAMETER in place and the caller observes it afterward, because a Tensor
parameter ALIASES the caller's storage (the same T5-census fact that makes
`fill` work at all). So `@grad` on `task loss(w: Tensor[dtype, [n]], ...) ->
float` synthesizes

    task loss_grad(w: Tensor[dtype, [n]], ..., w_grad: Tensor[dtype, [n]]) -> float

— every original parameter, unchanged, plus one trailing `mut` out-parameter
named `<tparam>_grad` (a genuine, plain, collision-checked declaration — see
naming.md), which the sibling fills with the gradient. It returns just the
loss as a plain `float`. A caller writes the ordinary two-line idiom
`mut g = Tensor[F32, [n]](); loss = loss_grad(w, g)`, not a special form.

**A second finding rode along, and it is the one a first draft of the
synthesis got wrong**: the differentiated parameter's adjoint during the
reverse sweep must stay an ORDINARY INTERNAL local (mangled `___I___`,
exactly like every other tracked value's), never the out-parameter itself.
Composing a whole-tensor `+`/`-` directly onto the out-parameter
(`w_grad = w_grad - delta`) is elementwise-CORRECT arithmetic but a
REBINDING — Tensor values are replaced, not mutated in place, by an
ordinary binary op — so the local parameter variable inside the callee
silently detaches from the caller's storage on the very first contribution.
Measured: the internal arithmetic was entirely right and the caller's
tensor stayed all-zero. The fix is the internal accumulator as originally
designed, plus ONE final step once the whole reverse sweep has landed: copy
its elements into the out-parameter one at a time (`n` unrolled
`out[j] = accum[j]` statements — `n` is bounded, literal, and already known
at synthesis time, so this is an ordinary compile-time code-generation
choice, not a loop the differentiated SOURCE program itself contains).

**Restrictions this slice adds, each a distinct fence message (T6-1),
narrower than the design doc strictly required but each independently
motivated and cheap to widen in T7-2+:**
- Exactly ONE Tensor parameter, RANK 1. Multiple/higher-rank tensor
  parameters are a real generalization (more out-parameters, or a
  multi-axis unroll) left for a later slice — the doc's op-set widening
  already scopes T7-2/T7-3 around richer shapes and kernels.
- The Tensor's dtype must be a FLOAT class (F16/BF16/F32/F64) — a gradient
  of an int-dtype tensor is not a meaningful concept, not merely an
  unimplemented one.
- The tensor's shape extent must be a BARE integer literal (`VELO_AST_INT`),
  not a general constant expression, AND at most `GRAD_MAX_EXTENT` (32) —
  a real, user-visible ceiling on the differentiable weight vector's length
  in this slice, not merely an implementation artifact worth burying in the
  code. The literal-only restriction exists because this transform runs
  BEFORE Pass 1, where a `const` identifier a shape expression might
  reference has not been validated yet — folding one here (even through the
  ONE existing evaluator, `try_fold_int`) risked a false refusal on an
  otherwise-valid program. A user who needs the generality writes the
  literal directly; every non-generic Tensor shape is some constant-foldable
  form already, so this asks for the narrowest one rather than the widest.
  The two facts ("not a literal" vs "a literal, but over the cap") are
  reported as two DISTINCT messages — sharing one message once told a `64`
  it was not a literal integer "between 1 and 32" (review finding) — and the
  cap is its own `GRAD_MAX_EXTENT` constant, deliberately not reused from
  `GRAD_MAX_INSTRS` (the body's UNRELATED instruction-count budget, which
  happens to share the value 32 today but is not the same quantity).
- Every body statement admitted (`@grad`'s "straight-line, three-address
  code") is either a `VELO_AST_LET` OR a bare (never `+=`/`-=`) `VELO_AST_
  ASSIGN` to an IDENT on its FIRST occurrence — because `parse_simple_stmt`
  makes a `mut`-less `name = e` an ordinary VELO_AST_ASSIGN, not a LET, and
  its FIRST occurrence is what `check_assign_target`'s `cur == NULL` arm
  turns into an (immutable) binding; the examples corpus itself writes
  locals this way (`s = a + b` in `tensor_elementwise_ops`). A body walker
  that only recognized LET would refuse the idiomatic spelling as a
  "reassignment" — measured directly, the first draft of this slice did
  exactly that.
- The RHS of each such binding is exactly one of: an IDENT (alias), a
  BINARY `+`/`-`/`*` of two IDENTs, an INDEX read of one rank-1 tensor
  IDENT (`t[i]`, scalar), or a bare INT/FLOAT literal — a strict
  three-address (A-normal) form, the standard shape a minimal reverse-mode
  source transform is built over (the tape genuinely IS these bindings, one
  instruction per line). A deeper expression is refused by name, asking the
  author to bind sub-expressions to their own locals first.
- The body's LAST statement must be `return <name>`, naming a SCALAR local
  the body computed (not a bare parameter, not a Tensor) — a compound
  return expression is refused the same way a compound RHS is, for the same
  reason.

**The reverse sweep only builds the adjoint accumulators the chain rule
actually reaches** — a backward-reachability pass from the returned
instruction (`grad_mark_needed`) marks which of the forward instructions'
values are ever consumed by something needed, so a truly dead intermediate
gets no adjoint local at all (the fatal `-Wunused-variable` class) and a
reachable-but-never-propagated-through one (only ever an operand of a
LITERAL-producing instruction, impossible in practice but structurally
possible) settles for a `-Wunused-but-set-variable`, which
`tools/codegen_parity.cflags` already demotes.

**Elementwise VJP rules implemented** (all three admitted kernels,
`velo_tensor_binop`'s ADD/SUB/MUL, applied identically whether the operands
are whole tensors or scalars — the same C shape either way):
- `c = a + b`: `da += dc`, `db += dc`.
- `c = a - b`: `da += dc`, `db -= dc` (spelled as `db = db - dc`, not a
  negation the language would otherwise need to support here).
- `c = a * b`: `da += dc * b`, `db += dc * a` — `a`/`b` read from the
  FORWARD pass's own locals, still in scope ("the tape is the locals",
  literally: no separate value storage).
- `c = a[i]` (INDEX read of a tracked rank-1 tensor): scatter-add,
  `da[i] += dc` (an ordinary indexed read-modify-write, the same primitive
  `t[i] = t[i] + v` already is).
- An IDENT alias (`c = a`): `da += dc`.
A literal is a base case (no propagation). `1.0` seeds the returned value's
own adjoint; every other tracked value's starts at `0.0` (scalar) or an
all-zero Tensor.

**Tests**: `tests/lang_cases/codegen/`'s `grad_elementwise_exact` (a
hand-computed, binary32-EXACT case — `w = [3, -2]` keeps every intermediate
a small integer, so the comparison needs no tolerance) and
`grad_elementwise_fd` (the EVIDENCE-RULE oracle: a central-difference
numerical gradient computed by calling the unchanged, ordinary `loss` task
directly at `w ± eps` — never `loss_grad`, so it shares not one line with
the transform), both registered in `test_codegen_grad_autograd`
(`tests/unit/test_lang_codegen_*.c`) via the ordinary `assert_codegen` +
`assert_case_vm_int` pair — which doubles as the independent-oracle pin,
since a wrong VJP would still make both backends agree (parity's blind
spot) but would flip the program's OWN encoded pass/fail int on both sides.
`tests/lang_cases/meta.velo`'s `grad_*` cases (28 of them, registered in
`test_meta_grad_refusals`, `tests/unit/test_lang_meta.c`) each pin one
distinct refusal message from the list above (a review pass found the
out-parameter's collision check missed BODY LOCALS sharing its minted name —
`grad_out_param_collision_local` pins the fix — and found two of the cap
messages above conflated into one, split by `grad_shape_not_literal` /
`grad_shape_too_large`). Both `tools/parity.sh` and `tools/parity-asan.sh`
were run by hand over the FD case during development (native == VM; ASan
clean); going forward the ASan coverage for `tests/lang_cases/*.velo` comes
from `asan_runtime_tier` (which runs `test_lang_codegen` — and so this file's
cases — under the instrumented build), NOT `codegen_parity_asan` (which
globs `examples/` only, per `tests/system/system_sanitizers.cmake`).

#### T7-2 — AS LANDED

**The rank fence widens from 1 to 2, not to `VELO_TENSOR_MAX_RANK`.** T7-1's
"exactly one rank-1 Tensor parameter" restriction was recorded as narrower
than the design doc required, cheap to widen — and matmul is exactly the
kernel that needs the widening: it is rank-2-only by the language's own
rule (`check_tensor_kernel`), so a differentiable matmul operand has to be
admitted at rank 2. Nothing else in the shipped kernel set needs a higher
rank (sum/relu are rank-agnostic elementwise/reduction walks), so the new
cap (`GRAD_MAX_RANK`) is the narrowest the kernel set asks for, and every
extent on EVERY axis is still a bare integer literal (the same "no folding
before Pass 1" argument, now applied per-axis via
`grad_parse_tensor_shape`).

**A second, related widening the design doc's "exactly one Tensor
parameter" restriction did not anticipate by name: any number of
ADDITIONAL, non-differentiated Tensor parameters (up to a fixed
`GRAD_MAX_CONSTS`).** matmul's second operand is a weight matrix in every
realistic use, and it cannot be conjured inside the fenced body (there is
no admitted RHS shape that constructs a fresh tensor) — it has to arrive as
a parameter. The rule is the FIRST Tensor parameter is the one
differentiated; every later one rides the forward pass exactly like a
scalar parameter, tracked only for its shape. This came essentially free:
`grad_target_adjoint`'s existing "untracked name" fallback (a scalar
parameter's contribution is silently dropped) already does the right thing
for a non-differentiated Tensor constant with no change at all — the ONLY
new code is classifying it and remembering its shape.

**Per-value SHAPE tracking replaces the T7-1 assumption that every tracked
tensor shares the differentiated parameter's own shape.** That assumption
was true in T7-1 (only same-shape elementwise ops existed), and false the
moment matmul can produce a `[M, N]` result from `[M, K]` and `[K, N]`
operands. Every tracked value (the differentiated parameter, a
non-differentiated constant, or a forward instruction) now carries a
`grad_shape_t` (a borrowed dtype-node reference plus resolved literal
extents), and `grad_lookup_shape` is the one place that resolves a name to
its shape — used both to decide "is this a tensor" (`grad_name_is_tensor`
is now a one-line wrapper over it) and to mint a correctly-shaped zero
accumulator or type annotation. The out-parameter's final copy-out
generalizes the same way: `grad_index_lit` decomposes a FLAT index into
per-axis literal coordinates for any tracked rank-1-or-2 shape, so the
same helper serves the copy-out (over the differentiated parameter's shape)
and relu/sum's reverse sweep (over an operand's shape).

**matmul's adjoint rides the existing view machinery, exactly as designed**
— `dA = dC.matmul(B.transpose())`, `dB = A.transpose().matmul(dC)` are
built as ordinary EXPRESSIONS from the forward pass's own operand names
(`grad_emit_matmul`), not unrolled element-by-element: `.transpose()` is a
zero-copy view and `.matmul()` is an ordinary kernel call, so the whole
adjoint is two calls, cheap by construction, and re-checked by the ordinary
Pass 2 exactly like hand-written code. `matmul_accel` on the differentiated
path is refused BY NAME (`grad_matmul_accel_declined`) rather than silently
accepted with an arbitrarily chosen adjoint kernel — DEC-T7-4 (whether the
adjoint inherits the forward's accelerated spelling) is explicitly T7-3's
question, not this slice's.

**relu and sum have no such kernel to compose through, and are UNROLLED
instead** — the tensor core is only `velo_tensor_binop`'s ADD/SUB/MUL, so
there is no "compare" or "broadcast a scalar" kernel to build a mask or a
broadcast-add from in one expression. Both `grad_emit_relu` and
`grad_emit_sum` walk every FLAT index of the operand's shape (bounded and
literal, `grad_shape_elems`), the same "ordinary compile-time
code-generation choice, not a loop the differentiated SOURCE contains"
argument the out-parameter copy-out already made in T7-1. relu's mask reads
the FORWARD local (`x[idx] > 0`, an ordinary synthesized `if`) — "the tape
is the locals" applies to the mask exactly as it does to matmul's
transposed operands; the boundary convention (`w == 0` gets mask `0` under
a strict `>`) is itself pinned exact (`grad_relu_exact`).

**The rank widening multiplies relu/sum's worst-case unroll, and needed a
SECOND cap (`GRAD_MAX_ELEMS`) beyond the per-axis one (review finding,
MEASURED).** `GRAD_MAX_EXTENT` (32) bounds each AXIS, which bounded a whole
rank-1 unroll at 32 statements in T7-1; at rank 2 it bounds a SINGLE
relu/sum call's unroll at 32*32 = 1024, and a chain of several (up to
`GRAD_MAX_INSTRS` = 32) at tens of thousands of synthesized statements — an
entirely LEGAL 30-line `@grad` body of chained rank-2 relu/sum calls
measured at 14.9s and 2.9 GB to `--emit-c`, the runaway-emitter class
CLAUDE.md treats as serious and which `perf_smoke` cannot see (it globs
`examples/` only). `GRAD_MAX_ELEMS` (256) caps the TOTAL element count of
any shape at the one or two places a shape is ever MANUFACTURED rather than
copied — a declared Tensor parameter's own shape (`grad_parse_tensor_shape`,
covering the differentiated parameter and every constant) and a matmul
RESULT's shape (`grad_parse_kernel_call`'s matmul arm: `[M, K] @ [K, N] ->
[M, N]` can multiply two already-capped extents into a much larger
product, which a per-parameter cap alone cannot see). Every other tracked
shape (alias, `+ - *`, relu) only COPIES an already-checked one. Re-measured
after the cap: the SAME shape of program (24 chained `relu()`/`sum()` calls,
now at 16x16 = 256 elements each, right at the new cap) takes 2.82s and
858 MB — roughly a 5x/3.4x reduction, though still not free, since
`GRAD_MAX_INSTRS` (32) is a separate, unrelated budget this cap does not
touch. A tighter joint bound (total unrolled statements across the whole
body) is possible follow-up work if a future slice's programs need it; 256
comfortably covers every shipped test (the largest is 3x2).

**Tests, all registered in `test_codegen_grad_autograd`**
(`tests/unit/test_lang_codegen_*.c`) and `tests/lang_cases/codegen/`:
`grad_alias_tensoradd_exact` (the T7-1 reviewer nit — a bare IDENT alias and
a tensor-tensor ADD, neither reached by `grad_elementwise_exact`/`fd`'s own
bodies, hand-verified exact); `grad_relu_exact` / `grad_relu_fd`;
`grad_sum_exact` / `grad_sum_fd`; `grad_matmul_exact` / `grad_matmul_fd`
(the second Tensor parameter rides as a non-differentiated constant, the
motivating shape for the classify-params widening); `grad_matmul_
nonsquare_exact` (a review finding: `grad_matmul_exact`'s square operands
cannot tell a swapped result-shape composition from a correct one —
`p: [2, 3]`, `q: [3, 2]` pins that `dp` takes `p`'s own shape, not a
transposed or square one); and `grad_matmul_relu_sum_fd`, the slice's own
"realistic tiny case" — `sum(relu(p.matmul(q)))` w.r.t. `p`, FD-checked
with every intermediate kept comfortably away from relu's kink.
`tests/lang_cases/meta.velo` gained `grad_too_many_tensor_params`
(replacing T7-1's now-legal `grad_two_tensor_params` — two Tensor
parameters is exactly what the widening admits), a rank-3
`grad_rank_not_one` (rank 2 is legal now; the case moved to the rank that
still isn't), `grad_matmul_accel_declined`, `grad_relu_bad_receiver` (a
tracked but SCALAR receiver) + `grad_relu_bad_call_shape` (a receiver that
is not a single name at all — a review finding: the two are different
facts and the first slice pinned only one), `grad_matmul_bad_call_shape`
(a malformed argument shape) and the operand-shape refusals split into
`grad_matmul_bad_left_operand` / `grad_matmul_bad_right_operand` with
DISTINCT needles (another review finding: one case with a needle matching
both operand messages could not tell a dropped right-operand check from a
dropped left-operand one) — each registered in `test_meta_grad_refusals`.
`tools/parity.sh` and `tools/parity-asan.sh`
were run by hand over one standalone program per new VJP plus the
composite (native == VM; ASan clean on all). TEETH PROVEN by planting one
bug at a time in a `tools/scratch_copy.sh` copy and reverting it after: an
inverted relu mask (`>` → `<`) flips `grad_relu_exact`'s encoded result from
1 to 12 (both gradient elements wrong); a dropped `.transpose()` on
matmul's `B` operand flips `grad_matmul_exact` to 60 (all four gradient
elements wrong, loss unaffected — the bug is purely in the backward pass);
a `+=` → `-=` typo in sum's broadcast flips `grad_sum_exact` to 12.

#### T7-3 — AS LANDED

**DEC-T7-4's mechanism is a one-line read-back, not a second adjoint kernel.**
`grad_instr_t` gained one field, `is_accel` (MATMUL only): set when the
forward call was spelled `matmul_accel` rather than `matmul`
(`grad_parse_kernel_call`'s matmul arm now admits BOTH spellings through one
code path, the same "one arm, one recorded difference" shape
`check_tensor_kernel` already uses for the two names at Pass 2 — sharing the
arm is what makes the rank/shape checks impossible to drift between the two
spellings, rather than an economy). `grad_emit_matmul` reads `ins->is_accel`
back to choose the method NAME (`"matmul"` vs `"matmul_accel"`, 6 vs 12
bytes) for BOTH of the synthesized adjoint's matmul calls — `dA =
dC.matmul_accel(B.transpose())`, `dB = A.transpose().matmul_accel(dC)` — and
nothing else about `grad_emit_matmul` changes: `.transpose()` stays
`"transpose"` unconditionally, because a view has no accelerated spelling to
inherit. The emitted C confirms the mechanism at the call site: both of the
backward pass's `velo_cgtensor_matmul(...)` calls carry the same
may-delegate argument (`1`) the forward call's own `matmul_accel` lowering
does, checked by hand against `--emit-c` output before the case was trusted.

**The FD oracle needed no change and validates the accel adjoint's MATH by
construction, exactly as DEC-T7-4's own note predicted.** `grad_matmul_
accel_ok` (`tests/lang_cases/codegen/`) is `grad_matmul_fd`'s same shape
and same non-tidy values, with the forward body calling `matmul_accel`
instead of `matmul`; the central-difference reference calls the SAME
unchanged `loss` task (which itself calls `matmul_accel`), so both the
oracle and the analytic adjoint ride whatever the accelerated kernel
actually computes — the low-bit reassociation caveat DEC-T7-4 says transfers
to the derivative transfers to the FD comparison too, with no separate
accel-specific tolerance or proof needed. (On this box `matmul_accel`
delegates to CBLAS; at the case's tiny 2x2 sizes the delegate's answer did
not need any tolerance loosening to pass at the same 0.05 bound
`grad_matmul_fd` uses.) The stale refusal case (`grad_matmul_accel_declined`
in `tests/lang_cases/meta.velo`, and its `test_meta_grad_refusals` row) is
retired — replaced by the admission, not merely widened.

**TEETH PROVEN** by `tools/teeth_run.sh` reverting `src/velo/lang/
typecheck.c` to HEAD (asserting the marker `ins->is_accel` — introduced by
this slice — is gone from the reverted file) and rerunning
`test_lang_codegen`: exactly one failure, `test_codegen_grad_autograd`,
failing on the pre-T7-3 refusal message
(`'@grad' differentiates plain 'matmul' only in this slice; 'matmul_accel'
in a '@grad' body is deferred`) — the new case cannot even compile without
the fix, which is as total a "no teeth" proof as a case gets. `tools/
parity.sh` and `tools/parity-asan.sh` were run by hand over `examples/
grad_descent.velo` (below): native == VM byte for byte, ASan clean.

**The gradient-descent example (`examples/grad_descent.velo`) is the `@grad`
epic's payoff demo** — the whole reason T7 has a fence at all is so an
ordinary task can call the synthesized derivative from a loop the fence
itself would refuse INSIDE the differentiated body. A `@grad`-decorated
`loss(w: Tensor[F32, [1, 4]], x: Tensor[F32, [4, 1]], y: float) -> float`
computes `(w.matmul_accel(x).sum() - y)^2` — a one-example linear-regression
squared error, `w.matmul_accel(x)` producing a `[1, 1]` tensor that `.sum()`
reduces to the scalar prediction (a rank-2 tensor cannot be element-indexed
inside a `@grad` body in this epic, but a full reduction of a one-element
tensor is the same number, so no new capability was needed to read it out).
`main` is ordinary velo: a plain `while epoch < 100:` loop calls
`loss_grad(w, x, y, g)`, updates `w` element-by-element (`w[0, j] = w[0,
j] - lr * g[0, j]` — the language has no tensor-scalar broadcast op, so this
is the per-element spelling of a scalar-mul and a subtract), and prints the
loss every 10 epochs. The loss falls from `10.24` to (accel build) `2.75122e-11`
over 100 epochs — captured from a real run. `tools/count_native.sh` confirms
it lowers natively (173/173 examples, unchanged by this slice's addition
needing no new gate work).

**SUPERSEDED (commit `f4c5518a`):** the paragraph above described the loss
digits as "pinned verbatim... one entry pins both backends without a second
copy of the expected values" — both halves of that claim went stale. A
fresh `VELO_TENSOR_ACCEL=OFF` build (no CBLAS; the pure-C `matmul_accel`
fallback) sums in a different order, and 100 compounding iterations turned
that into a real digit-level divergence (final loss `2.50679e-11` OFF vs
`2.75122e-11` ON, ~9%) that made `lang_example_grad_descent` fail on every
fresh OFF clone — see `docs/backlog-done.md`'s entry of the same name for
the full measurement and the fix. The exact digits are no longer pinned
anywhere; the example now computes and prints two FP-path-independent
booleans (`monotonically decreasing`, `converged`) that `run_tests.py`
pins instead. The parenthetical was also independently wrong on its own
terms: `run_codegen_parity_tests` never reads `LANG_TEST_CASES`'s expected-
pattern strings — it compiles each example's emitted C and diffs its
stdout against the VM's `--quiet` run directly, so the "one entry pins
both backends" framing conflated two different checks (the system-test
regex, and the parity diff) that happen to share one fixture list.

**Deviations from the slice-ladder entry's plan:** none of substance — the
mechanism, the pin, the example and the fence-widening cost were exactly
what DEC-T7-4's own recommendation and the T7-2 "as landed" note's forward
pointer described. The one thing worth naming is that `grad_check_shape_
elems`'s "a 'matmul()' result" message text was left generic rather than
threaded with the spelling (`mn`) the way the other new-or-touched messages
in this arm were — it names a SHAPE fact (the product's total element
count), not a spelling fact, so the two matmul names sharing one message
here costs nothing a user would notice.

#### T7-4 — AS LANDED

**The census's central finding: the fence is a POSITIVE WHITELIST, not an
enumeration of declines, so it is exhaustive BY CONSTRUCTION rather than by
having remembered every AST kind.** `grad_parse_body`'s per-statement test is
`is_let || is_new_assign` (with `RETURN` handled as its own, earlier arm) —
anything that is not one of those three shapes is refused, whichever
`VELO_AST_*` kind it turns out to be, including one nobody has invented yet.
`grad_parse_rhs` is the same shape one level down: an initializer is one of a
short list of admitted forms (`IDENT`, `INT`/`FLOAT`, `INDEX`, a two-IDENT
`+`/`-`/`*`, the four named kernel calls, or a REFUSED `TRYPROP`), and every
other `rhs->kind` — again, whichever one — falls to a final catch-all
refusal. This is the reason the census's main deliverable is not a list of
"declined: X" (that list already existed and was already complete, as the
two whitelists above guarantee) but a sweep for **diagnostics quality**: every
refusal in this design is provably SAFE (no statement/expression kind can
reach further into the transform than a refusal), so the only open question
was ever "is the refusal message TRUE and USEFUL", not "does one exist".

**TWO GENUINE GAPS were found this way — not merely untested messages, but
constructs that were refused (safely) yet MISNAMED**, which is exactly the
"vague/duplicated/misleading fence message" class this slice's diagnostics
pass exists to close:

1. **`VELO_AST_BLOCK` had no case in `grad_stmt_refusal` at all**, so it fell
   to the `default:` arm's bare "this statement" — and TWO real source forms
   reach it, neither of which is a `VELO_AST_WITH`/nested-block node a reader
   would expect from the name: `a, b = rhs` (parser.c's `desugar_unpack`)
   and `with <resource> as name:` (`parse_with_file`) are BOTH spliced by the
   PARSER into a bare `VELO_AST_BLOCK` before this transform ever runs, so
   neither ever reaches the `VELO_AST_WITH` case whose own comment used to
   (wrongly) claim it covered `'with <file>'` too. Fixed with one shared
   message on a new `VELO_AST_BLOCK` case (`typecheck.c`) naming both origins,
   and the `VELO_AST_WITH` case's comment corrected to say it is reached only
   by `with Domain()`. Pinned by `grad_body_destructure` and
   `grad_body_with_file` (`tests/lang_cases/meta.velo`).
2. **`await`/`spawn` used as an initializer (`b = await a`) had no arm in
   `grad_parse_rhs`.** Unlike `sleep`/`select`/`cancel` (each its own
   statement-level AST kind), `await` and `spawn` are parsed as EXPRESSIONS
   (`parse_unary`), so `b = await a` is an ordinary `LET` whose initializer
   is an `AWAIT` node — it never reaches `grad_stmt_refusal`'s statement-level
   "parking operation" message at all. MEASURED before the fix: the message
   was "a '@grad' body's local 'b' must be initialized from a single named
   operation ('a + b', 'a - b', 'a * b', 't[i]', 'a.matmul(b)', 'a.relu()',
   'a.sum()', or a literal)" — true (it IS refused) but silent on the actual
   reason, which is that a parking operation cannot appear in a
   straight-line differentiated body AT ALL, not that this one merely has
   the wrong shape. Fixed with a dedicated `VELO_AST_AWAIT`/`VELO_AST_SPAWN`
   arm in `grad_parse_rhs` sharing the SAME "parking operation" phrase the
   statement-position message uses, so the fact reported no longer depends on
   which syntax position exposed it. Pinned by `grad_body_rhs_await` and
   `grad_body_rhs_spawn`.

**A third, smaller finding: `@if`/`@for` (unexpanded meta statements) had no
case either**, for a reason worth recording rather than just fixing:
`synthesize_grad_tasks` runs BEFORE Pass 1 (beside `@derive` and the
refinement-constructor synthesis passes), and `expand_meta_if`/the `@for`
unroll run during Pass 2's block walk — LATER. So an `@if`/`@elif`/`@else` or
`@for f in @fields(T):` written inside a `@grad` body is still sitting there,
UNEXPANDED, when this transform reads the body. It used to fall to the same
`default:` "this statement". Fixed with a `VELO_AST_META_IF`/`VELO_AST_
META_FOR` case naming the construct and the reason (the transform's own
ordering, not a missing capability) — admitting it properly would mean
differentiating through a branch this transform never resolves, which is
real follow-up work, not a v1 fence gap. Pinned by `grad_body_meta_if` /
`grad_body_meta_for`.

**Every other candidate the "every block context" checklist names was ALREADY
refused correctly, by an EXISTING message — the census's job for these was
proving it with a pinned case, since most had none**: `with Domain()`
(`grad_body_with_domain`), `defer`/`errdefer` (`grad_body_defer`), `break`
(`grad_body_break`) and `continue` (`grad_body_continue` — a distinct case
from `break` on purpose, since both share one `switch` arm and only a case
for each proves BOTH reach it), a `pass` that is not the body's sole/last
statement (`grad_body_pass_mid_body`), `select` (`grad_body_select` — proves
SELECT reaches the same "parking operation" arm `sleep` already pinned,
without needing `f` to actually be a Future: the fence trips on the
statement's own kind before Pass 2 would ever check that), a bare `spawn f()
inside d` STATEMENT with no assignment (`grad_body_spawn_stmt` — an
`EXPR_STMT` wrapping the call, refused as "a call statement", a DIFFERENT
arm from the RHS-position gap above because it is a different AST shape for
the same user intent), a list comprehension as an initializer
(`grad_body_comprehension` — the same final catch-all `grad_body_bad_rhs`'s
chained-binary case reaches, from a different source shape), `coop while`
(`grad_body_coop_loop` — proves the loop fence is keyed on the AST KIND, so
the soft-keyword spellings get no side door), and `parallel for` with a
result binding (`grad_body_parallel_loop` — the only surviving `parallel
for` spelling since gitea #79 slice 2a removed the bare form; also proves a
type-annotated result binding like `out: Array[I64] = parallel for …` is not
mistaken for an ordinary `LET` by `grad_parse_body`'s `is_let` check, since
`parse_let` returns the loop node directly rather than wrapping it).

**Three checklist items turned out to be UNREACHABLE by construction, not
merely untested — confirmed by probing each, not assumed:**
- **`try`/`except`/`finally`/`raise`** were removed from the language
  entirely (docs/lang/error-model.md) — the PARSER refuses the keywords
  outright ("'raise' was removed — errors are values: …"), so `VELO_AST_
  RAISE` can never be constructed by any program this compiler accepts. The
  `VELO_AST_RAISE` arm still present in `typecheck.c`/`compiler.c`/
  `codegen.c`/`codegen_gate.c`'s OTHER exhaustive switches is defensive dead
  code from before the removal, not a live path this census needed to touch.
- **`yield`** is refused by the PARSER outside a generator task ("'yield' is
  only valid inside a generator task"), and a `@grad` task's return type must
  be EXACTLY `float` (`grad_synthesize_one`'s own check) — a generator's
  return annotation is never that bare shape, so the two checks compose to
  make a `@grad` body containing `yield` a parse-time error before this
  transform is ever invoked.
- **"Nested `@grad`" (DEC-T7-6)** needs no fence-level check of its own: there
  is no source syntax that names the SYNTHESIZED `_grad` sibling before it
  exists, so a user cannot write `@grad` above it. Writing `@grad` twice on
  the SAME declaration (`@grad` `@grad` `task f(...)`) is caught by the meta
  layer's existing, attribute-agnostic "duplicate attribute" check
  (`meta.c`), not by anything specific to `@grad`. Calling one task's `_grad`
  sibling from inside another `@grad` body is an ordinary task call, already
  covered by `grad_body_call`'s "may not call another task or method"
  refusal. DEC-T7-6 stays decline-and-record with nothing further to pin.

**The reviewer nit from T7-2 closed: `p.matmul(p)`** (a single tracked name
used as BOTH matmul operands) was FD-verified correct during T7-2's own
development but never given a pinned case. `grad_emit_matmul` accumulates
both transposed-operand contributions into the SAME adjoint via two
SEQUENTIAL `grad_emit_accum_expr` calls, each an ordinary read-current-add-
write statement, so aliasing `a_name == b_name` costs nothing extra: the
second statement's read sees the first statement's write, and the
contributions add correctly with no special-casing needed. Pinned by
`grad_matmul_self_exact` (hand-computed: `p = [[1,2],[3,4]]`, loss `54`,
grad `[[7,11],[9,13]]`) and `grad_matmul_self_fd` (the same non-tidy-value
FD oracle every other kernel gets), both in `test_codegen_grad_autograd`.
`tools/parity.sh` confirms native == VM on the exact case (`54, 7, 11, 9,
13`).

**No emitter or gate CODE changed beyond the two diagnostic fixes above** —
this slice's job was proving the existing fence and emitter are complete and
well-named, and the one place they were not (the two gaps) is now fixed. No
new capability was added to what a `@grad` body may contain.

**Diagnostics quality, beyond the two gaps:** the `VELO_AST_WITH` case's
comment (and now the `VELO_AST_BLOCK` case beside it) documents WHICH
concrete source spelling reaches which arm, since "with" as a user-facing
word names two AST shapes here and getting that pairing wrong is exactly how
the original (harmless-looking) comment drifted from what the code actually
does.

**Tests**: 22 new `grad_*` refusal cases in `tests/lang_cases/meta.velo`,
each registered in `test_meta_grad_refusals` (`tests/unit/test_lang_meta.c`)
on the existing check_case/needle pattern; 2 new value-oracle cases
(`grad_matmul_self_exact`/`_fd`) in `tests/lang_cases/codegen/`,
registered in `test_codegen_grad_autograd`. `tools/check_cases_registered.sh`
confirms every one is named. `tools/parity.sh` run by hand over the new
`p.matmul(p)` shape (native == VM, matches the hand-computed values).

### The #49 Tensor epic — CLOSED

**T1 through T7 are all SHIPPED.** What shipped, in one paragraph per phase:
const-generic dimension parameters (T1); storage-only dtypes with no runtime
tag (T2); the raw, alignment-controlled block plus `Array[T]`/`Array[T, N]`
(T3); `Tensor[T, [dims]]` built on that block, with view/slice/transpose
machinery (T4); compute kernels (`+ - *`, `matmul`, `relu`, `sum`) plus
elementwise fusion, both backends sharing one C core so they cannot disagree
(T5 — **the "cannot disagree" claim had a gap**: the fusion PASS itself was
native-only until the gitea #50 tensor-fp fix taught the VM the identical
detection and a way to run it; see the CORRECTION note in T5's own section
above for the rounding divergence that gap caused); the device story — CBLAS
delegation via `matmul_accel`, the device tag,
auto-detected `VELO_TENSOR_ACCEL` (T6); and reverse-mode automatic
differentiation as a compile-time front-end transform, `@grad` synthesizing a
`_grad` sibling with no runtime tape, ever (T7). Every phase re-censused
before starting, per this document's own opening promise, and every widening
did in fact un-mask the next constraint, exactly as predicted.

**What is explicitly POST-EPIC — recorded here, not built, and not blocking
anything that shipped:**
- **Loops inside a `@grad` body, via compile-time unrolling.** The fence
  refuses `while`/`for` today (T7-1); a bounded, literal-tripcount loop could
  in principle be unrolled into the same straight-line instruction list the
  transform already builds by hand for a fixed body — a real capability
  widening, not a bug fix, and one that would need its own cost-cap
  discipline (`GRAD_MAX_INSTRS`/`GRAD_MAX_ELEMS`'s style) since an unrolled
  loop multiplies the same runaway-emitter risk T7-2's `GRAD_MAX_ELEMS`
  finding already measured once.
- **Graph CSE / DCE / rematerialization.** `grad_mark_needed`'s backward-
  reachability pass is already a minimal form of dead-code elimination for
  the REVERSE sweep; a fuller pass (common-subexpression elimination across
  the forward and reverse instruction lists, or rematerializing a cheap
  forward value instead of keeping it live) becomes an ORDINARY compile pass
  once the graph is compile-time data — there is no runtime tape to
  complicate it — but none of the shipped kernel set's tiny bodies need it
  yet.
- **Cross-task gradients.** DEC-T7-3 confined v1 to one task by construction;
  the crossing question is explicitly tied to T6-5-adjacent territory (a
  tensor learning to cross a task boundary at all) and reopens only if and
  when that lands.
- **Higher-order gradients** (`@grad` of a synthesized `_grad` sibling,
  DEC-T7-6). Structurally conceivable — the sibling's body is itself
  straight-line tensor code — and declined for v1 with no fence-level
  mechanism needed (see T7-4's "unreachable by construction" note above).

## Dynamic shapes above rank 1 *(SHIPPED — gitea #112, classifier slice C2)*

T4's standing sentence was *"a `Tensor[...]` spelling folds every extent to a
compile-time constant, so there is no dynamically-shaped tensor above rank 1 to
widen into; when there is, it will inherit the same per-axis rule."* This is
that day, and the sentence held: the per-axis rule was inherited with no edit,
and the whole slice is a FRONT-END change.

### The rule

> A tensor's **RANK is always static**. Each of its **EXTENTS** is either a
> compile-time constant or a run-time value the descriptor carries. An
> agreement between two extents is a **compile error** where both are constants
> and a **positioned run-time fault** where either is not.

That second sentence is #44's `DEC-4-FAULT-SEAM` applied to shapes, and it is
the same split `tensor_static_index_ok` has always made for an index. The
first sentence is not a conservatism to relax later: a rankless tensor makes
`t[i]` un-typeable — element, or row view? — and the only way to carry the
answer is a run-time tag, which is the boxing this language does not have. So
the rank stays in the type at every spelling, and #119's row views will be
typed against it rather than around it.

Surface (naming.md **R35**): `_` marks one dynamic axis inside a shape list
(`Tensor[F32, [_, _]]`, `Tensor[F32, [_, 3]]`); a bare `Tensor[F32]` IS
`Tensor[F32, [_, _]]`, because `Array[F32]` already owns rank 1; and the
constructor supplies **one run-time extent per `_` axis, in axis order** —
`Tensor[F32](rows, cols)`, which is the classifier dream's own spelling,
unchanged. `Array[F32](n)` is that same rule at rank 1, and both spellings now
read it from one function (`check_block_ctor_extents`) rather than from two
arity rules that would have to agree about the same fact.

### What the fence lift found — and what it did NOT find

The prescribed lift (delete the checker's *"must fold to a compile-time int
constant"* and *"reshape needs a statically shaped source"* refusals, build,
emit) produced a short list, and the short list is the finding:

1. **`reshape` emitted the SENTINEL.** Both backends read a reshape's target
   shape off the call's recorded type, which at a dynamic axis holds `-1`.
   Measured: `velo_cgarray_reshape(..., (int64_t[]){INT64_C(-1), INT64_C(-1)},
   2, ...)` in the emitted C, and a VM fault reading *"reshape needs a
   contiguous source"* for a program whose source was perfectly contiguous.
   Both emitters now read the BRACKET at every axis the checker left dynamic.
2. **`tn()` leaked the sentinel** — `Tensor[F32, [-1, -1]]` in a real
   assignability message. It renders `_` now, and deliberately does not render
   the bare shorthand back, so the rank the shorthand chose is visible.
3. **The elementwise result took the LEFT operand's shape**, so `dyn + fixed`
   produced a dynamic result and the next `t[i, 4]` on it silently lost its
   compile-time bound — for no reason but operand order. The result is the
   per-axis MEET now (`tensor_shape_meet`): a fixed extent on either side is a
   fact the result keeps, and `a + b` types the same as `b + a`.
4. **`@grad`'s refusal named the wrong property.** A bare `Tensor[F32]` has no
   extents in its annotation AST, so the macro reported *"differentiates a
   rank-1 or rank-2 Tensor only; 'w' is neither"* — but the rank is fine and
   the extents are the problem. It now says so and points at #113.

Everything else already worked, at the first build, with no edit:
construction, indexing and its run-time bounds fault, `sum`/`relu`/`matmul`/
`matmul_accel` (the accel arm's leading dimensions were already run-time
arguments), **automatic elementwise fusion**, `transpose`, the gitea #111
crossing (struct field, spawn argument, awaited result), F16/BF16, the
fixed -> dynamic widening, and `len()` reading axis 0 off the descriptor. The
reason is structural rather than lucky: **the run-time descriptor was already
fully dynamic** (`velo_lang_array` / `velo_cgarray` each carry `ndim` and a
`shape[]`), because a rank-1 `Array[T]` has always had a run-time length, and
T4 reserved `VELO_LT_ARRAY_DYNAMIC` at every axis rather than at axis 0 and
wrote every reader as `dims[i] < 0`. The reservation is what made this a
front-end slice.

Fusion deserves its own sentence, because it is the one place a static shape
could plausibly have been baked in: `velo_ast_fuse_node_ok` reads TYPES and
never extents, so it admits a dynamic shape by construction, and what makes
that safe is that the fused loop takes its trip count from the descriptor and
the operands' agreement from `velo_cgtensor_fuse_ok` /
`velo_lang_array_fuse_operand_ok` at run time — exactly as a dynamic
`Array[F32]` pair already did. Pinned bit-for-bit against an unfused reference
computed in the same program (`tensor_dynamic_fused_matches_unfused`).

### The one runtime change

`reshape`'s element-count agreement became a REACHABLE fault. Until a target
extent could be a run-time value, T4's static rule guaranteed the counts
agreed, so a NULL from `velo_lang_array_reshape` could only mean "not
contiguous" and the VM said exactly that. The VM now asks the count question
itself and names it apart; `velo_cgarray_reshape` keeps one fault channel
(the emitted C has one per SITE and no message text) and says so in its doc.

### What is still refused, by name

- **A row view** `t[i]` at a run-time index — gitea #119 (C6), deliberately
  not built here. `t[i]` on a rank-2 tensor is still the rank compile error.
- **Reading a non-zero axis's extent.** `len(t)` is axis 0; the dream reads
  axis 1 as `len(x[0])`, which is #119's row view. No `.shape` accessor was
  added (DEC-T-DYN-3).
- **`slice` on a dynamic source** — its result extent is folded at compile
  time from the source's, so a run-time length has nothing to fold. Pinned
  beside the lifted reshape rule (`tensor_slice_dynamic_source`) so a later
  widening cannot quietly take one for the other.
- ~~**`@grad`** (gitea #113) and **`@elementwise`** (gitea #120) keep their
  literal-extent fences, each refusing by name.~~ BOTH FENCES ARE GONE —
  `@elementwise`'s count at gitea #120 (DEC-TM-15), `@grad`'s extents at
  gitea #173 (DEC-TM-16), each by reading the extent off the argument at
  run time exactly as this section's rule intends. Left struck through
  rather than deleted because the reservation this ruling made — "a fence
  around something the checker ACCEPTS" — is what let both lifts be
  front-end-only.
- **A dynamic tensor narrowing back to a fixed shape.** DEC-49-WIDEN's
  argument is unchanged and is inherited per axis: the way OUT is free
  (`Tensor[F32, [2, 3]]` flows into `Tensor[F32, [_, _]]`), the way IN is
  refused because it needs a check that does not exist.

### DEC-T-DYN-* — for the maintainer

> **RULED 2026-09-12 (user): all three AS IMPLEMENTED** — rank static at every spelling; a bare `Tensor[T]` means rank 2; no `.shape` accessor until #119's row views.

- **DEC-T-DYN-1 — the rank is static at every spelling.** Implemented as
  described. The alternative — a rankless `Tensor[T]` whose rank rides the
  descriptor — is what the dream's listings read like on a first pass, and it
  is refused above on typeability grounds, not on effort.
- **DEC-T-DYN-2 — a bare `Tensor[T]` means rank 2.** Implemented. The
  alternative is to refuse the bare spelling and require `Tensor[T, [_, _]]`
  everywhere, which costs the dream a spelling change in ~20 places and buys
  explicitness the `tn()` mitigation already provides. Reversible: it is one
  arm in `tensor_from_bracket`.
- **DEC-T-DYN-3 — no `.shape` accessor in this slice.** `len(t)` reads axis 0
  and every other axis waits for #119's row views, which is how the dream
  itself reads them (`len(x[0])`). A `t.extent(k)` or a `.shape` tuple is a
  new public spelling with its own R-entry and its own backend arms; it was
  not needed to unblock C2 and is better weighed against #119 than before it.

## Division and the broadcast scalar *(SHIPPED — gitea #116, classifier slice C3)*

T5 shipped `+ - *` on two tensors of one type and deferred everything else
"for its own reason rather than for lack of time". Two of those reasons came
due together, because the classifier dream writes `w - lr * g` and
`sum(...) / n` in the same five lines: **elementwise `/`**, and **a tensor
mixed with ONE SCALAR** in either operand order.

### The rule

**`/` is an elementwise operator like the other three, with two differences**,
each inherited from a fact the language already held rather than invented here:

1. **It is defined for FLOAT storage formats only.** velo's `/` is TRUE
   division, whose result is always a `float` (`check_binary`'s own `/` arm
   returns `TY_FLOAT` for two ints), and tensor arithmetic does not PROMOTE a
   storage format (T5's own deferral list). An `I32 / I32` would therefore
   have to either change the result's dtype or silently mean FLOOR division —
   one operator with two meanings, which is what the language spends its
   static typing to avoid. It is a compile error naming the fix
   (`tensor_div_dtype_ok`, one predicate read by the tensor-tensor and the
   tensor-scalar arm).
2. **A ZERO DIVISOR IS A FAULT, not an infinity** — `VELO_TENSOR_KERN_DIVZERO`
   from the kernel, raised by both backends with the code and the wording the
   SCALAR operator already uses (*"division by zero"*, `VELO_ERROR_LANG_RUNTIME`,
   positioned at the statement). Everything else about division is IEEE: an
   overflowing quotient is an infinity like any other, and whether a non-finite
   RESULT may be stored is the numerical guard's existing question, unchanged.

**A tensor and a NUMBER mix, in both operand orders, for all four operators.**
The result is the tensor's type (dynamic extents ride along untouched — a
scalar has no shape to disagree about). Two rules ride with it:

- **The scalar is NOT narrowed to the storage format.** It participates as the
  `double` the program's `float` already is, and the single narrowing stays the
  store. Pre-narrowing `0.1` to `F16` and widening it back would be a second
  rounding point, and would make `t * 0.1` disagree with the fused spelling of
  the same chain — the divergence class gitea #50's tensor-fp fix exists to
  close. MEASURED discriminator, pinned in three places: `3.0 * 0.1` in `F16`
  is `0.300048828125` one-rounded and `0.2998046875` pre-narrowed.
- **The CLASSES must match.** An `int` scalar against a float tensor converts
  exactly; a `float` scalar against an INTEGER-format tensor is a compile
  error, because storing it would need a silent truncation the language does
  not do anywhere else.

**Row/column broadcasting is OUT** — **SUPERSEDED FOR THE SINGLETON CASE by
DEC-T-BCAST (gitea #174), below; still true for everything else.** What C3
recorded was this: a rank-1 stretched across a rank-2 changes the agreement
rule from "same shape" to a per-axis stretch rule and gives the kernels a
second index mapping, and the dream could reach its answer with scalar
broadcast and explicit `matmul`, so it was refused by name rather than
overlooked. #174 took the per-axis stretch rule deliberately and paid for the
second index mapping with a stride of 0; RANK PROMOTION — the rank-1 half of
this paragraph — stays refused, and `[k]` against `[n, k]` with it.

### DEC-T-DIV-* — for the maintainer

> **RULED 2026-09-12 (user): all three AS IMPLEMENTED**, with one addition to
> DEC-T-DIV-1's record. **The hardware view leans the other way, on purpose:**
> GPUs have no floating-point traps (CUDA/ROCm/Metal/Vulkan compute are plain
> IEEE — `x/0` is `inf`, `0/0` is `nan`, nothing stops), so every framework
> follows suit (PyTorch/JAX/TF silent; NumPy warns by default; JAX's NaN/Inf
> checks are opt-in debug flags because each costs a device sync; mixed
> precision EXPECTS overflow and checks `isfinite` once per step at the loss).
> A future accelerated arm honours this fault by writing a device flag and
> reading it at the KERNEL boundary — one sync per fused kernel, never per
> element — so the fault does not block delegation, it prices it. The
> compatibility direction still favours faulting now: disarming a check later
> is additive, turning a silent `inf` into a fault after programs depend on it
> is not. **The escape hatch is an `@` DECORATOR** (its own item, gitea #136):
> a task decorated to opt into IEEE per-element semantics for tensor division
> — `inf`/`nan` results, the numerical guard as the only check — so a program
> that wants framework behaviour says so where it wants it, and the default
> stays the checked one.

- **DEC-T-DIV-1 — a zero divisor FAULTS.** The slice brief proposed the other
  answer (IEEE ±Inf/NaN per element, with only the numerical guard checking
  it), on the premise that the guard's overflow posture should decide. A probe
  settled it the other way: `1.0 / 0.0` on two velo `float`s is a RUNTIME FAULT
  today, on both backends (`velo_cgdiv_f`, cgrt.h; `VELO_OP_DIV_FLOAT`, vm.c) —
  which is exactly what T5's own deferral note said ("velo's scalar `/` is a
  checked fault"). The IEEE answer was implemented in the fence-lift copy and
  works (`a / b` over an `F32` pair printed `inf` and `-nan`, parity-clean), so
  this is a choice and not a limitation. It went the conservative way for three
  reasons: one operator must not mean two things depending on whether its
  operands happen to be tensors; relaxing a fault later is a compatible change
  while tightening a silent `inf` into a fault is not; and the fault is FREE to
  keep consistent across the fused and unfused arms, where the guard's
  intermediates are not (below).
- **DEC-T-DIV-2 — `/` is float-dtype only.** The alternative is floor
  division for integer formats, which is `//`'s meaning under `/`'s spelling.
  Refused above. Promotion (an `I32 / I32` yielding an `F32` tensor) is the
  other alternative and is T5's still-deferred dtype-promotion question, not
  this slice's to answer.
- **DEC-T-DIV-3 — the scalar keeps full precision.** The alternative
  (narrowing the scalar to the tensor's dtype first) is what a "widen the
  scalar to the tensor's dtype" reading of broadcasting would do; it is a
  second rounding point and it is measurable in `F16`/`BF16`. Refused.

### Why division may be checked inside the fused loop where the guard may not

T5 REFUSED checking each intermediate inside the fused loop, and the reason was
precise: it changes WHICH non-finite value is found first, and NaN and Inf are
two different reports, so a chain whose product is a NaN at element 3 and whose
sum is an Inf at element 0 would report differently on the two arms.

**Division has ONE code and ONE message.** Interleaving therefore changes which
ELEMENT is refused and nothing a program can observe — the position is the
STATEMENT on both arms (T2b's granularity), the code is the same, the text is
the same, and the result block is discarded either way. So the fused loop
carries a zero-divisor flag (`velo_tensor_div_f`'s out-parameter, read after
the element and broken on) and the unfused kernel carries the same check, and
the two arms agree.

**This was not optional.** `velo_ast_tensor_binop` is the ONE token->kernel map
and BOTH backends' fusion detection reads it, so adding a `/` row enrolled
division in fusion on both sides at once. Without the flag, a fused `a / b + c`
would answer an infinity where the unfused chain faults — and WHICH arm runs is
decided at run time by the numerical guard and by contiguity. That is a silent
divergence for the identical program, the costliest defect class here.

### What the fence lift found

Per CLAUDE.md, the checker's two refusals were deleted in a throwaway copy
(`tools/scratch_copy.sh -p c3-fencelift`) before any design work. Three
findings, two of which changed the plan:

1. **`/` on two tensors needed only THREE lines to work end to end** — the
   `VELO_TOK_SLASH` row in `velo_ast_tensor_binop`, the `DIV` member of
   `velo_tensor_op_t`, and its arm in the scalar rule. The gate, the emitter,
   the VM compiler, the VM's opcode and BOTH fusion paths picked it up from
   that one map with no edit at all. Measured: an `F16 a / b + c` chain fused
   on both backends and agreed bit-for-bit (`0.83349609375`) on the FIRST
   build. That is the one-copy discipline paying out — and it is also what
   makes the fused-division fault above mandatory rather than a nicety, which
   is the finding reasoning alone would have missed.
2. **Tensor-scalar needed a genuinely new path on every layer**, and every
   fence was TOTAL — no crash, no silent wrong answer. The VM's
   `VELO_OP_TENSOR_BINOP` arm refuses a non-Array operand by construction
   (*"internal: a tensor kernel got a non-Array operand"*), and natively the
   emitted C simply does not compile (`incompatible type for argument 5 of
   'velo_cgtensor_binop'`, exit 4 from `parity.sh`) because the helper takes
   two `velo_cgarray *`. So the work was the kernels and the operand-order
   plumbing, not the gate.
3. **An integer `/` with a stubbed scalar rule answered `0` silently.** That
   is what made the dtype refusal a hard compile error rather than a "nobody
   writes that" comment.

### The shape of the change

| Layer | What it grew |
|---|---|
| `tensorkern.h` | `VELO_TENSOR_OP_DIV`; `VELO_TENSOR_KERN_DIVZERO`; `velo_tensor_div_f` (the ONE division rule, with the zero-divisor out-parameter); `velo_tensor_binop_sf` / `_si` (the broadcast kernels, `s_right` carrying the operand order) |
| `ast.{h,c}` | the `SLASH` row in the one op map; `velo_ast_fuse_scalar_leaf_ok` (the named predicate for a scalar leaf, read by the detection AND the collector); `velo_ast_fuse_collect_scalars` |
| `typecheck.c` | `tensor_div_dtype_ok` + `check_tensor_scalar`, both called from the one `check_tensor_binary` |
| `fuse.h` / `bytecode.h` | `VELO_FUSE_STEP_SCALAR`, the recipe's `nscalars`, and `VELO_OP_TENSOR_BINOP_SCALAR` (`arg` = `(op << 1) \| scalar_is_right`) |
| `compiler.c` / `vm.c` / `array.c` | the mixed binary arm (with the `I2F` that widens an int scalar in a float chain, so the evaluator never reads a value TAG); the scalars pushed BELOW the tensor leaves so `FUSE_TEST`'s peek still sees only blocks; `velo_lang_array_binop_scalar` |
| `codegen.c` / `codegen_gate.c` / `cgarray.h` | the mixed gate and emitter arms; `fuse_scalar_expr`'s scalar-leaf and `/` arms; `fuse_chain_divides` (so a chain that does not divide emits byte-identical C to before); `velo_cgtensor_binop_sf` / `_si` |

There is **no delegation seam** for either addition: CBLAS has no elementwise
division, and `?scal` is a scalar MULTIPLY only, so three of the four broadcast
operators would have no arm and the fourth would buy an in-place copy. The
elementwise seam stays `velo_tensor_accel_binop`'s ADD/SUB, whose own
`op != ADD && op != SUB` guard already refuses `DIV` with no edit.

## Singleton-axis broadcasting *(SHIPPED — gitea #174, DEC-T-BCAST)*

C3 admitted a broadcast SCALAR and refused everything else by name (the
paragraph just above). What that left unwritable is the one shape every model
in this epic's own dream listings needs: a BIAS. `x.matmul(w)` is `[n, 1]`,
the bias is `[1, 1]`, and `z + b` was a compile error — so
`examples/classifier_train.velo` shipped a scalar `float` bias instead, which
a `@grad` body never differentiates (DEC-TM-14), which meant the bias stayed
at its initial zero for the whole training run. That was D-CT8, and this
slice is what closes it.

### The rule

**For `+ - * /` on two tensors, an operand axis whose extent is exactly 1 —
literal or run-time — stretches to the other operand's extent on that axis.**

Nothing else:

- **No rank promotion.** The ranks must already match; `[k]` against `[n, k]`
  is the same rank error it always was.
- **No general broadcasting.** Only a 1 stretches. `[3, k]` against `[2, k]`
  has no answer.
- **BOTH AXES MAY STRETCH**, and that is not a second rule — it is the first
  one applied twice. `[1, k] + [k, 1]` is `[k, k]`, the outer-product shape.
  Recorded explicitly because it looks like a bigger claim than it is.
- **Rank 1 stretches too**, for the same reason: `[1] * [n]` is `[n]`. The
  rule is per AXIS and the kernels are rank-generic, so refusing it at rank 1
  alone would have been the special case, not the general one.

**A statically visible mismatch is a compile error** — both extents literal,
neither 1, unequal — and the message now names both ways out:

```
elementwise arithmetic needs the same shape on both sides, or an extent of
1 to broadcast; Tensor[F32, [1, 3]] and Tensor[F32, [2, 4]] disagree on
axis 1
```

**A run-time mismatch is a positioned fault on both backends**, the C2/C5
pattern unchanged: the compile error where the compiler can see the
violation, the fault where it cannot (#44's DEC-4-FAULT-SEAM).

**Dtype and accumulation follow the existing elementwise rule** — both
operands widen exactly to binary64 on load, the result narrows ONCE at the
store — because a stretched axis is a different ADDRESS, not a different
load. C3's scalar-broadcast path is the template.

**ONE CELL OF THE RESULT-SHAPE RULE IS NEW AND WORTH READING**: `_` against a
literal `1`. Before #174 the meet took the literal, because a run-time extent
that was not 1 was a fault. Now the 1 is what stretches, so the run-time
extent is the answer and the result is DYNAMIC. `_` against a literal k > 1
still takes k (either they agree or the `_` is 1 and stretches). A dimension
VARIABLE (T4b) is a static extent for this rule, exactly as it was for the
equality it replaces.

### Natively, the stretch is a stride-0 view

No copy, ever. `velo_tensor_ref_stretch` (tensorkern.h) describes an operand
AS IF it had the result's shape, with a stride of 0 on every axis it
stretches — which is precisely what "this extent-1 axis repeats" means, since
a stride of 0 makes every position on that axis read the same element. It
rides C6's existing view machinery: a ref already carries `shape`/`strides`/
`off`, and `velo_tensor_lin` already unravels a flat index against the shape
and dots it with the strides.

Three properties of that spelling are load-bearing and each was chosen rather
than fallen into:

- **It SUBSUMES the old agreement test rather than sitting beside it.** An
  axis whose extents are EQUAL keeps its own stride, so a same-shape operand
  comes back bit-for-bit the ref it went in as — contiguity included. Every
  program written before #174 therefore walks exactly the refs it always did,
  which is why no pinned number in the suite moved.
- **A stretched ref is never contiguous**, so `velo_tensor_accel_binop`
  declines it and the pure core runs. `velo_tensor_contiguous` skips only
  extent-1 axes, and a stretched axis carries the OTHER operand's extent; the
  CBLAS arm's own `velo_tensor_ref_contiguous` precondition does the rest,
  with no edit to tensoraccel.c at all.
- **The FUSED path declines a broadcasting chain on both backends.**
  `velo_cgtensor_fuse_ok` / `velo_lang_array_fuse_ok` compare extents for
  EQUALITY, so a chain with a stretch runs the unfused kernels — identically
  on both sides, which makes it a performance note rather than a divergence.
  (A fused loop walks ONE flat index; a stride-0 operand is exactly what that
  index cannot describe.)

### What the fence lift found — and what it did NOT find

The fence was lifted in a `tools/scratch_copy.sh` copy before any emitter
work: the checker's per-axis equality test was relaxed to admit a 1 and
`[4,1] + [1,1]`, `[n,k] + [1,k]`, `[n,k] * [n,1]` and `[1,k] + [k,1]` were
run through both backends unchanged.

**What it did NOT find is the useful half.** There was no wrong answer and no
out-of-bounds read: both backends reported the same POSITIONED fault
(*"runtime error: tensor shapes disagree"*), `tools/parity.sh` agreed on it,
and nothing was read past the end of a block. `velo_tensor_ref_agrees` had
always tested the shapes on every elementwise call, so the kernel refused
before touching memory. The work was therefore a STRETCH, not a bounds fix.

**What it did find is the RESULT BLOCK'S SHAPE, which is not in the kernel at
all.** Both wrappers minted the result from the LEFT operand's shape
(`array_like(pool, a)` in array.c, `velo__a->velo__shape` in cgarray.h). With
only a stride-0 walk added, `row + a` — a `[1, 3]` against a `[2, 3]` — would
have allocated a 3-element block, and the checker types that expression
`[2, 3]`: six elements written into three. That is the memory bug this
feature could have shipped, and it is why `velo_tensor_bcast_shape` lives in
tensorkern.h beside the kernel and is called by BOTH wrappers rather than
being spelled twice. Two other things needed nothing (the accelerator and the
fusion gates, above), and finding that out cost one build.

### The shape of the change

Four files carry the rule, and each has exactly one copy of its half:

- **`include/velo/lang/tensorkern.h`** — `velo_tensor_bcast_shape` (the
  result shape) and `velo_tensor_ref_stretch` (the stride-0 view), plus the
  three lines in `velo_tensor_binop` that replace the old agreement test.
- **`src/velo/lang/array.c`** and **`include/velo/lang/cgarray.h`** — each
  wrapper allocates the result with `velo_tensor_bcast_shape` instead of the
  left operand's shape, and refuses a pair that has none (there is no shape
  to allocate with, so it cannot be left to the kernel).
- **`src/velo/lang/typecheck.c`** — `tensor_bcast_axis`, which holds the
  #112 MEET and the #174 STRETCH in one function so the two cannot drift
  apart, and which replaces `tensor_shape_meet` outright.

### Under `@grad`, the adjoint of a stretched operand is a SUM

The full account is in `docs/tensor-macro-design.md`; the rule is that the
adjoint of an operand that stretched on an axis is the SUM over that axis —
the bias gradient `gb = sum(g, axis=0)`. `autograd.velo` decides per axis
from the ADJOINT's own extent (an extent of 1 may have stretched, and
reducing it is correct either way since a reduction over one element is the
identity), statically where the annotation fixed it and with a run-time
`len(...) == 1` test where it left it `_`.

### The pins

Every pin is ABSOLUTE as well as differential, which this feature had no
choice about: both backends run ONE kernel, so a codegen-parity case is blind
by construction to a wrong answer they share (tensorkern.h's own header, and
the measurement recorded on `assert_codegen_value`).

- `tensor_bcast_ops_exact` — hand-computed F32-exact values, all four
  operators, both operand orders, all three rank-2 stretch shapes.
- `tensor_bcast_outer_and_rank1_exact` — the both-axes `[k, k]` shape and the
  rank-1 stretch.
- `tensor_bcast_dynamic_cross_oracle` — the same sweep at RUN-TIME extents,
  bit-for-bit against a reference that materializes the stretched operand
  with an explicit velo loop.
- `tensor_bcast_dtypes_exact` — F32/F64/F16/BF16/I32, at values exact even in
  BF16's 8 mantissa bits.
- `tensor_bcast_view_operand_exact` — a stretched operand that is a run-time
  row range or a transposed view, so the stretch composes with strides the
  operand already had.
- `tensor_bcast_dynamic_mismatch_faults` — the run-time refusal, positioned
  identically on both backends (`assert_fault_position`), with an unequal
  axis deliberately paired WITH a stretching one.
- `tensor_op_shape_mismatch` / `tensor_bcast_one_axis_stretch_other_refused`
  (typecheck.velo) — the compile error and its new wording, and the guard
  that stretching on one axis excuses nothing on another.
- `grad_bcast_exact`, `grad_bcast_cross_oracle`,
  `grad_bcast_logreg_dream_fd`, `grad_bcast_mlp_dream_fd` — `@grad`'s half,
  including section 1.4's own `logistic_loss`/`mlp_loss` with the dream's
  tensor bias.

### Teeth

Both PLANTED and RUN, not argued:

1. **Revert the checker rule.** `tools/teeth_run.sh -t velo -r <probe>
   src/velo/lang/typecheck.c` (the file reverted to HEAD inside the copy, the
   kernel and the cases left as they are): an admitted `[2, 3] + [1, 3]`
   comes back with the OLD message and exit 1 —

   ```
   error: elementwise arithmetic needs the same shape on both sides;
   Tensor[F32, [2, 3]] and Tensor[F32, [1, 3]] disagree on axis 0
   ```

2. **Neuter only the kernel stride**, in a `tools/scratch_copy.sh` copy (a
   partial edit, so not a whole-file revert `teeth_run.sh` could do):
   `velo_tensor_ref_stretch` keeps the source's own stride on a stretched
   axis instead of writing 0 — the "forgot to zero it" bug. The absolute pins
   come back WRONG, in bounds-looking numbers:
   `tensor_bcast_outer_and_rank1_exact` returns **62** instead of 1 (every
   one of its five sub-checks), `tensor_bcast_view_operand_exact` **14**,
   `grad_bcast_cross_oracle` **50**; the cases that divide fault instead
   (the stretched divisor reads a zero off the end of its block).

   **AND `tools/parity.sh` REPORTS CLEAN ON IT** — MEASURED on the neutered
   build: *"PARITY ok (both '62', rc=0)"*. The two backends produce the
   identical wrong answer, because they run the identical kernel. That is
   the whole argument for the absolute pins in one line, and it is why
   every case in this slice carries a hand-computed value or a second velo
   implementation rather than a diff between the backends.

## Run-time views: row views and mini-batches *(SHIPPED — gitea #119, classifier slice C6)*

T4 shipped three views and made all three fold at compile time: `reshape`'s
extents, `transpose`'s permutation and `slice`'s range are all compile-time
brackets, so every view's SHAPE was a static fact. C2 then made an EXTENT a
run-time fact and left two things named as this slice's: *"a row view `t[i]` at
a run-time index"* and *"reading a non-zero axis's extent"*. They are the same
item, and this is it.

### The rule

> **A subscript on an `Array`/`Tensor` with FEWER indices than the rank is a
> VIEW, not an element.** `k` indices on a rank-`n` tensor (`k < n`) name a
> position on the LEADING axes and yield a view of rank `n - k` over the axes
> that remain, at `offset += Σ idx[a] * strides[a]`. The remaining extents and
> STRIDES are inherited verbatim. Equal arity is the element access it always
> was; more than the rank is the compile error it always was.
>
> **`t[lo:hi]` is the run-time ROW RANGE** — `t.slice[lo, hi]()`'s twin for
> bounds the compiler cannot fold. Rank-preserving, axis 0 DYNAMIC (C2's `_`),
> every other axis inherited, the range refused by `velo_tensor_slice_ok`
> exactly as the bracketed spelling's constants are.
>
> Both are VIEWS in T4's sense: they ALIAS, they COMPOSE, and a region crossing
> MATERIALIZES them (gitea #111). A partial index is a READ only.

Three properties of that rule are load-bearing and each is a decision:

**THE INDEX RULE IS THE ELEMENT ACCESS'S, BECAUSE IT IS THE SAME FUNCTION.**
`velo_lang_array_row` and `velo_cgarray_row` both compute the offset with
`velo_tensor_offset` — the ONE index rule T4 established — over the first `k`
axes. So a negative row index counts from the end of axis 0 with no second
convention, an out-of-range one is refused at the same bound, and **`t[i][j]`
is in range exactly when `t[i, j]` is**, on both backends, with nothing to
drift.

**A ROW OF A ROW-MAJOR BASE IS CONTIGUOUS, AND NOTHING HAD TO BE TOLD SO.**
Inheriting shape and stride *together* is what makes that fall out: a row is
`shape [cols], strides [1]`, which `velo_tensor_contiguous` already answers
yes to, so automatic fusion admits it (`velo_cgtensor_fuse_ok` /
`velo_lang_array_fuse_ok`, unchanged) and a row RANGE has `strides[1] == 1`
with `strides[0]` the full row — exactly the leading-dimension form
`accel_gemm_ld` takes, whose own comment already named `t.slice[lo, hi]()` as
the case it was written for. A row of a TRANSPOSED base is strided and simply
takes the pure core's path, which every kernel already has.

**THE CROSSING RULE IS C1's, UNCHANGED.** A view borrows a block owned by a
region that is about to end, so `velo_lang_array_copy` / `velo_cgarray_copy`
compact it into a fresh base — and they compact the VIEW's own shape, which is
what makes a crossed row a rank-1 block rather than the base's rank-2 one.
Nothing about the lifetime story is new; what is new is that a row view is a
thing that can reach it, so both crossing cases are pinned
(`tensor_row_view_crosses_spawn`, `tensor_row_range_dynamic_and_crosses`).

### What the fence lift found

The prescribed lift — let the checker hand back a view type for a partial
index and for a SLICE of an array, build, emit — produced one finding repeated
seven times and four safe refusals:

1. **THE NATIVE GATE ADMITS A PARTIAL TENSOR INDEX, and always did.** Its
   `CT_ARRAY` arm gates every index EXPRESSION and then says outright that
   *"The RANK itself is the checker's — it is a compile error there, so
   nothing that reaches here disagrees with the type."* With the fence down
   that sentence stopped being true and the emitter lowered an ELEMENT read
   for a subscript whose recorded type was an array: seven of nine probes
   emitted `velo_cgarray_get_f64(x, VELO_DTYPE_F32, (int64_t[]){k}, 1,
   velo__err)` into a `velo_cgarray *` binding, and `tools/parity.sh` returned
   **exit 4** with *"incompatible types when assigning to type 'velo_cgarray
   *' from type 'double'"*. It is the gate/emitter drift CLAUDE.md warns
   about, in the one variant that is loud: the accessor returns a scalar into
   a typed destination, so the generated C refuses to compile instead of
   walking into uninitialised state. `len(x[0])` is the same defect one level
   up — `->velo__shape[0]` applied to a `double`.
2. **THE VM DOES NOT CRASH, it answers wrongly.** `VELO_OP_INDEX` /
   `velo_lang_array_get` refuse an arity that is not the rank *inside*
   `velo_tensor_offset` and report *"index out of range"* — a wrong message
   for a correct program, never an out-of-bounds read.
3. **`t[lo:hi]` was safe on both sides.** The gate's SLICE arm requires
   `CT_STRING`/`CT_LIST_I64`, so the statement DECLINED
   (`codegen_gate.c:5681`); `VELO_OP_SLICE` reported *"indexing requires an
   Array, list, tuple, range, string, or dict"*, and a kernel over the result
   reported *"internal: a tensor kernel got a non-Array operand"*.
4. **Three things needed no code at all**, which is the other half of the
   finding. The ASSIGNMENT TARGET already refused a partial index with the
   right message (`Tensor[F32, [2, 2]] has rank 2, so it takes 2 indices, got
   1`) on both backends, so keeping that refusal was a decision rather than an
   edit. `x[k][j] = v` worked the moment the read arm produced a view, because
   the write arm evaluates its base as an ordinary expression. And a row view
   as a spawn argument and as a list element went straight through C1's
   existing `type_crosses_by_aligned_copy` machinery.

### The shape of the change

Entirely front-end plus two runtime view constructors; no kernel, no fusion
predicate and no accel arm was touched.

- **Checker** — `tensor_static_index_ok`'s rank test became an UPPER bound and
  reports which of the two a subscript is through an out-parameter; the read
  arm turns a partial index into `tensor_view_drop_axes`'s type; the write arm
  passes NULL and keeps the equality. The `VELO_AST_SLICE` arm gained an
  `TY_ARRAY` branch.
- **Two NAMED PREDICATES** in ast.h — `velo_ast_tensor_index_is_view` and
  `velo_ast_tensor_slice_is_rows`. Both read the CHECKER'S DECISION (the
  node's own recorded type) rather than recomputing arity against rank, so
  there is no second copy of the rank rule for a backend to disagree with —
  the same discipline `velo_ast_fuse_node_ok` follows. Four kinds of reader
  each: `compiler.c`, `codegen_gate.c`, `codegen.c`, and (for the slice)
  `node_has_fallible`, because a tensor row range FAULTS where a step-less
  string/list slice is clamped and never does.
- **VM** — one new op, `VELO_OP_TENSOR_ROW` (the row range rides the existing
  `VELO_OP_TENSOR_SLICE`, whose `lo`/`hi` were always stack operands; only the
  bracketed spelling's bounds were constants).
- **Runtime** — `velo_lang_array_row` (array.c) and `velo_cgarray_row`
  (cgarray.h), the two halves of one offset rule.

### What is still refused, by name

- **A partial index as an ASSIGNMENT TARGET.** `t[i] = row` keeps T4's rank
  equality: a whole-row store has no consumer and no obvious meaning (copy the
  elements, or rebind the view?). A write through the row is `t[i][j] = v`.
- **An omitted bound** (`t[:k]`, `t[k:]`) and **a step** (`t[lo:hi:2]`), each
  with its own message naming `t.slice[lo, hi, step]()` — see DEC-T-VIEW-3.
- **`@grad` and `@elementwise`**, whose literal-extent fences stood when this
  was written and are now BOTH LIFTED (gitea #120 / gitea #173, DEC-TM-15 /
  DEC-TM-16) — each by reading the extent off the argument at run time. What
  is STILL refused under `@grad` is narrower and is about the OP SET rather
  than the shape: a ROW VIEW or a row RANGE inside a differentiated body has
  no VJP, and gitea #119 made both spellings legal velo, so each is a fence
  around something the checker ACCEPTS rather than around something it
  already refused — the shape gitea #116 recorded for `/` and the broadcast
  scalar. Pinned by name: `grad_body_row_view` lands on the tensor-index
  classifier's *"must be a tracked rank-1 Tensor"*, `grad_body_row_range` on
  the catch-all *"must be initialized from a single named operation"*.
- **`slice`'s static-source rule** (`tensor_slice_dynamic_source`) is
  unchanged: the bracketed spelling folds its result extent, so a run-time
  source length still has nothing to fold. `t[lo:hi]` is the spelling that
  does not need to.

One pin was RETIRED rather than kept: `tensor_index_rank_mismatch` pinned
T4's *"a partial index is a compile error rather than a row view"*, which is
precisely the rule this slice replaces. Its too-MANY twin
(`tensor_index_rank_too_many`) and the assignment-target one
(`tensor_assign_rank_mismatch`) both stay, and each says in its own docstring
what survives.

### DEC-T-VIEW-* — for the maintainer

> **RULED 2026-09-12 (user): all six AS IMPLEMENTED** — a partial index is a view at every rank; `t[lo:hi]` views while list/str slices copy; two bounds and no step; axis 0 always dynamic; a non-contiguous base admitted; still no `.shape` accessor.

- **DEC-T-VIEW-1 — a partial index is a VIEW at every rank, not a ROW special
  case.** `k` of `n` indices, one rule. The alternative is to admit only
  `k == n - 1` ("a row"), which is what the dream's own spelling needs and
  nothing more. Rejected on the grounds T4's `transpose()` already states for
  itself: the general rule says what the special case would say, and a special
  case would be a second rule. It costs one loop bound. `tensor_row_view_rank3`
  is where the two would first disagree.
- **DEC-T-VIEW-2 — `t[lo:hi]` VIEWS while `xs[lo:hi]` and `s[lo:hi]` COPY.**
  The same syntax means different things on different receivers, which is
  worth stating out loud. It is not a second rule so much as the absence of
  one: aliasing is the `Array`/`Tensor` type's whole design (T4's *"ALIASING
  IS THE DESIGN"*, and the reason a tensor may not be a struct field or a #44
  refinement's base), while a list and a string have no view concept at all —
  there is no descriptor for one to be. The discriminator is the receiver's
  STATIC type, so nothing is ambiguous at any site. The alternative — making
  `t[lo:hi]` copy, for consistency with the containers — would make a
  mini-batch loop allocate the whole training set once per batch and would put
  velo's `[a:b]` at odds with every numeric library its users come from.
- **DEC-T-VIEW-3 — `t[lo:hi]` takes exactly two bounds and no step.** An
  omitted bound and a step are each refused BY NAME. The step is the one with
  an argument behind it: a tensor slice's step is a compile-time constant at
  the bracketed spelling (DEC-65-2/3/4) *because that spelling's result extent
  had to fold*, and admitting a run-time step here would give one operation two
  rules about the same argument. That reason EVAPORATES for a row range, whose
  axis 0 is dynamic anyway, so this is a conservatism and not a wall — widening
  it is passing the step through instead of `INT64_C(1)` at two emitters, and
  both runtime helpers already take and defensively check one. An omitted bound
  is refused for a thinner reason: the list/str slice defaults one because it
  CLAMPS, a row range FAULTS, and no consumer has asked.
- **DEC-T-VIEW-4 — `t[lo:hi]`'s axis 0 is ALWAYS dynamic, even where both
  bounds fold.** One rule rather than a folding arm beside a run-time one, and
  C2's `_` extent is the honest answer either way. The cost is that
  `t[0:4].matmul(w)`'s row count is checked at run time where
  `t.slice[0, 4]().matmul(w)`'s is checked at compile time; the bracketed
  spelling remains the one to reach for when the bounds are constants, and it
  is unchanged.
- **DEC-T-VIEW-5 — a row RANGE of a NON-CONTIGUOUS base is ADMITTED, not
  refused.** The slice ladder's C6 entry raised refuse-by-name as an option;
  the verification says there is nothing to refuse. `lo` moves the OFFSET and
  never the strides, so the range of a transposed view stays transposed, every
  kernel takes the pure core's strided path, and the accel gemm's own
  leading-dimension guard declines it and falls back — all of which the
  BRACKETED `slice[lo, hi]()` has done since T4 for exactly this base.
  Refusing it here would have given one operation two rules and regressed the
  run-time spelling below the compile-time one. `tensor_row_range_of_transpose`
  and `tensor_row_view_of_transpose` pin the values.
- **DEC-T-VIEW-6 — DEC-T-DYN-3 stays ruled as it was: no `.shape` accessor,
  and none is needed.** It was deferred explicitly *to be weighed WITH* row
  views, and the weighing says the row view already answers the question that
  motivated it: the dream reads axis 1 as `len(x[0])`, which now works, and
  reads no other axis anywhere. A `t.extent(k)` or `.shape` tuple would be a
  new public spelling with its own R-entry and its own backend arms, bought
  for no consumer. It stays available if one appears — at rank 3 and above,
  `len(t[0][0])` walks two descriptors to read what one accessor would.

## The four transcendental kernels *(SHIPPED — gitea #117, classifier slice C4)*

T5 shipped three named kernels (`matmul`/`relu`/`sum`) and left the rest —
`exp`, `log`, `sigmoid`, `tanh` — as "runtime absent" (README §Tensor,
docs/classifier-app-design.md's D12). The classifier dream's own loss
function (`zb.sigmoid()`, `p.log()`, `q.log()`) needs exactly these four, and
`@elementwise`'s own `elementwise_sigmoid_parity` case had already proven the
numerics reach `math.exp` from a fused loop — this slice makes that a real
kernel instead of a macro a caller writes by hand each time.

### The rule

**Four new methods, exact mirrors of `relu()` in every structural way**: a
bare, zero-argument call on an array receiver, returning a NEW tensor of the
receiver's own shape and dtype, elementwise, joining the automatic fusion set
the same way `relu()`'s tail does. The one difference from `relu` is dtype
admission:

- **FLOAT-CLASS ONLY.** The same refusal `/` already has (`tensor_div_dtype_ok`,
  reused in spirit as `check_tensor_kernel`'s own float-class check): a tensor
  arithmetic rule never promotes a storage format, and there is no meaningful
  integer `exp`/`log`/`sigmoid`/`tanh` to fall back on. `relu` has both a
  float and an integer arm; these four have only the float one.
- **`exp`/`log`/`tanh` call the SAME libm entry points velo's SCALAR
  `math.exp`/`math.log`/`math.tanh` are `@native`-bound to** — `exp`, `log`
  and `tanh` on a `double`, never the `f`-suffixed single-precision forms —
  so a tensor element and a scalar computed from the same bits can never
  disagree (`tensor_unaryfn_matches_scalar_math` pins the agreement on both
  backends). Every element is computed in binary64 regardless of the storage
  format — F16/BF16 load to F64, compute, store back narrowing exactly once —
  the same "widen, compute, narrow at the store" contract every kernel here
  already follows.
- **`log(0.0)` is `-inf` and `log(negative)` is `nan`, PER IEEE, WITH NO
  FAULT** — unlike `/`'s zero-divisor fault (DEC-T-DIV-1). velo's scalar
  `math.log` already documents this verbatim (`"the natural logarithm of x:
  -inf at 0.0, nan for x < 0.0"`, `src/velo/lang/stdlib/math.velo`), so the
  tensor kernel following suit is the one function meaning one thing rather
  than the language inventing a second answer for the tensor case. The
  numerical guard (trap.h) still runs on the STORE exactly as it does for
  every other kernel: disarmed, both values store cleanly; armed, they report
  `VELO_TENSOR_KERN_INF` / `_NAN` like any other non-finite result.
  `tensor_unaryfn_log_zero_and_negative`-style coverage lives in
  `test_tensorkern.c` (the kernel-level pin) since no VM/native codegen case
  can distinguish a fault it never takes.
- **`sigmoid` uses the NUMERICALLY STABLE, `exp(-|x|)`-symmetric form**
  (`velo_tensor_unary_f`, tensorkern.h) rather than the naive
  `1.0 / (1.0 + exp(-x))`: split on the sign of `x` so the one `exp` call ever
  evaluated always takes a NON-POSITIVE argument, which cannot overflow in
  binary64. **For `x >= 0` the two forms are the identical expression** — the
  naive form's `exp(-x)` is already the tiny, safe argument the stable form's
  positive branch computes — so the argument is entirely about `x < 0`: the
  naive route computes `exp(-x)` (potentially HUGE) and forms `1/(1+huge)`,
  which loses precision a direct `tiny/(1+tiny)` (the stable route) preserves.
  IEEE guarantees `1/(1+Inf) = 0.0` even past the point `exp(-x)` genuinely
  overflows, so **neither form ever answers NaN or a wrong value at any x** —
  this is a PRECISION argument, not an overflow-avoidance one, and the
  numerical guard (which checks only the FINAL stored value, never an
  intermediate inside `velo_tensor_unary_f`) does not catch it either way.
  Measured: at `x = -100`, in full binary64 with nothing narrowed, the two
  forms disagree in the LAST BIT (`...356e-44` naive vs `...361e-44` stable) —
  which is why `tensor_sigmoid_tanh_extremes` is pinned at **F64**, not F32
  like the hand-computed cases: a narrower store rounds the one-ULP gap away.
  `x = +100` is included alongside it for coverage of the positive branch,
  not because it differs — it cannot. `tanh` needs no such treatment — libm's
  `tanh` is already the stable form and saturates cleanly to `+-1.0` well
  inside double range.
- **Fusion joins on RELU's own receiver-only recursion**
  (`velo_ast_fuse_node_ok`'s CALL arm, ast.c), widened rather than duplicated:
  a chain like `sigmoid(matmul(x, w) + b)` fuses its elementwise tail exactly
  as `(a * b + c).relu()` does, because the four share the RPN step
  `VELO_FUSE_STEP_UNARYFN` (fuse.h) — ONE step kind for all four rather than
  RELU's own per-op step, since they are float-only and share nothing an
  integer arm would need kept apart. `velo_ast_tensor_unary_op` (ast.h) maps a
  call kind to the `velo_tensor_unary_op_t` selector both the VM's fused
  evaluator (`array.c`) and the emitter's `fuse_scalar_expr` (codegen.c) read.
  `tensor_unaryfn_fusion_f16_bit_exact` is the TM-S1-style cross-oracle: a
  triple found by an exhaustive float16 search where materialising
  `a * b + c` to F16 BEFORE `sigmoid` (double rounding) disagrees with a
  single binary64 accumulator rounded once at the store (the fused answer),
  by one F16 ULP — `assert_codegen` pins VM==native and the literal pins that
  the shared answer is the CORRECT one.

### One opcode, four kernels

Rather than four new bytecode opcodes and four new `velo_cgtensor_*`
functions (one per transcendental), the four share ONE of each, selected by
a `velo_tensor_unary_op_t` argument — the same economy `matmul`/
`matmul_accel` already take with their one `may_delegate` flag on
`VELO_OP_TENSOR_MATMUL`:

| Layer | What it grew |
|---|---|
| `tensorkern.h` | `velo_tensor_unary_op_t` (`EXP, LOG, SIGMOID, TANH` — the order IS the contract, checked by a `_Static_assert` in ast.c against `velo_ast_tensor_unary_op`'s literals); `velo_tensor_unary_f` (the ONE scalar rule, float-only); `velo_tensor_unaryfn` (the unfused kernel walker) |
| `ast.h`/`ast.c` | the four `VELO_AST_CALL_BUILTIN_TENSOR_*` call kinds; `velo_ast_call_is_tensor_unaryfn` (the named predicate every dispatch site reads, mirroring `velo_ast_call_is_matmul`); `velo_ast_tensor_unary_op` (call kind -> kernel selector); the four names added to `velo_ast_call_names_tensor_kernel`; the widened CALL arm in `velo_ast_fuse_node_ok` |
| `typecheck.c` | the four `name_eq` checks and the float-class refusal in `check_tensor_kernel`; the two "no such method" messages now name all seven kernels |
| `fuse.h` | `VELO_FUSE_STEP_UNARYFN` (one step, `a` = the selector) |
| `bytecode.h` | `VELO_OP_TENSOR_UNARYFN` (`arg` = the selector) |
| `compiler.c` / `vm.c` / `array.c` | the VM dispatch arm (widened RELU/SUM's own); `build_fuse_steps`'s CALL arm (widened); `velo_lang_array_unaryfn`; `fused_eval_float`'s new case (never reached by `fused_eval_int` — an integer recipe never carries this step) |
| `codegen.c` / `codegen_gate.c` / `cgarray.h` | the emitter arm (widened) + `tensor_unary_op_cname` (selector -> C spelling); the gate arm (widened, receiver-only, exactly RELU's own shape); `fuse_scalar_expr`'s CALL arm (branches on unaryfn vs. RELU); `velo_cgtensor_unaryfn` |

There is **no delegation seam**, confirmed rather than assumed: CBLAS has no
elementwise transcendental, `velo_cgtensor_unaryfn`/`velo_lang_array_unaryfn`
call no `velo_tensor_accel_*` at all (only `velo_tensor_binop` and
`velo_tensor_matmul` do — grepped), and the emitter does not set
`native_has_tensor_kernel` for these four, matching `relu`/`sum`'s own
posture (a relu-or-sum-or-transcendental-only program never links OpenBLAS).

### What was still refused, by name, until gitea #115 (C9)

Through C4, `@grad`'s op set had no `exp`/`log`/`sigmoid`/`tanh`, refused
automatically with no code change here: `stdlib/autograd.velo`'s method
dispatch matched the callee's literal NAME against `"relu"`/`"matmul"`/
`"matmul_accel"` only (a separate, macro-level classification over the
curated `ast` sum, not `velo_ast_call_kind_t`), so a call named `exp`/`log`/
`sigmoid`/`tanh` fell to the catch-all *"'@grad' body may not call another
task or method"* exactly as any other unrecognised method call did. Gitea
#115 (classifier slice C9) closed this — all four now get a VJP, along
with tensor/tensor `/`, a tensor<->scalar broadcast, and `transpose()`; see
`docs/tensor-macro-design.md` §11 for the full account. The now-obsolete
pin this paragraph used to cite (`grad_transcendental_refused`,
`tests/lang_cases/meta.velo`'s own banner) is gone, not re-pointed — there
is no refusal left to name for that shape.

## Constraints that hold across every phase

| Constraint | Source | What it forbids |
|---|---|---|
| Both backends or neither | project invariant; `feedback_backend_divergence` | a shape check the VM enforces and native erases |
| Erasure | the no-boxing invariant | carrying shape or dtype evidence in a runtime tag |
| Static violation ⇒ compile error | #73 constraint 3 | trusting an annotation the compiler could have checked |
| Dynamic violation ⇒ FAULT | #44 `DEC-4-FAULT-SEAM` | changing every indexing expression's signature to `T!E` |
| One evaluator | `try_fold_int`'s own header | a second constant folder for shapes |
| One kernel core | gitea #12 (`bits`) | a VM kernel and a native kernel that could disagree |

## Open questions, recorded rather than answered

- **Value-parameter defaults** (`struct Buf[N: int = 16]`). Deferred out of T1.
  A default is evaluated in the declaration's context, not the use's, which is
  a second folding environment and wants its own slice.
- ~~**Value-argument inference.**~~ ANSWERED by T4b: the bracket is optional
  wherever the argument shapes name every value parameter, and mandatory
  wherever they do not.
- **`bool` and enum value parameters.** Cheap after T1's machinery exists;
  omitted from v1 so the folding contract has one type to be right about.
- ~~**Where the autograd tape lives** (T7).~~ ANSWERED by the T7 design
  round (2026-09-04): nowhere — there is no runtime tape. The transform is
  compile-time, the forward's locals are the tape, and task confinement is
  free because `array_fence` already refuses every crossing.
- **May an accelerated kernel answer differently from the pure core?** T6's
  DEC-T6-3, and the question the whole delegation posture turns on: T5 made
  the accumulation order part of the contract and every BLAS reassociates it.
  Recorded here too because it is not a T6 implementation detail — it decides
  whether "the pure-C path is the specification; the accelerated path must
  agree with it" (T5's own sentence) survives contact with a real accelerator.
- **A per-block destructor.** Neither backend has one: the VM frees blocks in
  one pool sweep (`array.c:294`) and natively a block is a bump allocation with
  no free at all. Nothing in the language needs one today; device memory would,
  and it is T6's expensive half rather than the type tag.
- **Quantized storage** (block-quantized `Q4`-class formats, not merely INT4).
  Not a dtype: a read is not a function of the element alone. T6's DEC-T6-7
  puts it in its own phase; `dtype.h`'s reserved ids 13-15 already hold the
  space and the reason.
