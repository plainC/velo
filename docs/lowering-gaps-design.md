<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Lowering gaps — design of record (the divergence-sweep residue)

## Current state (2026-10-10): epic COMPLETE (LG-S1..S7 landed); two declines remain

Status: SHIPPED 2026-09-07 per the doc's STATUS banner and git log. The
sections below the banner are the design round, kept as the argument of
record. File:line references inside it are against HEAD `62162044` and are
stale. Native List[<sum>] / List[<protocol>] lowers on the arena
`velo_cgproto {tag,obj}` cell; no boxing, no second container runtime.

Landed (hashes seen in git log):
- b7514d30 design of record, DEC-LG-* ruled (siblings-in, gap-3-first)
- LG-S1 1dea6b49 native `lst[i].field = v` (gap 3)
- LG-S2 fc61c17b List[<sum>] via arena cgproto cell (gap 1 core)
- LG-S3 03279089 async / generator walkers (pins only)
- LG-S4 a1b86180 List[<protocol>] dispatch, param, method-field (gap 2)
- LG-S5 b201be9b siblings: Dict VALUE, tuple positions, List[S] struct field
- LG-S6 ac0fb99c boundary crossing via per-element dup
- LG-S7 f0479f06 docs closer
- Self-recursive extension (a List[<sum>] reachable from a member of that
  same sum) shipped separately as gitea #69, JL-S1..S5; see
  docs/json-lowering-design.md. LG-S6's per-element dup was later
  replaced for cgproto by the map-threaded copy (commit 3edb551b).

Decisions: DEC-LG-1..10 all ruled; DEC-LG-5 scope = siblings IN, DEC-LG-3
sequencing = gap 3 first, the rest as recommended. Nothing open.

Residue / still declined (from the banner and section 7):
- `select` capture of a container future declines: native_select_ok admits
  NO container future capture of any element kind (pre-existing, broader
  than this epic, out of scope). Current status: unverified.
- A sum/protocol OK half of a fallible task (`parse -> Json ! JsonError`)
  was "still open" at this doc's writing; commit 8cd34453 (#69 JL-S2) says
  it fixed "a bare sum/protocol OK type in a fallible T ! E", so this is
  likely closed. Treat as unverified.
- Section 7 nits, none verified fixed: the set-element error named a sum as
  `any` (FIXED by gitea #763: it prints tn()); dict-comprehension value gate is
  narrower than the dict-literal gate (which is over-admitted is unknown);
  constant-index ATTR read emits the list get twice (perf nit).
- Fresh VELO_TENSOR_ACCEL=OFF configure failed lang_example_grad_descent on
  an unrelated tensor FP mismatch (filed separately, per banner); status
  unverified.

**Next slice reads:** "3.1 Gaps 1 and 2 - a sum/protocol element rides the
slot as a tuple does"; "4. Decisions - DEC-LG-*" (DEC-LG-6 cell
immutability, DEC-LG-7 None encoding, DEC-LG-8 boundary crossing); "5. Slice
ladder"; "7. Follow-ups found by this census (NOT this epic)". For
self-recursive shapes read docs/json-lowering-design.md RULINGS first.


**STATUS: SHIPPED (2026-09-07) — the whole 7-slice ladder landed on master.**
**Self-recursive extension SHIPPED SEPARATELY as gitea #69 (JL-S1..S5,
2026-09-11, `docs/json-lowering-design.md`): a `List[<sum>]`/`List[<protocol>]`
field reachable from a member of that same sum (`Call.args: List[Expr]`) —
which LG-S5 pinned only for a struct OUTSIDE the sum — now lowers and crosses a
boundary, letting the `ast` module drop its Nil/Cons workaround.**
LG-S1 gap-3 indexed store `1dea6b49`; LG-S2 the arena `velo_cgproto` cell
`fc61c17b`; LG-S3 async/generator walkers `03279089` (FREE — pins only, the
cell rode parks unchanged); LG-S4 `List[<protocol>]` `a1b86180` (FREE — pins
only, rides the same cell); LG-S5 the siblings incl. the `List[Shape]` STRUCT
FIELD (the json/DAP v2 unblock, §fact-3 below) `b201be9b`; LG-S6 the boundary
per-element deep copy `ac0fb99c`; LG-S7 this docs closer. Both user forks were
ruled as recommended: DEC-LG-5 scope = **siblings IN** (List, Dict VALUE, tuple
positions, `List[S]` struct field), DEC-LG-3 sequencing = **gap 3 first**. The
remaining DEC-LG-1/2/4/6/7/8/9/10 shipped as recommended. Two corrections from
the build, folded into §5 below: (a) the LG-S6 `select`-capture item was NOT an
LG-S6 shape — `native_select_ok` admits NO container future capture at all (any
element kind), a pre-existing broader gap, so it stays declined and is out of
this epic; (b) a fresh `VELO_TENSOR_ACCEL=OFF` configure fails
`lang_example_grad_descent` on an unrelated tensor FP-precision mismatch —
PRE-EXISTING (predates this epic; the ON build passes it), filed separately, not
a lowering-gaps regression.

No source file was modified for this round; every claim is grounded in a
file:line reference against HEAD `62162044` or a probe run through the tree's
`build/src/velo` and `tools/parity.sh` on 2026-09-06 (probe programs listed in
§8). Headline: **all three gaps are C-backend DECLINES the VM already runs
correctly, and two of them are ONE gap.** A sum value and a protocol value
share one native representation — the by-value 16-byte `velo_cgproto`
`{int32 tag, void *obj}` pair — and the only reason neither can be a container
element is that the container runtime has exactly one slot width, 64 bits
(`velo_list_i64`, `include/velo/lang/cgobj.h:138-142`), and one predicate
(`ct_slot_storable`, `src/velo/lang/codegen.c:3781-3789`) omits them. The
recommended representation adds NO second container runtime and NO boxing: a
sum/protocol element rides the existing slot **exactly as a heterogeneous
tuple already does** — an arena-minted, immutable `velo_cgproto` cell whose
pointer sits in the slot, dereferenced on read (`codegen_internal.h:231-234`
is that rule for tuples). The third gap, `lst[i].field = v`, is a gate
whitelist on the ATTR-store base (`codegen_gate.c:4734-4735`), motivated by
an emitter that lowers its receiver twice (`codegen.c:18423`/`18427`); the
fix is a hoisted receiver temp, one new arm.

## 1. The ask

The divergence-sweep campaign (2026-09-06, `feedback_backend_divergence`)
swept the four veins and found the semantics solid; what remained were
native DECLINES of shapes the VM runs — the safe class, but a class that
keeps whole programs VM-only. Three, ranked by the user:

