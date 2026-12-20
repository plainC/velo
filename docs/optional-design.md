<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `T | None` — optional values (gitea #1291)

## Current state (2026-12-04): OS-0 .. OS-6 landed; #1291 complete; value patterns on an optional (#1334, 3e); `==` / `in` over containers of optionals (#1328, 3c); optional Set elements / Dict keys (#1830, 3h: OK-1 str / bytes and OK-2 int / bool / char / enum landed)

Status: every decision below is ruled as recommended (user, 2026-11-16).
The spelling is `T | None` (PEP 604), the ONE spelling; `Optional[T]` is
refused with a hint.

OS-1a: the grammar (`VELO_AST_OPTIONAL_TYPE`, `parse_type`'s None-only
`|`, flattening), the `None | T` / `Optional[T]` / sum-variant / error-set
refusals, the reference-kind identity (`P | None` IS `P`), and
`ast.Type.nullable`.

OS-1 (scalar payloads int / float / bool / char / enum as a local, a
parameter incl. `= None` defaults, or a return; sync and park-crossing
locals, Domain bodies, methods):
- Checker: `TY_OPTIONAL` (elem = payload), minted in
  `ty_from_annotation_optional`; `assignable` wraps T and None in, never
  out. Narrowing is the `present` row of `TC_FLOW_FACTS`, set by
  `tc_narrow_cond` (if/elif/else edges, a diverting arm, `while` body) and
  `tc_narrow_enter`/`_leave` (`and`/`or` right operand, conditional arms),
  and by a store of a non-optional (`tc_value_present`). A `defer` body
  runs at scope exit, so it is checked with every proof cleared
  (`tc_unprove_optionals`) and proves only what it tests itself. A proved IDENT
  read types T and is stamped (`velo_ast_read_unwraps`, ast.h); `==`
  through `tc_optional_eq` (typecheck_optional.c).
- VM: `VELO_LT_OPTIONAL` is a cell kind (tag NONE = absent); a proved read
  NARROWs, a T/None WIDENs; `==` is the `EQ_OPT` op; print through
  render.h's `VELO_LT_OPTIONAL` arm (offsets/widths in the descriptor).
- Native: `CT_OPTIONAL`, the per-program `velo_cgopt_<token>` typedefs and
  `___I___eq` helpers (codegen_optional.c); the wrap in
  `lower_native_expr_to_t` (a None is named by the SLOT's type), the
  unwrap in `lower_expr_ident`, `cg_ident_identity` for a proved read's
  binding.
- Refused by name (later slices): a `float | None` Set element / Dict key
  (3h), a function value or a lambda capture of one,
  `main -> T | None` (also as `! E`), `@extern` / `@export`, `x += 1` on one
  (hint: `x = x + 1`), every non-scalar, non-reference payload.

OS-2 (pointer payloads str / bytes / List / Dict / Set / uniform tuple;
str() and f-strings of every optional): the projection is the payload's
own descriptor marked `nullable` (type.h), NULL / slot 0 = None; the
readers are listed in section 3a.
Pins: `test_lang_typecheck_optional`, `test_lang_codegen_optional`
(tests/lang_cases/codegen/87_optional_niche.velo for OS-2). OS-3a (struct
fields, a conditional's None arm), OS-3b (async, generics, a pointer ok
half), OS-3c (a by-value ok half, a generic struct at an optional) and
OS-4a (List elements, Dict values, tuple positions, `d.get(k)`): 3b, 3c.
OS-4b (`Chan[T | None]` elements and request-channel replies): 3d.
OS-5 (`match` over a `T | None` subject): 3e.
OS-6a (`nullable` deleted, `Nullable` refused; `@query_as` -> `T | None`): 3f.
OS-6b (a field of an immutable local that owns its value narrows): 3g.
Optional keys (#1830): OK-1 (`str | None` / `bytes | None` Set elements and
Dict keys) and OK-2 (int / bool / char / enum payloads) landed: 3h.

Slices (section 3): OS-0 .. OS-6 landed; later: `case int(n)`, optionals
at `@extern`.

Names (docs/lang/naming.md R118): `T | None`; `ast.Type.nullable`;
`velo_cgopt_<token>` with members `velo__present` / `velo__value`;
`Optional` stays reserved as a refused spelling.

**Next slice reads:** none queued here.

## 1. What the tree says today (probed against a89ba168d)

- `x: int | None = None` -> parse error "expected a newline after the
  statement but got PIPE".
- `q: P | None = None` -> the same parse error.
- `type PN = P | None` -> "expected a variant struct name but got KW_NONE".
- `x: Optional[int]` -> "unknown type 'Optional'".
- `type Num = int` -> "sum type 'Num' needs at least two variants": there
  is NO type alias.
- `s: str = None` -> "cannot assign None to 's' of type str"; `s == None`
  on a str -> "'==' is not defined for str and None". So **str is not
  nullable today**; only struct / sum / protocol / `@extern` handle slots
  are.
- `d.get(k)` (one argument) -> "get() takes a dict, a key, and a default
  value".
- `case int(n):` -> "a struct pattern matches a struct, sum, or protocol,
  not int".
- `if 3:` -> "an 'if' condition must be a bool ... the language has no
  truthiness".
- `print(None)`, `f"{x}"` of None and `print(p)` of a None struct all
  render `None`; `None == None` is True.
- `x is None` / `is not None` are sugar for `==` / `!=` (gitea #1272); `is`
  takes only `None` on its right.
- Side finding, resolved (gitea #1292, DEC-1292): `readline(f)` keeps the
  newline, so a blank line is `"\n"` and only EOF is `""`.

Representation facts the design leans on:

- VM (`include/velo/lang/slot.h`, `value.h`): a value is an 8-byte bare
  payload whose meaning the STATIC kind fixes; slot 0 loads as None for
  every POINTER kind. The one tagged representation is `velo_lang_cell_t
  {tag, payload}` (16 bytes): inline on the operand stack and in a struct
  body, an arena-minted cell behind a pointer in a container slot. Cell
  kinds today: SUM, PROTOCOL, ERRUNION. Its tag is read only through
  `velo_lang_cell_tag_read`.
- Native: `str` is `velo_cgstr *` (NULL is `ct_zero`; `velo_cgstr_carry`
  carries a NULL str back as NULL). Error unions and heterogeneous tuples
  are the two per-instantiation BY-VALUE record families
  (`velo_cgeu_<n>_<err>_<ok>`, `velo_cgtup...`), named through one token
  table (`ct_token_buf` / `emit_ct_token`), typedefs emitted from a usage
  scan, `ct_zero` `{0}` initializer-only. A `CT_TUPLE` in a container slot
  is an arena-minted record pointer.
- Checker: `TY_ERRUNION` carries `elem` = the ok type; the flow facts are
  one table (`typecheck_flow.h`, `TC_FLOW_FACTS`) whose `ty` join POISONS
  on disagreement.

## 2. Decisions (all ruled as recommended, user 2026-11-16)

**DEC-OPT-1 Grammar.** `T | None` is a TYPE form: `parse_type`, after one
type level, consumes `|` ONLY when the next token is `None` (so
`-> int ! A | B`'s error-set `|` is untouched). A new AST kind
`VELO_AST_OPTIONAL_TYPE` (`a` = the held type), not a flag on TYPE (a flag
is the kind of bit a reader forgets; a new kind fails loud in every
switch). `|` binds tighter than `->`, so `(int) -> int | None` is a
function RETURNING an optional. An optional FUNCTION value is out of
scope. Inside brackets it nests: `List[int | None]`,
`Dict[str, int | None]`, `Tuple[int, str | None]`. OUT OF SCOPE for now:
the meta comparison `@typeof(x) == P | None`, whose right operand parses as
an EXPRESSION (`|` binop) that `expr_to_annotation` does not convert, and a
sum or error-set `None | A`, which gets the `None | T` message rather than
its own.

**DEC-OPT-2 One spelling.** `T | None` only; `None | T` is refused ("write
`T | None`"); `Optional[T]` is refused ("velo spells an optional
`T | None`"). `T | None | None` and `(T | None) | None` FLATTEN to
`T | None`; `int | str` and every other non-None union stay refused.

**DEC-OPT-3 Payloads.** Admitted: int, float, bool, char, enum (incl.
`@flags`), str, bytes, a tuple, List/Dict/Set, a generic `T` (per clone), a
refinement (applies to the present value only). REFERENCE KINDS (struct,
sum, protocol, `@extern` handle) are already nullable: `P | None` is
accepted and is the SAME TYPE as `P`. A later "non-null references" round
is a separate decision. In a sum declaration `type S = A | B | None` stays
refused (hint: "a sum is already nullable; write `S | None` at the use").
`type X = int | None` stays refused (no type aliases). Refused payloads, by
name: None itself, Chan, File, Socket, Range, Array/Tensor, Future, shared
handles, Func; each is a pointer, so the niche rule admits it later at no
representation cost.

**DEC-OPT-4 Representation**, by the payload's REPRESENTATION, never its
arity (one named predicate asked everywhere):

- (a) POINTER payloads (str, bytes, List/Dict/Set, a uniform tuple): no new
  representation. Native: the same C type, NULL = None. VM: the same bare
  pointer slot, 0 = None. The VM slot ADMITS rule gains one input: a
  pointer stamp admits None when the static type is optional.
- (b) BY-VALUE payloads (int, float, bool, char, enum, a heterogeneous
  tuple). Native: a per-instantiation by-value record, the third family
  after `velo_cgeu` / `velo_cgtup`:
  `typedef struct velo_cgopt_<token> { bool velo__present; <T> velo__value; } velo_cgopt_<token>;`
  tokens from the same `ct_token_buf` / `emit_ct_token` table, the typedef
  emitted from the usage scan, `ct_zero` `{0}` (= absent), a new ctype
  `CT_OPTIONAL`. Present-first, so the zero record is None. VM: a CELL kind
  (`VELO_LT_OPTIONAL` is a cell when the payload is by-value): tag
  `VELO_LANG_NONE` = absent, else the payload's bare tag. That is
  ERRUNION's shape and adds no value kind and no new tagged representation.
- (c) CONTAINER SLOTS holding a by-value optional: native follows the
  `CT_TUPLE` precedent (NULL for None, else an arena-minted record pointer);
  VM: the cell pointer every cell-stamped slot already holds.

**DEC-OPT-5 Assignability and wrapping.** `T -> T | None`,
`None -> T | None`, `T | None -> T | None`; NEVER `T | None -> T` without
narrowing. `int -> float | None` composes. Native wraps in
`lower_native_expr_to` (the one slot-landing seam): `(velo_cgopt_i64){true,
v}` / `{0}`. Every expected-type context goes through it. A default
`x: int | None = None` is an ordinary default.

**DEC-OPT-6 Inference.** `x = None` (no annotation) stays a None-typed
local; `x: int | None = None` is how a local becomes optional.
`type_join(T, None)` stays an ERROR outside an expected-type context; a
later slice may let a ternary / inferred return join to `T | None`, with
its own ruling.

**DEC-OPT-7 Narrowing = a new flow-fact row**, not a change to `ty`. `ty`
keeps `int | None`; a row `present` says "proved non-None on this path":
JOIN = AND; weakens at a loop head; REBIND from the site (a non-optional
value or a narrowed read -> true, an optional -> false); DEFER_EXIT = AND.
Set by: the then-edge of `x is not None` / `x != None`; the else-edge of
`x is None` / `x == None`; a diverting arm (`if x is None: return / fail /
fault(...) / break / continue` -> the rest of the block); a `while x is not
None:` body; the right operand of `x is not None and ...` / `x is None or
...`; the then-arm of `a if x is not None else b`; a match arm's guard, for
that arm's body; `case None:` followed by
a capture arm; a walrus target. Scope: locals and parameters, plus (OS-6b, 3g) a field
`p.f` of an immutable local that owns its value, or (#1399, DEC-1399 a) of
a top-level match capture of a FRESH subject (a call or a constructor, not
a name), which owns it the same way; any other field path is not narrowed
(hint "bind it to a local first"; a conditional expression whose arm stays
`T | None` gives the same hint, DEC-1399 c). The checker STAMPS
each narrowed read (one named predicate); no backend re-derives narrowing.
Refused on an un-narrowed optional, each naming the type and the fix
("'n' is 'int | None' here; test `n is not None` first"): arithmetic and
unary ops, ordering, indexing/slicing/len/iteration, attribute and method
calls, `in`, a format spec, passing to a non-optional parameter, `!`, and
`if n:`. There is no runtime "None unwrap" fault: an unproved read never
compiles.

**DEC-OPT-8 Equality, ordering, hash, printing.** `x == None` / `is None`
and their negations: native `!x.velo__present` / `x == NULL`; VM cell tag /
slot 0. `x == v` (v: T) and `x == y` (both optional) are allowed
un-narrowed: equal iff both absent, or both present with equal payloads.
Ordering is refused un-narrowed. Hash (a Dict key / Set element) is refused
for now. print / `str(x)` / `f"{x}"` / a `@derive[str]` field render the
payload or `None`. No truthiness; `x or 0` stays refused (write
`x if x is not None else 0`). No new method names.

**DEC-OPT-9 match.** `case None:` over an optional subject. A bare capture
`case n:` after a `case None:` arm binds n at the PAYLOAD type. A literal
arm matches only a present value. `case None:` plus a capture is total.
`case int(n):` is later, as sugar over an optional subject.

**DEC-OPT-10 Error unions, `!`, fault.** `-> int | None ! E` is legal (the
ok half is the optional); postfix `!` yields the optional. `!` APPLIED TO an
optional is refused ("`!` propagates an error union; test `x is None`"), so
velo never grows a force-unwrap; `if x is None: fault("...")` narrows the
rest of the block and is the open spelling of one. An error set naming
None is refused. `main -> int | None` is refused.

**DEC-OPT-11 Crossings.** A by-value optional crosses a spawn, an await, a
park, a Domain capture, a channel and a select capture BY VALUE, minting
nothing; a niche `str | None` is a str to every analysis. A container of
optionals deep-copies like any container. Shared collections and the
`@extern` / export ABI refuse it at first (`str | None` <-> a NULL
`const char *` later).

**DEC-OPT-12 Library surface.** `d.get(k) -> V | None` beside the unchanged
`d.get(k, default)`; for an optional or nullable-reference V the result
flattens (`k in d` disambiguates). A future `next(it)` prefers an error
union; a future `input()` keeps "EOF is an error". A future
`@derive[json]` decodes `null` and a missing key into a `T | None` field.
`nullable.Nullable[T]` (R25) is superseded; user ruling 2026-11-19: the
module is DELETED in OS-6a and `Nullable` is a refused spelling (3f).

**DEC-OPT-13 Macro `ast` surface.** One additive, defaulted field on
`struct Type`: `nullable` (`Type(name="int", args=[], extents=[],
nullable=True)` reflects `int | None`; reify of `nullable=True` emits a
`VELO_AST_OPTIONAL_TYPE`). It lands in OS-1: a reflect that ignored the
node would silently drop `| None`. velofmt and `--outline` / `--slice`
print `T | None`.

## 3. Slices

Each lowers on BOTH backends with codegen-parity pins; a shape that would
decline natively is REFUSED in the checker instead (the 2026-09-13
feature-gate rule; never VM-first).

| slice | size | content |
|---|---|---|
| OS-0 | S | this doc; naming.md R118; the README None/nullable sections |
| OS-1 | L | parser (`VELO_AST_OPTIONAL_TYPE`, the None-only `|`, the `None \| T` / `Optional` hints); `TY_OPTIONAL` / `VELO_LT_OPTIONAL`; assignability + wrap, flatten, reference-kind identity; the `present` flow row, the read stamp and every refusal; `is None` / `==`; print / str / f-string; the ast field + reflect/reify; velofmt/outline. Payloads int/float/bool/char/enum in sync locals, params (incl. `= None` defaults) and returns. Native `CT_OPTIONAL` + `velo_cgopt_*`; the VM cell kind. Everything else refused BY NAME in the checker |
| OS-2 | M | niche payloads: str, bytes, List/Dict/Set, uniform tuple; parity-asan on each (a NULL str reaching a str helper is the hazard); `str(x)` / f-string of any optional (moved from OS-1) |
| OS-3 | M | struct fields (incl. `@derive[str]` / `[eq]`), generic `T \| None`, the errunion ok half, async (park-crossing locals, spawn args/results, await, Domain capture) |
| OS-4 | M-L | container slots, tuple positions, `d.get(k)`, crossing dups, `Chan[T \| None]` + select capture |
| OS-5 | S-M | match: `case None:` + capture totality, literal arms |
| OS-6 | S | `Nullable[T]` migration (queryas/sqlite3/pq), field-path narrowing, hash/key admission if wanted, `@extern` `str \| None` <-> NULL `char *` |

OS-1 starts with a fence-lift in a throwaway copy (an `int | None` local
admitted to the gate, the emitted C read) to settle the `CT_OPTIONAL`
spelling before the checker work.

## 3a. OS-2 as built (pointer payloads)

- Checker: still TY_OPTIONAL; `tc_opt_rides_null_niche` picks the
  representation. The projection (typecheck.c project_type) is the
  payload's own descriptor with `nullable` set (type.h; in
  velo_lang_type_eq; `velo_lang_type_rides_null_niche` is the descriptor
  twin), so every elem/key reader sees the payload. A container payload's
  `==` meets only None for now; comparing with a None-typed non-literal is
  refused; an expected type sees through the optional (`xs: List[int] |
  None = []`); the unproved-use refusals carry the `is not None` hint.
- VM: the payload's slot kind (slot 0 = None); `==` is the new EQ_OPT_PTR
  op over velo_cgstr_opt_eq; print through a VELO_LT_OPTIONAL render
  descriptor with no member offsets (render.h
  `velo_lang_render_desc_is_ptr_optional`); `str()` of a by-value optional
  is the new STR_OPT op (the payload kind rides the arg: a char's tag is an
  int's), of a NULL str nat_str's `None` arm.
- Native: the payload's C type; `==` lower_binary_opt_ptr_eq; str() through
  `velo_cgstr_or_none` / the family's `___I___str` helper
  (opt_str_converter); print through the same offset-less descriptor.
- Not yet: a container payload's `==` against a value.

## 3b. OS-3a as built (struct fields, a None arm)

- Checker: `tc_field_type` admits an optional field. A field read is never
  narrowed (DEC-OPT-7), and its unproved-use refusal hints at a local
  (`tc_optional_test_hint`); a struct sub-pattern on an optional field only
  captures (`check_pattern`). `@derive[eq]` admits an optional whose payload
  has equality; `@derive[str]` already asked `type_is_strable`;
  `@derive[json]` (typecheck_derive_json.c) decodes a missing member or a
  null to None (`_dj_member` + `_dj_absent`) and encodes through a local.
  Every crossing-row question asks `tc_cross_row_of` (an optional crosses as
  its payload); the reach walk descends into an optional's payload.
  `tc_opt_rides_null_niche` asks the descriptor's
  `velo_lang_type_rides_null_niche`: one rule for the checker and both
  backends.
- VM: a by-value field is the struct body's inline cell, a pointer one the
  payload's slot; the deep copy passes a nullable NULL through
  (vm_cow.inc `lang_value_deepcopy`).
- Native: the field's C type is `velo_cgopt_<token>` or the payload's; a
  constructor argument and a field store name the slot's type for the wrap
  (`field_type`, the ATTR node's rtype); a by-value optional field copies by
  value at a boundary (`struct_field_boundary_copyable`,
  `cg_copy_value_push`). `x if c else None` is admitted by
  `cond_arm_optional_ok` (codegen_gate_tryprop.c).
- Pins: tests/lang_cases/codegen/88_optional_fields.velo,
  tests/lang_cases/typecheck/optional_fields.velo.

OS-3b (async, generics, the pointer ok half):
- Checker: the spawn and park refusals are gone; an optional directly in a
  future or an error union's ok half is not "nested"
  (`type_nests_optional`), but a by-value ok half is refused by name
  (`tc_refuse_nested_optional`). A generic `T | None` resolves per clone:
  `type_to_annotation` spells an optional, `subst` flattens a reference or
  optional binding, `unify` binds T from a T or a `T | None` argument.
- VM: an await / select capture of a `str | None` narrows the None cell to
  the payload's zero slot (vm_frame.inc `vm_push_result_as`, the operand
  rule `velo_lang_slot_admits_zero`; every other narrow stays strict).
- A generic task instantiated at an optional T mangles it `Opt` + payload
  (typecheck_decl.c `mangle_type`). Not yet: a bad binding (`pick(True,
  None)`, a Chan) is reported at the generic's `-> T | None`, not the call.
- Native: a by-value optional classifies as a SCALAR crossing
  (`cg_cross_classify`); a spawn or sync-call argument into an optional
  parameter (or a None into a struct one) is classified from the
  PARAMETER, and the spawn emitter wraps
  the argument by the parameter's type (`push_spawn_arg_value`).
- Pins: tests/lang_cases/codegen/89_optional_async.velo.

OS-3c (a by-value ok half, a generic struct at an optional):
- Checker: `tc_refuse_nested_optional` admits any optional ok half and a
  generic struct's type argument (`type_nests_optional`: a struct's
  arguments hold an optional whole), except an optional over a type
  variable (`Box[T | None]` in a generic's field or parameter stays
  refused: no constructor argument is checked invariantly against it). The constructor's expected type binds
  a parameter its arguments bound to None or to exactly the payload
  (`b: Box[int | None] = Box(None)`; an int into `float | None` stays
  refused, as into `float`). An optional flows into an error union over
  it (`return f()!`), and `mark_widen` looks through an error union (an int
  returned as a `float ! E` ok value). The payload rule is one function,
  `tc_optional_payload_refused`, asked by the annotation and, once a
  generic is bound, at the call (`tc_refuse_optional_binding`) or where a
  struct instantiation is formed (`tc_refuse_struct_optional_binding`), so
  a bad binding is reported at the use.
- Shared: `velo_lang_type_absorbs_none` (type.h): `P | None` is `P` for an
  optional, a reference, or a nullable / niche P.
- VM: a method-less generic struct's `T | None` field resolves per layout
  (struct.c `field_kind` / `field_rtype`); `@derive[str]`'s walker
  (cgstruct.h) renders a NULL str field as `None` on both backends.
- Native: `CT_OPTIONAL` is an admitted ok half (codegen_ctype.c), named by
  its record (`ct_token_buf`, `eu_emits_same_typedef`), crossing like a
  scalar (`eu_cname_buf_impl`); the return wraps by the ok type
  (`lower_eu_return_value`). A `T | None` field resolves under the instance
  (`ctype_of_type`, `opt_cname_buf`, `field_type`); a struct instantiated at
  an optional is its own specialization (`mangle_ctype_walk` names it `None`
  + the payload, `arg_differs` splits it). A None-typed call as a pointer
  optional conditional's arm is `(call, NULL)` (`cond_arm_optional_ok`,
  `lower_native_expr_to_t`).
- Pins: tests/lang_cases/codegen/90_optional_eu_generic.velo,
  tests/lang_cases/typecheck/optional_generic.velo.

## 3c. OS-4a as built (container slots, `d.get(k)`)

- Checker: `type_nests_optional` (typecheck_optional.c) lets a List
  element, a Dict value and a tuple position hold an optional whole; a Set
  element / Dict key (hashable_key_ok), a Chan element, a function type and
  a by-value optional inside a container that is itself a tuple position
  (`type_holds_byvalue_optional`) stay refused. A sequence / dict / tuple
  literal is DRIVEN by an optional element type, each element marked
  `widen_float` into `float | None`. `d.get(k)` (`check_dict_get_optional`,
  typecheck_call_builtin.c) answers `V | None`, or V itself when V takes
  None (DEC-OPT-12's flattening); a payload no optional takes needs the
  default.
- VM: a by-value element is the cell every cell-stamped slot holds; the
  two-argument DICT_GET pushes a None default widened to the result kind,
  so a hit widens through `vm_push_elem`. A widened int appended to a
  `List[float | None]` privatises as the float payload.
- Native: `CT_OPTIONAL` is `ct_slot_storable` and `ct_slot_cell`: a present
  value rides an arena-minted record (`velo_cgopt_<t>___I___cell`, 0 for
  None) read back by `___I___slot_get` (0 = None); the readers are
  lower_slot_store (`lower_optional_slot_store`), lower_slot_read_open,
  cg_slot_expr and lower_list_elem_read. A None element / value is admitted
  by `container_elem_takes_none`. `d.get(k)` over a by-value column wraps the
  found slot (`dict_get_wraps_found`: `velo_cgdict_{si,ii}___I___get_ptr` or
  a struct key's own `get_ptr`, then `___I___from_ptr`); over any other
  column it is `get_or` with a 0 default. A tuple position holds the record
  by value (ctype_of_type's whitelist, render.h's position reader hands its
  address). A crossing re-mints each record (`CP_SLOT_OPT` in the minted
  copy generator); a DEEP copy shares them (immutable, same arena).
- `==` / `!=` over a tuple position, List element or Dict value of a
  scalar or str/bytes `T | None` (None equals only None): the VM's
  `value_equal` reads such an element as its cell (`eq_opt_cells`, EQ_OPT's core; the bare
  payload would read an absent cell as 0), the C backend calls the family's
  `___I___eq` and its `___I___{list,dict,dict_ii}_eq` (codegen_optional.c),
  a str element through the NULL-safe `velo_cgstr_opt_eq`. A literal on the
  right takes the left's type (`t == (1, None)`; a literal on the left keeps
  its own type, so `(1, None) == t` is refused). `x in xs` over such a
  List is the prelude's `_in_opt(x, xs)` (the optional `==`, x first).
- Refused: `sum` / `join` over a container of optionals (a None has no sum
  or text; filter first), `==` / `in` over a container payload's optional.
- Not yet: inference of a T / None element join (DEC-OPT-6), also a
  comprehension element (no driving annotation).
- Pins: tests/lang_cases/codegen/91_optional_containers.velo,
  tests/lang_cases/typecheck/optional_containers.velo.

## 3d. OS-4b as built (channels)

- Checker: `type_nests_optional` lets a channel's element and a request
  channel's reply (its key) hold an optional whole. A payload is admitted
  by its own row of the crossing table (`tc_cross_row_of` unwraps the
  optional), so `Chan[Color | None]` is refused as `Chan[Color]` is.
- VM: a received element, a `for v in c` element and an ask's reply are
  pushed by the operand rule (`VM_PUSH_RESULT_AS`), so a pointer
  optional's None arrives as its kind's zero slot; a by-value optional is
  the cell the envelope already carried.
- Native: a pointer optional is its payload to every analysis. A by-value
  record (16 bytes) does not fit the 64-bit slot, so it rides the region +
  envelope transport (`chan_payload_rides_envelope`, the one predicate
  the send / ask / reply builders, the recv decode and the channel gates
  read) as a region slot named by `chan_byval_payload_cname_buf`; the
  crossing table's E7 SCALAR cell admits it with no copy. The receiver
  copies the record out and destroys the region at once
  (`chan_payload_keeps_region` is false), so it needs no region pool or
  per-binding slot; the envelope include latch still asks
  `chan_payload_rides_envelope`, so a receive-only program compiles. A program holding an optional record latches the
  strings header (`type_holds_optional_record`): the record's `str` and
  `cell` helpers reach it.
- Select capture: a `case v = await f` of a `Future[T | None]` was already
  OS-3b's; the pins exercise it beside a channel.
- Not yet (unchanged): a generic `Chan[T]` (any T), an enum or char
  element, a `for v in c` over a by-reference element in a Domain body.
- Pins: tests/lang_cases/codegen/92_optional_channels.velo,
  tests/lang_cases/typecheck/optional_channels.velo.

## 3e. OS-5 as built (match)

- Checker: an arm over a `T | None` subject is one of three shapes
  (`check_optional_arm_pattern`, typecheck_stmt_pattern.c): `case None:`
  takes the absent value; `_` and a capture taken before any unguarded
  `case None:` (`tc_match_arm_takes_none`) take the whole optional; every
  other arm (a capture after it, a literal, an or-pattern, a sequence or
  mapping, a refinement) is checked against the payload and stamped
  (`velo_ast_pattern_unwraps`, ast.h). An unguarded `case None:` beside
  the payload's own total set (every member of a non-`@flags` enum, an
  irrefutable tuple arm) makes the match total; without it, `None` falls
  through. A subject that is a local is proved present (`present`) in
  every arm that matches only a present value.
- Value patterns (gitea #1334): a literal or `None`, or an or-pattern of
  them, tested against an optional (`case None | 0:`, `case P(None):`,
  `case (1, None):`, `case None:` on the ok value of `T | None ! E`) is
  rewritten in place by the checker into a capture of a minted name plus
  the `==` guard it means, None test first (typecheck_stmt_pattern.c
  "OPTIONAL VALUE PATTERNS"), so both backends lower an ordinary guarded
  capture. `tc_match_arm_takes_none` reads `case None | ...:` as taking
  None in both its written and its rewritten form. After an earlier
  `case None:` the None alternative is dropped instead.
- Refused: a value pattern in an error arm (the coverage rule counted it
  unconditional) or inside an or-pattern alternative; on the ok value of a
  fallible match before every error has an arm (a capture there would take
  an error value); a literal of another kind than the payload; a struct or
  sequence sub-pattern on an optional field or position. (A reference
  payload, `P | None`, is `P` itself: its patterns are a struct's.)
- VM: `compile_opt_arm_test` (compiler_stmt.c) tests presence (EQ_OPT /
  EQ_OPT_PTR against None) and narrows a cell into a payload temp. A
  narrowed IDENT read takes the optional's own row (compiler_expr_core.c),
  so an arm that retypes an inferred subject local does not leave the
  other arm reading a row it never wrote.
- Native: the subject is `velo__mopt<N>` and its payload `velo__match<N>`
  (`lower_opt_match_payload`), so an unwrapping arm is the payload's own
  arm behind a presence test, in the sync (`lower_opt_match_arm`) and goto
  (`emit_goto_match_arm_test`) forms; the gates admit the subject by its
  payload's ctype (`cg_match_opt_subject`, `cg_match_subject_ctype`). A
  float or bool subject now lowers like an int one
  (`native_scalar_pattern_ok`), plain or optional.
- Not yet: `case int(n):` (DEC-OPT-9, later); an optional sub-pattern
  inside a struct, tuple or mapping pattern. (`match await h` over an
  optional lowers: the C backend binds the await first, gitea #1304.)
- Pins: tests/lang_cases/codegen/93_optional_match.velo,
  tests/lang_cases/typecheck/optional_match.velo.

## 3f. OS-6a as built (the `nullable` module retired)

- User ruling 2026-11-19 (DEC-OPT-12, naming.md R25): delete, not
  deprecate. `src/velo/lang/stdlib/nullable.velo` is gone.
- Refusals, one diagnostic for both backends (the loader and the checker
  run before either): `Nullable[T]` in an annotation ->
  "velo spells an optional `T | None`, not `Nullable[T]`"
  (`ty_from_annotation_impl`, beside the `Optional` hint);
  `from nullable import ...` with no `nullable.velo` beside the importer ->
  "there is no `nullable` module: ..." at the import
  (`import_is_retired_nullable`, loader.c). A user's own `nullable.velo`
  still loads.
- `@query_as` (stdlib/queryas.velo) reads `Field.type_ann.nullable`: a
  `str | None` / `int | None` / `float | None` field is read as
  `mut qa_c<i>: T | None = None` and set behind `not pq.is_null(...)`
  (the int/float conversion keeps its own `Let` root for the `!`); any
  other `T | None` is a named `MacroError`. The caller no longer imports
  anything beyond `pq`. sqlite3 and pq themselves never used `Nullable`.
- The dead-generic-struct pins (`unused_generic_struct_with_methods`,
  `macro_dead_generic_never_instantiated`) use a local `Holder[T]`.
- Pins: `optional_spelled_nullable_rejected`,
  `optional_nullable_import_rejected` (test_lang_typecheck_optional),
  `error_query_as_nullable_unsupported_inner` (`bool | None`),
  `macro_struct_fields_nullable_arg`, `query_as_full_body`,
  `examples/query_as_demo.velo` (parity + parity-asan by hand; no live
  server, so a TUPLES_OK row is exercised by construction only).

## 3g. OS-6b as built (field-path narrowing)

- A None test of `p.f` proves the field for the reads that follow when `p`
  is a ROOT THAT OWNS ITS VALUE (`tc_field_root_narrows`): an immutable
  local, frozen, unshared, whose frozen origin is not a parameter. Frozen
  means no store through any name of this task's while it runs; a
  parameter (`self` included) is excluded because the caller may pass the
  same object to a `mut` parameter of the same call (`f(x, x)` with
  `f(p: P, mut q: P)`), and a view (`q = x` of a `mut x`) is not frozen.
  A `yield` ends every field proof (`tc_unprove_fields`): the consumer
  receives a yielded local as a fresh value it may store to while the
  generator is suspended (a mutability-layer hole of its own, reported
  separately). One level only (`p.f`, not `p.q.f`); a field index below
  64.
- Checker: the flow row `present_fields` (a bit per field index; JOIN
  AND, WEAKENS, REBIND `clear`, DEFER_EXIT AND) set by the same edges as
  `present` (`narrow_walk`); a defer body clears and restores it with the
  name proofs. `check_expr_attr` ends in `tc_read_field`, which types a
  proved read T and stamps the ATTR (`velo_ast_read_unwraps`); a proved
  field compared with None again is re-read with its proof lifted.
- VM: a stamped by-value read is GET_FIELD at the optional's kind, then
  NARROW (compiler_expr_core.c); a pointer payload reads as itself.
- Native: `lower_expr_attr` reads the record (its fault zero is the
  record's) and takes `.velo__value`; a pointer payload reads as itself.
- Refused (the hint names both fixes): a field of a parameter, `self`, a
  `mut` name, a view, a loop variable, after a rebind of the root or a
  `yield`, in a defer body tested outside it.
- Pins: tests/lang_cases/codegen/94_optional_field_paths.velo,
  tests/lang_cases/typecheck/optional_fields.velo
  (`optional_field_*_not_narrowed`, `*_unproves`, `_unproved`, `_path_ok`).

## 3h. Optional keys: a `T | None` Set element / Dict key (gitea #1830)

Ruled DEC-MX-1 (a) (user, 2026-12-04): an optional scalar is a Set element
and a Dict key on both backends; None hashes and compares as a value of its
own; no boxing. `T | None` keys iff `T` keys (hashable_key_ok), except a
struct `P`, whose `P | None` is `P` itself, so `float | None` stays refused
with `float`; a nested optional flattens. A None struct has no `__hash__`
(gitea #1862): a `P | None` Set element / Dict key annotation over a struct
is refused (`optional_struct_key_refused`), and so is a literal None inserted
into a struct-keyed container (`tc_none_key_refused`); a None held in a
variable faults with the method-on-None message on both backends. Pins:
tests/lang_cases/typecheck/struct_key_none.velo,
tests/lang_cases/codegen/161_struct_key_none.velo.

Representation: the key slot of a `T | None` is the SAME slot a
`List[T | None]` element holds (3a, 3c), so every reader of a container
element (iteration, `pop`, `keys()`, render, the crossing copies) reads it
unchanged:

| payload | key slot | hash of None | equality |
|---|---|---|---|
| str, bytes (OK-1) | the payload's `velo_cgstr *`, 0 = None | 0 | None equals only None, never `""` |
| int, bool, char, enum (OK-2) | 0 = None, else the container's minted cell (VM `{tag, as}`; native `velo_cgopt_<t>` record) | 0 | None only None; present payloads by value |

- Hashes are unobservable (iteration is insertion order), so the two
  backends need agree only on equality. A lookup never mints: the query
  slot is a stack cell; an insert mints only once the probe misses.
- OK-1 as built: the shared str key rules (`velo_cgkeyed_str_ops`,
  cgobj.h) already hash a NULL slot as 0 and compare it equal only to
  NULL; the VM's string body codec maps None to 0 and back. Checker:
  hashable_key_ok admits `str | None` / `bytes | None`;
  `type_nests_optional` takes a Set element and a Dict key whole; a set
  literal against `Set[T | None]` and a dict literal against an optional
  key are DRIVEN by it; a set / dict literal on the right of `==` takes the
  left's type. Native: `Set[str | None]` is `CT_SET_STR`, `Dict[str |
  None, V]` is `CT_DICT_SI`; a None literal key is the key's NULL, asked
  through `keyed_arg_ctype` (codegen_ctype.c) by every gate that matches a
  key argument (literals, `d[k]` read / store, `del`, add / remove /
  discard, `pop`, a mapping pattern); the dict render body op reads a
  pointer-optional key descriptor as a str key.
- OK-2 as built (docs/composite-keys-design.md): hashable_key_ok admits an
  int / bool / char / enum payload. VM: the key kind `VELO_LT_OPTIONAL`;
  a keyed op's key operand is the two-slot cell (`compile_key_operand`
  widens a T or a None into it and flags the op's arg with
  `VELO_KEY_CELL_BIT`), keyed by its address (`vm_key_slot`); an insert
  that misses copies the cell into the container's arena
  (`velo_lang_keyed_slot_owned`), and the bulk ops (`|=`, `update`, a
  merge) re-own every key they bring in. Native: the composite-key
  families named by the `velo_cgopt_<t>` record (codegen_composite_keyed.c);
  `keyed_arg_ctype` answers CT_OPTIONAL for every key argument and
  `cg_seq_key` lowers it to the record (a T wrapped, a None the absent
  record), at every keyed site (literals, comprehensions, `in`, `d[k]` read
  and store incl. `+=`, `del`, add / remove / discard, get / pop /
  setdefault, a mapping pattern sync and async). It crosses a task
  boundary and `.deepcopy()`s through the minted copy, each present key's
  record re-minted (gitea #1880), and its `popitem()` lowers natively
  (gitea #1935).
- Refused, unchanged: `sorted` / `min` / `max` / `join` over such a
  container (None does not order and has no text), a JSON object key
  (`@derive[json]` keys are `str`), a shared Set / Dict of optionals,
  `@derive[eq]` over a container of optionals (as for a List of them).
- A set / dict LITERAL on the left of `==` or as an operand of `|`
  (`{None} | s`) gets no expected type and is refused; put it on the right
  of `==`, or annotate it.
- Pins: tests/lang_cases/codegen/158_optional_keys.velo
  (`optional_str_keys`, `optional_str_keys_grow_and_clear`),
  tests/lang_cases/codegen/163_optional_scalar_keys.velo (OK-2: every keyed
  op, each payload kind, a rehash and clear, bulk ops, a mapping pattern
  across a park and in a generator, `optional_scalar_keys_cross_edges`),
  tests/lang_cases/typecheck/optional_containers.velo
  (`optional_str_keys_ok`, `optional_float_key_rejected`,
  `optional_float_dict_key_rejected`).
