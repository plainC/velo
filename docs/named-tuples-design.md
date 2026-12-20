<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Named tuples — design of record (gitea #66)

**STATUS: SHIPPED (2026-09-06) — S1→S3 ALL LANDED.** All DEC-66-\* ruled
(user, 2026-09-06): DEC-66-1 = (c), the other DECs accepted as recommended.
Named tuples are DECLINED as a feature; the one gap — constant-index
positional projection on a struct — is implemented as a single checker
rewrite in `typecheck.c` (the `VELO_AST_INDEX` arm beside the `__getitem__`
dispatch, plus the for-loop unpack fence in `check_stmt`'s `VELO_AST_FOR`
case) — no backend, gate, emitter, parser or `type.h` change, exactly as §5
predicted. Pinned by codegen-parity (`tests/lang_cases/codegen/`,
`native_struct_index_*`), typecheck rejections (`tests/lang_cases/
typecheck.velo`, `struct_index_*`), and one VM absolute case
(`tests/lang_cases/vm.velo`, `struct_index_projection_vm`); teeth-checked by
reverting the `typecheck.c` arm (`tools/teeth_run.sh`), which fails every new
pin with the pre-fix "indexing requires an Array…" / "cannot destructure …"
diagnostics. Keyword construction `Point(x=3)` remains deferred to gitea #67
per DEC-66-6. The census (§2) is the argument of record; every claim in it is
a `file:line` or a probe run against the tree's own `build/src/velo` on
2026-09-06 (the probe programs are quoted inline where the diagnostic is the
finding); §5's line numbers were current as of the design round and may have
drifted slightly by the time of shipping (unrelated commits landed between the
two).

## 1. The ask

gitea #66, "named tuples": a record whose fields are reached BY NAME (`p.x`)
and BY POSITION (`p[0]`, `x, y = p`), constructed positionally, printed and
compared structurally — Python's `collections.namedtuple` / `typing.NamedTuple`.

The question this round must answer before anything is built: **is a named
tuple a THIRD record kind, or sugar over machinery velo already has?** The
standing feedback is not neutral on this and is cited where it bites:
`feedback_coherent_no_forks` (one coherent system; reuse a primitive before
layering a parallel one), `feedback_no_engine_drift` (accept a documented
residue over a parallel value model), `feedback_representation_vs_semantics`
(a uniform tuple IS a list representationally; arity has its own accessor
and a ctype is never consulted for it — the trap option (b) below walks into).

## 2. Census — the argument of record (grounded, file:line)

### 2.1 What a struct already is

| Named-tuple property | Struct today | Where |
|---|---|---|
| Positional construction `Point(3, 4)` | YES — one positional per field, declaration order | `check_struct_ctor`, typecheck.c:6299-6323 |
| Trailing field DEFAULTS (`namedtuple(defaults=…)`) | YES — a trailing run of `field: T = e`; the ctor admits `nreq..nf` args | typecheck.c:6315-6323 (`nreq` from the first defaulted field) |
| Named read `p.x` / write `p.x = v` | YES; the checker resolves a field to an INDEX and the VM reads it by index | README 5463-5474; `VELO_OP_GET_FIELD` "arg=field index", bytecode.h:284; native `case VELO_AST_ATTR`, codegen.c:13551 |
| Methods, `__str__`, `__eq__`, `__hash__`, ordering, arithmetic dunders | YES; all checker-rewritten to plain method calls so no backend sees a dunder | README 2437-2600 |
| Derived structural `str`/`eq`/`hash` | YES — `@derive[str, eq, hash]` | README 2199-2257; typecheck.c:21426 (`str`), 22577 (`hash`); typecheck.c:3217 names the pair for set/dict keys |
| Positional PATTERN `case Point(a, b):` | YES — binds each field positionally, nests | README 5395-5399; typecheck.c:13996-14041; probe `pattern.velo` printed `7` |
| Immutability | YES, at the BINDING: `q = p; q.x = 9` → `error: cannot mutate 'q': it is immutable (declare it \`mut\`)` — `check_mutation_root` walks the ATTR/INDEX chain to the root name | typecheck.c:5596-5625; probe `alias.velo` |
| Field-name reflection (`_fields`) | YES — `@fields(T)` / `@for` / `@field(x, f)`, folded in the front end | README 2175-2198 |
| Crosses a spawn boundary | YES — copy-on-write | README 5481-5500 |
| Generic (`Pair[A, B]`) | YES — monomorphized per instantiation | README 2255 (`str`/`eq` per clone) |
| **Positional READ `p[0]` / `p[-1]`** | **NO** — `error: indexing requires an Array, list, tuple, range, string, or dict, got Point` | INDEX arm typecheck.c:11989-12060 (only a struct WITH `__getitem__` indexes, :11997-12026); probe `index.velo` |
| **Destructure `x, y = p`** | **NO — and it is the SAME diagnostic as the row above**, because destructuring is a PARSER desugar to constant indexes: `a, b = rhs` becomes `{ tmp = rhs; a = tmp[0]; b = tmp[1] }` | `desugar_unpack`, parser.c:1893-1908 ("no backend sees a new construct at all"); probe `unpack.velo` → `indexing requires … got Point` |
| **Loop destructure `for a, b in points`** over `List[Point]` | **NO** — `error: cannot destructure Point into 2 loop variables (a dict yields key, value; a tuple element one variable per position)`; this site is a CHECKER rewrite to the same `<tmp>[i]` shape (`funpack___I___n`) | fence typecheck.c:14826-14832; rewrite :14853-14875; probe `forunpack.velo` |
| Keyword construction `Point(x=3, y=4)` | NO — `error: keyword argument 'x' is only allowed in a task call, or as an \`Array[…]\` / \`Tensor[…]\` bracket's \`device=host\`` | typecheck.c:25378 ("a keyword argument is task-call-only"); probe `kw.velo` |
| `p == (3, 4)` (struct vs plain tuple) | NO — `error: '==' is not defined for Point and Tuple[int, int]`; nominal by rule | README 2450-2456; probe `eqtup.velo` |
| `len(p)` / `for v in p` | Only via `__len__` / `__iter__` — same as a HETEROGENEOUS tuple, which has no iteration or variable index either (README 5135-5139) | README 2470-2497, 2416 |

**Headline: a struct is missing exactly ONE mechanism for named-tuple use —
constant-index positional projection — and all three "missing" positional
rows are that one mechanism at three sites**: the INDEX expression arm
(:11989), the parser's unpack desugar (which produces INDEX nodes, so it needs
nothing of its own), and the for-loop unpack rewrite (:14826, its own fence
because the element type is read from the iterable, not from an INDEX node).