1. **`List[<sum type>]`** — a list whose element type is `type X = A | B`.
   The biggest: it needs a tagged-container representation with no boxing.
2. **`List[<protocol>]` as a task parameter.**
3. **`lst[i].field = v`** — a field store through an indexed element.

The question this round must answer: **what does a container of a
`{tag, obj}` value look like in emitted ISO C11 with no boxing, agreeing with
the VM's observable semantics, and how much of the emitter has to know?**

## 2. Census — the argument of record (grounded, file:line)

### 2.1 Reproduction — every gap is a DECLINE (parity exit 3), never a mislowering

| Probe (§8) | VM (`--quiet`) | `--why-not-native` (first decline line) | `tools/parity.sh` |
|---|---|---|---|
| **gap1** `shapes: List[Shape] = [Circle(3), Rect(4, 5), Circle(1)]`; `for s in shapes` + `shapes[1]` | prints `50` | `decline: main@24: this statement does not lower natively (codegen_gate.c:5256)` — the list-literal LET; the root cause has NO named decline (§2.3) | **3 DECLINED** |
| gap1e `mut shapes: List[Shape] = []` + `append` | `29`, `2` | same site, the empty-literal LET | (decline) |
| gap1c `Dict[str, Shape]` literal + `match d["b"]` | `20` | same site (`codegen_gate.c:5256`) | (decline) |
| gap1h `struct Bag: items: List[Shape]` | `1` | `decline: items@13: a non-native field type (codegen.c:7214)`; `decline: Bag@12: struct does not lower natively (codegen.c:11896)` — `docs/dap-design.md` fact 3 | (decline) |
| nb2 `Tuple[Shape, int]` local | `6` | same site (`codegen_gate.c:5256`) | (decline) |
| **gap2** `task total(shapes: List[Shape])` (protocol) | `37` | `decline: total@20: param type not native (…) (codegen.c:6930)` | **3 DECLINED** |
| gap2b `List[Shape]` (protocol) as a LOCAL, `for s in xs: s.area()` | `37` | `codegen_gate.c:5256` at the literal | (decline) |
| gap1f `List[Shape]` (sum) as a PARAM never called with a real list | `1` | `codegen.c:6930` — the param gate refuses the TYPE, not a value | (decline) |
| nb8 `spawn total(xs) inside d` with `xs: List[Shape]` | `13` | `codegen.c:6930` (the param gate fires before any boundary rule) | (decline) |
| **gap3** `mut ps: List[P]`; `ps[1].x = 30`; `ps[0].y += 5` | `37` | `decline: main@10: this statement does not lower natively (codegen_gate.c:5256)` | **3 DECLINED** |
| gap3c `mut d: Dict[str, P]`; `d["a"].x = 30` | `30` | same site | (decline) |

Controls that lower natively TODAY (parity 0), fencing the gaps precisely:
a sum-typed local/param/return with `match` (gap1d, prints `4`); a sum-typed
STRUCT FIELD `struct Holder: s: Shape` (gap1b, `3`); `Chan[Shape]` sent across
a spawn (nb3, `11`); the alias form of gap 3, `mut p: P = ps[1]; p.x = 30`
(gap3b, `30` — reference semantics, so the workaround exists); and a
side-effecting index inside an ATTR READ, `ps[idx.pop()].x` (nb4, parity ok —
the read path hoists, only a constant index is re-emitted, harmlessly).

**Headline: the three gaps reproduce, all as the safe DECLINE class, and the
first two share one root cause (§2.3). No mislowering was found anywhere in
the neighbourhood.**

### 2.2 The container runtime today — one slot width, one predicate

