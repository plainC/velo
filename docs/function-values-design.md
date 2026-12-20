<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Function values, closures and lambdas -- one typed closure on both backends (design round, gitea #567)

## Current state (2026-10-23): DEC-567-1..10 RULED (all recommendations); S0-S6 ALL LANDED (S4 the FUNC crossing row, 2026-10-23)

**What this is.** #563 §9's gap family: only a `(int) -> int` lambda /
task-as-value lowers natively (#101). Census §1, measurement §2, ONE typed
closure §3: a pointer to a `{owner, layout, fn, slots[]}` record (capture
block = a #560 layout), the capture set computed ONCE (`capture_plan.c`),
a typed per-signature ABI, a `FUNC` crossing row that COPIES by the layout.
S0-S6 (§4) retire #341, #558, #101 and the boxing census's CT_FUNC entry;
DECs §5 (USER RULED, all recommendations, 2026-10-16); #372 shapes §6.

**Landed: S4 the FUNC crossing row (2026-10-23).** `VELO_LANG_CROSS_ROW_FUNC`
(E1 COPY, E2 / E4 SHARE, E5 / E6 COPY, E3 / E7 / E8 REFUSE); the VM's deep
copy re-mints a record by its capture layout; the checker refuses a lambda
capturing a Socket / File / Chan / Future / TlsConn AT THE LAMBDA (DEC-567-10
(a), RULED 2026-10-23, §5); native copies through the record's
layout word (`velo_cgcaplayout_<i>`) + per-signature dispatchers, admits E1 /
E4 / E5 on `fn_sig_crosses_boundary_ok`, declines E6 by name. 16 absolute
rows; named declines: a `select` capture, an uncopyable capture, E2 (a capture that is not by value), E7
(a tuple with a function position crosses since #709: `tup_cname_buf`
spells the position `f_<mangle>`, and a tuple capture copies through
`_copy__rec`). Shape 5 wired (§6.1).
Detail, proofs, plants: §4.1.

**Landed: S0** the capture plan (`capture_plan.{h,c}`, #341 retired; both
backends read it, one 32-capture cap), **S1** the prototype block + a
growable registry (#558), **S2** the typed per-signature ABI (#101, #617:
`velo_cgfn_<m>`, `fn_type_native`, every decline named), **S3** the
record (F6's layout split closed): `closure.h`'s `struct velo_lang_closure
{owner; layout; fn; slots[]}` on BOTH backends, a function value is a
POINTER to it -- the VM mints it in the struct arena by an interned
capture layout (`velo_lang_capture_layouts_intern`; `closure_pool`
deleted; a capture-less value is a static record), native spells it
`velo_cgclosure_<m>` + `struct velo_cgrec_<i>` and calls through
`velo_cgcall_<m>` (one read of the callee, sequenced first); function
values ride List / Dict slots, tuple positions and struct fields natively
(p09 / p11 / p24). Per-slice detail, proofs, plants: §4.1. Measured S3:
§2.2a (VM 85 -> 31 B per minted closure; native 16 -> 31 B, the record
header now travels with the captures). **S5** the checker's holes F5-F8
(§4.1): `Func` RESERVED-ONLY (#621), an expected return flows into a lambda
body (#622), `o.f(x)` field-before-method (#620), generic unification
through a signature + the persisted sig compared (#619); with them #660
(the resolved-AST verifier's subscript-callee arm) and #658 (a value-less
declaration is not an assignment). After S5 (§4.1): #666 (a lambda as a
parameter default types against the declared type) and #654 (a lambda ADOPTS
an expected return its body widens to, converting at its own return).
Still declining, by name: a function value as a sync-call ARGUMENT (E2) when
a lambda of its signature captures anything but a scalar, enum, str or such a function value
(gitea #1996: the other signatures cross, as the E1 copy, `fn_sig_copy_is_share`), a
`select` capture of one (E6), a closure whose captures are not
boundary-copyable, a lambda in an enum / protocol method or a generic
struct's template (a struct method's lambda lowers, and a comprehension
in a lambda body, bar a nested lambda's, a multi-`for`, an f-string hole's
and an unpacking `.items()` one, #1801), a value-less
declaration (`mut f: T`, named since #658), a conversion
at a call through a value (`fn_value_fits_slot`; the checker is invariant
since gitea #643), a generator / parking task read as a value, a
None-returning function type anywhere.

**S6 landed (the #372 shapes, §6.1):** `tools/fuzz.sh --fnval S` builds
shapes 1, 2, 3, 4 and 6; shape 5 (CROSSING) landed with S4 (`--fnval 5`
builds an `fvx()` task: a spawn-arg closure with a heap capture and a parent
write after the spawn, an awaited closure, an `FnBox` and a List that cross;
1000 seeds clean, §6.1). The coverage counter gains the
function `Type` (`TypeForm.is_func` / `func_ret`: 3/7 -> 5/7 on
`fuzz_smoke`) and the lambda as `Shape.fn_lambda` (ast has no `Lambda`).

**Measured (§2, master f7d6f1a3, 37 probes).** Native then: `(int) -> int`
with int captures only; every other shape DECLINED safely (no mislowering).
Findings F1-F8 in §2.3: F1/F2 fixed (S1, S0+S1), F3 done (S2), F4 the
spawn-ARG / RESULT edge (S4), F5-F8 the checker's holes (S5, done).
Refused since S5, each with a message row: a generic struct FIELD typed as
a function of its own parameter (`f: (T) -> T`; native cannot substitute
through a field's signature yet), a lambda whose parameter type still
holds an unbound generic var, a function-typed field beside a same-named
method.

**Target (§3).** `velo_lang_closure {owner; layout; fn; slots[]}`: ONE
pointer on both backends, `layout` interned per lambda from the capture
plan, the call ABI the function TYPE's (S2's typedefs), a
`VELO_LANG_CROSS_ROW_FUNC` that COPIES by its capture layout on E1/E5/E6,
SHAREs on E2/E4, REFUSEs on E7. **Slices (§4):** S0, S1, S2, S3 DONE -> S4
the FUNC crossing row (Fable, DONE 2026-10-23) -> S5 the checker's holes
F5-F8 (Opus, DONE) -> S6 #372 shapes (Opus, §6; DONE, shape 5 with S4).
**Not this round:** a lambda
body reaching a parking callee (DEC-567-9), bound methods (DEC-567-7).

---

## 1. Census (master f7d6f1a3)

### 1.1 The language surface

A lambda is `lambda p0, p1, ...: <expr>` (one expression; parameter types
come ONLY from an expected function type -- `typecheck_expr.c:2659-2686`,
"cannot infer the type of lambda parameter"); a bare task name or `m.f` is a
capture-less function value (`typecheck_expr.c:2005-2035`, `:1380-1414`; a
generic task is refused, the main entry is refused). The type is `(P0, P1)
-> R`, nesting allowed; assignability was contravariant in params and
covariant in the return (`typecheck_types.c:1848`; INVARIANT since gitea #643 --
the VM read an unconverted int as a float), invariant inside a
container (`:1563`); `type_same` compares by sig POINTER (`:1644`,
"conservative"). The opaque `Func` annotation accepts any arity and a call
yields `any` (`typecheck_sig.c:879-905`) -- which the static checker then
rejects ("expression has no static type"), so `Func` is unusable (F7). A
lambda body may not contain `!` (`typecheck_expr.c:1955`). A function value
is not a channel element (`chan_elem_boundary_ok`, probe p18b), not
exportable (`typecheck_decl.c:2538`, DEC-X-13), may carry a handle
(`typecheck_place.c:378`) and pins its placement (`:462`,
`VELO_LANG_PIN_ARG_FUNC`); a lambda capturing a moved TLS value is refused
(`typecheck_tlsctx.c:911`, DEC-460-1). A function type's SIGNATURE is
dropped when the type is persisted: `typecheck.c:293` maps `TY_FUNC` to
`VELO_LT_FUNC` and `velo_lang_type` (`type.h:161`) has no sig slot, so
`desc_type_same` (`typecheck_decl.c:963-976`) calls ANY two function types
the same and `mangle_type` (`:83`) spells the shape from the tc-side sig
only; `type_has_var` (`typecheck_sig.c:~918`) walks `elem`/`key`/`elems`,
never a sig (F5). The reference text: `docs/lang/README.md` ~9489
("First-class functions"), ~884 (a call through a value and waiting
callees), ~7769 (what still boxes).

### 1.2 The VM

| Path | Where | What it does |
|---|---|---|
| Lambda slots | `compiler.c:7529` `assign_lambda_slots` | numbers every LAMBDA in program order into `node->aux` (outer before inner) |
| Capture set | `compiler.c:1352` `lambda_collect_captures` | SCOPE-AWARE: threads a `bound` set through nested LAMBDA params and COMPREHENSION vars; a free identifier that is an enclosing local (`local_get`) is a capture, first-appearance order, deduped; cap `VELO_LANG_MAX_CAPTURES` = 32 (`:1328`), overflow = compile error |
| Make | `compiler.c:1433` `compile_lambda` | `LOAD` each capture's slot, `MAKE_CLOSURE (idx<<8 \| nc)`; the body is its own chunk whose locals are `[captures..., params...]`; a capture's type is the ENCLOSING slot's (`:1523`); the lambda has NO fault site of its own (the calling statement's, `:1508`, #563 S5) |
| Task-as-value | `compiler.c:2969-2985`, `:4805-4818` | bare name / `m.f` -> `MAKE_CLOSURE (fn<<8 \| 0)` |
| Call through a value | `compiler.c:3928-3950` | a non-name callee or a local holding a Func: push callee, args, `CALL_VALUE argc` (an `emit_park` site) |
| Runtime object | `include/velo/lang/closure.h` | `{owner; int fn_index; velo_lang_capture_t *captures (16-byte tagged values); ncaptures}`, pool-minted (`vm.c:332` `closure_pool`, freed at teardown) |
| MAKE_CLOSURE / CALL_VALUE | `vm_ops_call.inc:390`, `:414` | mint + copy the stack values into `captures[]`; call = arity check, captures -> leading locals, args after, new frame (`vm_ops_funcval.spec`) |
| Value kind | `value.h:41` `VELO_LANG_FUNC`; `slot.c:104`; `vm.c:1313/1364/1541/1615` | a pointer slot (`slot.h`: "function value -> its pointer"), pool-owned, borrows a per-run pool |
| Crossing | `vm.c:2063` | the deep copy REFUSED a Func ("cannot cross a task boundary"); E1 SHARED it (`crossing.c:94`; `vm.velo` `func_spawn_arg_shared`, now `func_spawn_arg_copied` -- S4 copies, see Current state) |
| Render / eq / hash | `render.h:656` `<function>`; `==` is a type error (p15); not hashable (not a key / set element) | |

### 1.3 The native backend

| Path | Where | What it does |
|---|---|---|
| ctype | `codegen_ctype.c:336-340` | `VELO_LT_FUNC` -> `CT_FUNC`, "opaque, the `(int)->int` shape is enforced at the gate"; zero value `(velo_cgclosure){0, NULL}` (`:511`); in `ct_is_native` (`:536`); spelled `velo_cgclosure` (`codegen_types.c:1066`) |
| Representation | `codegen_struct.c:2411` `emit_closure_typedef` | a 16-byte BY-VALUE fat pointer `{int64_t (*velo__fn)(ctx..., void *env, int64_t); void *velo__env}` |
| Registry | `codegen_types.c:2201` `register_closures_walk`, `:2319` | every LAMBDA (with its enclosing task) and every task-as-value / `m.f` (`VELO_CG_MAX_LAMBDAS` = 64, `codegen_internal.h:146`) -- growable since S1, no program cap; run BEFORE gating (`codegen_program.c:1584`); `native_has_closures` (`:380`) emits the typedef + helpers program-wide |
| Capture set | `codegen_types.c:2132` `collect_lambda_caps` | FLAT: an identifier that is not the lambda's own param and `is_bound_in_task(encl)` is a capture -- a nested lambda's params / a comprehension var are NOT bound (#341); stops SILENTLY at `*n >= VELO_CG_MAX_LAMBDAS` (64, `:2136`; the gate's `caps[]` is sized by the same constant, `codegen_gate.c:1461`) where the VM fails loudly at 32 (DEC-567-8) |
| Helpers | `codegen_struct.c:2425` `emit_closure_helpers` | per lambda: `struct velo_cgenv_<i>` of `int64_t` captures, `velo_cglambda_<i>(ctx..., void *envp, int64_t p)` re-materialising captures as locals, body lowered with `cur_native_task = encl` and the plan's fault site; `velo_cglambda_<i>_make(arena, caps...)` arena-allocates the env; `:2561` a `velo_cgthunk_<task>` per value task. Emitted in registry order with NO prototypes (F1) |
| Gate | `codegen_gate.c:1078-1090` IDENT, `:1412-1422` ATTR (`task_is_int_int`, `codegen_types.c:2173`); `:1450-1473` LAMBDA (one param, int body, every capture `CT_INT`); `:1686-1693` CALL through a value (simple callee, exactly one int arg) | each arm a bare `return false` (F3); a lambda BODY calling a parking task hits the generic plain-symbol decline (`:2245`, "the callee has no plain symbol"), not a call-through-value arm |
| Emit | `codegen_expr.c:274-290` IDENT / `:1034` ATTR -> `cx_emit_task_closure` (`codegen.c:1021`); `:324-345` LAMBDA -> `velo_cglambda_<i>_make(velo__arena, <caps by current allocation>)`; `:2103-2126` `f(x)` -> `f.velo__fn(ctx..., f.velo__env, x)` (callee read twice, hence "simple") | |
| Crossing | `codegen.c:3510-3533` (the note), `codegen_cross.c:526` / `codegen_internal.h:2442` `CG_CROSS_OTHER` | CT_FUNC is on NO boundary allow-list: spawn arg (`codegen_gate_spawn.c:718`), await result (`:1102`), select, channel all decline |
| ABI assumptions elsewhere | `codegen_eq.c:161-172`; `codegen_classify.c:83-90`, `:462-483`; `codegen_feature.c:1628-1653` | "a native closure is always `(int) -> int`, so its return can never be fallible"; the `ctype_of(n->a) != CT_FUNC` exclusions (#192) keep a local closure from being read as a same-named builtin / task |
| Lambda in the async walks | `codegen_async.c:864`, `:882` | a lambda body is excluded from the with / call counts (it cannot park natively) |

### 1.4 The shared seams this design builds on

- `crossing.c:86`: `VELO_LT_FUNC` projects to `VELO_LANG_CROSS_ROW_OTHER`
  (coarse: func, future, range, None, var; "split it when a reader needs
  one apart"). E1 SHAREs OTHER (`:94`); the result edges REFUSE it (`:194`;
  for a func the VM's deep copy refuses at run time, for range/None "a
  refusal only native enforces today").
- `include/velo/lang/struct.h:61-110`: `velo_lang_struct_layout_t {decl,
  targs[], ntargs, typed, nfields, size, align, all_scalar, kinds[],
  offsets[], ftypes[]}` + `{owner, layout, int64_t slots[]}` (#560 §4;
  `velo_lang_struct_layout_memcpyable`, S6). Its `decl` is a STRUCT_DECL
  that MATCH_TYPE, dispatch and render read, and its `kinds[]` are built
  from the decl's FIELD rtypes -- a lambda has no FIELDs, so the capture
  block is a NEW interner entry over the same record (§3.1), not a reuse
  of the struct interner.
- `slot.h`: the one 8-byte codec (int/enum/char/bool bare, float as IEEE
  bits, every heap object its pointer, a cell kind an inline `{tag, obj}`).
- `exit_plan.h` / `fault_plan.h` / `cancel_plan.h` (#563 S0/S5, #154): a
  per-program side table computed once over the checked AST, `_create` /
  `_find(node)` / `_print` / `_trace`, a `--dump-*` flag and a recorder
  cross-check unit test -- the K2/K3 pattern the capture plan copies.
- `docs/lang/resolved-ast.md` (#323): the field x kind contract for a stamp
  on the node; a LAMBDA's `aux` is ALREADY taken by the VM's function-table
  slot (`compiler.c:7534`), which is why the capture set goes in a side
  table, not a stamp (DEC-567-2).

## 2. Measurement (probes under `/var/tmp/velo-scratch/fnval-probes`, `tools/parity.sh`, `--why-not-native`)

### 2.1 What lowers natively today, what declines, what diverges

| Probe | Shape | VM | Native | parity rc |
|---|---|---|---|---|
| p01 | `(int) -> int` lambda, int capture, passed to `apply` | 15 6 | native | 0 |
| p12 | a task returning a lambda (closures_2) | 110 13 | native | 0 |
| p23 | capture-by-value snapshot of a `mut` int | 2 99 | native | 0 |
| p32 | a lambda written inline as a call argument, capturing | 42 | native | 0 |
| p33 | 1000 closures minted in a loop, each capturing the loop var | 500500 | native | 0 |
| p10b | a struct FIELD `f: (int) -> int`, read into a local, called | dbl 42 | native | 0 |
| p02 | `(int, int) -> int` lambda | 42 | DECLINE (statement funnel only) | 3 |
| p03 | `() -> int` lambda capturing | 1 | DECLINE | 3 |
| p04 / p05 / p06 | `(str) -> str`, `(float) -> float`, `(Point) -> int` | hi! / 5 / 7 | DECLINE | 3 |
| p07 / p08 / p31 | an `(int) -> int` lambda capturing a str / a List[int] / a float+bool | 4 / 20 / 3 | DECLINE | 3 |
| p09 / p11 / p24 | `List[(int) -> int]` / `Dict[str, (int) -> int]` / `Tuple[(int) -> int, int]` | 16 / 42 / 15 | DECLINE | 3 |
| p20 | a `(int, int) -> int` task used as a value | 42 | DECLINE | 3 |
| p27 | `compose`: a lambda capturing two function values | 50 | DECLINE | 3 |
| p30 | a lambda body calling a parking task (`vm.velo` `closure_parks_across_call`) | 42 | DECLINE `codegen_gate.c:2245` (the plain-symbol decline, reached by the direct call inside the body) | 3 |
| p16b | `print(f)` | `<function>` | DECLINE | 3 |
| p17 | a function value as a spawn ARGUMENT | 42 (SHARED) | DECLINE `codegen_gate_spawn.c:718` | 3 |
| p29 | a function value as an AWAIT RESULT | **runtime error** "awaited task failed" (the deep copy refuses FUNC) | DECLINE `:1102` | 3 (F4) |
| p36 / p35b | a `List[(int) -> int]` / a struct holding a function value as a spawn argument | **runtime error** "the task failed with no detail recorded (error 2)" | DECLINE | 3 (F4) |
| p13 | #558: a lambda nested in a lambda's call argument | 7 | **gate accepts, C does not compile** | **4** (F1) |
| p14 | #341: a nested lambda's param `q` shadowing a task-local `q` | 4 7 | **gate accepts, C does not compile** (`unused variable 'q'`) | **4** (F2) |
| p15 | `f == g` | type error on both ("'==' is not defined for (int) -> int and (int) -> int") | same | 3 |
| p16 | `str(f)` | type error on both ("str() cannot take (int) -> int") | same | 3 |
| p18b | `Chan[(int) -> int]` | type error on both ("not supported as a channel element") | same | 3 |
| p10 / p35 | `o.f(21)` on a function-typed field | type error on both ("Op has no method 'f'") | same | 3 (F6) |
| p19 / p19b | `apply[T](f: (T) -> T, x: T)` with a lambda / an `(int) -> int` task | type error on both ("expects (T) -> T, got (int) -> int") | same | 3 (F5) |
| p22b | a bound method `p.scale` as a value | type error on both ("P has no field 'scale'") | same | 3 |
| p28 | the opaque `Func` (closures_3 shape) | type error on both ("expression has no static type") | same | 3 (F7) |
| p34 | closures_6: `-> (int) -> (int) -> int` returning a nested lambda | type error on both ("cannot infer the type of lambda parameter 'y'") | same | 3 (F8) |

No DIVERGENCE (rc 5) and no emitter crash (rc 6) in 37 probes: the native
side is narrow but not wrong. The two rc-4 shapes are gate/emitter
disagreements (CLAUDE.md "a gate that accepts what the emitter does not
handle").

### 2.2a S3's measurement (2026-10-16, `/usr/bin/time` peak RSS, Debug VM, `tools/codegen_parity.cflags` native, two runs agree within 1 MB)

| program | VM before | VM after | native before | native after |
|---|---|---|---|---|
| the loop alone, 1M iterations | 10.3 MB | 10.3 MB | 1.9 MB | 1.9 MB |
| p33 x 1M: a capturing closure minted per iteration | 95.2 MB | 41.0 MB | 17.5 MB | 33.2 MB |
| 1M capturing closures kept in a `List[(int) -> int]` | 103.3 MB | 49.1 MB | declined | 49.1 MB |

Per minted closure: VM 85 B -> 31 B (the 16-byte tagged capture cell is
an 8-byte slot, and the record is ONE arena bump instead of two mallocs
plus a pool slot); native 16 B -> 31 B (the record header -- owner,
layout, fn -- now travels with the captures, where S2's by-value pair kept
fn in the 16-byte VALUE and only the env in the arena). A value slot is 8
bytes on both (16 natively before). The two backends now spend the same
32 bytes per one-capture closure, which is the record DEC-567-1 (a) chose;
the native cost is its stated "one record per closure with captures".

### 2.2 The two emitted-C defects, read from the C

p13 (`p13.c`): `velo_cglambda_0` (the outer lambda, registry index 0) is
emitted first and its body calls `velo_cglambda_1_make(velo__arena)`; the
inner lambda's `_make` is defined 16 lines LATER. gcc: `implicit declaration
of function 'velo_cglambda_1_make'` -> `incompatible type for argument 2 of
'velo_user_apply'` -> `conflicting types for 'velo_cglambda_1_make'` (the
title of #558 is the LAST of three symptoms of one cause). The registry
numbers the outer lambda before walking its body
(`codegen_types.c:2234-2242`), which is the right order for `lambda_index`
but the wrong order for C without prototypes. The fix is prototypes for
every `velo_cglambda_<i>` / `_make` / `velo_cgthunk_` ahead of the bodies
(S1), not a renumbering: a lambda's index is also its name in every pin.

p14 (`p14.c`): `struct velo_cgenv_0 { int64_t q; }` and `int64_t q =
velo__env->q;` in the outer lambda, whose body never reads the enclosing
`q` -- the only `q` in it is the inner lambda's parameter. The VM's
`lambda_collect_captures` binds the inner lambda's params before walking
its body (`compiler.c:1392`); native's `collect_lambda_caps` asks only
`is_bound_in_task` (`codegen_types.c:2146`). #341 said "dormant until #101"
because it reasoned from the COMPREHENSION binder; the LAMBDA binder is
reachable at the `(int) -> int` ABI today. Note p13 carries the same
defect class without a shadowed name, so S1 alone makes p13 compile and S0
alone makes p14's `q` disappear; p14 needs both.

### 2.3 Findings to file (texts in the lane report; not filed from this lane)

F1 #558 root cause (re-title: emission order, prototypes). F2 #341 is
reachable today (re-title: NOT dormant; the p14 reproducer). F3 the lambda /
call-through-value gate arms carry no `CG_DECLINE` (CLAUDE.md: "any new
`return false` in a gate carries `CG_DECLINE`"; these pre-date the rule).
F4 the checker must refuse a function value (or a container / struct
holding one) on a RESULT edge and on a spawn-ARG edge where the VM would
fail at run time; the VM's "the task failed with no detail recorded (error
2)" is also a message defect. F5 generic unification through a function
signature. F6 `o.f(x)` on a function-typed field; the 16-byte field layout.
F7 retire `Func`. F8 the nested-lambda expected-type flow.

## 3. The target

### 3.1 One record, one pointer

```c
/* include/velo/lang/closure.h (S3): BOTH backends' function value */
struct velo_lang_closure {
    const void *owner;                       /* object.h prefix: the minting pool / arena; MUST be first */
    const velo_lang_struct_layout_t *layout; /* the CAPTURE BLOCK's layout, interned once per lambda
                                                (per clone of a generic); NULL = no captures */
    velo_lang_fn_t fn;                       /* VM: {fn_index}; native: the C function pointer --
                                                one 8-byte word on both (DEC-567-1) */
    int64_t slots[];                         /* the captures, #560's slot codec, native's env verbatim */
};
```

- A function VALUE is the POINTER to this record: an 8-byte slot
  everywhere (list / dict / set element, tuple position, struct field,
  local, channel envelope if ever admitted) -- the VM's slot codec already
  says "function value -> its pointer"; native stops carrying a 16-byte
  `velo_cgclosure` by value (F6's layout split closes; a function-typed
  field is one `int64_t`-sized member on both, like a struct field).
- The capture block IS a struct layout record: `kinds[]`/`offsets[]`/
  `ftypes[]`/`size`/`align`/`all_scalar`/`typed` computed from the capture
  plan's (name, enclosing type) list, in capture order, by a second
  interner entry `velo_lang_capture_layouts_intern(tab, lambda, types, n)`
  keyed by `(LAMBDA node, resolved capture types)` beside the struct
  layouts (#560 S2's `slayouts`; AS LANDED in S3 -- the resolved types
  stand in for `targs[]`, and a generic task's clones are distinct LAMBDA
  nodes, so each gets its own). Its `decl`
  is NULL (the decl-less path every reader of `layout->decl` --
  MATCH_TYPE, dispatch, render, deepcopy's `inst` -- already takes for an
  untagged layout; a closure never reaches those readers, and S3 audits
  each one).
  A capture of a sum / protocol / error-union is an inline 16-byte cell
  (DEC-560-3); everything else a bare slot. `velo_lang_struct_layout_
  memcpyable` answers "does this closure copy by one memcpy" for free.
- A capture-less value (a task-as-value, a lambda with no free variables)
  is a static record per task / lambda with `owner == NULL`,
  `layout == NULL` -- no allocation, no pool (AS LANDED: never written
  after it is built, but not `const`-qualified: a value is a non-const
  record pointer on both backends); `value_owner`
  (`vm.c:1313`) already returns NULL for a NULL owner and the native thunk
  keeps its static symbol.
- Minting: the VM `MAKE_CLOSURE` bump-mints in the struct arena (#560 S4)
  by `layout->size` and stores each capture through
  `velo_lang_slot_store` by `kinds[i]` (no tag read; the capture's kind is
  the enclosing slot's static kind, which the plan records); native
  `velo_cglambda_<i>_make` allocates the same bytes from `velo__arena` and
  assigns typed members (AS LANDED: a `struct velo_cgrec_<i>` whose first
  member is the `velo_cgclosure_<m>` header, so the captures are the same
  bytes for every 8-byte and cell capture; a by-value tuple capture is
  wider natively, where the VM holds its list pointer).

### 3.2 The call ABI is the function TYPE's

Native: one `typedef` per distinct function type reached by the program,
where `<mangle>` is `mangle_type`'s `fn...` spelling
(`typecheck_decl.c:83`) and `P`/`R` are the ctypes' C spellings (an int
`int64_t`, a float `double`, a str `velo_cgstr *`, a struct `T *`, a
sum / protocol `velo_cgproto`, ...). In S2, over TODAY's 16-byte `{fn,
env}` pair: `R velo_cgfn_<mangle>(ctx..., void *env, P0, P1)` with a TYPED
`struct velo_cgenv_<i>` (one member per capture, its ctype's C spelling,
no longer `int64_t` for all); a call `f(x, y)` is `f.velo__fn(ctx...,
f.velo__env, x, y)`. In S3 the record lands and `env` becomes `struct
velo_lang_closure *self`: a helper reads its captures through
`self->slots` (the `velo_cgenv_<i>` view is generated from the layout) and
the call is `f->fn(ctx..., f, x, y)` after ONE read of `f` (the "simple
callee" gate goes away). NO uniform-int64 punning (#101's proposal): a `double` passed
through `int64_t` bits is wrong identically on both backends and
`tools/codegen_parity.cflags` cannot see it, whereas a typed prototype
makes the C compiler the second checker (DEC-567-3).

The VM: a closure's chunk keeps `[captures..., params...]` as its locals;
`CALL_VALUE` loads `slots[]` through `velo_lang_slot_load` by
`layout->kinds[i]` into the leading locals (the same code GET_FIELD uses),
then the arguments. The function TYPE never reaches the VM at run time --
the checker already verified the call; only the layout (how many words,
which are cells) is needed, exactly as for a struct.

A fallible return through a value (`(int) -> int ! E`) is NOT spelled by the
grammar today (`codegen_eq.c:161-172` rests on that); it stays out of this
round (listed as a widening after S5).

### 3.3 The capture set, computed ONCE: `src/velo/lang/capture_plan.c`

A shared plan TU in the exit/fault-plan shape:

```c
/* include/velo/lang/capture_plan.h */
/* NOT velo_lang_capture_t: closure.h:25 already owns that name (the VM's
 * 16-byte tagged capture) until S3 rewrites it, and vm.c / compiler.c
 * include both headers in S0. */
typedef struct velo_lang_capture_entry {
    const char *name; uint32_t name_len;
    const velo_ast_node_t *binder;      /* the enclosing LET / PARAM / loop var it reads (identity, #31) */
    const struct velo_lang_type *type;  /* the enclosing binding's static type (= the slot kind) */
} velo_lang_capture_entry_t;
typedef struct velo_lang_capture_set {
    const velo_ast_node_t *lambda;      /* the LAMBDA node (the key) */
    const velo_ast_node_t *encl;        /* the enclosing task / method decl */
    uint32_t count;                     /* <= VELO_LANG_MAX_CAPTURES (one constant, DEC-567-8) */
    const velo_lang_capture_entry_t *caps; /* first-appearance order (the VM's order today) */
} velo_lang_capture_set_t;
typedef struct velo_lang_capture_plan velo_lang_capture_plan_t;
velo_error_code_t velo_lang_capture_plan_create(const velo_ast_node_t *program, velo_lang_capture_plan_t **out);
void velo_lang_capture_plan_destroy(velo_lang_capture_plan_t *plan); /* NULL-safe, as every sibling plan's */
const velo_lang_capture_set_t *velo_lang_capture_plan_find(const velo_lang_capture_plan_t *, const velo_ast_node_t *lambda);
void velo_lang_capture_plan_print(...); size_t velo_lang_capture_plan_trace(const velo_ast_node_t *program, FILE *out);
```

- The algorithm is the VM's `lambda_collect_captures` moved verbatim (the
  `bound` threading through nested LAMBDA params and COMPREHENSION loop
  vars, KWARG names skipped), run once per lambda over the checked AST
  after monomorphization (so a clone's captures carry the clone's types).
  "Is this name an enclosing local" is answered by the checker's stamps,
  not by a backend's own scope table -- the K1 cure. AS LANDED (S0): the
  checker stamps no binder on a local's IDENT (`resolved_decl` on an IDENT
  means a TASK value, #315/#323, and its readers rely on that), so the test
  is "a value read of a local = `rtype` set and `resolved_decl` NULL"
  (capture_plan.h, THE RULE), and the entry carries `ref` -- the first
  reading IDENT, whose `rtype` is the capture's type -- instead of the
  `binder` sketched above: no S0 reader needs the binding site (the VM maps
  a name to its slot, native to its allocation), and S3's layout interner
  needs only the type.
- Readers: `compile_lambda` (names -> VM slots by `local_get`, types ->
  `local_append`), the native gate (every `caps[i].type`'s ctype native?),
  `emit_closure_helpers` and the LAMBDA emit site (names -> `cg_alloc_use`),
  the layout interner (`type` -> kind / size / offset). Both backends'
  collectors are DELETED, not kept as a fallback; a lambda the plan does not
  know is a `cg_fail` / `co_fail`, never a silent empty set.
- `--dump-capture-plan` (one `include/velo/cli_options.spec` row beside
  `dump-exit-plan` / `dump-fault-plan`) prints `<task>@<line>: lambda@<line>
  [n]: name:type, ...`; a unit test cross-checks the plan against a hand-written expected
  table over `tests/lang_cases/parity.velo`'s closures cases, the p14 shape
  and a comprehension shape (the recorder pattern, `test_lang_exit_plan.c`).

### 3.4 Crossing: a `FUNC` row, COPY by the capture layout

Split `VELO_LANG_CROSS_ROW_OTHER`: `VELO_LANG_CROSS_ROW_FUNC` (func /
value-task; future / range / None / var stay OTHER). Cells:

| Edge | today (VM / native) | target (both) | why |
|---|---|---|---|
| E1 spawn arg | SHARE / DECLINE | COPY (`memcpy` of `layout->size` when memcpyable; else the field walk of `lang_value_deepcopy`'s STRUCT arm) | the record is a struct of the captures. Scalar captures: COPY is observably identical to SHARE. A heap capture (a List / struct): the snapshot holds the POINTER, so a later parent write is visible to the child under today's SHARE, and COPY makes it private (probe `p17-heap` in S4). A capture holding a Socket / File: the per-field CHECKER_MOVE is not expressible, so the CHECKER refuses it (F4) -- a rule beside the table, not a cell: E1's cell function promises "No REFUSE cell" (`crossing.c:99-100`) |
| E4 sync-call result | SHARE (the VM makes a plain call) / DECLINE | SHARE | `crossing.c:194-197`: "on E4 every REFUSE is native-only"; the caller is suspended on the call, the str cell SHAREs for the same reason |
| E5 / E6 await / select | runtime failure / DECLINE | COPY out of the child's pools (the struct rule), REFUSE when the layout holds a conduit / handle | p29 becomes legal; a closure minted in a child is copied before its arena dies |
| E7 channel | checker REFUSE | COPY a bare PURE function value (effects empty); a parking or mutating one, and one nested in an element, stay REFUSED (gitea #1832) | DEC-567-4 widened: the closure is copied by its capture layout into the send's region and outlives its minting task |
| E2 sync-call arg | SHARE / NONE (the shared table; native copies it as E1 does, admitted when every lambda of the signature captures only a scalar, enum, str or such a function value: `fn_sig_copy_is_share`) | SHARE / NONE | a capture is an immutable snapshot, so the callee cannot write through the value; the struct cell's COPY + READ_ONLY (`crossing.c:141-145`) exists for a MUTABLE argument, which a closure is not |
| E3 method receiver | REFUSE | REFUSE, unchanged | `cross_method_receiver` admits only STRUCT (BORROW + RW_DIRECT); a function value is never a receiver |
| E8 pfor buffer | n/a | n/a | |

Every reader of the row (the checker's `mark_moved_spawn_args` /
`chan_elem_boundary_ok`, the VM's SPAWN snapshot, `escape.c`'s copy class,
`cg_crossing`) flips together, as #563 S7 proved with its plant.

AS LANDED (S4, 2026-10-23): the "today" column above is history; every
"target" cell is the cell. The one deviation from the table's text: E5 / E6
say "REFUSE when the layout holds a conduit / handle" -- that refusal is the
CHECKER's, at the LAMBDA (`lambda_capture_crosses_ok`: a lambda may not
capture a Socket / File / Chan / Future / TlsConn or a value holding one),
since a crossing site sees only the signature; the cells themselves hold no
REFUSE for FUNC on E5 / E6, and the VM's deep copy never meets a conduit in a
record. Conservative: a lambda that never crosses is refused too (the
flow-sensitive widening is a follow-up); the walk runs first-pass, and a generic
implementor behind a protocol is settled after the fixpoint over its recorded
instances (`tc_defer_reach`), so a lambda is refused only when an instance
reaches the leaf. E7's REFUSE holds
at ANY depth: `chan_elem_boundary_ok` also refuses an element HOLDING a
function value (a struct field, a List / Dict element, an implementor
field), since the VM's new FUNC deep copy would otherwise run such a send.
Native copies: a tuple capture crosses only with NO aliasable position (its
`_copy` has no seen-map), and a by-reference container capture is wrapped
in the record copy's seen-map (velo_cgseen_get / _put) so a
container captured twice copies once, as the VM's cow_map keeps it.

### 3.5 Equality, hash, render

- `==` / `!=` on function values: a type error on both (kept; no identity
  semantics to lower, DEC-567-6). Not hashable: not a dict key, not a set
  element (kept; the checker's set rule already excludes it).
- `print(f)` / f-string `{f}`: `<function>` on both -- `render.h:656`
  already has the arm; native's render gate admits CT_FUNC in S2. `str(f)`
  stays a type error (kept; `str()` of an engine handle is a type error too).
- `@export` of a function type: DEC-X-13, unchanged.

### 3.6 Generics

A generic task over a function-typed parameter (`(T) -> T`) is admitted by
making unification walk the signature (`type_has_var`, `assignable`'s
TY_VAR binding, and the persisted descriptor: the sig rides
`velo_lang_type`'s `elems[]`/`nelems` like a tuple's positions, with
`elem` the return -- so `desc_type_same` can tell `(int) -> int` from
`(str) -> str` and `record_struct_inst` stops refusing the pair). Each
clone's lambdas get their own capture set and layout (§3.3). A generic
task-as-value stays refused (no instantiation to bind).

## 4. Slice plan (one lane each; corpus-identical = VM bytecode AND `--emit-c` identical over the 5.5k-program corpus except where named)

| Slice | Model | What lands | Proof | Retires |
|---|---|---|---|---|
| S0 capture plan -- **LANDED** | Fable | `capture_plan.{h,c}`, `--dump-capture-plan` (one `include/velo/cli_options.spec` row beside `dump-exit-plan` / `dump-fault-plan`), the VM cross-check (`test_lang_capture_plan.c`: every compiled lambda chunk's leading locals against the plan); `compile_lambda` and native's gate + helpers + LAMBDA emit read it (native through the one reader `cg_lambda_caps`); both collectors deleted; ONE capture cap, failing closed on both backends (DEC-567-8); an unchecked program refused (fail closed) | output-identical; `--emit-c` identical except the #341 class (p14's `q` capture disappears; its C still fails on the S1 defect until S1); the plan's unit table over closures_1/2/4/5/7 + p14 + a comprehension shape + kwarg / task-value / method / typed-capture shapes; a 33-capture lambda is a compile error on both (native used to truncate silently at 64), 32 admitted; plant: drop the `bound` threading, the shape rows and the p14 pin fail; `tests/system/systest/lang.py` row `dump_capture_plan_threads_the_binders` | #341 (incl. the comprehension binder, pinned) |
| S1 prototypes -- **DONE 2026-10-16** | Opus | `emit_closure_helpers` writes a prototype block (every `velo_cglambda_<i>`, `_make`, `velo_cgthunk_`) before the first body; the lambda / value-task registry becomes a growable array (the 64-lambda program cap goes) | output-identical; the `--emit-c` diff over the corpus is the prototype block only, for every program with `native_has_closures` (diffed and read); p13 (#558's program) as a codegen-parity case + the multi-level fault-position pin #550 could only run on the VM | #558 |
| S2 the typed ABI -- LANDED (see Current state) | Fable | per-type `velo_cgfn_<mangle>` typedefs over today's `{fn, env}` pair (§3.2); typed helper params / returns / captures; the gate widens from `task_is_int_int` + "int body, int captures" to "every param, the return and every capture ctype is native" (str, float, bool, enum, struct, sum / protocol, list / dict / set, tuple, a function value); `f(args)` for any arity; `print(f)`; `CG_DECLINE` texts on every arm (F3, incl. the plain-symbol decline a parking lambda body hits, DEC-567-9); the decline census gains its rows | newly-native: p02-p08, p16b, p20, p27, p31; each an ABSOLUTE parity case (`assert_codegen` with the expected stdout, not only a diff) + `tools/parity-asan.sh` on every admitted shape | #101; the CT_FUNC entry of the boxing census (#397 / #72, `docs/vm-debox-design.md`) |
| S3 the record -- **LANDED** (see Current state) | Opus | `struct velo_lang_closure` as §3.1 on BOTH backends: the VM's `closure.h` object becomes the layout record (closure_pool -> the struct arena), native's `velo_cgclosure` fat pointer becomes a pointer to the same record (`env` -> `self` in the S2 typedefs); the capture-layout interner; function values as pointer slots in containers / fields / tuples natively | output-identical for the corpus, `--emit-c` changes by the representation (diffed and read); newly-native: p09, p11, p24 (absolute parity cases + parity-asan); the #560 S3 measurement script on a closure-heavy bench (p33 x 1M: the 16-byte capture cell -> 8) | F6's layout split |
| S4 the FUNC crossing row -- **LANDED 2026-10-23** (see Current state, §4.1) | Fable | `VELO_LANG_CROSS_ROW_FUNC` + cells (§3.4); the VM's spawn snapshot and result copy use the layout copy; native's E1 / E4 / E5 / E6 admit a closure the way they admit a struct; the checker refuses F4's shapes statically where the cell says REFUSE | p17 COPY-pinned on both (a parent write after the spawn invisible to the child -- today's SHARE lets it leak at `--cores 1`? probe first); p29 / p36 / p35b legal or a compile error, never a runtime failure; plant: the E1 cell SHARE -> the three readers flip (#563 S7's proof shape); parity-asan | the "function value is task-local" paragraph in `docs/lang/README.md` ~9530 |
| S5 the checker's static holes -- **LANDED** (§4.1) | Opus | F5 (sig-aware unification + the persisted sig), F6 (`o.f(x)` resolves field-before-method), F7 (`Func` RESERVED-ONLY: a type error with a hint; its parity / typecheck rows re-expected), F8 (the declared return type flows into a nested `return lambda`'s inner lambda) | typecheck cases per item; closures_3 / closures_6 rows flip from 1305 to a value; newly-native closures_6/7 (F8) as absolute parity cases; a parity case per newly-accepted shape | the `Func` escape hatch (the "gradual-typing escape hatch" comments at `typecheck_types.c:1848`, `typecheck_sig.c:879`) |
| S6 fuzzer shapes -- **LANDED 2026-10-22** (§6.1; shape 5 deferred to S4) | Opus | §6 | teeth per shape (§6.1) | the #372 row for this family |

Sequencing: S0 and S1 are independent of each other and of everything
else (both can start now); S2 needs S0 (typed captures come from the
plan); S3 needs S2's typedefs; S4 needs S3's record (the copy is the
layout's); S5's F5/F7/F8 are independent of the rest (can run beside S0/S1),
F4 and F6 ride S4 / S3. #547 S2 (`codegen_render.c`) and this family touch
`render` only at `print(f)`: serialize S2 after #547 S2 lands or keep the
one-line arm in the shared `render.h`.

### 4.1 Landed slices: detail, proofs, plants

**Landed: S0 the capture plan (#341 retired).** `include/velo/lang/
capture_plan.h` + `src/velo/lang/capture_plan.c`: every lambda's captured
locals, first-appearance order, computed once over the checked program and
read by BOTH backends (`compile_lambda`; native's gate LAMBDA arm,
`emit_closure_helpers`, the LAMBDA emit site through `cg_lambda_caps`); both
old collectors DELETED. "Is this name an enclosing local" is the checker's
stamp on the reading IDENT (§3.3). ONE cap, `VELO_LANG_MAX_CAPTURES` = 32,
refused at the plan on both (DEC-567-8); an unchecked program is refused
(fail closed). `--dump-capture-plan` prints it. Proof:
`tests/unit/test_lang_capture_plan.c`, the system row
`dump_capture_plan_threads_the_binders`; corpus-identical except the #341
class.
**Landed: S1 (#558).** A prototype block before the closure helper bodies
(heads shared with the bodies, the `_make` parameters from the plan); the
registry is a growable array (no 64 cap). p14 compiles and runs natively.
**Landed: S2 the typed ABI (#101, #617).** The checker persists a function
type's signature in the recorded type (`elems`/`nelems` = params, `elem` =
return). Native: one `typedef R velo_cgfn_<m>(ctx..., void *, P...)` +
`velo_cgclosure_<m> {velo__fn, velo__env}` pair per signature reached
(`cg_t.fnsigs`, built unbound by `register_closures`; `<m>` = `Func`, the
count, then the positions through `mangle_ctype_walk`). ONE predicate, `fn_type_native`
(every position native, no None / fallible position, registered), read by
the IDENT/ATTR (`task_value_native`), LAMBDA and call-through-value gate
arms and asserted by `emit_native_type`; helpers are declared through the
typedef so the C compiler checks every typed head (DEC-567-3). Typed env
members from the plan's rtypes; thunks forward any arity; `print(f)`.
Every function-value decline is named (#617, incl. DEC-567-9's text).
Proof: `tests/lang_cases/codegen/11_function_values.velo` (19 absolute
rows + 3 named-decline pins), `tools/parity-asan.sh` clean on 19 probes,
corpus `--emit-c` changed for exactly the 3 function-value examples,
decline census native 3906 -> 3912 (only function-value rows move).
**Landed: S3 the record (F6's layout split closed).** `closure.h`'s
`struct velo_lang_closure {owner; layout; fn; slots[]}` on BOTH backends;
a function value is a POINTER to it, one 8-byte slot. VM: minted in the
struct arena (`velo_lang_struct_pool_mint`, the one bump `velo_lang_
struct_new` now shares; `closure_pool` DELETED) by the lambda's capture
layout -- `velo_lang_capture_layouts_intern(tab, lambda, types, n)`, a
decl-less typed struct layout keyed by (LAMBDA, resolved capture types),
on `velo_lang_function_t::capture_layout`; MAKE_CLOSURE stores and
CALL_VALUE loads each capture by `kinds[i]` (the GET_FIELD codec); a
capture-less value is the program's static record
(`velo_lang_function_t::value_record`, owner/layout NULL). Native: per
signature `velo_cgclosure_<m> {velo__owner, velo__layout, velo__fn}` (the
same three header words; forward-declared before the tuple typedefs), a
lambda's `struct velo_cgrec_<i> {hdr; struct velo_cgenv_<i> env}` minted
in the arena (`env` -> `velo__self` in the S2 typedefs; the native layout
word is NULL until S4 gives the copy a descriptor), static `_rec`s for
capture-less lambdas and value tasks, every call through
`velo_cgcall_<m>(ctx..., f, args)` (one read of `f`, sequenced callee
first: the "simple callee" decline is gone). Slots: CT_FUNC is
`ct_is_ptr` (List / Dict element), a tuple position (token `f_<m>`,
streamed-only so crossings / slots of such a tuple decline), a struct
field. Proof: `11_function_values.velo` +8 absolute rows (p09 / p11 / p24,
capturing records kept alive, every capture kind, eval order, generic /
tuple-return) + 1 decline pin; `examples/function_value_tables.velo`
(codegen_parity_asan); parity-asan + VM ASan/LSan clean on 37 probes +
6 shapes; VM bytecode identical over the corpus (examples, apps, modules,
every lang case), `--emit-c` changed for exactly the 100 closure-bearing
programs (read: the representation only); decline census native 4013 ->
4018, declined 171 -> 166 -- the 5 movers are all function-value rows
(typecheck function_types_11/12/14/16, tensor_view_names_free). Plants,
each caught: VM mint size 0 and a capture loaded by the wrong kind
(absolute rows), the static record never freed (LSan, asan_runtime_tier),
every native record minted into one static (fv_list_of_capturing_funcs),
CT_FUNC out of `ct_is_ptr` / the tuple whitelist (the slot rows decline),
the call unsequenced (fv_call_value_eval_order). Measured (§2.2a).
Review pass 1 added: a tuple with a function position in a List / Dict
slot or a generator yield DECLINES by name (`type_slots_func_tuple`; the
slot names a tuple through the buffered namer, which has no function
token -- the first cut failed in the emitter; #843 gave the namer that
token and removed the decline); the crossing fence CT_FUNC-in-`ct_is_ptr`
exposes is pinned VM-valued (an empty List / Dict / struct-held List as a
spawn argument, an empty List as an await result: the VM crosses, native
declines); escape.c's DEC-SP-5 note now says the closure decline guards a
LIVE record (pinned also through a callee). One VM behaviour moved outside
the corpus: a CAPTURE-LESS function value shared into a spawned child can
be stored into a container there (its static record has no owner, so COW
does not refuse it; a capturing one still fails, F4) -- sound (the record
is immutable and lives as long as the program); S4 settles the edge.
Still declining, by name: a function value on a crossing -- bare or in a
container / tuple / struct (S4), a lambda in a struct method (S5), a
comprehension in a lambda body (closures_7, pre-existing),
a conversion at a call through a value or into a WIDER function type
(`fn_value_fits_slot`: the checker's covariant return had no native
adapter; the checker is invariant since gitea #643), a generator / parking task read as a value, a None-returning
function type anywhere.

**Landed: S5 the checker's holes (F5-F8) + #660 + #658.** One commit per
item, then one review-fix commit:
- F7 (#621): `Func` RESERVED-ONLY (DEC-567-5): any annotation errors
  "`Func` is reserved, not a type: name the function's signature, e.g.
  `(int) -> int`"; assignable()'s opaque escape retired (a sig-less
  function type fits only another; an `any` POSITION stays a wildcard,
  which is how an unbound generic `(T) -> T` admits its argument).
  closures_3 flips 1305 -> 67; meta_has_signature drops its Func rows.
- F8 (#622): with an expectation, check_lambda_impl checks the body with
  check_expr_expected(expected->ret): a nested lambda infers its params
  (closures_6 flips 1305 -> 30, native), a literal body is typed by it.
  No conversion is inserted (#654).
- F6 (#620): an ATTR callee resolves field-before-method when the
  receiver struct has a FUNCTION-typed field of that name (substituted
  through a generic instance); the checker stamps the callee as the field
  read (aux = index, rtype = FUNC) -- `velo_ast_call_is_field_value` is the
  one predicate (VM call compile, cancel plan); native's value-call arm
  already dispatched on the callee's CT_FUNC ahead of the method arm. A
  function-typed field beside a same-named method is refused at the call.
  Found by the probes, pre-existing since S3: a FAULTED callee read (None
  receiver, index out of range) handed `velo_cgcall_<m>` a NULL record and
  SEGFAULTED natively; it now yields the zero and the caller's err check
  unwinds (latching a runtime error itself if nothing was latched).
- F5 (#619): type_has_var / subst / unify walk a signature; a LAMBDA
  argument to a var-bearing function parameter is checked last (check order
  only), and one whose parameter type still holds an unbound var -- at any
  depth, through any route (a direct argument, a container literal, a
  constructor) -- is refused (`type_has_any` in check_lambda_impl, the one
  site every route reaches; review blocker). The persisted sig:
  type_from_rtype rebuilds it and desc_type_same compares it (a methodful
  generic at two function types = two clones); native arg_differs gained
  the function arm mangle_ctype_walk had (a methodless one = two
  specializations; the C did not compile). A generic struct field over a
  function of its parameter was refused at its declaration
  (check_generic_func_fields) while it ran on the VM only; gitea #668
  lowered it (the ctor's slot check binds the instantiation, the signature
  registry already resolves through the binding) and lifted the refusal.
- #660: ast_verify.c took every INDEX callee for a tensor view and walked
  the inner call's untyped SELECTOR; a FUNC-typed subscript callee is now
  walked as the expression it is (no checker change was owed).
- #658: a LET without an initializer enters the table maybe_unassigned
  (sym_t.declared_unset picks the wording), so #272's merge decides every
  read path-sensitively; `n += 1` now asks sym_read_blocked (#272's own
  shape slipped through it too). Native's existing decline of a value-less
  LET is named.
  A value-less RE-declaration resets the name too (the VM stores None
  into the slot; second review's blocker -- a re-declared function / List
  SEGFAULTED, an int read 0).
- Second review (soundness): also `type_has_any` answers for a generic
  struct with no argument (an unbound `Box[T]`'s image), so a lambda typed
  through `List[(Box[T]) -> int]` is refused by name; sym_merge carries the
  #658 wording. Open, filed as residue: deferring a container-literal
  argument that holds a lambda (so `f([lambda v: v + 1], 3)` would type
  after `x` binds T, instead of being refused), and a generic struct
  FIELD over a function of T (needs native field_type substitution through
  a signature).

Proof: `11_function_values.velo` +11 absolute rows (fv_nested_lambda_*,
fv_lambda_body_typed_*, fv_field_call, fv_generic_*,
fv_call_through_indexed_call_result) + 2 fault-position rows (both
backends, one message) + 1 VM-valued decline pin, each newly accepted
shape parity-asan clean; typecheck rows per item, every refusal message-
asserted. Plants (15, one term each, in a scratch copy), each caught: the
Func arm, the F8 expectation, the F6 checker arm, the F6 VM arm (parity 5),
the cgcall guard (native SIGSEGV), unify's FUNC arm, the lambda deferral,
desc_type_same's sig compare, arg_differs' FUNC arm (parity 4),
type_from_rtype's sig (no unique specialization), the ast_verify arm (emit
abort), the LET unset mark, the `+=` read guard (its first rows had a later
read that masked it -- re-cut), type_has_any, check_generic_func_fields.
Decline census (lang cases on): native 4033 -> 4052, declined 169 -> 170;
movers: parity closures_3 / closures_6 native; the new codegen / typecheck
rows; `a parameter's function type does not lower` 2 -> 1 (a laundering row
is now a Func compile error); `a declaration without a value` 2 (the new
#658 pins, both by name).

**Landed after S5: gitea #666, a lambda as a parameter default.** The
checker checked a parameter default with check_expr, without the declared
type as its expectation (a call site re-checking an omitted default already
used check_expr_expected); check_task now checks it through the same
expected-type path as a call argument. Natively the default's lambda is
registered against its task (register_closures walks defaults since #659)
and its helper is emitted under that task's fault plan, which never reported
it (`cg_fault_site_index` asserted): `velo_lang_plan_walk` now reports a
default's LAMBDAS (only -- the rest of a default is the caller's) after the
body, in their own frame, with no owner. A capture-less default is a static
record. Pins: `function_types_lambda_param_default{,_mismatch}` (typecheck),
`fv_lambda_param_default` (absolute; bare / list-literal / nested defaults,
each used and overridden), parity-asan clean (native). Review blocker:
the VM met a default's lambda once per OMITTING call site
(compile_bound_args) and recompiled its body each time, leaking the
previous chunk (pre-existing for a zero-parameter default); compile_lambda
now compiles the body once per node and repeats only the creation site --
the VM side is pinned by `asan_runtime_tier` running the same row (two
omitting call sites). Not widened: a STRUCT FIELD
default lambda stays "cannot infer" -- giving it the expectation makes the
VM fail at run time ("the capture plan has no entry for this lambda") while
native declines it as a method-registry lambda, VM-only surface; a lambda
default on a SPAWNED task declines natively by the S4 crossing (named).

**Landed after S5: gitea #654, contextual lambda return typing.** With an
expectation, check_lambda_impl lets the lambda ADOPT the expected return
when its body is assignable to it by a conversion a `return` performs with
nothing but the target type (`lambda_ret_adopts`): int -> float, a struct
or None into a sum / protocol, None into a struct -- never an `any`
position (an unbound generic's return-only var still binds from the body),
a refinement, or anything else assignable. ONE conversion site, inside the
lambda: the VM's I2F from the body's widen_float mark (compiled into the
lambda's chunk), native's helper lowering the body through
lower_native_expr_to the signature's return ctype (C's own return
conversion covers int -> float). A call through the value reaches a
function of exactly the slot's type, so no adapter exists and function
types stay INVARIANT (#643): a NAMED function value -- including the value
a lambda became -- does not adopt (`function_types_lambda_adopted_value_
stays_invariant`). Review (soundness pass) narrowed it twice: only the
None LITERAL adopts (a None-typed call was then a void expression native
could not return; since #671 it lowers into a nullable slot, and the
narrowing is kept), and a GENERIC callee's omitted default whose declared type
mentions a type variable does not adopt (`tc->shared_generic_default`: that one
node serves every instantiation and the VM compiles its lambda once, so a
sticky I2F diverged -- `ap[T](d: T, g: (int) -> T = lambda x: x)` at
float then int). Found then, since fixed: a NON-lambda generic default
(`e: T = 3`) diverged the same way (gitea #670: the sticky widen mark rode
the generic's node into every later clone; each clone now starts unmarked,
and an empty `{}` against `Set[T]` no longer rewrites the shared node); a
task's `return noop(n)` (a void call) in a `-> Circle` task emitted C that
did not compile (gitea #671: it lowers as `(call, <the slot's None>)`).
Pins: typecheck rows (accepted, the invariant value, a narrowing float ->
int, the generic default and the void body still rejected);
`fv_lambda_adopts_return`
(absolute: struct -> sum and int -> float through a lambda passed to a task
and stored in a List, struct -> protocol, None -> sum / struct, a task's
declared return); parity-asan clean. Plants, each caught: drop the
checker's widen mark (VM DIVERGES: `4e-323` for 7.5, parity 5); lower the
native body without lower_native_expr_to (C does not compile, parity 4).

**Landed: S4 the FUNC crossing row (2026-10-23).** Shared table: `crossing.c`
`cross_spawn_arg` FUNC -> COPY, `cross_sync_async_arg` SHARE,
`cross_method_receiver` REFUSE, `cross_result` E4 SHARE / E5 E6 COPY (the str
rule), `cross_chan_elem` and `cross_pfor_buffer` REFUSE; `velo_lang_cross_
row_of(VELO_LT_FUNC)` -> the new row (OTHER keeps future / range / None /
var). VM: `lang_value_deepcopy`'s FUNC arm (static record -> share; else
`velo_lang_closure_new(dest.strct, layout, fn.index)`, memcpy when
`velo_lang_struct_layout_memcpyable`, else each capture through the slot codec
by `layout->kinds[i]` / `ftypes[i]`, cow_map-threaded like a struct) and the
SPAWN arm's mechanism filter admits `VELO_LANG_FUNC`; the result path needed
nothing (result_borrows_pool already named FUNC). Checker: `tc->lambda_nsyms`
(the innermost lambda's symbol floor), the IDENT arm's `lambda_capture_
crosses_ok`, `tc_type_reaches_task_bound` (tls_reach's `REACH_TASK_BOUND`
leaf: Chan / Socket / File / Future / TlsConn, strict). Native: `CG_CROSS_FUNC`
(cg_cross_classify CT_FUNC), `ARG_COPY_CLOSURE` / `ARG_COPY_CONTAINER_FN`
(byref_copy_kind), `fn_sig_crosses_boundary_ok` + `capture_type_crosses_
boundary_ok` (codegen_native.c; a cycle guard admits a signature re-entered
through its own capture -- compose), the forward block's `struct
velo_cgcaplayout` + `velo_cgclosure_copy_<m>[__rec]` + `velo_cg{list,dict_si,
dict_ii}_fn_dup_<m>[__rec]` (emit_fn_forward_typedefs / emit_fn_typedefs, all
static inline), the per-lambda `velo_cglambda_<i>_copy` + `velo_cgcaplayout_
<i>` (emit_closure_prototypes / emit_closure_helpers; `_make` writes the
layout word; `lambda_caps_cross_ok` is the one predicate the three sites
read), `cg_copy_value_push` (the type-driven copy expression every capture
and the two new struct-field arms use), `struct_is_graph_node` += a function
field / a captured struct (`program_lambda_captures_struct`, one walk
`program_any_lambda_capture` that program_needs_proto_copy and struct_needs_
container_copy read too), the struct-field / container-element / tuple-position
admissions, `emit_native_spawn_arg` + `lower_child_future_fulfill` (`fn_result`)
+ `boundary_value_is_byref(CT_FUNC)` + the tuple `_copy` fn position, cgobj.h
included on `native_has_closures`. Proof: 16 absolute `fv_*` rows
(`test_codegen_function_values_crossing`) incl. `fv_spawn_func_heap_capture`
("3 4": the parent's append after the spawn invisible to the child -- today's
SHARE did leak it at --cores 1, probed first), `fv_struct_capture_shared`
(two closures over one struct copy ONCE), `fv_closure_in_struct_cycle`;
`test_tc_lambda_capture_task_bound`; `func_spawn_arg_copied` (vm.velo);
the review-2 aliasing rows (`fv_capture_list_two_closures` / `_two_names`:
a container captured twice copies ONCE through the seen-map wrap;
`fv_capture_tuple_aliasing_struct` (declined then; lowers since #709 through the tuple's
`_copy__rec`, absolute 202): the two reviewer probes read 32 / 201
natively vs the VM's 33 / 202 before the fixes), the checker rows for E7 at
any depth and the tainted capture walk; parity-asan on 16 probes (ASan +
LSan clean), parity-ubsan on 4. Plants, each caught: A the VM
spawn filter (reads 4), B the deep copy refusing FUNC (an empty VM output),
C native admission off (declines), D the checker rule off, E the E1 cell as
SHARE (the three readers flip: the VM reads 4, native 3 -- the #563 S7
shape), F the per-lambda copy sharing a container capture. `--emit-c` changes
for every closure program (the forward block's dispatchers + dups and the
layout word).

## 5. Decisions for the user

**RULED 2026-10-16 (user): DEC-567-1..9 all take the recommendation** --
1 (a), 2 (a), 3 (a), 4 (a), 5 `Func` RESERVED-ONLY, 6 (a), 7 (a), 8 (a),
9 (a) + the lambda-specific reason text in S2.
DEC-567-2 (a) and DEC-567-8 (a) landed with S0.

- **DEC-567-1 representation.** (a) ONE pointer to an arena / pool record
  `{owner, layout, fn, slots[]}` on both backends (§3.1); (b) keep native's
  16-byte by-value fat pointer and give only the VM the record. **Recommend
  (a):** (b) keeps F6's layout split, keeps CT_FUNC out of the 8-byte slot
  codec (so function values in containers / fields need a second element
  shape natively), and leaves the crossing copy two mechanisms. Cost of (a):
  one extra indirection per call (`f->fn`) and an arena record per closure
  with captures (capture-less ones are static).
- **DEC-567-2 where the capture set lives.** (a) a plan TU side table keyed
  by the LAMBDA node (§3.3, the #563 K2/K3 pattern); (b) a stamp on the
  node (#323 style) -- `aux` is taken by the VM's function-table slot, so
  this needs a new field; (c) a table inside `velo_lang_typeinfo_t` written
  by the checker. **Recommend (a):** it gets `--dump-capture-plan` and the
  recorder cross-check for free, and runs after monomorphization like the
  other plans; (c) is equivalent but has no dump / cross-check idiom.
- **DEC-567-3 the native ABI.** (a) typed per-signature typedefs (§3.2);
  (b) #101's uniform `int64_t` slots, one typedef per arity, floats punned
  through their bits. **Recommend (a):** (b) makes a wrong reinterpretation
  invisible to both the C compiler and parity (#101 says so itself: "needs
  absolute parity assertions per punned shape"); (a) costs one typedef per
  distinct function type, which `mangle_type` already names.
- **DEC-567-4 crossing semantics.** (a) E1 COPY by the capture layout, E5/E6
  COPY, E2/E4 SHARE, E7 REFUSE (§3.4); (b) keep E1 SHARE on both (native
  BORROWs the parent-arena env: the parent outlives the joined child); (c)
  also widen E7 now. **Recommend (a):** a scalar capture makes COPY
  observably identical to SHARE; a heap capture (a List / struct) holds the
  pointer, so under SHARE a parent write after the spawn is visible to the
  child and COPY makes it private -- the rule a struct argument already
  follows; E7 later, with a probe of a closure surviving in a channel after
  its minting task ends.
- **DEC-567-5 retire `Func`.** The opaque function type is unusable in the
  static language (every use is "expression has no static type";
  closures_3 / closures_6 rows expect 1305). **Recommend: `Func` stays
  RESERVED-ONLY** -- the `any` precedent (`docs/lang/naming.md` ~96: a
  reserved name, not a type) and the I2/N2 pattern (a type error with a
  rename hint): any use errors "name the signature: `(int) -> int`". Under
  the naming freeze this clears the "absolutely necessary" bar because the
  name is unusable today (F7): removing it changes no working program.
  Lands in S5.
- **DEC-567-6 equality.** (a) `==` on function values stays a type error;
  (b) identity equality (same record pointer). **Recommend (a):** the VM
  copies a closure at a crossing (DEC-567-4), so identity would differ by
  edge, exactly the class of divergence this round exists to remove.
- **DEC-567-7 calling a function-typed field directly** (`o.f(x)`) and
  **bound methods as values** (`p.scale`). (a) admit `o.f(x)` (the ATTR
  resolves field-before-method; a call through a value) in S5, bound
  methods stay refused (their own issue: a method value needs a receiver
  capture, which the record can express later); (b) both now; (c) neither.
  **Recommend (a).**
- **DEC-567-8 the capture cap.** The VM fails LOUDLY at 32 captures
  (`VELO_LANG_MAX_CAPTURES`, "lambda captures too many variables"); native
  TRUNCATES SILENTLY at 64: `collect_lambda_caps` stops at `*n >=
  VELO_CG_MAX_LAMBDAS` (`codegen_types.c:2136`) and the gate sizes its
  `caps[]` with the same constant (`codegen_gate.c:1461-1462`), which is
  also the per-program lambda registry size. (a) one constant in
  `capture_plan.h`, 32 captures, failing closed on both (S0), the
  per-program lambda count unbounded (the registry becomes a growable array
  in S1); (b) keep both. **Recommend (a).**
- **DEC-567-10 (RULED (a) by the user 2026-10-23; proposed by S4) where the
  checker refuses a lambda whose capture no task boundary copies** (a
  Socket / File / Chan / Future / TlsConn, or a value holding one: no
  per-slot MOVE / REFUSE cell exists for a capture, §3.4). (a) AS LANDED:
  at the LAMBDA, whether or not it ever crosses -- static, one rule, zero
  programs in examples / apps / stdlib / tests tripped it (the reviewer's
  483-file sweep), but `get: () -> int = lambda: recv(ch)` used to run and
  is now a compile error; (b) per SIGNATURE: a crossing of signature S is
  refused when any lambda of S in the program captures such a value (the
  native admission's shape, fn_sig_crosses_boundary_ok), so a non-crossing
  lambda stays legal -- needs a pre-pass over every lambda before the first
  crossing is checked; (c) flow-sensitive: refuse only a value that reaches
  a crossing. **S4 recommends (a) now, (b) as the filed widening**: (b)
  costs a checker pre-pass and still refuses a never-crossing lambda when
  a sibling of its signature crosses; (c) is the escape-analysis class the
  checker has nowhere else. The widening is to be FILED (the lane cannot).
- **DEC-567-9 a lambda whose body reaches a parking callee** (p30, VM-only
  today; the generic plain-symbol decline `codegen_gate.c:2245`, hit by the
  direct call inside the body -- there is no call-through-value arm for
  it). (a) out of this round, filed as the call-through-value planned
  shape of #563's K3 ("a CALL_VALUE whose callee can wait" = an async
  branch with a dynamic target: every candidate callee's state machine
  reachable through the value's type); (b) in S2 as a decline-with-reason
  only. **Recommend (a) + a lambda-specific reason text on the plain-symbol
  arm in S2.**

## 6. Fuzzer shapes for #372

The curated `ast` surface (`src/velo/lang/stdlib/ast.velo:482`) has no
`Lambda` expression (a lambda prints as `Opaque`) and no function-value
call distinct from `Call`; `Type` already reifies a function type
(`is_func` / `func_ret`, #323 S2). The generator (`tools/fuzz/gen.velo`)
adds, behind one knob per shape, each with a planted-bug teeth run in a
scratch copy before the knob ships:

1. **`Lambda(params, body)` + a function-typed `Let`** -- the capture
   CLASSES: a free outer local, the lambda's own param, a NESTED lambda's
   param that SHADOWS an outer local (the p14 / #341 class), a comprehension
   var once comprehensions are admitted inline, a name that is a task (not a
   capture). Teeth: re-plant #341 (drop the `bound` threading in
   `capture_plan.c`); a seed range must report rc 4 / a divergence.
2. **Nesting in argument position** (the #558 class): a lambda inside
   another lambda's call argument, two and three deep, mixed with
   task-as-value arguments. Teeth: remove the S1 prototype block.
3. **The typed ABI** (after S2): every param / return ctype pair from the
   numeric family (`fuzzer.md` v2 slice 2's pools -- a `float` capture
   through a `double` member is where punning would have hidden), a str
   param with the string ops, a struct param with a field read, a capture of
   each ctype; call through the value with the side-effecting helpers as
   siblings (the #572 class: the lambda body's operand order vs its
   caller's).
4. **Function values in containers / fields / tuples** (after S3): built,
   stored, read back, called; a loop minting N closures over the loop var
   (p33) with N from the size knob -- the arena growth path.
5. **Crossing** (after S4, under the concurrency knob and #570's order
   classes): a closure as a spawn arg, as an await result, in a struct /
   list that crosses; a parent write after the spawn (COPY vs SHARE is
   observable there). Teeth: re-plant the E1 cell as SHARE.
6. **Faults inside a lambda body** at a random depth (the #550 class): the
   blamed line is the CALLING statement's on both (fault_plan corollary 2);
   division by zero, an index out of range, a None field read inside the
   body, two levels of lambda -> lambda -> task.

Coverage number: the `ast`-kind coverage counter gains `Lambda` and the
function `Type`; `fuzz_smoke` gates it like the others.

### 6.1 As landed (S6, 2026-10-22)

- **The knob:** `tools/fuzz.sh --fnval S` / `gen.velo --fnval S`; shapes 1-4
  in `fv0()`, shape 6 in `ft()` (a faulting tail, one family's per seed
when several are on: it faults two times in
  three). Lambdas are spliced as text (`ast` has no `Lambda`) and counted as
  `Shape.fn_*`; every function-typed annotation is an `ast.Type` printed by
  `type_to_source`, so `TypeForm.is_func` / `func_ret` are counted for real.
- **Shape 5 (CROSSING) landed with S4 (2026-10-23):** `--fnval 5` builds
  its own `fvx()` task (a parking callee, so main binds it with a plain
  `Let`, the `conc0` shape): a closure with a List capture spawned to
  `fxapply` with the parent appending to the list AFTER the spawn (COPY vs
  SHARE observable), an awaited closure minted in `fxmake` over a child
  local and a child list, an `FnBox` and a `List[(int) -> int]` crossing
  (`fxbox`, `fxlist`), the four awaits in a random order, one print after
  them (deterministic at any core count). Keys `Shape.fn_cross_spawn /
  _await / _box / _list / _parent_write`. Teeth: the E1 cell as SHARE
  (plant E) -- the VM reads the appended length, native the snapshot.
  Sweep (2026-10-23): 1000 seeds (40000-40999, `--fnval 5`, sizes 1-6,
  every child caged): generated 1000, checker rejected 0, native_ok 1000,
  declined 0, findings compile 0 / diverge 0 / crash 0 / other 0. Teeth: the
  E1 cell as SHARE on 40 seeds: 18 diverge (every seed with the parent
  write), 22 agree. Still not generated: a comprehension inside a lambda
  body (closures_7's decline).
- **Shape 1 shadowing, both forms:** the OUTER lambda's parameter shadowing
  a task local (`lambda q: lambda y: ...`) and a NESTED lambda's parameter
  shadowing it (`lambda y: lambda q: ...`, the capture plan's nested-lambda
  arm).
- **Teeth** (each plant in a `tools/scratch_copy.sh` copy through
  `tools/teeth_run.sh -d`, one at a time, the family run alone; smoke =
  `fuzz_smoke`'s 15 seeds
  with `--conc mix --fnval all`; the unplanted build agrees on all of them
  and on `--fnval all` seeds 1-40):

| Plant | smoke | targeted run | class |
|---|---|---|---|
| #341 re-planted: `capture_plan.c`'s nested lambda binds no parameters | 15/15 | `--fnval 1`: 40/40 | 4 (`unused variable 'y'`, `'y' undeclared`) |
| #558 re-planted: no prototype block (`emit_closure_helpers`) | 15/15 | `--fnval 2`: 40/40 | 4 |
| #572 re-planted: no sequencing window around a lambda body | 1/15 | `--fnval 3`: 6/40 (0/40 before the generator varied the body's operand nesting; GCC keeps the simple `h1(x) - h2(y)` order) | 5 |
| one shared record per lambda (`_make` always takes the static) | 12/15 | `--fnval 4`: 32/40 | 5 |
| native `//` loses its zero check (`velo_cgfloordiv_i`) | -- | `--fnval 6`: 10/40 (no `--fnval`: 0/40) | 5 |

  A plant on the lambda body's own fault-site stamp found nothing on 55
  seeds, as designed: corollary 2 blames the CALLING statement's edge, and
  the body's stamp is not what either backend prints.
- **Campaign:** 2000 seeds (30000-31999, `--conc mix --fnval all`, sizes 1-6,
  every child caged): 2000 agree (the faulting `ft()` included: the fault
  lines agree), 0 declines, 0 checker rejections, every `fn_*` key and
  `TypeForm.is_func` / `func_ret` reached. No finding.
