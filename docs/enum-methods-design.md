<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Enum methods — design of record (gitea #68)

**STATUS: DESIGN ROUND — ALL DEC-68-* RULED AS RECOMMENDED (user, 2026-09-06).**
Implementation (§ slice ladder S1–S6) is QUEUED after the current D3 + iterators
epics. Headline: an enum method reuses ~95% of the struct-method machinery
(same methods-container parse/bind/fixpoint-return-inference); the only
difference is `self` is an int64 ordinal, which both backends already handle —
no new gate, no new emitter arm. DEC-68-3 (at most one `__str__` per enum;
`@derive[str]` vs an explicit `__str__` conflict is a checker error) is the
gitea-#7 seam. Enum methods extend the shipped
enum feature (commit 1607f70) by admitting method definitions inside enum bodies.
The census (§2) proves the machinery is almost entirely existing struct-method
reuse. The seam with gitea #7 (`@derive[str]`) is load-bearing: both are
surfaces over synthesized methods, and they must not compete. Every claim is
grounded in file:line references or a probe run against the tree's `build/src/
velo` on 2026-09-06.

> **Landed (gitea #437):** a hand-written enum `__str__` renders through
> `str()`, f-string holes and `print` (as `@derive[name]` does); a plain enum
> renders its default text, `Color.GREEN`, through a minted name task like
> `@derive[name]`'s (gitea #1277). (gitea #441: the same rule applies to an enum
> nested in a printed container and to an enum field of a `@derive[str]`
> struct, on both backends.)

## 1. The ask

gitea #68: "enum methods" — allow methods on enum types, dispatched like struct
methods today. The intended use is to attach behaviour to an enum that is
intrinsic to the discriminant:

```velo
enum Color:
    RED = 1
    GREEN = 2
    BLUE = 3

    def is_warm(self) -> bool:
        return self == Color.RED

    def complement(self) -> Color:
        match self:
            case Color.RED:
                return Color.CYAN
            case Color.GREEN:
                return Color.MAGENTA
            case _:
                return Color.YELLOW
```

The question this round must answer: **can enum methods reuse struct-method
machinery, and where do the two types' fundamental differences (by-value enum vs
by-reference struct; receiver as int vs receiver as pointer) create new seams?**
The standing feedback on enum distinctness (`feedback_no_boxing`, "a uniform
value is not a boxed reference") and method synthesis
(`project_velo_derive_iter`, AST-synthesized `__iter__` injected as a method)
shapes where this lands.

## 2. Census — the argument of record (grounded, file:line)

### 2.1 Enum representation and value model

| Property | How enums are today | Where | Notes |
|---|---|---|---|
| Runtime representation | int64 ordinal; members auto-numbered 0..n-1 or explicit `= N`; @flags uses powers-of-two | parser.c:4365 (parse_enum); parser.c:4389-4420 (auto-number) | Distinct from struct (nullable reference) or string (velo_cgstr) |
| Decl structure | `VELO_AST_ENUM_DECL`: text=name, items=member IDENT nodes, aux holds int value | ast.h:53-55 | Each member is IDENT; STRING-VALUED members (for @derive[str]) in member→a |
| Member storage | Parser: auto-number next=0 loop; explicit `= N` overrides; @flags fnext powers-of-two | parser.c:4405-4413 (member as IDENT); parser.c:4423-4438 (STRING-VALUED handling) | Enum→items is just the IDENT list; methods are NOT in items |
| Type kind | `CT_ENUM` (resolved via ENUM_DECL sdecl) — erases to int at runtime | compiler.c:1337 (enum erases to int) | No container wrapper, no nullable reference |
| Receiver model today | None — enums have no methods yet; no →b container on ENUM_DECL | — | **This is the gap to close** |
| Pass-by-value | Yes — enums are scalars; all operations treat as int-like operands | compiler.c (method arguments would follow the same int-arg path) | No reference, no heap, no region — self is by-copy |

**Headline: enums are value types (int-like), represented as int64 at runtime,
with no methods or receiver model today. Methods need a container and a receiver
binding. The key distinction from structs: self is an int value, not a pointer.**

### 2.2 Struct methods — the existing machinery

| Aspect | Implementation | Where | Significance for enums |
|---|---|---|---|
| **Parsing** | `def` as TASK_DECL; parser collects into methods container (BLOCK) on STRUCT_DECL.b | parser.c:3972 (parse_method); parser.c:4238 (adoption into sdecl→b) | Enum needs identical spelling; create ENUM_DECL.b container, adopt methods into it |
| **Method binding** | Each method is type-checked as a task: receiver `self` bound to struct type; call rewrite to task call | typecheck.c:21433 (derive_inject synthesizes); typecheck.c:21777 (inject logic appends to sdecl→b) | Receiver bound to enum type (int-like) instead; rewrite machinery is identical |
| **Method lookup** | method_of(decl, name, len) finds method in decl→b | codegen.c:938 (method_of name lookup); compiler.c:6044 (method_of assignment during signatures) | Same interface; works for enum.b identically |
| **Return-type inference** | Struct methods use fixpoint inference across recursive calls | typecheck.c (signatures pass) | No change needed; enum methods hook the same fixpoint loop |
| **VM lowering** | Method call desugars to task call; `velo_lang_value_t self` holds the struct pointer | compiler.c:305 (method_of field tracks ownership) | **KEY SEAM**: enum self is `int64_t`, not pointer; dispatch via VELO_OP_CALL is identical |
| **C codegen** | Method call emits receiver on arg stack; ATTR receiver, CALL dispatch | codegen.c:14061 (CALL dispatch); codegen.c:15145 (protocol receivers route to dispatch functions) | **KEY SEAM**: C receives `int64_t self`, not pointer; no region parameters |
| **Dynamic dispatch** | Runtime method table lookup (struct type→methods) | codegen.c (protocol dispatch tables) | **Not applicable**: enum is unextensible; methods dispatch statically |

**Headline: six things REUSABLE with minimal adaptation (derive_inject,
method_of, container storage, @derive attribute, dunder dispatch, type-check pass).
One core difference: struct self is pointer, enum self is int. Call rewrite,
return inference, method lookup all work unchanged.**

### 2.3 Enum value semantics and their method implications

| Implication | Struct receiver | Enum receiver | Consequence |
|---|---|---|---|
| **Mutability** | Struct: `mut self` allows in-place field mutation; methods returning modified struct return new reference | Enum: self is by-copy, so `mut self` has no meaning in the language sense (no `self.member = v` to execute) | Methods return a NEW enum value; no `mut self` admitted in the signature |
| **Aliasing** | Struct: multiple references to the same struct; method visibility of mutations depends on which path was taken | Enum: each method invocation works on a value copy; no aliasing possible | No region parameters needed (gitea #34); no borrow-tracking |
| **@flags interaction** | Struct: no @flags decorator | Enum @flags: `A | B` is a composite value (not a declared member) — should methods apply to composites? | **YES, by value**: `Color.RED | Color.BLUE` is a valid int in the flag set's universe; a method receives it and computes on the int |
| **Receiver as the discriminant** | Struct: self is a reference to one instance among potentially many | Enum: self IS the discriminant; there are at most `n` distinct values (members) plus composites in a @flags enum | Methods see the full value space, including combinations; no hiding |
| **Spawn capture** | Struct: by-reference, region-tracked (gitea #34) | Enum: by-value, no region | Method bodies that spawn tasks (inside a Domain) work identically; self captures as an int |

**Headline: five implications all reduce to "enum self is a value, struct self is
a reference." Methods work correctly given this distinction; no new semantic
surprises, but @flags changes the member-value assumption.**

### 2.4 Match exhaustiveness on enums — what methods do not change

| Feature | Implementation | Where | Impact on methods |
|---|---|---|---|
| **Enum-match totality** | Non-@flags enum: compiler checks if all members covered; sets MATCH.flag=true if total | typecheck.c:10809 (enum_match_is_total validates every member) | **NO CHANGE**: methods are orthogonal; a match on an enum value still sees same members |
| **Member enumeration** | All members live in ENUM_DECL.items (IDENT nodes); `enum_member_lookup` searches items by name | typecheck.c:2863 (enum_member_lookup); typecheck.c:10821 (pattern_names_member match test) | Member list (items) unchanged; methods sit in separate ENUM_DECL.b container |
| **Pattern matching** | `VELO_AST_ATTR_ENUM_MEMBER` tag set when resolving enum member in a pattern | typecheck.c:11844 (tag set) | Methods are not patterns; member coverage check walks items, not methods |
| **@flags composite values** | @flags enum can have composite values (A \| B) not declared members; no exhaustiveness check needed | typecheck.c:10695 (enum_is_flags carve-out) | A method receives the full int value, including composites; method must handle them |
| **Decl structure** | Methods sit in a methods CONTAINER on ENUM_DECL (ENUM_DECL.b, same as STRUCT_DECL.b) | To be added; not yet in census | Member enumeration never walks methods; member identity constant |

**Headline: methods are orthogonal to match exhaustiveness. The enum's
member set (items) and their totality are unchanged. Methods sit in a separate
container and see the full value space (including @flags composites).**

### 2.5 The @derive[str] seam — the load-bearing intersection

| Feature | Current behavior | Implementation | Enum-method interaction |
|---|---|---|---|
| **@derive[str] on enums** | Synthesizes a hidden `__str__` method via AST injection | meta.c:161 (@derive targets); meta.c:155-162 (documented); typecheck.c:21433 (derive_inject); typecheck.c:21777 (injection appends to decl→b) | The synthesized `__str__` is a METHOD, injected into enum→b by derive_inject() |
| **Member string declaration** | Members can declare a string via `Member = "text"`; synthesized __str__ returns it | typecheck.c:21015 (enum_member_string retrieves STRING-VALUED member) | @derive[str] rewrites str(v) to call __str__, which renders the text |
| **Explicit `__str__` in struct** | Hand-written method in struct body; precedence: explicit > @derive | codegen.c:12624 (method_of lookup for __str__); codegen.c:14907 (emission) | Same precedence applies to enums |
| **The interaction: can both coexist?** | Today: both would inject into the same container, creating a duplicate method (conflict) | Checker does NOT validate uniqueness across synthesized + explicit | **DEC-68-3 below: must forbid the conflict** |
| **Receiver in synthesized method** | Both backends: rewrite `str(v)` to `v.__str__()` call; receiver is the value | typecheck.c:26267 (checker validation); native.c:392-408 (dispatch) | int for enum, pointer for struct; no backend change needed |
| **@derive[name] parallel** | Synthesizes __str__ returning member NAME (identifier); @derive[str] returns DECLARED STRING | Both use derive_inject() + AST synthesis into the method container | Methods are identical; only the returned literal differs |

**Headline: @derive[str] is already a method synthesis on enums, working
correctly today. It injects a __str__ method into enum→b via derive_inject().
Explicit __str__ methods in enum bodies must not duplicate this. The seam:
both paths can try to inject __str__, creating a conflict that must be caught.**

### 2.6 @flags enums — operations and mask definition

| Feature | Implementation | Where | For methods |
|---|---|---|---|
| **Bit operations** | `|`, `&`, `^` stay IN the enum type (no coercion to int) | compiler.c:1340 (ops stay in type) | A method receives the full int value; bitwise ops on it work normally |
| **Bounded complement** | `~` is `mask & ~value` (not unbounded bitwise NOT) — velo_ast_enum_mask is the ONE mask definition | ast.c:643 (velo_ast_enum_mask — OR of all member values); compiler.c:2001 (VM use); codegen.c:13572 (C codegen same formula); typecheck.c:11667 (mask-aware complement) | Methods work on the enum value; no special mask handling needed at method boundary |
| **Composite values (A \| B)** | Not declared members; valid enum values at runtime; no match exhaustiveness check | typecheck.c:10695 (enum_is_flags carve-out) | A method *can* receive a composite; it must handle via match wildcard or conditional |
| **Powers-of-two numbering** | @flags parser auto-numbers: fnext=1, then fnext<<=1 per member; explicit `= N` composites never collide | parser.c:4390 (fnext logic) | Methods see the full int universe; no restriction on what values they receive |

**Headline: @flags enums have a full int value space (members + composites).
Methods receive the full space and are responsible for correct handling (via
match, if, etc.). The mask definition is shared with both backends, so no
method-specific changes needed.**

## 3. The design (recommended)

**Enums admit methods by extending the shipped enum feature to accept method
definitions in the body, parsed and checked identically to struct methods, with
two rules addressing the receiver model difference.**

### 3.1 Receiver model — by-value, no `mut self`

> **Enum method receivers are by-value copies, not mutable references.**
> A parameter named `self` in an enum method body has the enum's value type
> (the ordinal int). The method cannot mutate the receiver in place
> (`self.member = v` is a type error — enums have no fields to mutate).
> A method returning a modified enum value simply returns a new enum value,
> by value.

This mirrors Rust's `enum` methods and the language's own value-type semantics
for enums. `mut self` in the signature is a parse error (enums are immutable
values; the keyword is meaningless). Inside the body, `self` is immutable and
type-checked as the enum type.

**Implication for @flags**: A `@flags` enum method receives the full int value,
including composite values like `A | B` that are not declared members. The method
must handle them explicitly (via match wildcard, if/else, etc.) or accept that
undefined combinations produce undefined behaviour (the same as calling an enum
value with no method).

### 3.2 @derive[str] and explicit __str__ — the single-method-per-type rule

> **An enum may have at most one `__str__` method: either synthesized by
> `@derive[str]` or `@derive[name]`, or hand-written in the enum body.
> Both cannot coexist on the same enum.**

Rationale: `__str__` is special syntax on both backends (the rewrite at str()
call sites); having two competing implementations creates ambiguity. A hand-written
`__str__` wins (precedence: explicit > synthesized), mirroring the rule for
structs. A second `__str__` in the same body after a `@derive` is a compile error
naming the conflict.

**Consequence for #7**: `@derive[str]` and `@derive[name]` are separate,
mutually exclusive choices on an enum (the same as on a struct today). An author
picks one rendering strategy. A hand-written `__str__` overrides both.

### 3.3 Methods in the enum body — grammar and parsing

> **Methods in an enum body are spelled and parsed identically to struct
> methods: `def method_name(self, args) -> RetType: body`.**
> The parser collects them into a methods CONTAINER on the ENUM_DECL
> (mirroring STRUCT_DECL.b), separate from the members IDENT list.

Parser change: at the `enum` body level (parser.c:8300-8450), when parsing an
item that begins with `def`, parse it as a method and add it to the methods
container, rather than treating it as an (erroneous) enum member. The enum body
now admits two kinds of items: member definitions (text/value) and method
definitions (def/body).

**Velofmt**: No new rule needed — `def` is already lexed and formatted; the
enum body formatting already handles members top-down, methods nest into it
the same way struct methods do.

### 3.4 No dynamic dispatch — single method table

> **Enum methods do not use dynamic dispatch. The receiver type is known
> statically (it is the enum type itself); method calls inline directly
> without a virtual table lookup.**

Enums are not extensible (you cannot add variants at runtime), so there is no
need for a method table keyed on the enum type. Both backends call the method
directly, as if it were a static function with an implicit first parameter
`self: EnumType`.

**Implication for match-arm methods**: A method defined inside an enum is
visible from anywhere the enum type is in scope, not just from inside match arms.
The method is part of the enum type's definition, period. (This mirrors struct
methods today.)

### 3.5 Return-type inference and mutually-recursive methods

> **Enum methods participate in struct methods' fixpoint return-type
> inference. An unannotated return type is inferred from the method body
> and propagated across recursive calls.**

No new rule — struct methods already do this. Enum methods hook into the same
fixpoint loop. An enum method that calls another enum method (or a struct method)
on a different type benefits from inference identically.

## 4. Decisions — DEC-68-*

Each has a RECOMMENDATION; rule "as recommended" or pick an alternative.

- **DEC-68-1 — Receiver model.** RECOMMENDATION: **by-value, no `mut self`**.
  Rationale: enums are immutable values in the language; allowing `mut self` would
  create the illusion of in-place mutation when none is possible. *Alternatives:*
  (a) allow `mut self` anyway for parallelism with structs, but document that it
  has no effect on the enum value itself — rejected as confusing; (b) allow `mut`
  locals inside the method but not on `self` — already the case (locals are
  immutable by default and opt-in `mut`; self is immutable always).

- **DEC-68-2 — Handling @flags composite values in methods.** RECOMMENDATION:
  **methods receive the full int value, including composites; the method is
  responsible for correct handling.** Rationale: composites are valid enum values
  at runtime (they pass through match, comparison, bitwise ops); a method is just
  another path that receives them. The method author must cover all cases. *Alternatives:*
  (a) forbid methods on @flags enums — rejected as loss of expressiveness; (b)
  synthesize a method that handles all combinations automatically — rejected as
  impossible (what does a method do for RED|GREEN?); (c) narrow `self` to
  declared members only — rejected as a silent difference between the enum's
  runtime value space and what methods see.

- **DEC-68-3 — @derive[str] and explicit __str__ coexistence.** RECOMMENDATION:
  **at most one __str__ per enum: either synthesized (`@derive[str]` or
  `@derive[name]`) or hand-written, not both.** If a hand-written `__str__` is
  declared, any `@derive[str]` or `@derive[name]` on the same enum is an error
  naming the conflict. *Alternatives:* (a) explicit __str__ overrides @derive
  silently (like structs do) — rejected as surprising (enum methods are new; an
  explicit error makes the precedence clear); (b) allow both, with undefined
  precedence — rejected as a defect waiting to happen.

- **DEC-68-4 — Method grammar in the enum body.** RECOMMENDATION: **methods are
  spelled `def name(...):` inside the enum body, collected into a methods
  container on the ENUM_DECL.** Parser change at the enum body level to route
  `def` items into the methods container, not the members list. No new keywords.
  *Alternatives:* (a) introduce a `methods:` block inside the enum body (like
  `methods: def foo(self): ...`) — rejected as syntactic noise; (b) disallow
  methods in the body, only allow them via `@method` decorator — rejected as
  displacement of the proven syntax.

- **DEC-68-5 — Match exhaustiveness and methods.** RECOMMENDATION: **no change**.
  Methods are orthogonal to match exhaustiveness. The ENUM_DECL's items (member
  IDENT nodes) define the member set; methods sit in a separate container and
  have no bearing on it. A match statement on an enum with methods checks
  exhaustiveness exactly as it does today. *Alternatives:* (a) require methods to
  cover all members — rejected as conflating two concerns (match is about
  dispatching values; methods are about operations on values); (b) auto-generate
  match arms from the methods — rejected as an implicit coupling between methods
  and match arms that does not exist.

- **DEC-68-6 — Dynamic dispatch?** RECOMMENDATION: **no dynamic dispatch**.
  Enum methods call directly; no virtual table. The enum type is known statically
  and never subtyped. *Alternatives:* (a) add dynamic dispatch for
  "extensibility" — rejected as a property enums do not have (you cannot add
  variants to an existing enum); (b) add a method table anyway for simplicity
  (same code path as structs) — accepted as a low-cost implementation choice, but
  the surface does not expose or require it.

- **DEC-68-7 — Name binding for synthesized @derive[str] methods on enums.**
  RECOMMENDATION: **no new identifier**, use the same method-synthesis path as
  struct @derive[str] (meta.c's `derive_string`). The hidden method is `__str__`,
  identical to structs. No R-entry needed. *Alternative:* a different name (e.g.,
  `__enum_str__`) — rejected as unnecessary distinction.

- **DEC-68-8 — Region parameters and enum methods (gitea #34 residue).**
  RECOMMENDATION: **enum methods do NOT support region parameters.** `self` is a
  value, not a reference, so there is no receiver region to track. If a future
  design admits region parameters to enum methods for some reason, it is a
  separate decision. *Alternative:* reserve syntax for future region parameters
  (e.g., `def foo[R](self: self[R]) -> ...`) — rejected as premature and
  confusing (enums have no regions now; the syntax would be misleading).

- **DEC-68-9 — Return-type annotation requirement.** RECOMMENDATION: **same as
  struct methods today** — unannotated return types are inferred via fixpoint;
  the checker requires an annotation only if inference cannot converge. No new
  rule. *Alternative:* require all enum method returns to be annotated — rejected
  as regression from the existing struct-method flexibility.

- **DEC-68-10 — Naming and documentation.** RECOMMENDATION: the README's Enum
  paragraph gains one sentence ("enum members can be followed by method
  definitions, which are spelled `def name(self, ...) -> Type: ...` and dispatch
  as static calls given the receiver's known type"), the docstring guidance is
  untouched (methods are tasks, same rules), and `examples/enums.velo` or a new
  `examples/enum_methods.velo` gains a simple example (a method computing a
  derived value from the member, e.g., `Color.RED.is_warm() -> bool`). No R-entry
  needed. *Alternative:* move enum-method documentation to a separate section of
  the README — rejected; enums and their methods are one concept.

## 5. Slice ladder (if all DEC-68-* rule as recommended)

Sonnet-sized, each pinnable on BOTH backends and grounded in a parity case
(the rewrite lives in the checker; both backends receive the same AST).

- **S1 — enum method parsing and collection.** Parser admits `def` items in an
  enum body and collects them into a methods container on ENUM_DECL (new field).
  Tests: `tests/lang_cases/typecheck.velo` rejection cases (method with no
  receiver, method returning untyped, etc.), `tests/lang_cases/codegen/`
  parity case (a simple method: `Color.RED.is_warm() -> True`). Pins: parsing
  only, no backend change. Teeth: revert the parser change; the enum cannot
  hold a `def` item.

- **S2 — enum method type-checking and binding.** Checker admits method names
  in ENUM_DECL.methods; binds `self` as the enum type; rewrites `obj.method(...)`
  calls to task calls with `self` as an int argument. Same binding/rewrite logic
  as struct methods (checker route). Tests: parity case with a method calling
  another enum method (recursion check), a case where the method's return type
  is inferred, a case with `@flags` composite value input. Pins: call rewrite
  and argument packing. Teeth: revert the method binding; no method found.

- **S3 — enum method lowering on the VM.** compiler.c's method-call arm handles
  enum `self` (int value) the same way it handles struct methods (pointer
  argument). Tests: parity case runs through the VM, same as codegen. Pins: the
  method executes with the correct `self` value. Teeth: break the argument
  packing; self arrives as 0 or garbage.

- **S4 — enum method lowering on the C backend.** codegen.c's CALL arm (and
  ATTR receiver) handles enum `self` as an int argument, not a pointer. Tests:
  parity case with a method that inspects its receiver value (e.g., `if self ==
  Color.RED`). Pins: self is the correct ordinal value. Teeth: emit `self` as a
  pointer; the condition fails.

- **S5 — @derive[str] / __str__ conflict checking.** Checker rejects an enum
  with both a hand-written `__str__` method and a `@derive[str]` on the same
  enum, naming the conflict. Tests: `tests/lang_cases/typecheck.velo` rejection
  case (`@derive[str]` + `def __str__`: error). Pins: the diagnostic. Teeth:
  remove the conflict check; both methods silently coexist (incorrect).

- **S6 — docs closer** (`tools/verify.sh --fast`, docs-only): README per
  DEC-68-10, `examples/enum_methods.velo` example (at minimum: a Color enum with
  an `is_warm()` method), velofmt unchanged (already handles `def`), backlog.md
  and gitea #68 closed as answered, this doc's status line flipped to SHIPPED.

**S1–S4 ship together or in a single slice** (all backend concern); S5 is
checker-only; S6 is docs. No slice should touch `ast.h` beyond adding a
methods container to ENUM_DECL, and none should change codegen architecture.
If a slice finds it must, the design is wrong, not the gate.

## 6. Naming

**No R-entry is needed under the recommendation.** The naming freeze
(`docs/lang/naming.md`, R1-R18) governs NEW names. Enum methods introduce none:
`self` is already a reserved keyword, `def` is already a keyword. Method names
follow the same rules as task names (user-chosen, no freeze). Diagnostic wording
(e.g., "enum method receiver must be by-value") is not a frozen surface.

If the user rules against the recommendation on any DEC (particularly DEC-68-4's
method grammar), an R-entry may become necessary.