Two more facts sharpen how small that is:

- The checker already REWRITES an INDEX node in place on a struct base — into
  `obj.__getitem__(i)` — with a documented contract for the provisional pass
  (`tc->quiet`: return the type, do not mutate the tree; typecheck.c:12004-
  12019, and the same contract at 11023-11025 / 11065-11067 for the arithmetic
  dunders). A field PROJECTION is the same shape of rewrite with a simpler
  result: the INDEX becomes an ATTR naming field `i`, which both backends
  already lower (VM `GET_FIELD` by index, native ATTR) — no gate, no emitter,
  no bytecode learns anything. CLAUDE.md's "no backend ever sees a meta node"
  discipline applies verbatim: no backend ever sees a positional struct index.
- The VM's struct IS a positional vector: `velo_lang_value_t *fields; size_t
  nfields` (struct.h:37-38), and `p.x` is compiled to `GET_FIELD <index>`
  (bytecode.h:284). `p[0]` and `p.x` are the same instruction today; only the
  checker refuses the first spelling.

### 2.2 What a tuple already is — and what it has no room for

- A heterogeneous tuple keeps per-position REAL types (`elems`/`nelems`,
  type.h:157-165), arity is part of the type, a constant index is
  bounds-checked at compile time (typecheck.c:12076-12090), and destructuring
  `a, b = t` / `case [a, b]:` / `for a, b in xs` all exist (README 5130-5148).
- **`velo_lang_type_t` has NO name slot.** Its whole field list is `kind`,
  `elem`, `key`, `sdecl`, `elems`/`nelems`, `dims`/`ndim`, `dtype`, `device`
  (type.h:146-222). A field name for a tuple position has nowhere to live.
- `Tuple[x: int, y: int]` is a **parse error** today: `expected ']' but got
  COLON` (probe `tupnames.velo`; the bracket parser at typecheck.c:4635 counts
  positions of `parse_type` results).
- **The representation is chosen by UNIFORMITY, not by the author**: `elem` is
  set only when every position has the same type (type.h:148-152), and a
  uniform tuple "keeps lowering as CT_LIST_I64 — this tag is only minted when
  the checker left `elem` NULL" (codegen_internal.h:217-226). The VM
  "represents a tuple as a (tagged) list" (README 5150). Arity therefore has
  its own accessor, `velo_lang_type_value_count` (type.h:296, type.c:112-125),
  whose header carries the incident: reading `== CT_TUPLE` as "more than one
  value" silently dropped an `@extern` C result, because `Tuple[int, int]` is a
  list at runtime.
- Tuple type equality is STRUCTURAL per position (`velo_lang_type_eq`,
  type.c:31, the tuple arm at :96-105); the per-shape C typedef is keyed on the position types alone
  (`velo_cgtup_<t0>_<t1>`, codegen_internal.h:217-221).

### 2.3 The corpus — the struct is already the record kind in use

- 49 structs across `examples/*.velo` + `apps-velo/*.velo`; **42 have zero
  methods** — pure records, i.e. what a named tuple would be declared for.
- 33 destructuring assignments (`a, b = …`) across examples, apps, the stdlib
  and `tests/lang_cases` — the positional idiom is live, and today a task that
  wants to be destructured must return a NAMELESS tuple. That is the real
  friction #66 names.
- Three `Tuple[` annotations in the examples corpus, all in
  `examples/tuples.velo` (which already puts a STRUCT in a tuple position:
  `p: Tuple[int, Point] = (1, Point(2)); n, q = p`).

### 2.4 What each option costs, measured against the census

**(a) A struct DECLARATION FORM that also admits positional
construction/destructuring** (`type P = (x: int, y: int)` or a one-line
`struct P(x: int, y: int)`). Half of (a) is already true: positional
construction exists. The other half — destructuring — is the §2.1 gap and is
NOT a property of a declaration form; it is a property of every struct or of
none. So (a)'s declaration form is a **second spelling of `struct`** with no
semantics of its own: a new branch in `parse_type_decl` (parser.c:4740-4830,
whose first element is parsed as a TYPE and dispatched on `where` / `|`)
synthesizing a `VELO_AST_STRUCT_DECL`, a velofmt arm, an R-entry, and a
README section explaining when to write which. That is a surface fork
(`feedback_coherent_no_forks`) buying nothing the census cannot get from one
checker arm.

**(b) Field names ON the Tuple type** (`Tuple[x: int, y: float]`). This is the
expensive, risky option, and the reasons are structural, not effort:

1. *No home for the names.* `velo_lang_type_t` would grow a `names` vector
   parallel to `elems` — a second per-position count to keep in lockstep with
   `nelems`, the exact "two names for the count" disease
   `feedback_representation_vs_semantics` records (`argc` vs `nparams`).
2. *The representation is chosen by uniformity.* `Tuple[x: int, y: int]` is
   UNIFORM, so it lowers as `velo_list_i64` natively and as a tagged list on
   the VM. Then `t.x` asks a LIST for a field — the emitter would need an ATTR
   arm on `CT_LIST_I64`, or the checker rewrites `.x` → `[0]`. The rewrite is
   the same one-arm checker change as the fix below, just aimed at a type that
   has no field table — so (b) does (c)'s work AND changes the type.
3. *Nominal vs structural.* Is `Tuple[x: int, y: int]` the same type as
   `Tuple[a: int, b: int]`, as `Tuple[int, int]`? `velo_lang_type_eq` is
   structural per position; names force a ruling, and either answer touches
   `assignable`, `tn()` rendering, `type_join`, and the `velo_cgtup_*` mangle
   (two named shapes sharing one C typedef, or not).
4. *The VM has no place for the names either* — a tuple is a tagged list
   (README 5150). Runtime names would be new per-value state, the parallel
   value model `feedback_no_engine_drift` forbids; a checker-only rewrite
   keeps the VM honest but then the names exist in exactly one pass.
5. *It duplicates the struct.* After (b), velo has TWO named-field record
   kinds with different equality (structural vs `__eq__`), different
   nullability (a tuple is a value, a struct is a nullable reference), and
   different method surfaces. That is the third record kind the ask warns
   against, and it lands in every position a tuple already reaches (the
   twelve boundary/slot axes at README 5150-5167).

**(c) Decline as redundant with structs, closing the one gap directly.** The
gap is one checker arm at the INDEX expression site plus one widened fence at
the for-loop site; both backends receive an ordinary ATTR. No new syntax, no
new type, no representation change, no gate, no emitter. §3 is this.

## 3. The design (recommended): no named tuples — a struct projects by position

**A struct is velo's named tuple.** What it lacks is spelled in three places
and is one rule:

> **Constant-index projection.** For a struct-typed base `p` with declared
> fields `f0 … f(n-1)` and no `__getitem__`, a CONSTANT integer index `p[i]`
> (with `-n <= i < n`, negative counting from the end exactly as a tuple's) is
> the field read `p.f(i)`. It is rewritten in the checker into the ATTR node
> the field access already produces; no backend sees an INDEX on a struct.

Everything else falls out of existing desugars:

- `x, y = p` — the parser already emits `tmp = p; x = tmp[0]; y = tmp[1]`
  (parser.c:1908); with the rule, each `tmp[i]` becomes `tmp.f(i)`. The
  arity check is the rule's bounds check ("struct index 2 is out of range for
  Point (2 fields)"), the same way a tuple's arity mismatch is its
  out-of-range diagnostic today.
- `for a, b in points` over `List[Point]` — the fence at typecheck.c:14826
  admits `TY_STRUCT` with `nfields == ntargets` beside `TY_TUPLE`; the rewrite
  at :14853 already produces `<tmp>[i]` and needs no change. The quiet-pass
  arm (:14833-14852) binds each target at field `i`'s type.
- `case Point(a, b):` — already exists; unchanged.
- Structural `==` / `str` / hashing — `@derive[eq, str, hash]`, unchanged. A
  named tuple's "structural by default" is NOT adopted: a struct's default
  `==` stays identity (README 2443), because flipping it would be a semantic
  change to every existing struct.

**The representation-vs-semantics trap, addressed.** The rule consults NO
ctype and NO runtime shape: it is resolved from `sdecl->items` (the declared
field list) at check time and disappears into an ATTR. `velo_lang_type_value_
count` is untouched — a struct remains ONE value (arity 1) wherever "how many
values" is asked (`@extern` result composition, out-params); destructuring a
struct is a projection of one value, not a multi-value return, and the
accessor must not be taught otherwise. The uniform-tuple-is-a-list ambiguity
cannot arise: a struct has one representation on each backend and the
projection never reads it.

**Precedence with `__getitem__`.** A struct that DEFINES `__getitem__` keeps
dispatching `p[i]` to it (typecheck.c:11997-12026) — a user method wins over
sugar, and a container struct (README 2470's `Grid`) must not have `g[0]`
silently become its first field. The projection fires only on a struct with no
`__getitem__`. A VARIABLE index on such a struct is an error naming the fix
("a struct needs a constant index or a field name — its fields have different
types"), the twin of the heterogeneous tuple's message (:12093-12096).

**Read only.** `p[0] = v` stays a compile error (the assignment-target INDEX
arm, `check_assign_target` typecheck.c:12789+, is not widened): a tuple has no
`t[i] = v` either, and `p.x = v` is the one field-write spelling. The
sequence pattern `case [a, b]:` on a struct subject is likewise NOT admitted:
`case Point(a, b)` already is that pattern, and a second spelling of it would
be the fork this design exists to refuse.

**Both backends by construction.** `velo_lang_run_vm` and
`velo_lang_codegen_c` each re-check the PROGRAM node (CLAUDE.md, the loader
seam), so both see the rewritten ATTR: the VM emits `GET_FIELD i`
(bytecode.h:284), native takes `case VELO_AST_ATTR` (codegen.c:13551) and
`native_expr_ok`'s existing ATTR arm — a shape every gate already admits, so
`--why-not-native` reports nothing new. The parity pin is therefore honest:
it exercises the rewrite through two independent lowerings of ATTR.

**Generic structs.** The projection reads the CLONE's field list, so
`Pair[int, str]`'s `p[1]` is a `str`; under `quiet` the field type resolves in
the struct's type-param scope exactly as the `__getitem__` quiet arm does
(:12013-12017, `tc->tparam_scope = base.sdecl->c`). An opaque `@extern` handle
(`sdecl->flag`, :6310) has no fields and keeps the index error. A SUM- or
protocol-typed base is not a struct and is not projected (match the variant
out first).

**What stays out, named honestly.** Keyword construction `Point(x=3, y=4)` is
the SECOND real ergonomic gap the probes found and is the only Python-namedtuple
property this design leaves unclosed. It is not a named-tuple question: keyword
arguments are task-call-only today (typecheck.c:25378) and gitea #67 (default
arguments) is the census that owns the kwarg machinery. It is recorded as
DEC-66-6 so the ruling is explicit rather than forgotten.

## 4. Decisions — DEC-66-*

Each has a RECOMMENDATION; rule "as recommended" or pick an alternative.

- **DEC-66-1 — What a named tuple IS.** RECOMMENDATION: **(c)** — decline
  "named tuples" as a feature (no third record kind, no names on `Tuple`), and
  close the ONE gap directly: constant-index projection on a struct (§3).
  gitea #66 closes as "a struct is the named tuple; positional destructuring
  of a struct is the deliverable". *Alternatives:* (a) additionally add a
  declaration form (`type P = (x: int, y: int)`) — rejected as a second
  spelling of `struct` with no semantics of its own (§2.4); (b) names on the
  Tuple type — rejected on all five counts in §2.4.
- **DEC-66-2 — The projection rule.** RECOMMENDATION: constant integer index
  only; negative indexes admitted (mirror the tuple); an explicit
  `__getitem__` takes precedence; a variable index is a compile error naming
  `.field`; out-of-range names the field count. *Alternatives:* no negative
  index (would make `x, y = p` and `p[-1]` disagree with the tuple's rule for
  no gain); projection even when `__getitem__` exists (unsafe — silently
  changes `Grid`'s `g[0]`).
- **DEC-66-3 — Read only.** RECOMMENDATION: `p[0] = v` stays an error; the
  write spelling is `p.x = v`. *Alternative:* admit the constant-index store
  as `p.f(i) = v` (a one-arm addition in `check_assign_target` later, if a use
  appears; a tuple has no store, so v1 stays symmetric with it).
- **DEC-66-4 — Sites.** RECOMMENDATION: THREE positional sites are the rule
  — the INDEX expression (:11989), the parser unpack (free, via INDEX), and
  the for-loop unpack fence (:14826) — and all three ship, because a rule
  present at two of its three sites is the "walk EVERY block context" defect
  class (CLAUDE.md). The sequence pattern `case [a, b]:` on a struct is
  excluded (`case Point(a, b)` exists). *Alternative:* INDEX + unpack only,
  for-loop later — rejected; the loop site is a fence widening, not new
  machinery.
- **DEC-66-5 — Equality across kinds.** RECOMMENDATION: no change — a struct
  and a tuple stay incomparable (`'==' is not defined for Point and
  Tuple[int, int]`), a struct's default `==` stays identity, structural
  equality stays opt-in via `__eq__`/`@derive[eq]`. *Alternative:* structural
  `==` by default for "record-like" structs — rejected: a semantic change to
  every existing struct keyed on a representation-ish property (has methods
  or not), the trap in miniature.
- **DEC-66-6 — Keyword construction `Point(x=3, y=4)`.** RECOMMENDATION:
  DEFER to gitea #67 (default arguments), whose census owns kwargs; record
  here that it is the one Python-namedtuple property left open. *Alternative:*
  do it in this ladder — it is a struct-ctor arm in `check_struct_ctor` plus
  the kwarg-position rule at :25378 and BOTH backends' call lowering, i.e. a
  slice of #67's shape, not of this design's.
- **DEC-66-7 — Documentation stance.** RECOMMENDATION: the README's Tuples
  paragraph gains one sentence ("there are no named tuples: a struct is one —
  it constructs positionally, reads by name, and destructures by position"),
  the Structs paragraph gains the projection rule, and `examples/structs.velo`
  gains a `x, y = p` line (it must keep lowering natively — the
  `examples_lower_natively` gate globs it). *Alternative:* a separate
  "named tuples" README section — rejected; naming a feature that does not
  exist is how the next #66 gets filed.
- **DEC-66-8 — Naming.** RECOMMENDATION: no R-entry. The design mints no
  keyword, no type, no attribute, no builtin and no method; `naming.md` is
  untouched. See §6. *Alternative:* only if (a)'s declaration form is chosen
  over the recommendation does an R19 become necessary (spelling candidates
  in §6).

## 5. Slice ladder (if DEC-66-1 rules as recommended)

Sonnet-sized, each pinnable on BOTH backends by construction (the rewrite
lands before either backend runs), each teeth-checked with
`tools/teeth_run.sh` against its checker arm.

- **S1 — constant-index projection at the INDEX site + `x, y = p`.** One arm
  in `check_expr`'s `VELO_AST_INDEX` case beside the `__getitem__` dispatch
  (typecheck.c:11997-12026): when `base.kind == TY_STRUCT`, no `__getitem__`,
  `!sdecl->flag`, and `const_int_index(node->b, &ci)` (the tuple's own helper,
  :12082) — bounds-check against `sdecl->items.count` (the fields; defaulted
  fields count), under `quiet` return the field's type resolved in
  `tparam_scope` (mirror :12013-12017), otherwise rewrite the node in place
  into the ATTR for field `ci` and re-check it (the existing ATTR path
  annotates the field index). Diagnostics: variable index → "a struct needs a
  constant index or a field name"; out of range → "struct index %lld is out
  of range for %s (%zu fields)". Pins: `tests/lang_cases/codegen/`
  parity cases (`p[0] + p[-1]`, `x, y = p`, a generic `Pair[int, str]`, a
  struct with a trailing default, a struct WITH `__getitem__` keeping the
  dunder), `tests/lang_cases/typecheck.velo` rejections (variable index,
  out of range, `p[0] = v`, an opaque handle, a sum-typed base), one
  `vm.velo` case. Teeth: revert the arm; every codegen pin must fail with
  today's "indexing requires…" error. `--why-not-native` on the new examples
  line must print nothing. `bench/` untouched (no embedded program uses it).
- **S2 — the for-loop unpack fence.** Widen typecheck.c:14826-14832 to admit
  a `TY_STRUCT` element with `items.count == ntargets` and no `__getitem__`;
  the quiet arm (:14833-14852) binds targets at field types; the rewrite
  (:14853-14875) is unchanged — its `<tmp>[i]` now hits S1's arm. Keep the
  dict `key, value` path untouched (`d.items()` still waits on
  `List[Tuple[K, V]]` lowering, README 4063 — not this slice). Pins: parity
  `for a, b in points` over `List[Point]`, a rejection on arity mismatch
  (`for a, b, c in points`), the loop-variable immutability rule still firing
  (:14812-14824). Teeth: revert the fence.
- **S3 — docs closer** (`tools/verify.sh --fast`, docs-only): README per
  DEC-66-7, `examples/structs.velo` line, `docs/backlog.md`/gitea #66 closed
  as answered, this doc's status line flipped to SHIPPED. velofmt needs
  nothing (no syntax changed — it is token-driven and already prints `p[0]`
  and `x, y = p`).

Nothing in the ladder touches `compiler.c`, `vm.c`, `codegen*.c`, `parser.c`,
or `type.h`. If a slice finds it must, that is the signal the design is wrong,
not a reason to widen a gate.

## 6. Naming

**No R-entry is needed under the recommendation.** The naming freeze
(`docs/lang/naming.md`, R1-R18) governs NEW names — keywords, types, builtins,
attributes, methods, kwargs. Constant-index projection introduces none: `p[0]`
and `x, y = p` are spellings velo already lexes and parses, applied to a base
type they were refused on. Diagnostic wording is not a frozen surface.

If the user rules for (a)'s declaration form against the recommendation, an
**R19** is required before any slice, and the candidates are: `type P = (x:
int, y: int)` (rides the existing `type X = …` head, parser.c:4740, whose
first element is parsed as a TYPE — a parenthesised field list would be a new
`parse_type` production, and `type` already dispatches THREE meanings on that
position: refinement `where`, sum `|`, and this), or a one-line `struct P(x:
int, y: int)` (a parenthesised body on the `struct` head). Both are a second
spelling of one declaration; the design recommends neither.

The second gap, keyword construction, will need no R-entry either when #67
takes it — `Point(x=3, y=4)` reuses the task-call kwarg syntax (R6 governs
kwarg NAMES; a field name is the struct's own).