| Property | How it is today | Where |
|---|---|---|
| The ONE list type | `velo_list_i64 { int64_t *velo__items; int64_t velo__len; int64_t velo__cap; }` — no element-size field; every element is one 64-bit slot | `include/velo/lang/cgobj.h:138-142` |
| The ONE list ctype | `CT_LIST_I64` for ANY slot-storable element (int/bool/enum direct; float bit-punned via `velo_cg_f64_to_slot`; a by-pointer kind as its pointer) — there is no `CT_LIST_STRUCT`/`CT_LIST_STR` family; element kind is recovered from the velo type on demand | `src/velo/lang/codegen_internal.h:147-161`; `cgobj.h:118-137` |
| Element predicate | `ct_slot_storable(t) = CT_INT \|\| CT_BOOL \|\| CT_ENUM \|\| CT_FLOAT \|\| CT_TUPLE \|\| ct_is_ptr(t)`; `ct_is_ptr` = struct, list, string, the three sets, the three dicts | `codegen.c:3781-3789`; `codegen.c:3745-3750` |
| Where it decides | LIST arm: `ct_slot_storable(et) ? CT_LIST_I64 : CT_OTHER`; uniform-tuple arm (identical two lines); Dict VALUE arm; the param gate | `codegen.c:3411-3418`; `:3455-3457`; `:3556-3560`; `:6919` |
| Gate re-statements (all CALL the one predicate — no forks) | list literal, dict-literal value, list comprehension, `append`, `pop`, `d[k] = v`, `xs[i] = v` | `codegen_gate.c:1821`, `:1840`, `:505-506`, `:638-641`, `:615`, `:4760`, `:4799-4802` |
| One divergent copy (NOT this epic's) | the DICT COMPREHENSION value gate hardcodes a narrower list (no struct, no nested container) than the dict literal admits | `codegen_gate.c:492-497` — recorded in §7 as a follow-up, not widened here |
| Set elements | NOT `ct_slot_storable` — a bespoke kind switch (`CT_SET_I64`/`_STR`/`_STRUCT` with `__eq__`+`__hash__`) | `codegen.c:3512-3548` |
| Dict runtime | `velo_cgdict` (str keys, `int64_t *velo__values`) and `velo_cgdict_ii` — values are the SAME 64-bit slot | `cgobj.h:1246-1251`; `:1328-1333` |
| Struct value | `struct velo_user_<Name> *`, arena-allocated, **no header, no type-id field** — only the declared fields (plus `char velo__unit` for a field-less struct, for identity) | `codegen.c:5548-5556`; `:20691-20765` |

**The slot contract — the named spellings.** The tuple comment at
`codegen.c:3783-3787` lists them, and they are the whole surface a new slot
kind has to teach: `lower_slot_store` (`codegen.c:11994`; CT_TUPLE arm
`:12004-12019` mints `(int64_t)<tup>_new(velo__arena, v)`),
`lower_slot_read_open`/`_close` (`:12043`, `:12073`; CT_TUPLE arm `:12049`,
paren rule `:12075`), `cg_slot_expr` (`:12287`; `case CT_TUPLE` `:12148`),
`lower_list_elem_read` (`:15802`; tuple deref arm `:15852-15864`, by-pointer
arm `:15865-15875` — a DIRECT `velo__items[k]` read, the loop bound is the
check), and the index-assign store (`:18611-18690`, tuple mint at `:18646-18648`
via `lower_slot_store`). `codegen_async.c` has NO copy of the predicate and
reaches elements only through the exported `lower_list_elem_read` (`:5201`,
`:8538`) and `container_elem_ctype_of` (`codegen.c:7420`).

**Headline: the container is a uniform 64-bit slot array; a multi-word value
already has ONE precedent for riding it (the heterogeneous tuple: mint an
immutable arena copy, store the pointer, deref on read), and that precedent's
sites are enumerated by the `CT_TUPLE` arms of five named helpers.**

### 2.3 Sum and protocol values — one representation, one predicate, and why the slot refuses it

| Property | How it is today | Where |
|---|---|---|
| Checker kinds | `TY_SUM` (`.sdecl` = SUM_DECL; variants are IDENT nodes naming declared structs) / `TY_PROTOCOL`; public `VELO_LT_SUM`/`VELO_LT_PROTOCOL` | `typecheck.c:61`, `:1832`; `ast.h:56`; `include/velo/lang/type.h:56` |
| Sum membership | nominal by lexeme: a variant struct, the same sum, or **None** is assignable to a sum slot (`struct_in_sum`) | `typecheck.c:2541-2549`; `:3145` |
| Protocol conformance | structural: same method name, arity, param + return annotations (`struct_satisfies_protocol`); a struct, the same protocol, or None | `typecheck.c:3327-3349`; `:2513-2523` |
| Container of sum/protocol in the CHECKER | ADMITTED: `List[T]` has no element gate beyond `Array`; a literal is DRIVEN by the expected sum/protocol element (`drive = expected_elem.kind == TY_SUM \|\| TY_PROTOCOL`), tuple positions and dict VALUES likewise; **invariant**: `List[Circle]` is not a `List[Shape]` (nb1: "expects List[Shape], got List[Circle]") | `typecheck.c:4598-4616`; `:12578`, `:12651`, `:12694`; probe nb1 |
| The VM | a sum/protocol value is a plain struct object whose HEADER carries its decl pointer; `MATCH_TYPE` compares `v.as.strct->decl == chunk->sdecls[arg]`; a list of them is a list of those objects — no sum-specific value kind | `value.h:128`; `struct.h:39`; `bytecode.h:346`; `vm.c:4368-4383`; `compiler.c:3413-3446` |
| **Native ctype** | a SUM maps to **`CT_SUM`** (renamed from `CT_ANY`, #798), a protocol to `CT_PROTOCOL`; **`ct_is_cgproto(t) = CT_SUM \|\| CT_PROTOCOL` is the ONE predicate saying the two share a representation** | `codegen.c:3585-3592`; `:3372-3375`; `:3644-3647` |
| **Native C type** | `typedef struct velo_cgproto { int32_t velo__tag; void *velo__obj; } velo_cgproto;` + `#define VELO_CGPROTO_NONE_TAG (-1)` — emitted per program, BY VALUE (16 bytes), `emit_native_type` spells both ctypes `velo_cgproto` | `codegen.c:23525-23534`; `:5586-5587`; probe gap1d.c |
| The tag | `struct_index` — the struct's DECLARATION-ORDER index in the program (starts at 0, hence −1 for None); the same tag serves sums, protocols and the boundary copy | `codegen.c:663-675` |
| Struct → sum/protocol widening | `(velo_cgproto){struct_index, <expr>}`; `None` → `(velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL}` (never a bare `NULL`, never `{0, NULL}` — tag 0 is a real struct) | `codegen.c:13091-13098`; `:13061-13088`; `:3702-3709` |
| `match` on a sum | `lower_native_match` → `lower_any_match_arm`; the test is `obj != NULL && tag == struct_index(sd)`; **`obj == NULL` is the None test, THE TAG IS NEVER THE None TEST** (a None struct widened into a sum keeps its variant's real tag with a NULL obj); field capture casts `velo__obj` | `codegen.c:17255`, `:17301-17303`; `:16962`, `:16997-17001`; `:13074-13078`; `:17016-17032` |
| Protocol method call | `is_dispatch = is_method && ctype_of(recv) == CT_PROTOCOL` → calls `velo_dispatch_<Proto>___S___<m>(…, velo_cgproto self, …)`; the helper is a None guard (obj) then a **`switch (velo__self.velo__tag)`** over every struct that `struct_provides_slot`s the method | `codegen.c:15158-15292` (was 15145); `:21713-21878`; `:21689-21707`; probe shapes.c |
| Native TYPE predicate | `ct_is_native` lists `CT_PROTOCOL` AND `CT_SUM` — a sum/protocol is a native VALUE (local, param, return, struct field) | `codegen.c:3730-3739`; `struct_fields_native` `:7184-7211` |
| **Native ELEMENT predicate** | `ct_slot_storable` lists NEITHER — **refusal is by OMISSION**: the LIST arm collapses to `CT_OTHER`, `ct_is_native(CT_OTHER)` fails the gate's blanket test at `codegen_gate.c:768`, and NO `CG_DECLINE` names the element. That is why every gap-1/2 trace above reports only `codegen_gate.c:5256` (the reporter, `native_block_ok`) or the param gate | `codegen.c:3781-3789`; `:3411-3418`; `codegen_gate.c:768`; `:5240-5261` |
| Boundary crossing (scalar sum/protocol) | already solved: `velo_cgproto_copy` tag-dispatches to the variant's `velo_cguser_copy_<V>`; a sum crosses spawn arg / await result / select capture; a protocol arg requires EVERY satisfying struct to be copyable | `codegen.c:22163-22178`; `:7962-8057`; `examples/sum_await_result.velo`, `sum_select.velo`, `protocol_spawn_arg.velo` |
| Boundary crossing (container of struct) | a generated per-element copy helper, routed by `container_dup_fn` — "the one owner of the container→dup mapping" (str-element list dups strings, scalar list copies slots raw) | `codegen.c:7396-7411`; `:7380-7386` |
| Rendering | `print(xs)` on a `List[Shape]` renders `[#Circle, #Rect]` on the VM (the opaque `#<Name>` form) | probe nb7 |

**Headline: the "tagged-container representation" the memory calls for does
not need a new value model — the tagged value exists (`velo_cgproto`), both
gaps 1 and 2 are the SAME omission in ONE predicate, and the only real design
question is how a 16-byte pair rides an 8-byte slot. The README already
states the gap in those words (`docs/lang/ref-09-id-object-identity.md:776-778`).**

### 2.4 Gap 3 — the ASSIGN arm and its indexed base

| Aspect | Gate (`codegen_gate.c`, `native_stmt_ok` `:4656`, `case VELO_AST_ASSIGN` `:4712-4835`) | Emitter (`codegen.c`, `case VELO_AST_ASSIGN` `:18395`) | VM (`compiler.c:3894`) |
|---|---|---|---|
| ATTR lvalue `x.f = v` | `:4726-4738`: field resolved (`aux >= 0`), op ∈ `=`/`+=`/`-=`, `expr_struct(base) != NULL`, **base kind ∈ {IDENT, ATTR}** (`:4734-4735` — the refusing line for `ps[1].x`; `expr_struct(ps[1])` itself succeeds), base + rhs native. Rationale `:4722-4725`: "the checked write double-evaluates the receiver … so it must be a side-effect-free place expression" | `:18404-18448`: `if (<recv>) != NULL) { (<recv>)->f = <rhs>; } else { velo_cgfault(velo__err); }` — receiver lowered TWICE (`:18423`, `:18427`); rhs via `lower_native_expr_to(…, annotation_ctype(field))` so a struct widens into a sum field | `:3900-3931`: `compile_expr(co, attr->a)` — **any base expression**; `SET_FIELD attr->aux`; eval order base → rhs |
| INDEX lvalue `xs[i] = v` | `:4799-4811`: `CT_LIST_I64`, base ∈ {IDENT, ATTR}, int index, `ct_slot_storable(elem)` for `=`, int/float for `+=` | `:18611-18690`: brace block with single-evaluated temps `velo__al`/`velo__ai`/`velo__av`, inline bounds check, rhs evaluated BEFORE the check to match the VM's `eval_index` order (`:18639-18644`); no `velo_cglist_set` helper exists | `:3936-3989`: `compile_expr(co, ix->a)` |
| Dict `d[k] = v` | `:4749-4767` | `:18449-18544` (`velo_cgdict_set`/`_ii_set`; find-then-update for `+=`) | same INDEX arm |
| Anything else | IDENT fallthrough `:4832-4835` | IDENT `:18710-18733` | `:3990-3994` "only simple names can be assigned" — the VM's admitted set is {ATTR-on-anything, INDEX-on-anything, IDENT}, a strict superset of the gate's |
| Checker | `check_assign_target` types the base as an ordinary expression, no shape rule | `typecheck.c:12935`, `:12975+` | shared |

**Headline: `INDEX(...).f` has no emitter path AT ALL (the ATTR arm returns
its seq for IDENT/ATTR bases only), so the gate MUST refuse it today — which
it does, correctly. The fix is one arm whose receiver is hoisted into a temp
so it is evaluated once, which also retires the double-lowering the whitelist
exists to protect.**

### 2.5 Neighbours settled by construction (scope the design does not have to)

| Shape | Status | Where |
|---|---|---|
| `Set[Shape]` | CHECKER rejection: "a set element must be int, str, bool, enum, char, or a struct with `__eq__` and `__hash__`, not any" — the diagnostic now prints the real spelling via `tn()` (was `any` through `kind_name`; fixed by gitea #763) | `typecheck.c:3204-3227`; `:1878-1879`; probe gap1g |
| `type X = A \| None` | PARSE error ("expected a variant struct name but got KW_NONE"); None is admitted as a VALUE of any sum slot instead | `parser.c:4806`; `typecheck.c:2548` |
| `x in xs` on `List[Shape]` | CHECKER rejection ("'in' on a list of Shape is not supported yet (only scalars)") | probe nb7 |
| `xs == ys` on `List[Shape]` | CHECKER rejection ("'==' is not defined for List[Shape] and List[Shape]") | probe nb7 |
| `List[Circle]` where `List[Shape]` expected | CHECKER rejection (invariance) — the two representations never alias | probe nb1 |
| Sum-typed struct field, sum local/param/return, `Chan[Shape]` across a spawn | LOWER natively today | probes gap1b, gap1d, nb3 |
| Alias store `mut p: P = ps[1]; p.x = v` | LOWERS natively today | probe gap3b |

## 3. The design (recommended)

### 3.1 Gaps 1 and 2 — a sum/protocol element rides the slot as a tuple does

> **A `List[S]` / `Dict[K, S]` / uniform-tuple position whose element `S` is
> a sum or a protocol keeps the existing `velo_list_i64` / `velo_cgdict*`
> storage. Each element is an arena-minted, IMMUTABLE `velo_cgproto` cell;
> the slot holds the cell's pointer as `int64_t`; a read dereferences it to
> the by-value `{tag, obj}` pair every existing consumer of a sum/protocol
> already takes. Nothing about the pair, the tag, `match`, protocol
> dispatch, or None changes.**

Concretely, in emitted C (all in the per-program prelude beside the
`velo_cgproto` typedef at `codegen.c:23525`, so a program with no sum and no
protocol emits none of it):

```c
static inline velo_cgproto *
velo_cgproto_cell(velo_arena_t *velo__arena, velo_cgproto velo__v)
{
    velo_cgproto *velo__c = velo_cgalloc(velo__arena, sizeof *velo__c);
    if (velo__c != NULL) { *velo__c = velo__v; }
    return velo__c;      /* NULL only after an OOM latch (velo_cg_oom_* rule) */
}
```

- **Store** (`lower_slot_store` arm, beside CT_TUPLE's at `:12004`):
  `(int64_t)velo_cgproto_cell(velo__arena, <expr lowered TO the element
  ctype>)` — the `lower_native_expr_to(…, elem_ct)` route already performs the
  struct→sum/protocol widening (`:13091-13098`) and the None spelling
  (`:13061-13088`), so `[Circle(3), Rect(4, 5), None]` needs no new coercion
  code: each element is widened exactly as it is when assigned to a `Shape`
  local. Every store mints a FRESH cell — `xs[i] = v` never overwrites a cell
  in place (§4 DEC-LG-6 says why).
- **Read** (`lower_slot_read_open`/`_close` arm beside `:12049`, `cg_slot_expr`
  `case` beside `:12148`, `lower_list_elem_read` arm beside `:15852`):
  `(*(velo_cgproto *)velo_cglist_i64_get(xs, i, velo__err))` for an indexed
  read, `(*(velo_cgproto *)<tmp>->velo__items[k])` for a loop element — the
  deref yields the by-value pair, which is what `match`, a `Shape` local, a
  protocol call and `velo_cgproto_copy` consume today. An OOM-latched `NULL`
  cell pointer is a real hazard here (a deref, unlike the tuple's, would fault
  before the latch is read): the read arm must guard it the way
  `velo_cglist_i64_get` guards an empty OOM list — return the None pair when
  the slot is 0 — and the guard is the one new runtime-visible rule.
- **The predicate.** `ct_slot_storable` gains `|| ct_is_cgproto(t)`. Because a
  second condition now reads at every slot-contract site ("does this element
  ride the slot as an arena cell?"), it becomes a NAMED predicate per
  CLAUDE.md's rule: `ct_slot_cell(t) = t == CT_TUPLE || ct_is_cgproto(t)`,
  whose doxygen lists the five helper sites, and the existing `== CT_TUPLE`
  tests at those sites become calls to it (the tuple arm keeps its own
  `<tup>_new` spelling; the cgproto arm its `velo_cgproto_cell`). Two inline
  copies of "is a cell" on two axes is precisely the #60 slice-3 drift shape.
- **Iteration.** Sync `for s in xs` binds the loop variable from
  `lower_list_elem_read`, so the loop var is a `velo_cgproto` local — the same
  thing `s: Shape = xs[i]` makes. The async and generator walkers call the same
  function (`codegen_async.c:5201`, `:8538`), so an async `for` over a
  `List[Shape]` held across a park is expected to fall out; §5 S3 pins it
  rather than assumes it. `coop_for_iter_ctype_ok` (`codegen_gate.c:4251`) is
  a CONTAINER predicate (`CT_LIST_I64` is already in it) and is untouched.
- **`match xs[i]:` / `match s:`** — unchanged (`lower_any_match_arm` on a
  by-value pair). **`s.area()` on a protocol element** — unchanged
  (`is_dispatch` on `ctype_of(recv) == CT_PROTOCOL`; the receiver is the pair).
  This is why gap 2 is not a separate design: once the element is storable,
  `List[Shape]` is `CT_LIST_I64`, `ct_is_native` admits it as a param, and
  dispatch never sees a list.
- **Nesting.** `List[List[Shape]]`: the inner list is `CT_LIST_I64`, which is
  `ct_is_ptr` — already storable; nothing new. `Dict[str, Shape]` /
  `Dict[int, Shape]`: the dict VALUE arm (`:3558`) calls the same predicate,
  and the dict value read/write sites route through `cg_slot_expr` /
  `lower_slot_store` — expected free, pinned in S5. A uniform tuple
  (`Tuple[Shape, Shape]`) IS a list (`:3455-3457`, the "representation is not
  semantics" rule) — same. A HETEROGENEOUS tuple position (`Tuple[Shape, int]`)
  is a `velo_cgtup*` struct member, spelled through `cx_emit_native_type` like
  a struct field — a sum field already lowers (gap1b), so this is expected
  free and pinned in S5; if the tuple's field-ctype path refuses it, that is
  the S5 finding.
- **A `List[Shape]` STRUCT FIELD** (`docs/dap-design.md` fact 3, the recursive
  JSON DOM): `struct_fields_native` asks `ct_is_native(fct)` and
  `List[Shape]` becomes `CT_LIST_I64` — falls out; pinned in S5. This is the
  slice that unblocks a value-shaped `json` v2.
- **Boundary crossing** (spawn arg / await result / `Chan` envelope of a
  `List[Shape]`): `container_dup_fn` returns `velo_cglist_i64_dup`, which
  copies slots RAW — a cell pointer copied raw into another task's arena is a
  dangling pointer once the source arena dies. So the boundary needs a
  per-element dup (`velo_cglist_proto_dup`: for each slot, `velo_cgproto_copy`
  the pair into the destination arena, mint a fresh cell there) routed through
  `container_dup_fn` and admitted by `container_crosses_boundary_ok_rec`
  (`:7380-7386`) under the SAME "every variant / every satisfying struct is
  copyable" rule the scalar crossing already enforces (`:7975`, `:8022-8047`).
  Until that slice lands, the boundary gate must keep declining a list of
  sums/protocols WITH A NAMED DECLINE — the gate/emitter agreement rule: a
  widened `ct_slot_storable` makes `List[Shape]` `ct_is_native`, and a
  boundary site that admits any native container would then hand the raw dup
  a list of cells. §5 S2 is therefore NOT complete until it has re-read every
  boundary admission site for the new kind. `Chan[List[Shape]]` is the same
  crossing and the same slice.
- **Rendering.** A sum element renders as `#Name` on the VM (`[#Circle,
  #Rect]`, probe nb7); the native `cg_slot_expr` render path must produce the
  identical text — a parity case in S2 pins it (whether the native render of a
  sum LOCAL already matches was not probed this round: unverified).
- **What stays out by construction** (§2.5): `Set[Shape]`, `in`, `==`, a
  covariant `List[Circle]`→`List[Shape]` — the checker refuses all four on
  both backends, so no native arm and no parity case can exist for them.

**Why this and not the alternatives** — §4 DEC-LG-1 carries the full list;
the short form: a second list runtime type (`velo_list_proto`, 16-byte slots)
duplicates ~15 helpers and every element-kind switch in three TUs for one
element kind (`feedback_coherent_no_forks`); a tag stored IN the object
changes the layout of every struct (the scheduler-scale `_Static_assert`
records, `Out[T]`, `@extern` handles) and is the wrong tag anyway (the tag is
per-sum declaration order, an object would need a global id and a remap per
sum); pointer-tagging the low bits caps variants at 15 and hides a
representation trick behind every read; struct-of-arrays pairs every
mutating helper. The cell is the one option that adds zero runtime types and
zero new value models, and it is the option the tree already chose once.

### 3.2 Gap 3 — a hoisted-receiver ATTR store

> **The ATTR-store arm admits an INDEX base (a list or dict of structs)
> by hoisting the receiver into a typed temp evaluated ONCE, then performing
> the existing NULL-checked store through the temp. The IDENT/ATTR base arms
> keep their current, byte-identical emission.**

```c
{
    struct velo_user_P *velo__lv = <ps[1] lowered as an rvalue>;   /* bounds + err */
    int64_t velo__rv = <rhs>;                                       /* VM order: base, rhs */
    if (*velo__err == VELO_SUCCESS) {
        if (velo__lv != NULL) { velo__lv->x = velo__rv; } else { velo_cgfault(velo__err); }
    }
}
```

- **Gate**: the base-kind whitelist at `codegen_gate.c:4734-4735` becomes a
  named recursive predicate `attr_store_base_ok(n)`: IDENT; ATTR whose own
  base is ok; INDEX whose container is a `CT_LIST_I64` of structs or a
  `CT_DICT_*` with a struct value, with the container's base ∈ {IDENT, ATTR}
  and the index native — i.e. exactly the reads the INDEX-rvalue path already
  lowers. `lst[i].a.b = v` (ATTR on ATTR on INDEX) falls out of the recursion.
  `+=`/`-=` follow the same arm (the temp makes the read-modify-write single-
  evaluation for free).
- **Emitter**: one new arm in `case VELO_AST_ASSIGN` (`codegen.c:18404`
  neighbourhood) keyed on "base is not IDENT/ATTR", reusing `lower_native_expr`
  for the base (the indexed read already emits the bounds-checked
  `velo_cglist_i64_get` / `velo_cgdict_get` with the struct cast) and the
  existing field-resolution (`:18410-18417`) and rhs widening (`:18437-18439`).
  Eval order base → rhs → store matches `compiler.c:3913` → `compile_expr(b)`
  → `SET_FIELD`.
- **Why not hoist for IDENT/ATTR bases too**: it would change the emitted text
  of every existing field store, which the `echo_module_generated_fresh` gate
  turns into a regeneration of every checked-in `modules/*/*.gen.c` and a
  large parity-output churn, for no semantic gain (those bases are
  side-effect-free by the whitelist). DEC-LG-4 offers the unified form as the
  alternative.
- Gap 3 does not interact with gaps 1/2: a sum has no fields, so
  `xs[i].f = v` on a `List[Shape]` is a checker error on both backends.

### 3.3 A named decline for what remains declined

Today the element refusal has no name (§2.3): `--why-not-native` reports
only the block's statement line. Whatever S2 leaves declined — the boundary
crossing until S6, and any shape S2 fences deliberately — gets a
`CG_DECLINE(n, "a sum/protocol container does not cross a task boundary yet")`
class message at the site that refuses it, per the "a gate that cannot say
why it refused is the thing you interrogate most" rule.

## 4. Decisions — DEC-LG-\*

Each has a RECOMMENDATION; rule "as recommended" or pick an alternative.

- **DEC-LG-1 — The tagged-container representation (gap 1).**
  RECOMMENDATION: **an arena-minted, immutable `velo_cgproto` cell per
  element, pointer in the existing 64-bit slot, deref on read — the tuple
  precedent (`codegen_internal.h:231-234`), one new predicate `ct_slot_cell`,
  no new runtime container type.** Rationale: zero new value models, zero
  new runtime types, the widening/None/match/dispatch/copy code for the pair
  is reused unchanged, and the site list is already enumerated by the
  `CT_TUPLE` arms. Cost: 16 bytes of arena per element store (arena memory,
  freed with the task) and one pointer indirection per read. *Alternatives:*
  (a) a second list runtime `velo_list_proto` with 16-byte slots — a parallel
  helper family (~15 helpers) and a new arm in every element-kind switch
  across three TUs, the "parallel value model" the no-forks feedback forbids;
  (b) a global type-id header in every emitted struct so the object IS the
  tag and a plain `velo_list_i64` of object pointers suffices — changes every
  struct's layout (scheduler-scale's `_Static_assert`ed records, `Out[T]`,
  `@extern` handles, `@align`) and the existing tag is per-sum declaration
  order, so `match` would need a per-sum remap anyway; (c) pointer-tagging
  the low bits of the object pointer (`VELO_ARENA_ALIGN` frees them) — caps a
  sum at 15 variants, None needs a sentinel, and every read hides a
  representation trick, the thing `feedback_representation_vs_semantics`
  warns against; (d) struct-of-arrays (a parallel tag list) — pairs every
  mutating helper (append/pop/slice/insert/remove) and every site.

- **DEC-LG-2 — Gap 2 is not a separate design.** RECOMMENDATION: **`List[<
  protocol>]` (param, local, field, loop) is admitted by the SAME predicate
  change; protocol dispatch stays the per-(protocol, method) `switch` on the
  tag, invoked on the by-value pair read from the cell; no per-element
  dispatch table and no per-list vtable.** Rationale: `ct_is_cgproto` already
  unifies the two, `is_dispatch` keys on the receiver's ctype and never sees
  the container. *Alternatives:* (a) a per-list method table — a second
  dispatch mechanism for the same protocol; (b) keep protocol lists declined
  until a separate slice — leaves a widened predicate that admits the type
  while a protocol-specific site refuses it, which is exactly the gate/emitter
  drift to avoid; the S4 pin exists to catch such a site, not to build one.

- **DEC-LG-3 — Sequencing.** RECOMMENDATION: **gap 3 first (one slice, a
  warm-up on the ASSIGN arm, independent of the cell work), then the gap-1/2
  ladder S2→S5, then the boundary slice S6, then docs.** Rationale: S1 is
  the smallest pinnable unit and its files overlap S2's, so it cannot run
  concurrently anyway — better first than interleaved; S2 is the biggest and
  riskiest and should start from a clean tree with the fence-lift probe.
  *Alternatives:* (a) gap 1 first because it is the biggest value — accepted
  if the user prefers value-first; nothing in S1 is a prerequisite for S2;
  (b) gap 3 deferred entirely — the alias workaround exists (gap3b), but a
  VM-only shape this common is the class the sweep exists to close.

- **DEC-LG-4 — The indexed-lvalue store (gap 3).** RECOMMENDATION: **a new
  ATTR-store arm for a non-IDENT/ATTR base that hoists the receiver into a
  typed temp evaluated once; a recursive named predicate `attr_store_base_ok`
  in the gate; the IDENT/ATTR arms unchanged and byte-identical.**
  *Alternatives:* (a) hoist for EVERY base (one arm, no whitelist) —
  cleaner, but regenerates every checked-in `.gen.c` and churns parity output
  for no semantic gain; acceptable if the user prefers one path over
  stability; (b) admit INDEX bases by re-lowering the base twice like the
  ATTR arm does — rejected: the double evaluation is what the whitelist
  guards, and a side-effecting index (`ps[idx.pop()].x = v`) would diverge
  from the VM's single evaluation, the costliest class.

- **DEC-LG-5 — Scope of the container kinds.** RECOMMENDATION: **IN: List,
  Dict VALUE, uniform-tuple and heterogeneous-tuple positions, a `List[S]`
  struct field (all reached by the one predicate or the field-ctype path);
  OUT by construction: Set element and dict KEY (checker), `in`, `==`.**
  Sum-typed struct FIELDS already lower and need nothing. *Alternatives:*
  (a) List only in the first ladder, Dict/tuple/field later — rejected: they
  share the predicate, so admitting one while a sibling site is unpinned is
  a silent widening; pin them in S5 rather than fence them; (b) widen the
  set rule too — a separate checker decision (`__eq__`/`__hash__` on a sum has
  no meaning today), not a lowering gap.

- **DEC-LG-6 — Cell immutability.** RECOMMENDATION: **every store mints a
  fresh cell; a cell is never overwritten in place.** Rationale: `xs[:]`,
  `xs.copy()`-style dups and slices copy slots RAW (`velo_cglist_i64_dup`,
  `_slice`), so two lists share cells; an in-place overwrite of `xs[i]` would
  mutate `ys[i]` — the VM's `xs[i] = v` rebinds one slot (probe nb6: an alias
  read before the store keeps its old value). Immutability is the exact
  argument the tuple comment makes. Cost: a store in a hot loop grows the
  arena by 16 bytes per iteration. *Alternative:* in-place overwrite (zero
  allocation per store) — rejected for the shared-cell aliasing above; it
  could be revisited only with a copy-on-write dup, which is a different
  epic.

- **DEC-LG-7 — None element encoding.** RECOMMENDATION: **a None element is
  a real cell holding `{VELO_CGPROTO_NONE_TAG, NULL}`; a ZERO slot means only
  "OOM-latched" and reads as the None pair.** One rule for every read, and
  the OOM sentinel stays distinguishable from a stored None by the latch, not
  by the slot. *Alternative:* encode None as a NULL slot (no cell) — saves 16
  bytes per None and makes every read branch on the slot; rejected for having
  two spellings of one value.

- **DEC-LG-8 — Boundary crossing of a container of sums/protocols.**
  RECOMMENDATION: **a separate, last slice (S6) with a per-element
  `velo_cgproto_copy` dup routed through `container_dup_fn`; until it lands
  the boundary gate DECLINES the kind with a NAMED reason.** Rationale: the
  scalar sum-boundary arc took three examples' worth of slices
  (`sum_await_result`, `sum_select`, `protocol_spawn_arg`) and each was a
  region-ownership question; folding it into S2 makes the biggest slice
  bigger. *Alternatives:* (a) in S2 — rejected for size; (b) never (VM-only
  across boundaries) — rejected: `docs/dap-design.md`'s DAP handler is exactly
  a sum-list crossing a task boundary, and the cost is one dup helper.

- **DEC-LG-9 — Naming.** RECOMMENDATION: **no R-entry; no rename of `CT_ANY`.** (Superseded: renamed `CT_SUM`, gitea #798.)
  Nothing user-visible changes (no new syntax, no new stdlib row); the ctype's
  historical name is internal and renaming it is churn in a file another
  agent is editing. *Alternative:* rename `CT_ANY`→`CT_SUM` in a docs/rename
  slice after the ladder — fine as a follow-up, not part of this epic.

- **DEC-LG-10 — The named-decline rule.** RECOMMENDATION: **S2 adds a
  `CG_DECLINE` naming the sum/protocol element at every site that still
  refuses it (the boundary until S6), and S1 names the refused lvalue base.**
  *Alternative:* leave the by-omission refusal — rejected; this round spent
  its first hour locating a refusal that a one-line decline would have named.

## 5. Slice ladder (if all DEC-LG-\* rule as recommended)

Sonnet-sized, each pinnable on BOTH backends via `assert_codegen` cases in
`tests/lang_cases/codegen/` (compile AND run the emitted C, diff against
the VM). Every gate lift lands **in the same commit** as its emitter arm.
**File collisions: S1–S6 ALL touch `codegen.c` and `codegen_gate.c`, so they
are strictly serial with each other and with any other slice on those files
(the agent editing parser/typecheck/compiler/codegen concurrently today must
be off `codegen.c` first). None touches `typecheck.c`, `parser.c` or
`compiler.c` — the VM side already runs every shape.**

- **LG-S1 — `lst[i].field = v` (gap 3).** Gate: `attr_store_base_ok`
  replaces the whitelist at `codegen_gate.c:4734-4735` (INDEX bases over a
  list/dict of structs, recursive through ATTR). Emitter: the hoisted-temp
  arm beside `codegen.c:18404`. Pins: `ps[1].x = 30`, `ps[0].y += 5`,
  `d["a"].x = v`, `lst[i].a.b = v`, a side-effecting index
  (`ps[idx.pop()].x = 1` — the index must be evaluated once; the VM's `len(idx)`
  afterwards is the oracle), an out-of-range index faulting on both. Teeth:
  `tools/teeth_run.sh` reverting both files — every case must return to
  DECLINE (parity 3), never a wrong answer. Files: `codegen_gate.c`,
  `codegen.c`.

- **LG-S2 — the cell (gap 1 core, sync).** **THE BIGGEST AND RISKIEST.**
  Step 0, per CLAUDE.md: lift `ct_slot_storable` in a `tools/scratch_copy.sh`
  throwaway, emit gap1/gap1e/nb6, and READ the compile errors — that is the
  real site list, not this doc's. Then: `ct_slot_cell` (named predicate, doc
  lists its readers), `velo_cgproto_cell` in the prelude, arms in
  `lower_slot_store`, `lower_slot_read_open`/`_close`, `cg_slot_expr`,
  `lower_list_elem_read`, the index-assign store (`:18611-18690`), the
  list-literal path (`:13789-13804`), `append`/`pop`/`slice`; the render
  path; the boundary-admission sites re-read and given the S6 named decline.
  Pins: gap1 (literal + for + index), gap1e (append), nb6 (None element,
  wildcard arm, alias-then-rebind, `len`), `print(xs)` → `[#Circle, #Rect]`,
  a list comprehension over a `List[Shape]`, a slice `xs[0:1]`, a `pop()`
  matched. Teeth: revert the predicate — DECLINE, never a wrong answer. Files:
  `codegen.c`, `codegen_gate.c`, `codegen_internal.h` (the predicate's
  prototype). The risk to watch: a slot site keyed on `ct_is_ptr(elem)` that
  treats "not a pointer" as "a raw int64" and silently mis-casts a cell —
  parity on every pin above is the net, and `tools/parity-asan.sh` on each
  (an emitted-C use-after-free prints the right answer without ASan; #60
  slice 3 shipped two).

- **LG-S3 — async and generator walkers.** Expected largely free
  (`codegen_async.c:5201`, `:8538` call the shared read), but pinned, not
  assumed: a `List[Shape]` LOCAL held across a park inside `with Domain()`
  (persisted in the task struct), an async `for s in xs` with a `sleep`
  inside, a generator yielding from a `List[Shape]`, a `match` on the element
  inside the async walker. Files: `codegen_async.c` (+ `codegen.c` if a site
  is found).

- **LG-S4 — `List[<protocol>]` (gap 2).** Pins only unless a site leaks:
  gap2 (param), gap2b (local + `s.area()` in a loop), `for s in self.items`
  over a `List[<protocol>]` field inside a method (`codegen_gate.c:5000-5003`
  names this shape), a None element reaching dispatch (the obj guard faults,
  both backends). Files: `codegen.c`/`codegen_gate.c` only if S2 left a
  protocol-specific refusal.

- **LG-S5 — the siblings on the same predicate.** Pins: `Dict[str, Shape]`
  (gap1c) and `Dict[int, Shape]` incl. `d[k] = v` and `d[k] += ...` declined
  (non-scalar value), `Tuple[Shape, int]` (nb2), `Tuple[Shape, Shape]`, a
  `List[Shape]` STRUCT FIELD (gap1h — the `json` v2 unblock, cross-reference
  `docs/dap-design.md` fact 3), a list comprehension building a
  `List[Shape]`. Files: `codegen.c`/`codegen_gate.c` for whatever refuses.

- **LG-S6 — the boundary (DEC-LG-8).** `velo_cglist_proto_dup` (per-element
  `velo_cgproto_copy` into the destination arena, fresh cells), routed through
  `container_dup_fn` (`codegen.c:7396`), admitted by
  `container_crosses_boundary_ok_rec` under the existing every-variant-
  copyable rule; the S2 named decline retired. **SHIPPED `ac0fb99c`.** Pins: nb8
  (spawn arg), an awaited `List[Shape]` result, `Chan[List[Shape]]`, and the
  `List[Shape]` STRUCT FIELD crossing (await direction — the toothed one, a
  parent outlives its spawned child so the spawn-arg direction cannot dangle);
  `tools/parity-asan.sh` on all (a dangling cell is invisible without ASan, and
  the surgical proof is: neuter `container_dup_fn`'s cgproto branch → ASan
  reports `heap-use-after-free in velo_cgproto_slot_get`). **CORRECTION:** a
  `select` capture of a `List[Shape]` future is NOT this slice's shape and stays
  DECLINED — `native_select_ok` admits no container future capture of ANY
  element kind (a pre-existing, broader gap, pinned here as a decline). Deep-copy
  crossing for `Dict[K, sum]` values and `Tuple[sum, …]` spawn args also stays
  out (different dup mechanisms), pinned as declines. Files: `codegen.c`,
  `codegen_gate.c`, `codegen_internal.h`.

- **LG-S7 — docs closer** (`tools/verify.sh --fast`): `docs/lang/README.md:
  5453-5464` rewritten (the paragraph that documents the gap), an
  `examples/list_of_sums.velo` and `examples/protocol_list.velo` (both must
  lower — `examples_lower_natively` grows by two), `docs/dap-design.md` fact 3
  annotated, `docs/backlog.md`, this doc's status flipped to SHIPPED.

## 6. Naming

**No R-entry is needed under the recommendation** (DEC-LG-9). The naming
freeze (`docs/lang/naming.md`) governs user-visible names; this epic adds no
syntax, no stdlib row, no diagnostic that a program depends on. Internal
names introduced: `ct_slot_cell`, `attr_store_base_ok`, `velo_cgproto_cell`,
`velo_cglist_proto_dup` — the `velo_cg*` prefix and the `_ok` predicate suffix
follow the existing emitter conventions.

## 7. Follow-ups found by this census (NOT this epic)

- `kind_name` (`typecheck.c:1851`) has no `TY_SUM` arm and falls to
  `"any"`, so the set-element rejection named a sum as `any`. FIXED by gitea
  #763: `hashable_key_ok` prints `tn()`.
- The dict-COMPREHENSION value gate (`codegen_gate.c:492-497`) hardcodes a
  narrower value set than the dict LITERAL gate (`:1840`, via
  `ct_slot_storable`) and its comment's rationale ("the dict would alias it")
  does not hold for the literal path that admits exactly those kinds. Either
  the literal is over-admitted or the comprehension is over-declined;
  unverified which, and it must not be widened as a side effect of S2.
- The constant-index ATTR READ `ps[1].x` emits `velo_cglist_i64_get` twice
  inside a ternary (probe gap3b.c lines 118-119) — harmless (parity ok with a
  side-effecting index, nb4, because that path hoists), but a hoisted read
  would halve the bounds checks; a perf nit, not a correctness one.

- **A different boundary widening, same neighbourhood, gitea #107 (closed,
  after this epic): a fallible task's STRUCT ok half** (`-> S ! E`) now
  crosses a spawn/await and a sync-call-to-async, keyed on the SAME
  boundary-copyability predicate `struct_decl_boundary_copyable` this
  epic's LG-S6 dup machinery already relies on for a plain struct result —
  `eu_cname_buf`'s ok-half whitelist (codegen.c) widened from int/float/
  bool/str to admit a boundary-copyable struct too, one shared predicate
  (`struct_decl_crosses_boundary_ok`) rather than a second copy of the
  admission rule. Distinct axis from DEC-LG-8 above (a SUM/PROTOCOL ok half
  — `json.velo`'s `parse -> Json ! JsonError` — stays open; CT_SUM/
  CT_PROTOCOL were not touched). See `docs/http-server-design.md`'s S3
  finding 2 for the full argument and the two pre-existing TRYPROP/async-
  return gaps this widening's fence-lift found alongside it, and the
  `native_fallible_struct_*` cases in `tests/lang_cases/codegen/` for
  the pin.

## 8. Method — the probes

All under the session scratchpad (`…/scratchpad/probes/`), never the repo;
run as `build/src/velo --quiet <p>`, `build/src/velo --emit-c
--why-not-native <p>`, `tools/parity.sh <p>`: `gap1_list_sum`, `gap1b_sum_field`,
`gap1c_dict_sum`, `gap1d_sum_local`, `gap1e_append`, `gap1f_param`,
`gap1g_set_sum`, `gap1h_list_sum_field`, `gap1i_none_sum`, `gap2_list_proto`,
`gap2b_list_proto_local`, `gap3_index_field_assign`, `gap3b_alias_assign`,
`gap3c_dict_field_assign`, `nb1_invariance`, `nb2_tuple_sum`, `nb3_chan_sum`,
`nb4_double_eval`, `nb5_list_tuple`, `nb6_none_elem`, `nb7_list_ops`,
`nb8_boundary`; emitted C read for `gap1d_sum_local`, `gap3b_alias_assign`,
`nb5_list_tuple` and `examples/shapes.velo`. Their sources are worth
re-creating as the S1/S2/S5/S6 parity cases nearly verbatim.
