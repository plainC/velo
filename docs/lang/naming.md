<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Naming census — the consistency freeze (X3)

The census step of the naming epic (user-set, 2026-08-18): inventory every
user-visible name in the language, extract the rules the surface already
mostly follows, name every deviation, and propose the ruleset that gets
FROZEN — after this epic, nothing naming-related changes unless absolutely
necessary. **The maintainer decided the five originally-open questions on
2026-08-18, each per the census's recommendation** (see the DECIDED
markers); ALL rename slices N1–N4 SHIPPED 2026-08-18 — the freeze is
IN EFFECT.

Every inventory row (in [naming-inventories.md](naming-inventories.md)) is sourced from a TABLE in the code, not from
prose — the first draft sourced two rows from the README and shipped four
phantom names and four tombstones-as-live; a review regenerated them
(2026-08-18). Re-derive from the named tables, never from documentation.

Censused 2026-08-18 from: `keyword_lookup` (lexer.c), `check_ident_kw` +
the parser's lexeme matches (soft keywords), `is_builtin_type_name`
(typecheck.c), `g_attrs` + its key arrays (meta.c), `g_natives` (native.c),
the checker's `name_eq(callee, …)` set (typecheck.c), `method_is_dunder` +
the live dunder dispatch sites (typecheck.c), the docstring-directive
parser (compiler.c ~4095), and `src/velo/lang/stdlib/*.velo`.

## Inventories, convention and inconsistencies

The per-surface inventories, the convention the surface already follows and the I1-I14 inconsistency table live in [naming-inventories.md](naming-inventories.md).

## The ruleset (FROZEN — decisions made 2026-08-18)

Each rule names its ENFORCEMENT: `checker` (a diagnostic), `review` (the
velo-reviewer checklist row N4 added), or `lexer` (the spelling cannot be
written otherwise). A rule with review-only enforcement is a convention
until a lint exists — named honestly, since unenforced rules are how
I1–I14 accumulated.

- **R1 — Literals** *(DECIDED + SHIPPED as N1)*. Singleton value
  literals are CapWords, like the types they belong to (`None` already
  was). The old spellings are TOMBSTONED TOKEN KINDS (like
  try/except/raise), so a stale program fails loudly with the rename
  named in EVERY position — as plain identifiers a stale `case true:`
  silently became a capture-anything pattern (review-measured: both
  backends agreed on the wrong answer, parity-blind by construction).
  RENDERING moved in lockstep on both backends (`print`/`str`/f-strings
  emit `True`/`False`). Enforcement: lexer+parser. Slice N1.
- **R2 — Types** *(DECIDED; container half SHIPPED as N2)*.
  CapWords-only containers; `range` stays lowercase. The scalars `int float bool char str` and the value-like
  `range` are the SIX lowercase builtins; every other type is CapWords.
  The lowercase container twins are dropped — a type error with a hint
  (slice N2; enforcement: checker). USER types: CapWords is
  review-enforced only (probed: a lowercase struct/enum compiles today).
- **R3 — Callables and constants.** snake_case; borrowed names keep
  their borrowed spelling (`clz`, `bswap32`, `sizeof`, `typeof`,
  `typename`), velo-original names spell words out (`bit_reverse`).
  Enforcement: review.
- **R4 — Enum members.** ALL_CAPS by convention (universal in stdlib and
  corpus; probed NOT checker-enforced). Enforcement: review.
- **R5 — Attributes.** Lowercase; predicates take `is_`/`has_`;
  extractors are nouns, plural iff they yield a list; borrowed C words
  stay solid. Enforcement: review (g_attrs is the gate).
- **R6 — Kwargs and mode strings.** Lowercase short words — attribute
  kwargs (`header lib module coroutine` + #33's `runtime ticks`,
  T-CAP's `free`, GI 7b's `emit_cast` — the ONE two-word kwarg,
  adjudicated at the freeze standard: it names WHICH slot the cast
  serves, a bare `cast=` would read as a value cast, and snake_case is
  the kwarg convention; recorded here rather than shipped silently —
  and T-CAP c's `array_len`, the ruled spelling for the counted-array
  capability's pointer↔length coupling: an attribute kwarg naming the
  coupled C length parameter, chosen over a new marker TYPE because
  `Array` is reserved by the Tensor epic; two-word for the same reason
  `emit_cast` is — `len=` alone would read as a value, not a
  parameter-name coupling — and R172's `memory_vm`, a budget named by the
  key it qualifies plus its backend), builtin kwargs (`cap file sep end flush`), mode strings
  (`"r" "w" "a"`). Enforcement: review.
- **R7 — Setters/getters.** `set_<x>(v)` / bare `<x>()`, in whichever
  namespace the pair lives. AUDIT (N3, 2026-08-18): the only unpaired
  setter is the global `set_priority` — DISPOSITION recorded, not fixed
  here. Re-banding is an ACT the runtime must witness (the
  set-before-queue contract); reading one's own band is reflection with
  no recorded use case yet, and when one appears the getter's name is
  already frozen by this rule: `priority()`, bare (backlog #31's
  follow-ups carry it). `set_deferred_enabled`/`deferred_enabled` pair
  correctly, and `set_trap_numeric_enabled`/`trap_numeric_enabled`
  (gitea #50 D1) is the SECOND pair, added under this rule rather than
  beside it: the slice was proposed as
  `set_trap_numeric` + `trap_numeric_enabled`, which is not an R7 pair at
  all — the setter's `<x>` would be `trap_numeric` and the getter's
  `trap_numeric_enabled`, reproducing I6's split inside ONE namespace.
  Taking `<x> = trap_numeric_enabled` makes the getter a predicate that
  reads as one (`if trap_numeric_enabled():`) and matches the gate pair
  already there. No other setter exists in the stdlib (re-censused
  2026-08-29).
  Enforcement: review.
- **R8 — Dunders.** Python's spellings only; velo-specific reflection
  dunders (`__flags__`) ride the same shape. Enforcement: checker (the
  recognized set — the table N3b REPAIRED, with pins in both
  directions).
- **R9 — Modules and packages.** Lowercase single words, each segment of
  a module path (`gpu.cuda`). A NEW stdlib module is flat unless it is one
  of a FAMILY of modules sharing a domain and an API shape (`gpu.cuda`,
  `gpu.metal`); then it goes in that family's package, and a package is
  created when its first family member is (no single-member package for its
  own sake). A package holds modules only. Enforcement: review (user ruling
  2026-11-21, DEC-PKG-9; docs/packages-design.md). A module or package
  named `_x` is package-internal: only modules under its parent package
  import it (the loader refuses any other importer; gitea #1977,
  DEC-VIS-1/2), the module-level twin of a `_name` declaration.
- **R10 — Keywords** *(DECIDED: `task`/`def` KEPT)*. Lowercase. `task`
  declares a top-level schedulable unit, `def` declares a member —
  velo's identity, now documented. `yields` stays (declaration marker vs
  the `yield` statement). `del` (gitea #1022, DEC-68-19; a List element and
  slice too, gitea #1270, DEC-1270-1) is Python's
  statement word for `del d[k]`, `del xs[i]` and `del xs[a:b]`, reserved with no corpus identifier spelled
  `del` (checked 2026-11-07); a GI binding renames a C parameter named `del`
  (GTK's `gtk_drag_finish`) through gi_bind's keyword list, like any other
  keyword. `error` (the `error struct` marker) is also a NAME in three
  positions: after `.`, `task` and `def` (gitea #1452, DEC-LOG-2), so
  Python's `logging.error(...)` and a method named `error` read as written;
  a bare `error(...)` and `from m import error` stay refused, each with a
  hint naming the dotted call, as Python's soft keywords `match`/`case` are
  a keyword in one position and a name in another. A module's own `task
  error` is therefore reached only by its importers. Enforcement: lexer and
  parser (`expect_name`).
- **R11 — The I/O + concurrency family stays FREE-FUNCTION style; the
  `sock_` prefix stays** *(DECIDED — with a premise correction)*.
  Methods are for container/str/dict ops; `open read write readline
  close send recv connect listen accept sock_send sock_recv sock_read
  sock_write` stay free functions, and the `sock_*` names keep their
  prefix until Socket grows a real method surface — renaming twice is
  worse. `sock_read`/`sock_write` (gitea #55 slice S1) follow the SAME
  rule at first use, not a new one: the raw-stream pair beside the framed
  pair. NOTE the
  maintainer's original decision was made against a narrower framing
  ("sock_ prefix vs channel methods"); the review corrected the premise
  (channels have no methods — I3 is the real split), and the decision's
  no-change OUTCOME carries over to the superset unchanged. Enforcement:
  review.
- **R12 — Storage dtypes: `F64 F32 F16 BF16 I64 I32 I16 I8 U8`**
  *(RULED — approved by the maintainer as proposed, 2026-08-28
  (DEC-49-R12); raised by gitea #49 phase T2)*. Raised here rather than
  shipped silently, because
  the freeze says a new name gets its ruling BEFORE it ships and these
  fit **none** of R2/R3/R4 cleanly. R2 would make them CapWords
  (`Float32`, `BFloat16`); R3's borrowed-spelling principle would take
  the source vocabulary's own form, which is lowercase in Rust
  (`f32`/`i8`) and numpy (`float32`/`int8`); R4's ALL_CAPS is for enum
  members. The argument FOR the spelling above: **a dtype is not a
  type** in velo, and that is the load-bearing distinction of the whole
  epic — `docs/tensor-design.md`'s T2 states it as "storage formats,
  not scalar types", with no new scalar in the type system, no
  operators and no literals. It appears only as a generic argument
  inside an `Array[...]` / `Tensor[...]` bracket, contextually (like
  `where`), reserving nothing in user scope. R2 governs TYPES, so on
  that reading it does not reach these at all, and R3 does — with the
  borrowed vocabulary being the accelerator/IR one (Mojo's `DType`,
  PTX/LLVM `f16`/`bf16`, ONNX), where the letter+width form is exactly
  how a storage format is spelled. **Status:** the spelling is already
  the plan of record in `docs/tensor-design.md` (T2/T4) and is baked
  into `velo_dtype_name` and the `dtype_names_free` lang case, but it
  is user-visible as of T3 (`Array[F32, 8]`), inside the `Array[...]`
  bracket only. The spellings still reserve nothing: `array_from_bracket`
  in `typecheck.c` is the sole caller of `velo_lang_dtype_from_name_n`,
  which is the whole of what makes them contextual, and two lang cases
  pin it — the typecheck group's `dtype_names_free` (a struct, enum, field,
  method and local named after dtypes) and `codegen.velo`'s
  `array_dtype_names_contextual` (a struct named `F32` beside a real
  `Array[F32]` in one program). Changing the spelling is still one table
  in `include/velo/lang/dtype.h` plus those cases and the docs, with no
  corpus sweep and no rename slice. Enforcement: review.
- **R13 — `@abi[prefix="myns"]`: the emitted-C symbol prefix**
  *(RULED by maintainer direction, 2026-08-30 — the spelling was
  delegated to the implementer and is recorded here for review; raised
  by gitea #6's leftover)*. The module-position decorator that replaces
  the default `velo_user_` on every C symbol a compiled unit mints. R5
  governs it (attributes are lowercase, borrowed C words stay solid),
  and `abi` is a borrowed word in exactly that sense.

  **Why `abi`, and not something nearer the thing it sets.** The prefix
  governs the unit's LINKAGE SURFACE — the names its tasks and types
  carry at the C boundary, which is the only place another translation
  unit can see them. So the attribute names that boundary, the way
  `@align` names layout rather than naming the padding it inserts. It is
  also a FAMILY HOME rather than a knob: gitea #6's other configurability
  item (naming the generated source and header) rides this same kwarg
  surface later as `source=` / `header=`, as would any future
  linkage-shaped setting, instead of one sibling decorator per knob. That
  is why the surface is keyword-only from the start — `@abi["myns"]` is a
  compile error naming the key — even though there is one key today: a
  positional argument would have to keep meaning `prefix` forever.

  **The `@extern` hint, and why it was not taken.** The maintainer's
  first direction was to hang this off `@extern`. Recorded because the
  disposition matters more than the outcome. `@extern` today means *this
  declaration binds TO an external C symbol* — the compiler is told a
  name that already exists elsewhere. The prefix runs the other way: it
  declares what name velo will PUBLISH. One attribute carrying both would
  make `@extern`'s meaning depend on its position (task/struct = consume,
  module = publish), which is the shape the position table exists to
  prevent. The maintainer withdrew the hint on being shown this ("maybe
  extern is a bad destination then") and ruled `@abi`. Rejected
  candidates, one line each: **`@extern`** — opposite direction, above;
  **`@emit`** — sits confusingly beside the reserved `Emit` type;
  **`@prefix`** — prefix of *what*? (this file already carries three
  prefix concepts: this one, `--emit-lib`'s `<stem>_` export prefix, and
  the runtime's `velo__`); **`@c_prefix`** — the single-purpose
  runner-up, honest but it forecloses the family.

  **Status:** SHIPPED, prefix key only. The default is unchanged and
  byte-identical (measured across 177 programs), so nothing regenerates.
  The value is validated in the CHECKER, so both backends refuse the same
  programs even though only the C backend reads one; the rules live in
  `velo_mangle_user_prefix_reason` — non-empty, at most 32 bytes, opening
  with a LETTER and continuing in letters/digits/`_`, not `velo`-leading
  in any case, and free of the `___` minting joint. Two of those are
  reservations rather than syntax: `velo` is the runtime's C namespace,
  and the leading letter is C11 7.1.3's (a leading `_` would mint `__x`
  or `_Xx`, which the standard gives to the implementation). The joint
  is the rule with no other home — an attribute VALUE is a string
  literal, so the lexer's identifier reservation never sees it. One occurrence per unit, and only in the
  module being compiled — an imported module's copy is a loader error
  rather than a silent no-op. Enforcement: checker.
- **R14 — The device vocabulary: `device=host` (and later `cuda` /
  `metal` / `rocm`), lowercase, kwarg-only, contextual**
  *(RULED — approved by the maintainer as recommended, 2026-09-03
  (DEC-T6-6); raised by gitea #49 phase T6)*. The device tag is spelled
  as a KEYWORD argument inside the `Array[...]` / `Tensor[...]` bracket —
  `Tensor[F32, [2, 3], device=host]` — never as a third positional slot
  and never as a CapWords enum reference. The argument is R12's, made
  for dtypes and inherited whole: **a device is not a type** — it names
  where a block's bytes live, appears only inside the tensor bracket,
  and must reserve nothing in user scope, so R2 (types) does not reach
  it and R6 governs the kwarg name (`device`, a lowercase short word)
  while the values take the borrowed accelerator vocabulary's own
  lowercase form (CUDA's `cuda:0`-style device strings, PyTorch/JAX
  `device=`). Kwarg rather than positional (DEC-T6-6's (a)) because a
  positional third slot would have to keep meaning `device` forever and
  is not self-describing at the use site; `Device.HOST` (option (c))
  was rejected for reserving a name and needing an enum in scope — the
  exact properties R12 avoided. **Status:** SHIPPED with T6 slice T6-1 —
  a type-only tag, `host` the sole legal value, any other device a
  compile error naming the gap ("'cuda' is not an available device:
  `host` is the only one today, and device backends are future work").
  The kwarg is admitted only past bracket position 0 and must come last,
  `device` is the only keyword either bracket takes, and the values are
  read at exactly one site (`device_from_bracket_kwarg` in
  `typecheck.c`), which is the whole of what makes them contextual — the
  same one-caller property R12 records for `velo_lang_dtype_from_name_n`.
  Two lang cases pin the non-reservation: the typecheck group's
  `device_names_free` (a struct, method, task and parameter named after
  devices) and `codegen.velo`'s `device_host_tag_lowers_unchanged` (a
  struct named `host` beside a real tagged tensor in one program), both
  shaped after R12's pair. Enforcement: checker (contextual, like the
  dtype names — recognised only inside the bracket).

- **R15 — Loop labels ride an `as` clause, and `as` may name a
  COMPILE-TIME-ONLY SCOPE**
  *(RULED — user, 2026-09-04 (DEC-63-1 option (b)); raised by gitea #63,
  named loops)*. The spelling: `for x in xs as name:` / `while cond as
  name:` introduces a loop label; `break name` / `continue name` target
  it (a bare trailing IDENT operand, mirroring `cancel d`'s exactly;
  spelled `d.cancel()` since R216).
  The PRINCIPLE this entry freezes, beyond the one spelling: `as` in velo
  binds either a runtime VALUE (a `with <file> as f` resource, a match
  refinement capture, an import alias) or a **compile-time-only scope
  name that is never a value** — and the second sense is not new here:
  `with Domain() as d` already introduces one (the parser's own comment
  at `cancel`: "d is not a value in this language... no binding exists"),
  referenced by `cancel d` and `spawn ... inside d`. A loop label is that
  sense's second instance, completing the symmetry (`break name` is to a
  loop what `cancel d` is to a Domain). A census option to spell labels
  Java-style (`name: for ...`) was ruled against: foreign to the
  Python-family shape, and its `let`-annotation collision needs a
  lookahead the `as` clause doesn't. Labels mint no binding, occupy the
  ordinary IDENT namespace, and a duplicate among ENCLOSING loops is a
  compile error rather than shadowing (DEC-63-6) — a label with two live
  meanings in one lexical reach is ambiguous to a reader in a way
  variable shadowing is not. No new keyword, no new token; R10 untouched.
  Enforcement: checker (resolution + duplicates), parser (the clause's
  position: after the iterable/condition, after an optional `coop`'s
  loop, before the colon). Ships with gitea #63 slice 1; the full design
  of record is `docs/named-loops.md`.

- **R16 — `parallel` is a loop modifier keyword, sibling to `coop`**
  *(RULED — user, 2026-09-05 (all DEC-79-* accepted); raised by gitea #79,
  parallel for)*. The spelling: `parallel for x in xs:` / `parallel while
  cond:` — a lowercase **soft (contextual) keyword** immediately before
  `for`/`while`, exactly mirroring `coop` (which it sits beside in the
  grammar and excludes: a loop is `plain`, `coop`, or `parallel`, never two).
  It marks a loop that spawns one child per iteration into an implicit Domain
  and joins at the end — a no-copy parallel tensor/array builder. Like
  `coop`, it needs no lexer token and no veloscan mirroring (recognised by
  the parser only in the pre-loop position), so R10's keyword table is
  untouched. The lowercase-modifier form is deliberate: it reads as an
  adverb on the loop the way `coop` does, not as a new statement head. No new
  token; the future `parallel`-family extensions (an opt-in atomic-reduction
  target, automatic chunking — see docs/parallel-for.md §8b) stay within this
  one keyword rather than minting siblings. Enforcement: parser (the
  modifier position + coop/parallel exclusivity by construction), checker
  (the mutation rule, the synchronous-body fence, the break/continue-out
  ban). Ships with gitea #79 slice 1; the full design of record is
  `docs/parallel-for.md`.
- **R17 — `format(value, spec)` + the v1 format-spec mini-language**
  *(RULED — user, 2026-09-05 (DEC-64-2/DEC-64-1); raised by gitea #64
  slice 1, `docs/string-interpolation.md`)*. `format` is a lowercase,
  R3-borrowed builtin (Python's `format(value, spec)`), one native row —
  snake_case, no new keyword, the same shape as `str`/`int`/`float`. The
  SPEC GRAMMAR is the actual new surface, and it is raised here rather
  than shipped silently: the "f-strings" note just above USED to say "no
  format-spec mini-language — nothing to freeze", which was true until
  this slice made a hole's `:spec` text a real grammar an author must
  learn, not inert literal content. v1's subset (DEC-64-2):
  `[fill]align` (align ∈ `<` `>` `^`, an optional fill character
  immediately before it), `width` (an unsigned integer), `.prec` (`.` +
  an unsigned integer — float decimal digits under `f`, SIGNIFICANT
  digits under no type char (matching `%g`, so `format(0.0, "")` is
  `"0"` like `str(0.0)`, not `"0.0"`), or `str` truncation length),
  `type` ∈ `{f, d, s}` (`f` fixed float, `d` decimal int, `s`
  str). Lowercase single letters, matching Python's own format-spec
  spelling letter-for-letter (R3's borrowed-vocabulary principle) rather
  than inventing a velo-flavored alternative — the whole point of
  borrowing the grammar is that a reader who already knows Python's
  f-strings needs to learn nothing new here. **SLICE 2 SHIPPED
  2026-09-05**: the `0` zero-pad shortcut (Python's sign-aware zero pad since
  gitea #533 DEC-533-8, which replaced v1's plain `0>`-fill of `'0'` — see
  formatlang.c's parse_spec doc),
  the remaining type letters `e` (scientific float), `g` (general float,
  `%g`-style — the same rendering the no-type-char float case already
  used), `x`/`X` (hex int, lower/upper), `o` (octal int), `b` (binary
  int, built by hand — no printf conversion exists for it), and
  self-documenting `{x=}` (a PARSER-level capture of the hole's own
  source text before the `=`, desugared to a literal label + `str()`/
  `format()` — no runtime primitive, so nothing new to freeze there; a
  trailing `<`/`>`/`!`/`=` before the `=` excludes `==`/`!=`/`<=`/`>=`
  from misfiring as self-doc). An int-radix type (`x`/`X`/`o`/`b`) on a
  non-int value — INCLUDING a float, so the type char never reads a
  float's bit pattern as an int — is the same clean-runtime-error
  treatment as `d`'s pre-existing mismatch rule. **Still recorded, not
  built** (slice 3, future): `!r`/`!s` conversion flags (once a `repr`
  exists), `sign`/`#`/`,`/`%`, and multiline f-strings. A conversion flag
  (`{x!r}`/`{x!s}`) stays a clean parse ERROR rather than silently doing
  something wrong, which is the freeze's spirit applied to a feature
  that isn't built yet: say so, don't guess. Enforcement: parser (the
  nesting/quote-aware hole scanner finds the top-level `:` separator and
  refuses a nested hole inside the spec text; the same scan's expr
  region feeds the `{x=}` trailing-`=` check), the native registry +
  checker (`VELO_NAT_ARG_FORMAT_SPEC` — the value is int/float/str, the
  spec is a str), `formatlang.c` (the full grammar is ONE core both
  backends call, so it cannot be rendered two different ways).
- **R18 — the `json` module surface** *(RULED — user, 2026-09-06, accepting
  DEC-D3-JSON/DEC-D3-SERIALIZE/DEC-D3-NAMES's recommendations as drafted;
  raised by gitea #50 D3-S1, `docs/dap-design.md`)*. Module name `json`
  (R9, lowercase single word). `JsonDoc`/`JNode`/`JsonError`/`JsonWriter`
  are CapWords (R2's container/type convention) and `JKind` (an enum) is
  the same. `parse(text: str) -> JsonDoc ! JsonError` is the one entry
  point; `JsonError` carries `msg`/`pos` (a byte offset), matching
  `ArgError`'s shape. **Python's `loads`/`dumps` are REJECTED FOR CAUSE**
  (R3's borrowed-name principle is for names whose SEMANTICS match, and
  these do not): `json.loads` returns dynamic nested values in Python,
  while this module's flat `JsonDoc` is a handle read back through typed
  queries — a borrowed name over changed semantics is exactly what R3
  exists to prevent, the same argument `argparse`'s header makes against
  `Namespace`. The query verbs (`root`/`kind`/`is_null`/`arr_len`/
  `arr_at`/`obj_key`/`obj_get`/`as_str`/`as_int`/`as_float`/`as_bool`/
  `serialize`) are **`JsonDoc` METHODS, not free functions** — R11 assigns
  container/dict-shaped lookups (the role `str`/`List`/`Dict` methods
  already play, and the role `Args.get_int`/`get_str` play over a
  declared option set) to methods, and a `JsonDoc` is exactly that shape:
  a lookup structure indexed by node id. The writer is a **builder struct**
  (`JsonWriter`, method verbs `obj_begin`/`obj_end`/`arr_begin`/`arr_end`/
  `elem_*`/`member_*`/`text`), not a `dumps`-shaped one-shot: DAP messages
  are assembled incrementally by a handler that knows its own shape at
  each call site (design doc §6.1), so a builder is the natural fit and
  there is no single recursive value type for a one-shot `dumps` to take
  (see the module's own docstring on why). Two accessor families FAULT on
  the wrong kind (`as_str`/`as_bool`/`as_int`/`as_float`, `arr_at`,
  `obj_key` — "key not found" / index-out-of-range, the same "undeclared
  name faults" contract R7's audit already accepted for `Args`), while
  `obj_get` and `arr_len` answer -1/0 rather than faulting (a member/child
  COUNT is well-defined at 0 even for the wrong kind, and a missing key is
  an ordinary "not found", not a programming error) — the split is
  documented per-method, not a blanket rule. Enforcement: review.

  **UPDATE (2026-09-11, gitea #69 JL-S2) — RE-ARGUED FOR THE RECURSIVE DOM,
  NOT REVERSED.** `json` is now `type Json = JNull | JBool | JNum | JStr |
  JArr | JObj` (`docs/json-lowering-design.md` DEC-JL-5(b)) plus `JEntry`
  (an object member: `key: str, value: Json`) — CapWords throughout, R2's
  container/type convention, the SAME family the CapWords above already
  named, so the roster is recorded here rather than left to be inferred:
  `Json`/`JNull`/`JBool`/`JNum`/`JStr`/`JArr`/`JObj`/`JEntry`. `JsonDoc`/
  `JNode`/`JKind` are GONE, and so are the METHODS `root`/`obj_key`/`kind`
  (a `Json` value needs no index into a side table, and a `match` says a
  kind more directly than a `kind(idx)` comparison would). `parse(text:
  str) -> Json ! JsonError` and `JsonError` are UNCHANGED. **`parse`/
  `JsonWriter` stay named as before, and the `loads`/`dumps` rejection
  gets STRONGER, not weaker, on re-examination**: R3's test is whether the
  borrowed name's SEMANTICS match, and `json.loads` returns Python's
  DYNAMIC nested values (any shape, checked at run time) while `parse`
  returns a STATICALLY typed `Json` sum whose every read is `match`-
  checked at compile time — further from `loads`' dynamic-value semantics
  than the flat handle-plus-queries shape was, not closer to it, so the
  original verdict holds a fortiori. What DOES change: every query verb
  moves from `JsonDoc` METHODS to **free TASKS** — `obj_get`/`arr_len`/
  `arr_at`/`is_null` (unchanged names) and `as_str`/`as_bool`/`as_int`/
  `as_float`/`serialize` (also unchanged names, just no longer a method
  call) — R11's test ("a lookup structure indexed by node id", the role
  `Args.get_int` plays over a declared option set) no longer has a
  receiver to attach a method to, since a `Json` value IS the value, not
  an index into one, and a sum type carries no methods at all
  (`docs/lang/README.md`'s sum-type section). `obj_key` is dropped
  outright (not renamed): `JEntry{key, value}` is a plain struct a
  `for e in entries:` walks directly, so a positional `obj_key(idx, i)`
  accessor would duplicate what `e.key` already says. The wrong-kind-
  FAULTS/`obj_get`-and-`arr_len`-answer-a-default split (R7's "undeclared
  name faults" precedent) is UNCHANGED in spirit, extended by exactly one
  new case the flat table could not have: a bare `None` (which fits any
  sum-typed slot, `docs/lang/README.md`'s "None also fits a sum slot") now
  takes the same wrong-kind fault arm as a mismatched variant, since
  neither is a named `Json` variant. See the module's own docstring
  (`src/velo/lang/stdlib/json.velo`) for the full argument. Enforcement:
  review.
- **R19 — the `dap` module and the D3-S2 `debug` rows** *(the `dap` module
  half PROPOSED, drafted in `docs/dap-design.md` §8 and ruled with the other
  DEC-D3-NAMES recommendations; the `debug` rows half SHIPPED with D3-S2,
  gitea #50)*. Module name `dap` (R9, lowercase single word), carrying an
  `@abi[prefix=...]` from birth (R13 — it imports `json`, and any second
  checked-in unit that imports `json` collides at link under the default
  prefix, the `cd`/`pwd` precedent). Driver flags `--dap`/`--dap-port` are
  `cli_options.spec` rows, recorded for the record like `--debug` was.
  **The D3-S2 `debug` rows ride this entry** and follow the module's existing
  conventions (lowercase verbs, one C core per row in `debuglang.c`):
  `interrupt()` is the DAP `pause` — the imperative verb for "stop now", not
  `pause` itself, which R3 would read as a state noun colliding with the `W`
  park-state a debugger already shows; it takes NO id because a v1 session
  controls one target (DEC-D3-THREADS), so it reads as "interrupt the
  debuggee". The enumeration pair `break_line(i)`/`break_path(i)` mirror the
  `frame_line`/`frame_path` shape already in the module (an int line, a `str`
  path, both indexed), so a reader who knows one knows the other.
  `break_clear_others()` is named against `break_clear_all()` — "all" clears
  every breakpoint and refuses while stopped; "others" clears every one
  *except* the stopped task's own active site and never refuses, the one word
  carrying the S2-hazard boundary (`docs/dap-design.md` DEC-D3-BREAKPOINTS,
  `velo/lang/vmdebug.h`). Reason column: `stop_reason()` gains `2` = an
  interrupt (pause) landed here, beside `0` breakpoint / `1` step, and a
  breakpoint still outranks a coincident pause exactly as it outranks a step.
  Enforcement: review.
- **R20 — the `ast` module (macro system S1)** *(SHIPPED, docs/macros-
  design.md DEC-MACRO-4/DEC-MACRO-10; extended by macro codegen MC-S1,
  docs/macro-codegen-design.md DEC-MC-2/DEC-MC-3; further extended by tensor
  macro TM-S2, docs/tensor-macro-design.md DEC-TM-5/DEC-TM-11)*. Module name
  `ast` (R9, lowercase single word; free at census time, `docs/macros-
  design.md` §1.9). Every curated node struct is CapWords (R2): `Ident Int
  Float Str Bool NoneLit Binary Unary Call Attr Index MultiIndex Propagate
  ListLit TupleLit Let Assign ExprStmt Return Fail If While For Block Pass
  Type Opaque` — `NoneLit`/`ListLit` rather than `None`/`List` because those
  spellings are reserved (R1's literal, R2's container type). `Fail` mirrors
  the live `fail` keyword verbatim (R2); `Raise` was rejected as a
  tombstoned keyword (naming.md's own tombstone list) and `ErrReturn` as an
  abbreviation (R3). `Propagate` names velo's postfix `!` try-propagate
  operator (already called that below, at R-entry for `!`); `TryPropagate`
  would have been the acceptable longer alternative, `TryProp` rejected as
  an abbreviation (R3). `MultiIndex` names a multi-axis subscript `t[i, j]`
  (gitea #50 TM-S2) — `Subscript` (Python's word) was considered and set
  aside because it does not say "several", the same test `Propagate`'s
  alternatives were held to.
  The two sums are CapWords too: `Expr`, `Stmt`. Two
  enums, ALL_CAPS members (R4): `BinOp` (`ADD SUB MUL DIV FLOORDIV MOD POW
  SHL SHR BITAND BITOR BITXOR EQ NE LT LE GT GE AND OR IN`) and `UnOp`
  (`NEG INVERT NOT POS`; `POS` is unary `+`, gitea #1272); a third, `AssignOp` (`SET ADD SUB MUL DIV FLOORDIV MOD POW SHL SHR BITAND BITOR BITXOR`; `MUL` to `POW` joined with gitea #565's `*=` `/=` `//=` `%=` `**=`, the last five with gitea #1087's `<<=` `>>=` `&=` `|=` `^=`, named as `BinOp`'s), was ADDED beyond
  the design doc's proposed roster — `Assign`'s `=` / compound distinction
  needed an ordinal and no enum for it was named in DEC-MACRO-4, so this
  follows the same ALL_CAPS convention rather than inventing a bare `int`
  tri-state. The error struct is `MacroError(msg: str)`, following the
  `RefineError`/`JsonError`/`ArgError` convention exactly (error-model
  README table). **`ExprList`/`StmtList`, and their `ExprNil`/`ExprCons`/
  `StmtNil`/`StmtCons` members, were ADDITIONS beyond DEC-MACRO-4's roster**:
  a struct that is itself a member of a sum could not hold `List[<that sum>]`
  and lower natively at the time (measured; see ast.velo's module comment and
  `docs/macros-design.md`'s S1 report), so "a list of children"
  (`Call.args`, `ListLit.elements`, every statement block) was a hand-rolled
  Nil/Cons chain instead of `List[Expr]`/`List[Stmt]` — CapWords for the
  sums, a `Nil`/`Cons` naming pair with no precedent elsewhere in the
  stdlib but read directly off the concept it names (Lisp's `nil`/`cons`,
  R3's "borrowed names keep their borrowed spelling" spirit). Enforcement:
  review (g_attrs is not the gate here — none of this is a `@` form; S2's
  `@macro`/`@quote`/`@splice`/`@capture` are a SEPARATE, not-yet-shipped
  R-entry, since S1 ships no new `@` surface).
  **REMOVED (gitea #69 JL-S4, docs/json-lowering-design.md DEC-JL-5(c)/
  DEC-JL-7): `ExprList`/`ExprNil`/`ExprCons` and `StmtList`/`StmtNil`/
  `StmtCons` are GONE, not aliased.** JL-S1/S3 fixed the self-recursive
  `List[<sum>]`-reachable-from-a-member-of-that-sum lowering gap that
  motivated the Nil/Cons workaround, so `Call.args`/`ListLit.elements`/
  every statement block are now plain `List[Expr]`/`List[Stmt]` — the
  direct spelling this entry's own text names as what the workaround stood
  in for. Pre-1.0, every consumer in-tree (fix-don't-go-around): the six
  removed names simply no longer parse as `ast` module members: a macro
  written against the old surface is a compile error naming the unknown
  type/function, not a silent second spelling.
- **R21 - `@macro`/`@quote`/`@splice`/`@capture` (macro system S2)** *(SHIPPED,
  docs/macros-design.md DEC-MACRO-2/10)*, the R-entry R20 flagged as separate
  and not-yet-shipped. All four are the design's OWN proposed spellings
  (DEC-MACRO-10's table), landed unchanged:
  - `@macro` - a `g_attrs` DECORATOR row (R5: lowercase, no verb prefix,
    argless like `@grad`/`@unique`), `META_POS_TASK`. Marks a task a MACRO
    DEFINITION; its "parameters" are a hole roster, never an ordinary
    signature, so it is the one decorator whose row exists purely for
    surface validation (form/position/arity) - by the time
    `velo_lang_meta_check`'s decorator pass would read it, expansion has
    already dropped the task from `items` (the `@derive`/`drop_generics`
    shape).
  - `@quote` / `@splice` - R5 again; `splice` is not a new coinage but the
    EXISTING verb `expand_meta_if` already uses for what it does to a live
    `@if` arm (design doc S1.2), reused rather than invented, per R3's
    spirit. `@quote` gets its OWN AST kind (`VELO_AST_META_QUOTE`, parsed
    where `@if`/`@for` are - the parser's soft-keyword check on the
    identifier "quote", the `coop`/`parallel` pattern, since `quote` is not
    a lexer keyword and DEC-MACRO-2 rules out adding one); `@splice` stays
    an ordinary `VELO_AST_META` node, recognized by name only INSIDE a
    quotation's expansion walk (meaningless, and rejected as an unknown
    attribute, anywhere else) - no new g_attrs row for it, since its
    surface (arity 1, one positional argument) is validated by the
    expander itself, not the table.
  - `@capture` - R5; the deliberate-capture escape (an anaphoric macro's
    `it`). Same shape as `@splice`: an ordinary `VELO_AST_META` node,
    meaningful only inside a quotation.
  - **The fall-through is the naming-freeze-relevant mechanic, not a new
    name**: `@name(args)` where `name` is not a `g_attrs` row now resolves
    to a visible `@macro` task (DEC-MACRO-8) instead of an unconditional
    "unknown attribute" - so `g_attrs`' names are now a RESERVED prefix a
    macro definition cannot shadow (`velo_lang_meta_attr_known` is checked
    first, unconditionally), the same protection R5's roster already gives
    a builtin `@` form against a same-named future row.
  - **Joint**: `___X___` (`VELO_MANGLE_JOINT_EXPANSION`, mangle.h) - the
    hygienic rename every binder a `@quote` introduces gets
    (`<name>___X___<n>`). M/G/I/R/S were taken; X (for "eXpansion") is the
    design doc's own proposal (DEC-MACRO-10's table), landed unchanged.
    Asserted alongside every other family joint in
    `test_every_family_joint_holds_the_reserved_run`
    (`tests/unit/test_lang_lexer.c`).
  - Enforcement: review, like R20 (g_attrs enumerates `@macro` for the
    surface-validation reason above; `@quote`/`@splice`/`@capture` are not
    table rows and so are not machine-checked against this entry the way a
    `g_attrs` name is).
- **R22 — `VELO_CONFIG_MACRO_FUEL` (macro system S3)** *(SHIPPED,
  docs/macros-design.md DEC-MACRO-7/10)*: the config-constant convention
  (`config.h`, `#ifndef`-guarded, documented default), the design doc's own
  proposed spelling, landed unchanged. NOT user surface — it bounds a
  procedural `@macro` body's per-invocation VM-instruction step count (the
  DEC-MACRO-7 point 1 fuel bound), read only from `vm.c`'s dispatch loop and
  `typecheck.c`'s macro expander. `VELO_CONFIG_MACRO_DEPTH`/
  `VELO_CONFIG_MACRO_EXPANSIONS` from DEC-MACRO-10's proposed table are NOT
  introduced by S3 — it reuses S2's existing `VELO_LANG_MACRO_MAX_DEPTH` /
  `VELO_LANG_MACRO_MAX_EXPANSIONS` (typecheck.c-local `#define`s, not
  `config.h` entries) for both tiers, so those two names stay exactly as R21
  left them; no second R-entry is needed for reusing an existing name.
  Enforcement: review (a `config.h` constant is not machine-checked against
  naming.md the way a `g_attrs` row is).
- **R23 — `Param`/`ParamList`/`Field`/`FieldList`/`StructDecl`/`TaskDecl`/
  `DeclList` (macro system S4, item/declaration macros)** *(SHIPPED,
  docs/macros-design.md DEC-MACRO-6/10)*: seven new curated struct/sum names
  in the `ast` stdlib module (`src/velo/lang/stdlib/ast.velo`), all R2
  CapWords types, following the `Type`/`Expr`/`ExprList` naming this module
  already established (S1) rather than coining a fresh convention:
  - `Param` (a synthesized method's parameter: name + type), `ParamNil`/
    `ParamCons`/`ParamList` — the SAME Nil/Cons-chain shape (not
    `List[Param]`) `ExprList`/`StmtList` already use, for the identical
    reason (ast.velo's own module comment): a struct that is itself a
    member of a sum cannot hold `List[<that sum>]` and lower natively.
  - `Field` (one struct field, reflected for an item macro's structural
    inspection: name + type, never a resolved type) and its `FieldNil`/
    `FieldCons`/`FieldList` triple, same shape.
  - `StructDecl` (the decorated struct, reflected: name + fields) — INPUT
    only, never reified back; see its own doc comment in ast.velo for why
    (S4 injects METHODS onto a struct, never replaces or reconstructs it).
    CORRECTED (macro hardening MHF-S4, docs/macro-hardening-design.md
    DEC-MHF-4): an item macro's signature was originally "exactly one
    `StructDecl` parameter" — it is now "`StructDecl` as its FIRST
    parameter, every further parameter `Expr`" (bound from a bracket
    argument, `@name[a, b] struct S`, PROCEDURAL item macros only — a
    TEMPLATE item macro's quote cannot name an argument and stays a bare
    decorator). No new name: this reuses R23's own `StructDecl`/`Expr`
    (the latter R21's), so no new R-entry is needed (R22's precedent,
    `naming.md:803-804`).
  - `TaskDecl` (a synthesized method: name, params, optional return type,
    body) — OUTPUT only, never reflected; reified into an ordinary
    `VELO_AST_TASK_DECL` and injected via `derive_inject`, the same
    primitive `@derive` uses.
  - `DeclNil`/`DeclCons`/`DeclList` — the Nil/Cons list an item macro
    RETURNS, holding `TaskDecl` elements directly (S4 curates no generic
    `Decl` sum: this slice's narrowed surface — methods onto a struct only,
    see the S4 commit message and docs/macros-design.md's own scope-
    narrowing note — never needs one; DEC-MACRO-10's proposed `Decl` sum
    name stays reserved for a future widening, not spent here).
  **REMOVED (gitea #69 JL-S4, docs/json-lowering-design.md DEC-JL-5(c)/
  DEC-JL-7): `ParamNil`/`ParamCons`/`ParamList` and `FieldNil`/`FieldCons`/
  `FieldList` and `DeclNil`/`DeclCons`/`DeclList` are GONE, not aliased** —
  the same JL-S1/S3 lowering-gap fix that removed `ExprList`/`StmtList`
  (R20's own REMOVED note) applies identically here: `Param`/`Field` were
  never themselves sum members, so `List[Param]`/`List[Field]` never hit
  the gap at all (only shared the Nil/Cons SHAPE for consistency with
  `ExprList`/`StmtList`, per this entry's own text above) — with the gap
  gone elsewhere, the consistency argument reverses just as completely,
  and `StructDecl.fields`/`TaskDecl.params` are now plain `List[Field]`/
  `List[Param]`. An item macro's PROCEDURAL return type is now
  `List[TaskDecl]` directly — no dedicated list-cell type, since `TaskDecl`
  is an ordinary (non-sum) struct; DEC-MACRO-10's `Decl` sum name stays
  reserved for a future widening exactly as before, unaffected by this
  removal. Pre-1.0, every consumer in-tree (fix-don't-go-around): the nine
  removed names simply no longer parse as `ast` module members.
  - No new `@`-form, no new lexer/parser token: item-macro INVOCATION reuses
    the existing bare `@name` decorator surface unchanged (a struct
    decorator not known to `g_attrs`, resolving to a visible `@macro` task
    via the SAME `find_visible_macro`/DEC-MACRO-8 fall-through R21 already
    named) — S4's only new grammar is `@quote:`'s decl SHAPE (a quoted
    `def name(...): ...` method in place of a statement list, told apart
    structurally by which of the existing `VELO_AST_META_QUOTE` node's
    `a`/`b` slots is populated, no new node field), which is parser-internal
    machinery, not a naming-frozen user surface.
  - Enforcement: `api_documented` (every curated struct/sum here carries a
    docstring, the same stdlib convention every other `ast.velo` type
    follows) plus review (a stdlib type name is not machine-checked against
    naming.md the way a `g_attrs` row is).
- **R24 — `sqlparse` module + `SqlParseError`/`SqlSelect`/`parse_select`
  (the gitea #39 `query_as` dogfood slice — a syntactic SQL SELECT parser,
  standalone, no macro dependency)** *(recorded at the module's own commit;
  a review flagged the naming freeze had no entry for this yet)*:
  - `sqlparse` — R9 lowercase single word, conforming as written. It is
    also a well-known PyPI package name (not a Python STDLIB module), whose
    main entry points are `sqlparse.parse(sql)` (returns a token/statement
    tree; a deliberately NON-VALIDATING formatter — it accepts malformed
    SQL and reports nothing) and `sqlparse.format(...)`. Applying R18's
    OWN test (its `json` ruling borrowed the MODULE name `json` without
    hesitation but REJECTED specific function names, `loads`/`dumps`,
    whose semantics differed from this module's): the module-level name
    borrows fine here for the identical reason `json`/`ast` do (it names
    the DOMAIN, "SQL parsing", not a promise to replicate one library's
    behavior) — and unlike `json.velo` (which had to actively reject a
    same-named, differently-behaved function), this module never spells
    `parse` or `format` at all, so there is no borrowed FUNCTION name with
    changed semantics to rule on; `parse_select` (below) was chosen
    specifically to name what it does rather than collide with either.
  - `SqlParseError`/`SqlSelect` — R2 CapWords, following `JsonError`/
    `JsonDoc`'s exact pattern (R18): a "reads a domain string" module names
    its error type `<Domain>Error` and its result type `<Domain><Noun>`.
  - `parse_select` — R3 snake_case callable. Deliberately NOT `parse`
    (`json.velo`'s own entry-point name) or PyPI `sqlparse`'s `parse`/
    `format` — this module parses exactly one statement KIND, so naming
    the kind avoids both collisions at once and reads clearer at a call
    site (`parse_select(sql)`, not `parse(sql)`) than either precedent
    would have.
  - Enforcement: review only, same as R23 — a stdlib type/task name is not
    machine-checked against naming.md.
- **R25 — `nullable` module + `Nullable[T]`/`has_value`/`value` (macro
  hardening MHF-S3 — the gitea #39 `query_as` prerequisite: velo has no
  optional type, needed to map a NULL-able SQL column to a typed field)**
  *(RETIRED 2026-11-19, gitea #1291 OS-6; was docs/macro-hardening-design.md
  DEC-MHF-3)*:
  - **User ruling 2026-11-19 (DEC-OPT-12):** the `nullable` module is
    DELETED, not deprecated. `Nullable` is a REFUSED spelling, like
    `Optional`: `Nullable[T]` in an annotation is a checker error
    ("velo spells an optional `T | None`, not `Nullable[T]`"), and
    `from nullable import ...` a loader error ("there is no `nullable`
    module: ..."), the same diagnostic on both backends. `@query_as` maps a
    NULL-able column to a `T | None` field (`ast.Type.nullable`). A user's
    own `nullable.velo` beside the importer still loads. The bullets below
    record the retired names.
  - `nullable` — R9 lowercase single word, naming the DOMAIN ("a value that
    may be absent"), the same test R18/R24 already applied to `json`/
    `sqlparse`. A new one-type module (not folded into `pq.velo`, which
    `sqlite3.velo` also needs; not `ast.velo`, a runtime value type rather
    than a syntax one; not `velo.core`, reserved for the runtime's own
    vocabulary) is the honest home for one generic type two other modules
    depend on.
  - `Nullable[T]` — R2 CapWords, an ordinary stdlib generic struct (no
    language change; the generic-struct machinery already lowers on both
    backends, `examples/generics.velo`'s `Box[T]`).
  - `has_value`/`value` — R3 snake_case fields. `has_value` is checked
    first; `value` carries no meaning when it is false (conventionally the
    held type's zero value).
  - **`Optional` is DELIBERATELY NOT SPENT here** — it stays RESERVED for a
    possible future LANGUAGE-level optional-scalar type (the one
    `docs/lang/README.md` already names as what a bare `d.get(k)` waits
    on), which DEC-MHF-3 places exactly one constraint on: it must be
    spelled as a generic-looking type (`Optional[T]`), not a `?` suffix, so
    `ast.Type` carries it for free. Alternatives considered and rejected
    for THIS stdlib name: `Option[T]`/`Some` (Rust — `Some` reads as a
    constructor velo does not have), `Maybe[T]` (Haskell — no precedent in
    this stdlib), `Opt[T]` (abbreviation, against R3's spirit).
    **Amended by R118 (2026-11-16):** the language-level optional is spelled
    `T | None`, not `Optional[T]`; `Optional` stays reserved as a REFUSED
    spelling with a hint, and `Nullable[T]` is superseded (retired by the
    2026-11-19 ruling above).
  - `is_absent`/`unwrap_or` — R3 snake_case instance methods. The rejection
    of `Option[T]`/`Some` above is about the TYPE/constructor surface
    specifically: those are the CapWords names a future language-level
    optional would most want, so spending them now on the stdlib generic
    would waste the good name out from under that future round (the same
    reasoning R25's `Optional` reservation states). An ordinary snake_case
    accessor method carries no such reservation — no future SYNTAX needs a
    method to be spelled a particular way — so borrowing `unwrap_or`'s
    common cross-language spelling (Rust, and the same shape as
    `dict.get(k, default)`'s existing velo precedent) is an R3 judgment
    call, not a conflict with the type-name rejection above. **NOT**
    `is_none`, though (an earlier draft used it, review-caught): velo's
    `None` literal does not inhabit a `Nullable[T]`'s `value` slot (`T` is
    for a scalar, which `None` cannot fit — a struct is already nullable
    via plain `None`, `docs/lang/README.md`'s "a struct reference is
    nullable" line), so `n.is_none()` invites misreading as `n.value ==
    None`. `is_absent` names the actual state (`has_value == False`) with
    no such collision, and matches this module's own "the absent case"
    vocabulary already used throughout its docstrings.
  - Enforcement: review only, same as R23/R24 — a stdlib type name is not
    machine-checked against naming.md; `api_documented` covers the
    docstrings.
- **R26 — `queryas` module + `query_as` macro (macro hardening MHF-S5 —
  the gitea #39 flagship, closing the `query_as` dogfood entry)**
  *(SHIPPED)*:
  - `queryas` — R9 lowercase single word, naming the DOMAIN ("a
    database-query macro"), the same test R18/R24/R25 already applied to
    `json`/`sqlparse`/`nullable`. A new one-macro module, not folded into
    `pq.velo` (which `sqlite3.velo` also needs and which never imports
    `ast`) or `sqlparse.velo` (a syntactic parser with no macro-system
    dependency of its own, kept standalone per its own header).
  - `query_as` — R3 snake_case task name, the `@macro`-decorated task
    `@query_as(...)` invokes; matches the design's own SQLx-`query_as!`
    precedent (R18's cross-language-precedent test) without the trailing
    `!` (postfix `!` is velo's try-propagate operator, `VELO_AST_TRYPROP`
    — reusing it here would collide, exactly DEC-MACRO-2's own objection
    to a Rust-style `name!(...)` invocation form).
  - Its four helper tasks (`_sql_text_of`/`_field_names`/`_check_columns`/
    `_check_param_count`) are module-private (leading `_`, naming.md's
    existing convention, `sqlparse.velo`'s own `_Lexer`/`_Parser` precedent)
    — an importer reaches only `query_as` itself.
  - Enforcement: review only, same as R23/R24/R25 — a stdlib name is not
    machine-checked against naming.md; `api_documented` covers the
    docstring on the one public row.
- **R27 — `elementwise` module + `@elementwise` macro (tensor macro epic
  TM-S1 — gitea #50, `docs/tensor-macro-design.md` DEC-TM-2(a))**
  *(SHIPPED)*:
  - `elementwise` — R9 lowercase single word, naming the DOMAIN ("an
    elementwise-kernel macro"), the `queryas`/`json`/`sqlparse`/`nullable`
    precedent (R18/R24/R25/R26's own test). "map" was considered and set
    aside (design doc DEC-TM-2): Python's own higher-order verb, and it
    reads as a list builtin, not a fused kernel; "kernel" over-claims (the
    module is one macro, not a kernel library).
  - `@elementwise` — R5 lowercase attribute, the macro-decorated task's own
    name (the `@query_as`/`@derive` precedent: an invocation spells the
    decorated task's name, never a separate verb).
  - `_elementwise_subst`/`_elementwise_subst_list`/`_require_ident`/
    `_names_as_list`/`_exprs_as_list`/`_require_int_literal` — module-
    private (leading `_`, `queryas.velo`'s `_sql_text_of` precedent)
    helpers, EVERY one tagged `@macro` itself (review-caught, TM-S1) so
    `drop_macro_decls` removes them from the program unconditionally (none
    is ever invoked via `@name(...)`; each is called only as an ordinary
    function from `elementwise`'s own compile-time body). Not a uniform
    stylistic choice: `_exprs_as_list` returns `List[Expr] ! MacroError`, a
    curated-`ast`-sum-bearing shape that survives untagged into the
    native-lowering gate it was never meant to reach
    (`docs/macro-codegen-design.md`'s §8.1 finding, which fires only once
    the importing program ALSO instantiates an unrelated generic elsewhere
    — silent otherwise); `_require_ident`/`_names_as_list`/
    `_require_int_literal` return plain scalars/`List[str]` with no
    native-lowering-gate exposure of their own (the `_check_columns`/
    `_check_param_count` precedent could leave them untagged), but are
    tagged the same way rather than left as a per-helper judgment call.
  - The macro's own fabricated binders (`ew_fo`/`ew_fi<i>`/`ew_k`) are not
    a public naming surface (hygienically renamed at every splice site,
    DEC-MACRO-5) but follow the `qa_`-prefix convention `query_as` set:
    an unusual prefix an ordinary caller is unlikely to pass as an
    argument name, minimizing (never eliminating — the existing
    binder-vs-argument refusal covers the rest) an accidental collision
    with an echoed invocation argument.
  - Enforcement: review only, same as R23/R24/R25/R26 — a stdlib name is
    not machine-checked against naming.md; `api_documented` covers the
    docstring on the public row.
- **R28 — `Param.mutable` + `TaskDecl`'s reflect direction (task item
  macros, gitea #50 TM-S3, docs/tensor-macro-design.md DEC-TM-7)**
  *(SHIPPED)*:
  - `mutable` — R2 lowercase field name on R23's existing `Param` struct
    (`ast.velo`), the ONE additive field this slice adds: whether the
    reflected parameter was declared `mut` (`parse_param`'s own "flag =
    mutable" — the exact word this field borrows). Additive per DEC-TM-7:
    a trailing field with a default (`mutable: bool = False`, the
    language's own struct-field-default mechanism — `docs/lang/
    README.md`'s field-default note), so every existing two-argument
    `Param(name, type_ann)` construction (R23's own struct-item-macro
    cases) still compiles unchanged.
  - No new name for `TaskDecl` itself — R23 already coined it. What
    changes is its DIRECTION: R23 shipped it OUTPUT-only ("reified into
    an ordinary `VELO_AST_TASK_DECL`... never reflected"); TM-S3 adds the
    REFLECT half (an item macro decorating a TASK receives it as its
    first parameter, structurally — `name`/`params: List[Param]`/
    `has_ret`/`ret_type`/`body: List[Stmt]`), the task-decorating twin of
    R23's `StructDecl` reflect. Both directions now share ONE struct
    definition in `ast.velo`, per DEC-MACRO-4's additive-stability
    contract (a widened direction is not a renamed or retyped field).
  - Enforcement: review only, same as R23 — `api_documented` covers the
    stdlib docstrings; `Param.mutable`'s default keeps the field itself
    out of any positional-arity check.
- **R29 — `Type.extents` (tensor macro TM-S4, gitea #50,
  docs/tensor-macro-design.md DEC-TM-6)** *(SHIPPED)*:
  - `extents` — R2 lowercase field name on R20's existing `Type` struct
    (`ast.velo`), the ONE additive field this slice adds: a bracketed SHAPE
    list (`Tensor[F32, [2, 3]]`'s own `[2, 3]`) carried as the extent
    `Expr` VALUES it actually is (an `Int`, a T4b dimension-variable
    `Ident`, a folded `Binary`, ...), never as more `Type`s. Before this
    field existed, `reflect_type` walked a shape list the same way it
    walks a nested type, reading the LIST node's own empty name and its
    digit-text children as if they were nested types — present, but
    unreadable as a concrete value and impossible to reify back into the
    `VELO_AST_LIST` a shape bracket actually is (`reify_type` always minted
    a `VELO_AST_TYPE`). Additive per DEC-TM-6: a trailing field with a
    default (`extents: List[Expr] = []`, the same field-default mechanism
    R28's `Param.mutable` used), so every existing two-argument
    `Type(name, args)` construction (every item-macro case already in this
    tree) still compiles unchanged. Populated ONLY for a bracket argument
    that is itself a `[...]` list; a bare, unbracketed extent
    (`Array[F32, 8]`'s `8`) is left in `args` exactly as before this field
    existed, since `Array` and `Tensor` are semantically different
    surfaces (the checker refuses a bracketed shape list on `Array`); a
    bare extent does not reify back to a real annotation today either
    (`Array[F32, 8]` still reifies to a bogus `Type("8", [])` — a separate,
    pre-existing gap this slice leaves as found), but conflating the two
    would additionally erase the one distinction a future fix would need.
  - No new struct name — R20 already coined `Type`. No new `ast` module
    row and no checker/backend change: `ast.Type` is purely SYNTACTIC (a
    reified `Type` is the ordinary type-annotation node the checker
    already handles), so this widens only the marshaller (`astvalue.c`)
    and the curated surface it feeds.
  - Enforcement: review only, same as R23/R28 — `api_documented` covers
    the stdlib docstring; `extents`'s default keeps the field itself out
    of any positional-arity check.
- **R30 — `autograd` module + `@autograd`/`@grad` macro (tensor macro epic
  TM-S5..TM-S7 — gitea #50, `docs/tensor-macro-design.md` DEC-TM-8(a),
  DEC-TM-9)** *(SHIPPED)*:
  - `autograd` — R9 lowercase single word, naming the DOMAIN (the
    `elementwise`/`queryas`/`nullable` precedent, R27's own test). Unchanged
    by the TM-S7 rename below — only the exported MACRO's own name moved.
  - `@autograd` (TM-S5..S6) → **`@grad`** (TM-S7, DEC-TM-9): at ship time
    `@grad`'s own name was reserved to the C builtin ("a built-in `@` form
    always wins" — a macro cannot be spelled the same as a live `g_attrs`
    row), so the macro borrowed the ML-vocabulary word one level up,
    `@autograd`, as R5 lowercase attribute (the `@elementwise`/`@query_as`/
    `@derive` precedent). TM-S7 deleted the C builtin (`synthesize_grad_
    tasks`, its `g_attrs` row) once the macro reached full parity with it
    and handed `@grad` to the macro — the `autograd` task in `stdlib/
    autograd.velo` is now literally named `grad`. A caller writes
    `from autograd import grad` then `@grad`; the synthesized sibling keeps
    the EXISTING `<name>_grad` suffix (naming.md's own `@grad` entry, just
    above) unchanged, so surface code written against the OLD C builtin is
    identical under the new macro, module import aside.
  - The nine `_ag_*` helper tasks (`_ag_is_float_dtype`/`_ag_digits_to_int`/
    `_ag_shape_elems`/`_ag_parse_shape`/`_ag_classify_params`/`_ag_lookup_
    shape`/`_ag_name_is_bound`/`_ag_out_name`/`_ag_classify_rhs`/`_ag_stmt_
    refusal`/`_ag_walk_body`/`_ag_mark_needed`/`_ag_adjoint_name`/`_ag_find_
    adjoint`/`_ag_emit_accum`/`_ag_emit_scatter`/`_ag_emit_reverse_instr`/
    `_ag_index_lit`/`_ag_tensor_zero`/`_ag_tensor_type`) and the SIX
    internal value structs (`_AgShape`/`_AgConst`/`_AgClassified`/
    `_AgInstr`/`_AgPlan`/`_AgLookup`) are ALL module-private (leading `_`,
    `queryas.velo`'s `_sql_text_of`/`_Lexer` precedent) — REVIEW-CAUGHT
    (TM-S5): a first draft left the six structs public (CapWords, no
    leading `_`), which is a real collision surface, not merely a style
    miss — a user program declaring its OWN `struct AgPlan: ...` (unrelated
    to this module) makes `@autograd`'s own internal code fail to
    type-check, with the diagnostic pointing at the USER's `@autograd`
    line rather than at the real cause; meanwhile an importer could not
    reach the type anyway (`unknown type 'AgShape'` from outside the
    module), so publicness bought nothing. Every `_ag_*` helper is tagged
    `@macro` itself (the `_elementwise_*`/R27 precedent) so `drop_macro_
    decls` removes it from the program unconditionally; the six structs
    need no such tag (an ordinary, non-`@macro` struct is never native-
    lowering-gate-checked the way a boxed-`ast`-sum-bearing TASK return can
    be — R27's own `_exprs_as_list` finding — since a struct declaration
    carries no body a backend is ever asked to lower).
  - The minted adjoint-local prefix `ag_d__<name>` follows the `ew_`/`qa_`
    convention (R27/R26): an unusual prefix an ordinary caller is unlikely
    to pass as an argument name, backed by an EXPLICIT collision check
    (`_ag_name_is_bound`) rather than DEC-MACRO-5's binder-hygiene alone —
    REVIEW-CAUGHT (TM-S5) and confirmed by a dedicated scratch probe before
    a single VJP was written: unlike a STATEMENT macro's own locals
    (`@elementwise`'s `ew_fo`/`ew_k`, spliced into an EXISTING body and
    hygienically renamed at the splice site), an ITEM macro's introduced
    `Let`s live in a whole FRESH sibling task it constructs itself, and
    that posture is NOT covered by the same hygiene pass — two `Let`s of
    the same literal name in one reified body compile with no diagnostic,
    the later one silently winning every read. `autograd.velo`'s own
    module header carries the full argument.
  - The minted reverse-sweep LOOP-VARIABLE prefix `ag_i__<axis>` (gitea
    #113, classifier C7 — `ag_i__0`, `ag_i__1`) follows `ag_d__<name>`
    exactly: same module, same `_ag_*`-family posture, same EXPLICIT
    `_ag_name_is_bound` check rather than hygiene, for the same measured
    reason. `<axis>` is the tensor axis the loop spans, outermost first, so
    the two names read in the order the nest does. Separate from `ag_d__`
    on purpose: an adjoint local and a loop variable have different
    lifetimes (the sibling's whole body vs one nest) and a reader who sees
    `ag_i__1` should not have to ask whether it holds a gradient.
  - **`@grad[constants=[...]]` and the out-parameter rule for SEVERAL differentiated
    parameters (gitea #114, classifier C8, `docs/tensor-macro-design.md`
    DEC-TM-14)**: `@grad` differentiates EVERY Tensor parameter, and the
    synthesized sibling takes one `<param>_grad` out-parameter per
    differentiated parameter, **in parameter order**, after all the forward
    parameters — the existing single-parameter spelling repeated, never a
    new one (`loss(x, w, b)` ⇒ `loss_grad(x, w, b, w_grad, b_grad)`), so a
    single-parameter program's sibling is unchanged. The opt-out is
    `grad`'s own defaulted ARGUMENT, spelled `@grad[constants=[x, y]]` and
    naming the parameters to hold constant. **It shipped (C8) as a SECOND
    exported macro `grad_const`, spelled `@grad_const[[x, y]]`, and gitea
    #145 retired that name**: two names rather than one optional bracket
    was forced by the macro system, not chosen — an item macro's bracket
    ARITY was exact and a bracket KEYWORD argument was refused (MHF-S4) —
    and #145 removed exactly that limitation (DEC-MACRO-11), so the second
    name collapsed into `grad`'s `constants: Expr = []` parameter with no
    change to any program's meaning. The keyword is `constants` and NOT the
    `const` C8 would have preferred (velo's own keyword for a binding that
    does not change, R3's "borrowed names keep their borrowed spelling"):
    `const` is a reserved KEYWORD (`KW_CONST`) and so cannot be a parameter
    name at all — R38's own note — which makes this R5's "spell it out"
    side by necessity rather than by taste. The rejected alternative
    `@grad_wrt[[w, b]]` (naming the TRACKED set) is recorded with its
    trade-off in DEC-TM-14, and `wrt` is an abbreviation against R3
    besides. There is now ONE entry point over `_ag_synthesize` rather than
    two wrappers, so there is not even a surface left to drift.
  - The C8 additions to the `_ag_*` family follow it exactly: the struct
    `_AgTracked` (module-private CapWords beside `_AgConst`, whose meaning
    narrowed from "any Tensor parameter past the first" to "one the author
    marked") and the helpers `_ag_name_in`/`_ag_const_names`/
    `_ag_synthesize`, all `@macro`-tagged and leading-`_` like the rest
    (`_ag_const_names` keeps its name after #145: it still turns the
    `constants` list into parameter names, and a bare `@grad` reaches it
    too, with the default's empty `ListLit`).
  - Enforcement: review only, same as R23/R26/R27/R28/R29 — a stdlib name
    is not machine-checked against naming.md; `api_documented` covers the
    docstring on the public row (`autograd`'s `grad` — the only one since
    gitea #145 deleted `grad_const`).
- **R31 — `Param.keyword_only`/`has_default`/`is_vararg` + `TaskDecl.doc`/
  `is_async` (tensor macro epic TM-S7, gitea #50, `docs/tensor-macro-
  design.md` DEC-TM-9's field-closure step; `is_async` a review follow-up
  closing a genuine permissiveness gap the first cut's docs wrongly called
  shared)** *(SHIPPED)*:
  - `keyword_only`/`has_default`/`is_vararg` — R2 lowercase field names on
    R23's existing `Param` struct (`ast.velo`), following `Param.mutable`'s
    own R28 precedent exactly: three trailing, additive fields each
    defaulting to `False`, so every existing `Param(name, type_ann)` /
    `Param(name, type_ann, mutable)` construction still compiles unchanged.
    `keyword_only`/`has_default` are the two fields DEC-TM-9's own ruling
    text named (closing the census gap `grad_kwonly_param` pins);
    `is_vararg` is an EXTENSION this slice added beyond that literal list,
    to reach the C `@grad` builtin's actual refusal condition
    (`grad_classify_params`'s single combined check also covers `*args`/
    `**kwargs`, `p->aux != VELO_AST_PARAM_NORMAL`) rather than leave a
    third, undocumented permissiveness gap standing beside the two the
    ruling closed — the DEC did not literally ask for it, so it is called
    out here rather than folded in silently.
  - **AMENDED 2026-11-16 (user ruling, gitea #1275): `Param.positional_only`**,
    an eighth, trailing, additive `bool` field (default `False`) in R31's
    series, approved like `UnOp.POS`: True for the parameters before a bare
    `/`. It lets the macro round trip keep the `/` (reflect reads the
    parser's marking; reify takes a leading run of them, refuses a
    non-prefix or a keyword-only one, and the `ast` printer writes the `/`).
  - `doc` — R2 lowercase field name on R23's existing `TaskDecl` struct, a
    sixth, additive, trailing field defaulting to `""`, so every existing
    positional `TaskDecl(name, params, has_ret, ret_type, body)`
    construction still compiles unchanged. Carries the RAW, triple-quoted
    docstring lexeme, the same "quotes included" convention R23's own `Str`
    struct already established — REFLECT is unconditional (empty when the
    decorated task has none); REIFY validates the triple-quote framing
    before minting (CLAUDE.md's Docstrings invariant) and refuses a
    malformed one rather than minting a docstring slot the C backend's
    comment reflow cannot trust.
  - `is_async` — R2 lowercase field name on R23's existing `TaskDecl`
    struct, a SEVENTH additive, trailing field defaulting to `False`, so
    every existing positional `TaskDecl(name, params, has_ret, ret_type,
    body[, doc])` construction still compiles unchanged. A REVIEW-CAUGHT
    follow-up, not part of the original 3-field ruling text: `node->flag`
    (the async marker) reflected verbatim, and reified unconditionally
    onto the minted declaration (never refused — nothing about minting a
    `TASK_DECL` makes async illegal). Closes a genuine permissiveness gap
    a review found in the shipped TM-S7 docs' own claim that the async
    blind spot was shared with the C builtin — it was not; the C builtin
    refused an async task unconditionally, by name, before ever walking
    its body, and `@grad` (the macro) now does the same.
  - No new struct name for either `Param` or `TaskDecl` — R23 already
    coined both; this widens only their field sets, per DEC-MACRO-4's
    additive-stability contract (a widened field set is not a renamed or
    retyped one).
  - Enforcement: review only, same as R28/R29 — `api_documented` covers
    the stdlib docstrings; every new field's own default keeps it out of
    any positional-arity check.
- **R32 — `split`/`splitlines` str methods (gitea #55 S2/DEC-HTTP-8, the
  HTTP-server epic's language slice)** *(SHIPPED)*: two new str methods,
  `s.split(sep) -> List[str]` and `s.splitlines() -> List[str]`. Both are
  R3's borrowed-name case (Python's own spellings, unchanged) applied to
  R11's "container/str/dict ops are METHODS" side of that split — the
  same shelf `upper`/`lower`/`strip`/`find`/`join`/`chars` already sit on,
  so this is the established pattern, not a new one. No new struct/module
  name: both return the existing `List[str]` shape. The one judgment call
  that is NOT purely a naming matter but is recorded here for the same
  reason R31's field additions are — `split`'s empty-separator posture:
  an empty `sep` is a bad-ARGUMENT-VALUE mistake (the caller's own
  Python-`str.split("")`-is-nonsensical case), decided as a runtime FAULT
  (a literal `""` caught at compile time, a dynamic one at runtime),
  never a checked `! ValueError` union — the same posture `sock_read`'s
  bad `max` takes (R11), not `int()`'s "expected bad external data"
  posture. `splitlines` takes no argument and is never fallible.
  `replace`'s `old` takes the same empty-pattern posture (gitea #533,
  DEC-533-7 (c), ruled 2026-10-14): one rule for every "empty pattern"
  argument. Enforcement: review.
- **R33 — the `http` module + `Request`/`Header`/`HttpError`/
  `parse_request`/`read_request`/`header_get`/`max_header_bytes`/
  `max_body_bytes` (gitea #55 S3, the HTTP-server epic's request parser)**
  *(SHIPPED)*: no new pattern, three existing rules applied to a new
  module. `http` — R9, lowercase single word, same shelf as `json`/`math`/
  `sqlite3`. `Request`/`Header` — R2 CapWords struct names; `Request` is
  never ambiguous with anything else in scope because R18's own
  re-argued-for-the-DOM precedent (see `json.velo`'s naming section)
  already settled that a module's public names are reached dotted
  (`http.Request`), so two modules' same-shaped name never collides at a
  use site. `HttpError` — the established `*Error` suffix for a checked
  error struct (`JsonError`, `IoError`, `ValueError`); no separate ruling
  needed, it is the same convention applied to a new domain. `parse_request`
  / `read_request` / `header_get` — R3 snake_case callables, task names that
  say what they do (mirrors `json.parse`, `json.obj_get`'s own naming: a
  verb for an action, `_get` for a lookup with a "not found" answer rather
  than a fault). `max_header_bytes` / `max_body_bytes` — R3 snake_case
  constants (`const`), the same lowercase-not-ALL_CAPS shelf `int_max`/
  `float_max` (`limits.velo`) sit on — velo constants are never shouted,
  unlike C's. **The one judgment call recorded here, not purely a naming
  matter** (**SUPERSEDED by R180**, naming-rulings.md: "not complete yet"
  is the error `Incomplete`, and `HttpError` gains `pos`): `HttpError.status == 0` DOUBLES as a real HTTP status AND, only
  at that one reserved value, "not a complete request yet" — a convention
  rather than a second error type, because `0` is not a valid HTTP status,
  so it costs nothing to reserve (see `docs/http-module-notes.md`
  for the full argument, and `read_request`'s docstring for how the
  accumulation loop reads it). **A genuine compiler-gap finding, not a
  naming matter, surfaced by this slice and recorded here for visibility**:
  a task shaped "loop until a parked read completes, then answer" used to
  be unable to `return` from inside the park loop (`native_park_loop_ok`,
  codegen_gate_park.c) — `read_request` was written with a mutable accumulator
  instead, a free rewrite, not a workaround with a cost. **CLOSED (gitea
  #108)**: the gate's blanket refusal is gone (see
  docs/http-server-design.md's S3 row for the "AS LANDED" note and
  `http.velo`'s own docstrings), `read_request`/`read_request_tls` are
  now written with the natural early-return form, and the mutable-
  accumulator rewrite is history — and, more
  deeply, a fallible task whose OK half is a plain struct (not a scalar/
  str) cannot cross a spawn/await OR sync-call-to-async boundary to a
  caller AT ALL yet (`eu_cname_buf`'s ok-half whitelist, codegen_gate.c) —
  the same pre-existing class `json.velo`'s own module docstring already
  records for a spawned `Json`-returning task, here for a struct-with-List
  OK half rather than a sum one. Filed as follow-up work
  (docs/http-server-design.md's S3 row), not fixed at the root: closing it
  means widening the crossing's deep-copy machinery to an arbitrary
  native struct/list OK half, genuinely new machinery rather than a mirror
  of anything existing. Enforcement: review.
- **R34 — `Response`/`reason_phrase`/`response`/`response_json`/
  `response_error`/`response_set_header`/`serialize_response`/
  `write_response` (gitea #55 S4, the HTTP-server epic's response writer)**
  *(SHIPPED)*: no new pattern, R33's own three rules applied to this
  module's other half. `Response` — R2 CapWords struct name, reusing
  `Header`/`List[Header]` verbatim from the request side (R33's own
  `Header` docstring: `name` lowercased). `reason_phrase`/`response`/
  `response_json`/`response_error`/`response_set_header`/
  `serialize_response`/`write_response` — R3 snake_case callables, each a
  verb (or, for the three one-line constructors, the noun the module's own
  docstring already treats as this domain's task-shaped noun, the same
  `parse_request`/`header_get` shelf); `_set_header` mirrors `header_get`'s
  own suffix precedent for "look at/adjust one header" rather than a whole
  response. **A free-task API, NOT struct methods, decided here and
  recorded because it is a judgment call, not a naming one**: `json.velo`'s
  `JsonWriter` proves a `mut self` method lowers natively in this exact
  mutate-a-field-in-place shape (pinned by `json_escapes_round_trip`), so
  `response_set_header` could have been a method — it stays a free task
  purely for consistency with THIS module's OWN existing surface
  (`header_get`/`parse_request` are already free tasks), not because the
  method shape would have declined. **The one judgment call recorded here,
  not purely a naming matter, mirroring R33's own status==0 entry**: a
  `Response.status` outside 100-599 is a programming error, not a rare-but-
  legal input, and FAULTS (never a checked `! Error`) — the same posture
  `json.velo`'s `_fault_wrong_kind` takes for a different invariant, checked
  at BOTH `reason_phrase` and `serialize_response` so a hand-built
  `Response` with a non-empty `reason` cannot skip it either. **A genuine
  compiler finding, recorded for visibility, that this slice did NOT hit**:
  `write_response`'s OK half is a plain `int` (`sock_write`'s own return
  type) and `sock_write` itself never parks, so unlike S3's `read_request`
  this crosses a spawn/await boundary with no restriction at all — the
  first http.velo shape in this epic to do so, confirmed by a real
  codegen-parity case over a loopback socket
  (`native_http_response_write_loopback`) with no VM-only carve-out.
  Enforcement: review.
- **R41 — `Handler`/`serve`/`_handle_conn` (gitea #55 S5, the HTTP-server
  epic's accept-loop server driver)** *(SHIPPED)*: `Handler` — R2 CapWords,
  but a `protocol` rather than a struct — the same capitalisation rule
  either way, and the module's first protocol type. `serve` — R3 snake_case,
  a verb naming the whole accept loop (mirrors `listen`/`accept`'s own
  one-word-verb shelf, one level up: those name ONE socket op, this names
  the loop built on top of them). `_handle_conn` — R3 snake_case + the
  leading-`_` module-private convention (naming.md #27): called only from
  `serve`'s own accept loop, with a `Socket` MOVED into it at the spawn
  statement (gitea #110), so no other caller could hold it safely anyway.
  **The one judgment call recorded here, not purely a naming matter**:
  DEC-HTTP-4 asks for "a single `handle(req) -> Response` the accept loop
  calls" and reads, on its own, like a bare function VALUE. It cannot be
  one: `native_expr_ok`'s func-call arm (codegen_gate.c) admits calling a
  func value only with ONE `int` argument (backlog #76 residue), and
  `native_spawn_ok`'s argument fence has no `CT_FUNC` disjunct at all, so a
  `(Request) -> Response` value could not cross the per-connection `spawn`
  either. `Handler` is DEC-HTTP-4's OWN SPELLING kept exactly (`handle`,
  `req`, `Response`) with the single method dispatched through a `protocol`
  instead of held in a function slot — the SAME crossing mechanism
  `protocol_spawn_arg_deep_copy` (`tests/lang_cases/codegen/`) already
  pins, so no new machinery was needed, unlike a function-value crossing
  would have been. This also answers a SEPARATE, non-naming question
  `docs/classifier-app-design.md`'s "what #55's S5 must look like" section
  raises (a handler needs application STATE): state now rides in the
  fields of whatever struct implements `Handler`, crossing each
  connection's spawn as an ordinary part of that boundary-copyable
  protocol value. **Recorded delta, not a naming matter either**: the
  classifier dream's OWN `examples/classifier_serve.velo` listing does not
  call this module's `serve` at all — it writes its own `serve`/`handle`
  pair directly against this module's primitives (needing TLS, which does
  not exist yet, and a single typed state parameter it is simpler to bind
  directly than to wrap in a `Handler` struct) — see `http.velo`'s own
  module docstring's "THE CLASSIFIER DREAM'S SPELLING" section for the
  full argument; both patterns are intentionally supported side by side.
  **Two review findings, not naming matters either, recorded here because
  they were found chasing this very slice's naming/shape review**: (1)
  **gitea #133** — `Handler` is what SURFACED a pre-existing gate/emitter
  drift: a protocol-dispatched call whose implementing method parks passed
  `native_expr_ok`'s protocol-call arm with no fence at all (its sibling
  concrete/enum-method check, `callee_method_decl` + `task_emits_plain_fn`,
  is always `NULL` for a protocol receiver by construction), reaching
  `emit_native_dispatch_helpers`' unconditional plain-symbol call —
  uncompilable C. Closed at the gate (`protocol_dispatch_ok`, codegen_native.c):
  a protocol call declined by name whenever ANY satisfying struct's
  implementation of that method is async. **The root fix has since landed
  and #133 is CLOSED** — the call site parks and the receiver's tag selects
  which concrete child to spawn (`lower_native_proto_dispatch_spawn`); the
  thunk is a plain C function and could never have been the thing that
  awaits. `protocol_dispatch_ok` survives, narrowed to the PLAIN-call
  positions, and `emit_native_dispatch_helpers` now reads the same rule and
  skips exactly the thunks it refuses. See
  `docs/http-server-design.md`'s §"gitea #133: protocol dispatch into an
  async method", including why `serve` with a parking handler stayed VM-only
  after it (a native-struct RESULT and a by-ref ARGUMENT, neither of them a
  protocol question) — **both have since landed as gitea #90
  (part 1 the RESULT, part 2 the read-only by-ref ARGUMENT), and `serve`
  with a parking handler now lowers.** See that document's "gitea #90"
  sections. (2) **gitea #134** — a handler
  that FAULTS (never one that fails: `Handler.handle`'s signature carries
  no `!`, so a fallible implementation cannot structurally satisfy the
  protocol at all) cancels every sibling connection and propagates to
  `serve`'s own caller as an uncatchable runtime fault (the ruled DEC-FP
  semantics, `docs/fault-propagation-design.md`) — documented as G10 in
  `docs/http-server-design.md` and pinned as current behaviour rather than
  silently left to a future change in fault propagation to alter
  unnoticed. Enforcement: review.

- **R35 — `_` is a DYNAMIC extent, and a bare `Tensor[T]` is its rank-2
  shorthand** *(SHIPPED with gitea #112 / classifier slice C2; raised by
  the classifier dream's `Tensor[F32](len(texts), dim)`)*. Two spellings,
  one fact — an extent the type declines to fix, whose value arrives at the
  constructor and rides the descriptor:

  - **`_` inside a `Tensor[...]` shape list** marks one axis dynamic:
    `Tensor[F32, [_, _]]`, `Tensor[F32, [_, 3]]` (a slot that takes any
    number of rows and exactly three columns), `Tensor[F32, [_, _, _]]`.
    Lowercase, one character, contextual in exactly R12's sense: it is a
    spelling recognised INSIDE the shape bracket. Outside it `_` is the
    DISCARD (DEC-1453-b, gitea #1453): `_ = e` binds nothing, takes any
    type, may repeat, and reading `_` (or annotating, `mut`-declaring or
    augmenting it) is a compile error, so no local is named `_`; a task,
    struct or field named `_` is unaffected, and the extent is still read
    at its one site (`shape_extent`, typecheck.c). `_` rather than `?` or
    `dyn` because it is the placeholder
    every borrowed vocabulary already uses for "a value I am not naming"
    (Rust's `_`, Python's `_`, and velo's own `match` wildcard), and
    because it needs no keyword and no grammar change — a shape list's
    items already parse as expressions.
  - **A bare `Tensor[T]`** IS `Tensor[T, [_, _]]`. `Array[T]` already owns
    the rank-1 dynamic spelling, so rank 2 — the matrix, which is what a
    dataset, a weight block and a label column each are — is the one rank
    left without an abbreviation; rank >= 3 spells its axes out. The rank
    is NOT dynamic at any spelling and cannot become so: a rankless tensor
    would make `t[i]` un-typeable (element or row view?) without a run-time
    tag, which is the boxing this language does not have.
  - **`Tensor[T](e0, ..., ek)`** supplies one run-time extent per `_` axis,
    in axis order — the rule `Array[T](n)` has always had, stated per axis
    and now shared by both spellings (`check_block_ctor_extents`). So
    `Tensor[F32](rows, cols)` is the dream's own spelling, unchanged, and
    `Tensor[F32, [_, 3]](rows)` takes the one extent it left open.

  **The mitigation that makes the shorthand safe**: `tn()` never renders
  it back. A bare `Tensor[F32]` prints as `Tensor[F32, [_, _]]` in every
  diagnostic, so the rank the abbreviation chose is visible in the first
  message rather than hidden behind it. Pinned by the typecheck group's
  `tensor_dynamic_needs_extents` (the constructor arity message names the
  rank) and by `codegen.velo`'s `tensor_dynamic_*` family. Enforcement:
  review. See docs/tensor-design.md's *Dynamic shapes above rank 1* for
  the semantics and DEC-T-DYN-1/2 for the alternatives weighed.

- **R36 — a SUBSCRIPT shorter than the rank is a VIEW, and `t[lo:hi]` is the
  run-time row range** *(SHIPPED with gitea #119 / classifier slice C6;
  raised by the classifier dream's `len(x[0])` and its mini-batch loop)*.
  Two spellings, no new NAMES at all — which is the point of the entry:
  the dream wrote `x.row(i)` and `dst.row(di).assign(src.row(si))`, and
  the shipped surface reserves neither `row` nor `assign`.

  - **`t[i]` (fewer indices than the rank)** is a view of the axes that
    remain, at every rank: `k` of `n` gives rank `n - k`. The subscript
    is the spelling velo already has for "reach into this container", so
    a partial reach is the natural reading of a partial index — and the
    RANK is static at every spelling (R35), which is what makes the
    result's type decidable. A `row()` METHOD would have been a name on
    the receiver's type (reserving nothing, per the T4 view rule), but it
    reads the rank-2 case only and would need a second name at rank 3;
    an `extent()` / `.shape` accessor was weighed against this and stays
    out (DEC-T-VIEW-6), because `len(x[0])` is how the dream itself reads
    axis 1.
  - **`t[lo:hi]`** is the run-time row range — the same `[a:b]` syntax a
    list and a string already take, with the meaning the RECEIVER's type
    gives it. On a list or a string it COPIES; on an `Array`/`Tensor` it
    VIEWS, because aliasing is that type's whole design (DEC-T-VIEW-2).
    Both bounds are required and there is no step, each refused by name
    (DEC-T-VIEW-3); the strided, compile-time-constant view stays
    `t.slice[lo, hi, step]()`.

  **A partial index is a READ only.** `t[i] = row` keeps the rank error it
  always had, so no spelling means "store a whole row". Pinned by
  the typecheck group's `tensor_assign_rank_mismatch`,
  `tensor_row_range_needs_both_bounds` and `tensor_row_range_takes_no_step`,
  and by `codegen.velo`'s `tensor_row_view_*` / `tensor_row_range_*` family.
  Enforcement: review. See docs/tensor-design.md's *Run-time views* for the
  semantics and DEC-T-VIEW-1..6 for the alternatives weighed.

- **R37 — `exp`/`log`/`sigmoid`/`tanh` are TENSOR METHODS, exact mirrors of
  `relu()`** *(SHIPPED with gitea #117 / classifier slice C4; raised by the
  classifier dream's `zb.sigmoid()`, `p.log()`)*. Four new spellings, one
  rule, and it is `relu`'s own rule (the `matmul`/`relu`/`sum` entry above):
  namespaced by the RECEIVER's type, so `exp`/`log`/`sigmoid`/`tanh` reserve
  nothing at top level or as a struct field — a task, a field or a local of
  any of these four names keeps compiling beside a real tensor's own
  `.exp()`.

  - **Methods, not free functions or a `tensor` module row**, for the exact
    argument `relu`'s own naming already settled: the caller types the
    RECEIVER first, and only then asks whether the name is one of these.
  - **The same four SPELLINGS `math.exp`/`math.log`/`math.tanh` already use**
    (velo has no scalar `sigmoid`) — chosen deliberately over a distinct
    tensor-only name (`texp`, `vexp`, …) so a reader who knows the scalar
    function already knows the tensor one, and because the two must in fact
    call the SAME libm entry point to agree (tensorkern.h's own doc). `log`
    is base-e, matching `math.log` (not `math.log2`/`math.log10`, which the
    kernel set does not need).
  - **FLOAT-CLASS ONLY**, the same refusal `/` already has (the R-entry
    above), because a tensor arithmetic rule never promotes a storage format
    and there is no meaningful integer transcendental.

  Pinned by the typecheck group's `tensor_unaryfn_*` family (arity, the int-dtype
  refusal, the reserves-nothing property) and by `codegen.velo`'s
  `tensor_unaryfn_*` family (every float storage format, a fused chain
  bit-exact against the single-rounded answer, a dynamic-shape and a row-view
  receiver, and the scalar/tensor agreement). Enforcement: review. See
  docs/tensor-design.md's *The four transcendental kernels* for the numerics
  posture (`log(0)`/`log(negative)`, sigmoid's stable form) and the fusion
  argument.
- **R38 — macro BRACKET/CALL keyword names (gitea #145,
  `docs/macros-design.md` DEC-MACRO-11)** *(SHIPPED — recorded as a
  NON-rule, so the question is not re-asked)*: a macro invocation may now
  bind an argument by keyword (`@grad[constants=[w, b]]`,
  `@join[sep="-"]`). **A bracket keyword name needs NO R-entry of its own**:
  it is not a new name in the language, it is the MACRO'S OWN PARAMETER
  NAME, written at the call site the way any keyword argument names its
  parameter — so it is already governed by whatever rule governs that
  macro's parameters (R9/R5 for a stdlib macro's own surface, review for a
  user's). Nothing new to freeze. Two consequences worth recording because
  each was decided rather than fallen into: a keyword name is **never
  hygienically renamed** (it is not a binder inside any expansion — it names
  a slot in a signature), and a velo KEYWORD cannot be a parameter name, so
  a macro cannot offer `@name[const=…]` (`const` is `KW_CONST`) — which is
  why `autograd`'s parameter is spelled `constants`. Admitting keyword
  TOKENS as bracket keyword names was rejected: an ordinary call cannot do
  it either, and DEC-MACRO-11's whole posture is to mirror ordinary calls.
  No new surface name; no new pattern. Enforcement: review.

- **R42 — the `model` module + `Classifier`/`ModelError`/`save`/`load`/
  `save_tensor`/`load_tensor`/`save_array`/`load_array`/`magic` (and the
  per-dtype `save_tensor_f64`/`load_tensor_f64`/`_f16`/`_bf16` siblings)
  (gitea #121, classifier epic slice C13 — `docs/classifier-app-design.md`'s
  G11)** *(SHIPPED)*: no new pattern, the same three rules `R33`/`R34`
  already applied to `http` applied again to a new module. `model` — R9,
  lowercase single word, same shelf as `json`/`http`/`math`. `Classifier` —
  R2 CapWords struct name. `ModelError` — the established `*Error` suffix
  for a checked error struct (`JsonError`, `HttpError`, `IoError`); no
  separate ruling needed. `save`/`load` — R3 snake_case verbs, the plainest
  possible names for the one thing this module's public surface does (a
  reader reaches them dotted, `model.save`/`model.load`, per R18's
  already-settled precedent that a module's public names are never
  ambiguous with another module's same-shaped name); `save_tensor`/
  `load_tensor`/`save_array`/`load_array` name what they write (a rank-2 vs
  a rank-1 section) the same way `header_get`'s own name says what it looks
  up. `magic` — R3 snake_case constant, the same lowercase-not-ALL_CAPS
  shelf `int_max`/`http`'s `max_header_bytes` sit on.

  **The one judgment call recorded here, not purely a naming matter**: the
  dream listing (`docs/classifier-app-design.md` section 1.2) spells the
  per-tensor writer/loader `write_tensor`/`load` with no dtype suffix,
  generic over whatever `Tensor[F32]` the caller passes. That genericity is
  not expressible — `Tensor[T]` with `T` a generic type parameter is
  refused (`'T' is not a storage format`, probed directly: the dtype
  bracket is checked against a fixed enum before generic substitution
  runs). So `save_tensor`/`load_tensor` are the F32
  pair `Classifier` actually uses, and `_f64`/`_f16`/`_bf16` are three more
  complete, concrete copies, not instantiations of one generic — a LANGUAGE
  GAP filed for the compiler backlog (see `model.velo`'s own module
  docstring, DELTA D-M7, for the full argument and the probed diagnostics).
  Naming-wise this is the ordinary `_f16`/`_bf16`-suffix convention every
  other dtype-keyed name in this codebase already uses (`tensor_f16_
  narrowing_2d`, `array_f16_bf16_round_trip` in the test corpus) rather than
  a new one.

- **R39 — the `datasets` module + `DataError`/`Table`/`read_delimited`/
  `column`/`tokenize`/`Vocab`/`fit_vocab`/`Labels`/`encode_labels`/
  `label_column`/`Split`/`train_test_split`/`copy_row` (gitea #122,
  classifier epic slice C14 — `docs/classifier-app-design.md`'s G12)**
  *(SHIPPED)*: the same three rules R33/R34/R42 already applied to `http`
  and `model`, applied again to a new module — every one of these names is
  the dream listing's OWN choice (`docs/classifier-app-design.md` section
  1.1), unchanged. `datasets` — R9, lowercase, plural because the module's
  whole subject is corpora rather than one artefact (contrast singular
  `model`, one trained classifier). `DataError`/`Table`/`Vocab`/`Labels`/
  `Split` — R2 CapWords struct names, `*Error` the established checked-error
  suffix (`JsonError`, `HttpError`, `ModelError`). `read_delimited`/
  `column`/`tokenize`/`fit_vocab`/`encode_labels`/`label_column`/
  `train_test_split`/`copy_row` — R3 snake_case verbs, each naming exactly
  the one thing it does (`fit_vocab` mirrors the scikit-learn `fit`/
  `transform` split the dream's own `Vocab.transform` method half already
  uses, a naming choice this module inherits rather than invents).

  No new judgment call: unlike `model`'s R42 (which recorded a real
  signature widening as the naming-adjacent finding), every gap this slice
  found is a either a body-level rewrite that leaves the PUBLIC surface
  untouched (D-DS1's `! DataError | IoError` widening on `read_delimited`
  mirrors `model.velo`'s own D-M5 exactly, so it sets no new precedent) or
  a spelling correction with no design freedom (D-DS2: the dream's
  `is_alnum()` is simply not the method's real name, `isalnum()` is —
  see `datasets.velo`'s own module docstring for both deltas and the
  probed diagnostics, and for the pre-existing cross-module import gap
  (D-DS4) found while writing this slice's own tests).

- **R40 — `mean()` and the `axis=` keyword (gitea #118, classifier epic
  slice C5 — `docs/classifier-app-design.md`'s G8)** *(SHIPPED)*: `mean` is
  R3 snake_case naming exactly what it computes, the same tensor-method
  namespace `sum`/`relu`/`matmul` already occupy (methods reserve nothing —
  the T4 review's own lesson, restated in `check_tensor_kernel`'s doc). The
  judgment call is the ARGUMENT, not the name: `sum`/`mean`'s axis form
  takes a KEYWORD (`axis=`), not a second positional — `print(..., file=f)`
  is the one precedent in the language for a special-form builtin taking a
  keyword beside its ordinary arguments, and this is the second. `axis` is
  R6 lowercase, one word — the numpy/dream-listing spelling
  (`docs/classifier-app-design.md`'s own `sum(axis=0)`) rather than a
  Velo-invented synonym — inheriting an established name over minting one is
  the same choice R33/R34/R42/R39 record for `http`'s and `datasets`'
  fields. No struct, no module: the whole surface is two method names and
  one keyword on two of them.

## Rename slices (queued work)

- **N1** (R1) — **SHIPPED 2026-08-18**: `True`/`False` — TWO keyword tables (`lexer.c` AND the
  velo-written `apps-velo/veloscan.velo`, pinned token-for-token by the
  `velofmt_lexer_parity` gate), BOTH backends' bool RENDERING (native.c,
  cgobj.h), the corpus/stdlib/apps/bench/docs sweep (~353 occurrences,
  ~36 files), every expected-output row that prints a bool (system rows,
  assert_output cases, parity goldens), and the "did you mean" parse
  hints. `docs/lang/README.md`'s old "booleans are `true`/`false`" sentence
  reverses.
- **N2** (R2) — **SHIPPED 2026-08-18**: lowercase container annotations
  are checker errors with the rename hint; diagnostics render CapWords;
  corpus (620 sites), C-test strings, runner rows and live docs swept
  (backlog history left as written). The reserved list still holds the
  lowercase names — a user struct named `list` stays rejected.
- **N3** (R7/I6) — **CLOSED 2026-08-18 as a disposition** (see R7);
  **N3b** (I14) — **SHIPPED 2026-08-18**: `method_is_dunder` repaired
  (three phantoms out, `__getitem__`/`__contains__` in), pinned in both
  directions — a live `__contains__` refuses `set_priority` (it runs in
  the consumer's task; previously this LEAKED), and a method merely
  named `__in__` is ordinary (previously falsely restricted).
- **N4** — **SHIPPED 2026-08-18, THE FREEZE IS IN EFFECT**: the
  normative "Naming rules (FROZEN)" brief in `docs/lang/README.md`
  (rules in brief, enforcement detail stays HERE), the velo-reviewer
  checklist row (item 17 — new names must conform; renaming EXISTING
  surface needs "absolutely necessary"), the stale `__iter__`-"not
  wired" README line fixed, and backlog #75 closed.

- **R43 — the `tls` module + `sock_fd` + the `velo_tls_*` shim (gitea #126,
  classifier epic slice C15 — `docs/classifier-app-design.md`'s G16)**
  *(SHIPPED)*: no new pattern anywhere, but four choices are worth recording
  because each had a tempting alternative.
  - `tls` — R9, lowercase single word, the same shelf as `json`/`http`/`math`.
    Not `ssl`: the protocol has been TLS since 1999, and the module binds a
    shim that could sit on a different library tomorrow (gitea #129), so
    naming it after today's implementation would be the one name guaranteed
    to age.
  - `TlsContext` / `TlsConn` — R2 CapWords, keeping the `Tls` prefix even
    though `tls.Context` would read well under module namespaces, because
    `docs/classifier-app-design.md` §1.3's dream listing imports them
    unqualified and C17 is meant to compile that listing. `Step` takes the
    opposite choice and stays bare: it is only ever read as `Step.DONE`, so
    a prefix would stutter. Its members are R4 ALL_CAPS enum members.
  - `sock_fd` — **RETIRED in C16 (gitea #127), see R44.** It was R3 snake_case
    in the bare-builtin `sock_read`/`sock_write`/`sock_send`/`sock_recv` family;
    the name is now unbound.
  - `close_context` / `close_conn`, NOT `close` — the bare name is the
    BUILTIN that closes a `Socket` or a `File`, and importing a module task
    over it shadows the builtin for the whole importing file. Measured, not
    predicted: the first program to use this module failed to compile with
    *"argument 'c' of 'close' expects TlsConn, got Socket"* on an ordinary
    `close(sock)`. A session and its socket are closed in that order, so both
    names have to be reachable in one scope. (This is a deliberate departure
    from the dream listing's `from tls import close as tls_close`: renaming
    at every import site is the same fix paid for repeatedly.)
  - C side: `velo_tls_*` host symbols in `include/velo/tls.h`, the
    `velo_os_random_u64` (`velo/csprng.h`) spelling for a velo-owned C
    primitive a stdlib module binds by `@extern`; `velo_tls_step_t` +
    `VELO_TLS_*` for the enum, the project's standard type/enumerator pair.
    The codegen helpers follow their own families: `velo_cgstr_from_u8_array`
    beside `velo_cgstr_from_char` in `cgarray.h` (`velo_cg_sock_fd` was in
    `cgsock.h` and went with the builtin).

- **R44 — the `tls` module's PARKING operations (gitea #127, classifier epic
  slice C16 — `docs/classifier-app-design.md`'s G17)** *(SHIPPED)*: five new
  velo names, one retirement, and two new C families.
  - `accept_tls` / `connect_tls` / `handshake_tls` / `read_tls` / `write_tls` —
    R3 snake_case, and the `_tls` SUFFIX is load-bearing twice over rather than
    decoration. (a) A bare `read`/`write`/`accept` is a BUILTIN, and importing a
    module task over one shadows it for the whole importing file — measured in
    C15 with `close_conn`, whose own entry records the same lesson. (b) The C
    backend's three recursive "does this subtree park" walkers take a bare AST
    node with no module id, so they cannot resolve a declaration and must
    recognise a call by NAME; a suffix no builtin carries is what makes that
    test safe. This is a NAMED DEPARTURE from
    `docs/classifier-app-design.md` §1.3's listing, which says `read`/`write`.
  - `TlsError` — R2 CapWords, a real `error struct` declared BY the module (not
    an ambient builtin error), with `msg`/`detail` both `str`, exactly as §1.3's
    listing has it.
  - `sock_fd` — **RETIRED.** The ruling is that the `Socket`'s fd stays hidden,
    so the name is unbound rather than merely unused: the operations that need a
    descriptor read it inside C. Retiring surface needs the "absolutely
    necessary" bar (reviewer item 17) and this is it — an exposed fd cannot be
    hidden again later, while opening it again later is additive.
  - C side: `velo_tlslang_*` in `include/velo/lang/tlslang.h` — the
    `velo_bitlang_*` / `velo_pathlang_*` / `velo_velolang_*` family for "a
    stdlib module's natives at velo's own boundary types", and named after the
    module exactly as those are. `velo_cg_tls_*` in
    `include/velo/lang/cgtls.h` — the `velo_cg_sock_*` family in `cgsock.h`,
    one header per runtime area. `velo_tls_conn_fd` joins the shim's own
    `velo_tls_*` in `velo/tls.h`, because the fd is the shim's to know.
  - `VELO_OP_TLS_STEP` and `velo_nat_park_t` / `VELO_NAT_PARK_*` — the
    project's standard opcode and type/enumerator spellings. `park` for the
    registry column, not `is_async` or `blocking`: it names what the row DOES
    to the calling task, which is the one thing both backends key on.

- **R45 — `http.read_request_tls`/`http.write_response_tls` (gitea #128,
  classifier epic slice C17 — `docs/classifier-app-design.md`'s G18)**
  *(SHIPPED)*: no new pattern, two departures worth recording.
  - `read_request_tls` / `write_response_tls` — R3 snake_case, the SAME
    `_tls` suffix R44 records, kept even though `http` has no bare `read`/
    `write` of its own to shadow: consistency with the `tls` module's own
    parking ops (which these two sit directly on top of) is the reason here,
    not a second shadow risk.
  - §1.3's dream listing's `from tls import close as tls_close` has no
    `close` to import at all: R43/R44 already retired that name in favour of
    `close_conn`/`close_context`, so the listing is read with that substitution
    (`from tls import close_conn`) rather than as a live gap — `import X as
    Y` and `from M import x as y` are BOTH supported by the loader (checked
    directly against `parse_import`), so this is a NAME that does not exist,
    never a missing aliasing mechanism.
  - DEC-C17-1 (`docs/classifier-app-design.md`): neither task takes a
    `handshake_tls` call from its caller — each drives it internally,
    idempotently, before its own first `read_tls`/`write_tls`. Not a naming
    choice by itself, but it is why §1.5's `handle` needs no additional name
    (a `handshake_tls` call) beyond what `read_request_tls` already gives it.
  - `tls.last_error_is_peer_close` / `velo_tls_last_error_is_peer_close`
    (added by C17's review, the 400-mapping finding) — R3 snake_case, and a
    bare predicate under R7, spelled SUBJECT-FIRST (`last_error_is_...`)
    rather than as `is_peer_closed`, the same choice `targets_has` makes
    over `is_target`: the subject is the LAST ERROR, which is also what the
    row it is read beside is about (`error_string`), so the two read as one
    family.
    Not `peer_closed()` (which reads as an event that happened, not as a
    property of the failure in hand) and not `last_error_class()` returning
    a code — there is one distinction any caller can act on, and an enum
    would be a vocabulary to keep in step across two files for no second
    member. C side: the `velo_tls_*` host-symbol family R43 records.

- **R46 — `argparse`'s `Kind.FLOAT` / `opt_float` / `Args.get_float` /
  `_to_float` (gitea #109, classifier epic slice C18)** *(SHIPPED)*: a
  genuine STDLIB gap found writing `examples/classifier_train.velo`, which
  needs a `--lr` (learning rate) option -- a float, and `argparse.velo` had
  no float option kind at all (`FLAG`/`INT`/`STR` only). Fixed at the root,
  in the module that owns option kinds, mirroring `opt_int`/`get_int`/
  `_to_int` exactly: `FLOAT` — R4 ALL_CAPS enum member, the same shelf as
  `FLAG`/`INT`/`STR`. `opt_float` — R3 snake_case, the `opt_` prefix
  `opt_int`/`opt_str` already established for "a spec maker for an option
  that carries a value" (as opposed to `flag`, which carries none).
  `Args.get_float` — R3 snake_case method, the `get_` prefix `get_int`/
  `get_str` already established. `_to_float` — leading-`_` module-private
  (naming.md's own #27), the `_to_int` shelf for "parse this option's raw
  text, or fail naming the option". No new pattern; every name slots into
  a shelf this module already had three members of.

- **R47 — `model.init_model` (gitea #109, classifier epic slice C18)**
  *(SHIPPED)*: another genuine STDLIB gap the same slice found --
  `docs/classifier-app-design.md`'s dream listing calls `init_model(vocab,
  d, hidden, seed)` to build a freshly initialised `Classifier`, and no
  such constructor existed in `model.velo` (the module that already owns
  `Classifier`/`save`/`load`). `init_model` -- R3 snake_case, an ordinary
  verb-first task name, the same shelf `save`/`load` (R42) already sit on;
  no `make`/`new`/`create` prefix, because `model.velo`'s own established
  names (`save`, `load`) are already bare verbs and a constructor reads no
  differently under this module's own precedent. Seeded and deterministic
  on both backends (the same `random.velo` SplitMix64 every other seeded
  helper in this epic already uses), so the exact-transcript pin
  (DEC-CLS-6) covers the model's INITIAL weights too, not only the split.

- **R48 — `datasets.vocab_from_terms` (gitea #179)** *(SHIPPED)*: closing
  `model.velo`'s own D-M1 residue needed a way to rebuild a `datasets.Vocab`
  from the ordered term list a `.vtm` file's `load` reads back, with no
  corpus to `fit_vocab` from. `vocab_from_terms` -- R3 snake_case, the
  `_from_` infix reading exactly as it does everywhere else in this
  codebase ("construct FROM this other shape"), the same pattern
  `Vocab`'s own sibling constructor `fit_vocab` sits beside (`fit_` for
  "derive by counting a corpus", `_from_terms` for "trust an already-
  ordered list verbatim") -- no `make`/`new`/`create` prefix, matching
  `fit_vocab`'s own bare-verb shelf. Lives in `datasets.velo` (the module
  that owns `Vocab`), not `model.velo`, so `Classifier`'s own hand-built
  test fixtures (`examples/model_roundtrip.velo`, the `model_round_trip*`
  codegen-parity cases) can build a `Vocab` without a corpus either.

- **R49 — `argparse` v2: `parser`, bare option names, optional trailing
  `short` (gitea #187, DEC-CLS-7)** *(SHIPPED)*: the classifier epic's own
  dogfooding (D-CT1/D-CS1, both examples' headers) found the SAME three
  ergonomic complaints against `argparse`'s original, fully-dashed surface
  often enough that the user ruled a hybrid: keep the DESIGN (typed
  defaults, `Args` getter methods, `rest()`, a declarative `List[Spec]`, a
  pure `parse`) and take three call-site wins from the "dream" listing.
  `parser` -- R3 snake_case, replacing `make` (RETIRED, not aliased: R9's
  module-task naming has no room for two names doing the same thing, and an
  alias would leave the very half-migrated state DEC-CLS-7 is designed to
  make loud). Bare NAMES -- `opt_int("seed", 7, "help")`, never
  `opt_int("-s", "--seed", 7, "help")` -- because the two leading dashes
  were pure ceremony: every caller respelled the same option twice (once as
  a bare concept, once as its CLI form), and `Spec.long`/`Spec.short` now
  hold the bare text with the dashes added by the library itself at both
  `parse`'s match time (`_find_spec`) and `format_help`'s display time
  (`_spec_label`) -- ONE dashing rule, so the two can never disagree and the
  RENDERED help text is unaffected (still `-v, --verbose`). `short` as an
  OPTIONAL TRAILING parameter -- R3's own default-parameter-value shape,
  the `greeting: str = "Hello"` idiom `examples/default_args.velo` already
  established -- rather than a leading positional that was `""` at nearly
  every call site in the tree (grep `argparse` before this slice: every
  `flag`/`opt_*` call opened with `"-x", "--long", ...` or `"", "--long",
  ...`). A NAME STILL SPELLED WITH ITS PRE-#187 LEADING DASH is a run-time
  `ArgError` from `parse` (not `parser`, which -- like `make` before it --
  does no checking at all; see `Spec`'s own docstring) -- a half-migrated
  caller fails loudly the first time its spec list is exercised, rather
  than silently declaring an option `_find_spec` can never match (it would
  add a SECOND leading `--`/`-`). No new pattern beyond what R46's `FLOAT`
  slice already established for this module: every changed name slots into
  a shelf `argparse.velo` already had.

- **R50 — `isolate`, lowercase, kwarg-only, contextual, inside `Domain(...)`
  only (gitea #134, CF-S2)** *(SHIPPED)*: the contained-fault epic's
  containment mode is spelled as a KEYWORD ARGUMENT in the Domain header —
  `with Domain(isolate=True) as d:` / `with Domain(50ms, isolate=True) as
  d:` — following R14's device-tag precedent (a kwarg beats a bare word or
  a leading positional for the same reason: self-describing at the use
  site, and admits a second optional argument without reordering the
  first). `isolate` is recognised ONLY at that one grammar position
  (`parse_with`, right after Domain's optional deadline expression) — the
  same soft-keyword shape `priority` already has in a `spawn ... inside d
  priority <expr>` clause: no lexer row, so `isolate` stays an ordinary
  identifier everywhere else (a variable, a field, a task parameter). The
  VALUE is a checked LITERAL (`True`/`False`), not a runtime expression
  (DEC-CF-2) — the parser accepts any expression there so a non-literal is
  a TYPE-CHECK diagnostic ("Domain's 'isolate' takes a literal True or
  False"), not a parse error, mirroring `meta.c`'s `check_kwarg`
  bool-attribute arm. Enforcement: parser (the contextual recognition) +
  checker (the literal rule). Runtime C names follow
  `velo_nursery_failed`'s spelling: `velo_nursery_set_isolate`, the
  `isolate` and `contained_faults` fields (`include/velo/nursery.h`).

- **R51 — `serve_ready`/`_serve_loop`/`ready` (gitea #241, the readiness-
  signal slice)** *(SHIPPED)*: `serve_ready` — R3 snake_case, following
  R41's `serve` shelf exactly (a verb naming the accept loop) with a
  trailing noun disambiguating it from `serve` itself, the same
  `<verb>_<qualifier>` shape `read_request_tls`/`write_response_tls` (R45)
  already established for this module's OWN sibling-entry-point pattern —
  a second entry point differing in ONE respect (here: a readiness signal;
  there: transport) gets the qualifier appended, not a wholly new verb.
  `ready` — R9 lowercase single word, the parameter/local name for the
  `Chan[int]` a caller supplies or `serve`/`serve_ready` themselves bind,
  matching `docs/loopback-tests.md`'s own canonical shape (`ready: Chan[int]
  = Chan()`) verbatim — the SAME name a test-owned server/client pair in
  that doc already uses, so a reader who has seen one loopback case
  recognises this module's version on sight. `_serve_loop` — R3 snake_case
  + the leading-`_` module-private convention (naming.md #27, R41's
  `_handle_conn` precedent): the ONE accept loop `serve` and `serve_ready`
  both `spawn`, taking an already-`listen()`-bound `listener: Socket` — not
  called directly, and not sync-called by its two callers either (a real
  native-lowering constraint, not a style choice: see `_serve_loop`'s own
  docstring and gitea #248, filed by this slice). No new grammar or
  decorator; a rename-only entry plus one new task/parameter pair on an
  existing shelf.

Every rename slice follows the standing flow, sweeps `bench/` and
`apps-velo/` too, and updates velofmt's corpus fixtures in the same
commit.

- **R52 — `timeout` on `sock_read`, and `read_timeout` on `http.velo`'s
  reads/server driver (gitea #193, the timed-sock_read slice)**
  *(SHIPPED)*: `sock_read(s, max, timeout=<duration>)` — a KEYWORD
  argument, contextual in the sense R14/R50 established (self-describing
  at the use site, admits a second argument with no reordering), but with
  a mechanical wrinkle those two never hit: `timeout` is not a fresh word
  — it is ALREADY a hard-reserved token (`VELO_TOK_KW_TIMEOUT`, the
  `select … timeout <dur>:` arm, which predates this slice), so it could
  not be recognised the R14/R50 way (never adding a word to the keyword
  table at all). `parse_call_arg` — the ONE general call-argument parser,
  not a bespoke grammar rule like `with Domain(...)`'s — was widened to
  accept `VELO_TOK_KW_TIMEOUT` immediately followed by `=` as a kwarg
  name too, alongside the ordinary `VELO_TOK_IDENT` case; no ambiguity
  with `select`'s own arm (that spot never has `=` right after `timeout`)
  and no regression (a bare `timeout` was already a parse error
  everywhere outside that one position). `sock_write` did not take the
  keyword at the time this rule shipped — it was synchronous and had
  nothing to park a deadline on, so it was refused by the plain arg-count
  check rather than needing a dedicated diagnostic. **SUPERSEDED for
  `sock_write` by R58 below (gitea #306)**: once `sock_write` gained a
  parking, 3-argument form, it took the SAME `timeout=<duration>` keyword
  `sock_read` already had, by the identical `parse_call_arg`/checker
  mechanism — see R58 for what changed and why nothing about THIS rule's
  own mechanism needed to move. `read_timeout` — R3 snake_case, the parameter
  name `http.read_request`/`read_request_tls`/`_handle_conn`/`_serve_loop`
  carry and `http.serve`/`serve_ready` default (to `default_read_timeout_
  ms`, R9 lowercase-words `const`): a DIFFERENT spelling from the bare
  `timeout` keyword by design, the same way a policy PARAMETER threading
  a language primitive through a module is conventionally named for what
  it configures (`read_timeout` reads as "the bound on reading", where a
  bare `timeout` at this level would leave "timeout of WHAT" to context
  the module's own multiple parking operations do not all share). No new
  grammar beyond the one `parse_call_arg` widening; enforcement: parser
  (the token-widening) + checker (the duration-type rule, mirroring
  `sleep`/`with Domain(...)`/`select … timeout`'s existing three).

- **R53 — `keep_alive` on `http.serialize_response` (gitea #195, HTTP/1.1
  keep-alive)** *(SHIPPED)*: `serialize_response(r, keep_alive: bool =
  False) -> str` — R3 snake_case, a plain (never reserved) word reading as
  what it configures at the call site, the same "self-describing, no
  reordering" contextual shape R14/R50/R52 already establish for a
  keyword-style parameter, though this one needed no grammar change at
  all: `bool` is an ordinary type, so no new token was involved, only an
  ordinary defaulted parameter. `False` (`Connection: close`) is the
  default so every PRE-#195 caller of `serialize_response(r)` keeps its
  exact wire bytes; `_write_response_conn` (module-private, `_handle_conn`
  gitea #195's own sibling of `write_response`) is the one caller that
  ever passes `True`. No new PUBLIC task was added alongside it — see
  `docs/http-module-notes.md`'s DEC-195-3 for why a general "read another
  request off this open connection" sibling (a `read_request_conn`-shaped
  name this slice's own task description asked to consider) is not
  buildable under the existing gitea #110 Socket-move rule, and stays
  unnamed rather than added as a stub. A FENCE-LIFT FINDING, not a naming
  one, rode along: adding this parameter broke two PRE-EXISTING, unrelated
  native pins that reach `serialize_response` through a gitea #170/#155
  sync-forwarding chain (`write_response_tls` forwards `resp` to
  `serialize_response(resp)`) — an omitted default on a forwarded argument
  declines that carve-out BY NAME (`node_uses_binding_beyond_reads`'s own
  doc comment, codegen.c), so both of this module's internal
  `serialize_response(r)` callers were made to pass `keep_alive` EXPLICITLY
  (`serialize_response(r, False)`) rather than rely on the default —
  measured directly with `--why-not-native` before and after.

- **R54 — chunked transfer encoding (gitea #196)** *(SHIPPED;
  **SUPERSEDED for the `Response` fields `chunked`/`chunks` by R180**
  (naming-rulings.md): the body is one `Body` sum)*:
  `_parse_chunked_body`/`_ChunkedBody` — R3 snake_case + the leading-`_`
  module-private convention (naming.md #27), `_parse_prefix`'s own
  `_ParsedPrefix` shelf: a private BODY-DECODING task and its result
  struct, named the same way (`_parse_<thing>` / `_<Thing>`) as the
  sibling it sits beside rather than a new verb. `_max_chunk_line_bytes` —
  R9 lowercase-words `const`, matching `max_header_bytes`/`max_body_
  bytes`'s own spelling (module-private per its leading `_`, since it is
  reached only from `_parse_chunked_body`, unlike the two PUBLIC size
  constants it sits beside). `_hex_digit`/`_parse_hex_nonneg_int` —
  `json.velo`'s own `_hex_digit` name re-declared here (a leading-`_` name
  is module-private, so it cannot be imported cross-module; each module
  keeps its own copy) and `_parse_nonneg_int`'s own hex-radix sibling,
  same `_parse_<what>` shape. `response_stream` — R3 snake_case, the
  `response`/`response_json`/`response_error` shelf's fourth member: a
  verb naming what it builds (matching that shelf exactly) with the
  qualifier (`stream`) distinguishing it the same way R51's
  `serve_ready` qualifies `serve`. `Response.chunked`/`Response.chunks` —
  R9 lowercase-words struct fields, `chunked` a bare adjective (matching
  `Param.keyword_only`'s own bare-adjective precedent, R31, over an
  `is_`/`has_` form — R5's predicate prefix rule is for `@` ATTRIBUTES,
  not general struct fields, and this codebase already has both shapes
  live) and `chunks` its plural companion, the ordinary `<name>`/`<name>s`
  pairing a flag and the collection it gates read naturally at a call
  site (`r.chunked` / `for piece in r.chunks`). `write_response_chunked`/
  `write_chunk`/`write_chunk_end` — R3 snake_case, a `write_<what>` shelf
  matching `write_response`/`_write_response_conn`'s own existing verb,
  with `_chunked` qualifying the streamed ENTRY POINT (paralleling
  `response_stream`'s own qualifier) and `write_chunk`/`_end` the
  ordinary `<verb>_<qualifier>` pair (R14/R50/R52's contextual-suffix
  shape) distinguishing "write one piece" from "write the terminator" —
  considered and rejected: a `finish`-named sibling (the issue's own
  draft spelling) reads well in isolation but drops the `write_` prefix
  the rest of this trio shares, so a reader scanning the module's task
  list would not group it with `write_chunk` by name alone; `write_chunk_
  end` keeps the whole trio alphabetically and visually adjacent. A
  `ChunkedWriter`-class value (the issue's other draft spelling) was
  considered and rejected on ARCHITECTURE grounds, not naming — see
  `docs/http-module-notes.md`'s "A FREE-TASK API, NOT STRUCT METHODS"
  section, which this slice's writer follows rather than reopens.
  `_chunk_frame` — R3 snake_case + module-private, the one shared
  framing helper both `write_chunk` and `serialize_response`'s `chunked`
  branch call, named for what it renders (`<hex-size>\r\n<bytes>\r\n`, ONE
  chunk's frame) rather than a verb, matching `_check_header_safe`'s own
  descriptive (non-verb) private-helper naming on this shelf.
- **R55 — routing layer (gitea #194)** *(SHIPPED)*: `Router`/`Route` —
  R2 CapWords struct names, the noun for the table-as-a-`Handler` and the
  noun for one of its rows (matching `Request`/`Response`/`Header`'s own
  bare-noun shelf; `Route` over `RouteEntry`/`RouteRow` because the module
  names its records by what they ARE, not by their container role).
  `router()` — R3 snake_case, the module's constructor-as-free-task shape
  (`response()`/`response_json()` mint a `Response` the same way: a bare
  noun-verb naming what it builds). `route(mut r, method, path, h)` — R3
  snake_case free task on the `response_set_header(mut r, ...)` shelf
  (this module's "A FREE-TASK API, NOT STRUCT METHODS" convention, not a
  `Router.add` method): the verb form of the row it appends, so a table
  reads `route(r, "GET", "/", Hello())`. `Router.routes` / `Route.method`
  / `Route.path` / `Route.h` — lowercase-words struct fields (no R-rule
  covers a FIELD's spelling; lowercase by the module's own convention,
  precedent R54's `Response.chunked`/`chunks`); `h` is the
  SAME one-letter name every `serve`/`serve_ready`/`_handle_conn`
  signature in the module already gives a `Handler` parameter, kept
  rather than expanded to `handler` so a row and a signature spell the
  slot identically. Considered and rejected: `Router.add`/`.get`/`.post`
  per-verb methods (a second API shape in a module that has none, and a
  verb list the router would have to be extended for), and `Route` as a
  tuple (a struct field named `h` survives a call site; a tuple index
  does not).
- **R56 — ephemeral ports (gitea #240)** *(SHIPPED)*: `sock_port(s: Socket)
  -> int` — R3 snake_case on the `sock_*` shelf (`sock_send`/`sock_recv`/
  `sock_read`/`sock_write`, the ONLY prefixed members of the free-function
  I/O family, I3), a bare noun after the prefix naming what it RETURNS
  (the local port) the way `sock_read` names what it does; considered and
  rejected: `sock_local_port` (docs/loopback-tests.md's own sketch — the
  qualifier buys nothing, there is no `sock_remote_port` to tell it
  from, and the shelf's other members are one word after the prefix),
  `local_port`/`bound_port` (dropping the prefix would make it the family's
  only bare accessor beside `connect`/`listen`/`accept`, which are verbs),
  and a `Socket.port` method (the I/O family has no methods, I3). The
  runtime seam `velo_ipc_local_port` is the first pure ACCESSOR in
  `include/velo/ipc.h` (every other row there is a verb); it names what it
  returns, the way `velo_clock_now_ns` and `velo_scheduler_arena` do.
- **R57 — half-close (gitea #255)** *(SHIPPED)*: `sock_shutdown_write(s:
  Socket) -> int` — R3 snake_case on the `sock_*` shelf, a verb (what it
  DOES to `s`) rather than R56's noun shape, matching `sock_send`/
  `sock_read`/`sock_write` (verbs) over `sock_port` (the shelf's one
  accessor). Spelled after the POSIX call it wraps (`shutdown(fd,
  SHUT_WR)`) rather than a shorter `sock_close_write`/`sock_half_close`:
  "shutdown" is the name a reader who already knows sockets recognizes,
  and "write" (not "send", which this shelf otherwise prefers,
  `sock_send`/`sock_write`'s own split already keying `send` to the FRAMED
  pair and `write` to the RAW pair) matches its sibling `sock_write`
  exactly, naming the SAME direction the same way. Considered and
  rejected: `sock_close_write` (longer, and "close" overstates it -- the
  read side stays open, which "shutdown" already implies to anyone who
  knows the syscall); `sock_half_close` (names the general concept, not
  which HALF -- `_write` is the information a caller actually needs).

- **R58 — `timeout` on `sock_write`, and `write_timeout` on `http.velo`'s
  writes/server driver (gitea #306, the timed-sock_write slice)**
  *(SHIPPED)*: `sock_write(s, data, timeout=<duration>) -> int ! IoError`
  -- the SAME keyword, on the SAME `parse_call_arg`/checker mechanism
  R52 already built for `sock_read`, extended rather than duplicated: the
  parser's `VELO_TOK_KW_TIMEOUT` widening needed no change (it was never
  specific to which builtin follows), and typecheck.c's shared sock_read/
  sock_write arm grew ONE more admitted item count (3, not just 2) and
  the SAME duration-type check on it, rather than a second copy of
  either. Only the C-backend/VM MECHANISM is new: `sock_write` had never
  parked before this slice (R52's own text explained why -- "synchronous,
  nothing to park a deadline on"), so the 3-argument, timed form is a
  dedicated opcode (VM `VELO_OP_SOCK_WRITE`; C backend `emit_async_
  socket_write_park_into`), while the plain 2-argument form is UNCHANGED
  -- still the ordinary synchronous `CALL_NATIVE` row, never touching the
  new machinery. `write_timeout` -- R3 snake_case, the parameter name
  `http.write_response`/`_write_response_conn`/`write_chunk`/`write_
  chunk_end`/`write_response_chunked`/`_handle_conn`/`_serve_loop` carry
  and `http.serve`/`serve_ready` default (to `default_write_timeout_ms`,
  R9 lowercase-words `const`) -- the write twin of `read_timeout`, named
  for what it configures the same way, and DIFFERENT enough from the bare
  `timeout` keyword for the identical reason R52 gives. No new grammar;
  enforcement unchanged from R52's own (parser + checker), since this
  rule reuses both rather than adding a third copy.

- **R59 — `max_request_target_bytes` (gitea #308, the precise-status-codes
  slice)** *(SHIPPED)*: a new public `http.velo` `const`, no new pattern
  -- R33's own rule for `max_header_bytes`/`max_body_bytes` applied again:
  R3 snake_case, the same lowercase-not-ALL_CAPS `int_max`/`float_max`
  shelf, named for the exact thing it bounds. "request-target" (not
  `max_path_bytes`/`max_uri_bytes`) is the RFC's own term for the token
  (RFC 9112 §3.2 -- it may be a path, an absolute-form URI, an
  authority-form, or `*`; `http.velo` never splits it from a query string
  either, so "path" alone would undersell what the bound actually
  covers). The private helper `_http_version_well_formed` needs no entry
  here -- a leading `_` is module-private (ENFORCED privacy, gitea #27,
  not the freeze's public-surface rule), the same posture every other
  `http.velo` private (`_parse_headers`, `_content_length`, …) already
  takes.

- **`connect(..., timeout=<duration>)` (gitea #922)** — the `timeout` keyword of
  R52/R58/R60 on the fourth socket park, bounding the whole call; 1508 on expiry.
  `debug.connect_blocking(host, port)`: `connect` plus the qualifier saying what
  sets it apart, for a shell handler that cannot park.
- **R60 — `accept(s, timeout=<duration>)`, and `stop`/`drain_timeout` on
  `http.velo`'s `serve`/`serve_ready` (gitea #307, the graceful-stop
  slice)** *(SHIPPED)*: `timeout` on `accept` is the SAME keyword, on the
  SAME `parse_call_arg`/checker mechanism R52/R58 already built for
  `sock_read`/`sock_write` -- extended, not duplicated, a third time: the
  parser needed no change at all (R52's `VELO_TOK_KW_TIMEOUT` widening was
  never specific to which builtin follows), and typecheck.c's accept arm
  grew the identical optional-kwarg/duration-type shape sock_read/
  sock_write's own arm already carries. Only the C-backend/VM MECHANISM is
  new, mirroring R58's own split: `accept(s)` (1 argument, UNCHANGED --
  still infallible, a genuine accept(2) failure still faults) stays the
  ordinary untimed opcode; `accept(s, timeout=...)` (2 arguments) is a
  dedicated timed park on both backends, returning `Socket ! IoError`
  where the deadline expiring is the ONLY catchable value (a new reserved
  code, `VELO_ERROR_SOCKET_ACCEPT_TIMEOUT`, types.h) -- a real accept(2)
  failure is UNCHANGED either way, so this widens accept's SHAPE without
  touching its infallible callers (superseded by #2028). `stop` -- R9 lowercase
  single word, the parameter/local name for the `Chan[int]` a caller
  supplies (or `serve`/`serve_ready` themselves bind to a private one
  nobody sends on, `stop: Chan[int] = Chan()`) to ask the accept loop to
  stop gracefully -- matches `ready`'s own R51 precedent exactly (a bare
  noun naming the ONE channel this module's readiness/stop signals both
  use, read at a call site the same way either shelf already does:
  `serve_ready(..., ready)` / `serve(..., stop=my_stop)`). Considered and
  rejected: `shutdown` (this module's own `sock_shutdown_write`, R57,
  already uses "shutdown" for a DIFFERENT, half-duplex socket operation --
  reusing the word for "ask the whole server to stop" one shelf over would
  read as the wrong kind of stop) and `cancel` (the language's own `cancel
  d` verb means something narrower and more immediate -- HTTP's graceful
  stop deliberately does NOT cancel in-flight work by default, only after
  `drain_timeout`, so naming the parameter after the verb that skips the
  drain entirely would mislead). `drain_timeout` -- R3 snake_case,
  UNSUFFIXED to match `read_timeout`/`write_timeout`'s own un-suffixed
  shape on this exact parameter shelf (R52/R58) exactly, not R33's `_ms`
  convention (review Should-fix: a first draft spelled it
  `drain_timeout_ms`, which is the DEFAULT CONST's own shape, not the
  PARAMETER's -- the two siblings it sits beside carry no unit suffix,
  only their `default_*_ms` consts do), qualified by what it bounds (the
  DRAIN window after `stop`, not a per-call I/O deadline like its two
  siblings) rather than by direction; defaults to the new public
  `default_drain_timeout_ms` const, the same `default_<name>_ms` shelf
  `default_read_timeout_ms`/`default_write_timeout_ms` already populate
  (R33) -- the CONST keeps the unit suffix even though the parameter does
  not, exactly as `read_timeout`/`default_read_timeout_ms` already pair.
  `_accept_poll_interval_ms` (the private `const` governing how often the
  accept loop wakes up to re-check `stop`) needs no entry here -- leading-
  `_` module-private, the same posture R59's own `_http_version_well_
  formed` takes. Mechanism note, not a naming point: the stop CHECK itself
  is `len(stop) > 0`, a non-blocking peek at the channel's queued-value
  count (the SAME primitive `native_http_serve_ready_signal` already pins
  via `len(ready) == 0`) -- an earlier draft spawned a one-shot watcher
  task and raced it against a timed `accept` via `select`, which review
  measured adding real per-accept latency (a `select` timeout arm genuinely
  parks for its duration); replaced before shipping, so no watcher name
  ever reached this shelf.
- **R61 — `Param.has_type`, `TaskDecl.has_body`/`is_generator`,
  `For`/`While.is_coop`, `Type.errors`/`qualifier`/`is_func`/`func_ret`, and
  the printer tasks `type_to_source`/`binop_to_source`/`unop_to_source`/
  `assignop_to_source`/`expr_to_source`/`stmt_to_source`/`block_to_source`/
  `params_to_source`/`task_to_source` (gitea #323 S2, the corpus-wide
  reflect/reify round-trip + the `ast` module's printer)** *(SHIPPED)*:
  eight new curated fields, each following `Param.mutable`'s own R28
  precedent exactly -- an additive, trailing field with a default, found
  live by running the round-trip sweep over the real corpus rather than
  designed up front, each closing one silent reflect/reify misreading:
  - `Param.has_type: bool = True` -- R2 lowercase field name on R23's
    `Param`, mirroring `TaskDecl.has_body`'s own "presence bit" shape
    below: a `self`/enum-method-receiver parameter has no type annotation
    at all (legal and common), which `type_ann` alone cannot tell apart
    from a real one; reify mints (and `reify_type` runs) only when
    `has_type = True`.
  - `TaskDecl.has_body: bool = True` -- R2 lowercase field name on R23's
    `TaskDecl`, same "presence bit" shape: a body-less `@extern`/`@native`
    task reflects `body: List[Stmt]` as empty, indistinguishable from an
    ordinary task with a genuinely empty body; reify mints a body only
    when `has_body = True` (the task's own decorator is never curated --
    see R-entry below and the module's own header doc -- so a
    `has_body = False` task is already a documented DECLINE elsewhere,
    not a round-trippable shape).
  - `TaskDecl.is_generator: bool = False` -- R2 lowercase field name on
    R23's `TaskDecl`, its own dedicated marker (`ast.h`'s `node->
    is_generator`), separate from `is_async`'s `node->flag`: a generator
    task's return annotation is rewritten to `List[T]` by the parser, but
    nothing else distinguished it from an ordinary task before this field
    existed, so reify always produced a non-generator task.
  - `For.is_coop: bool = False` / `While.is_coop: bool = False` -- R2
    lowercase field name, the SAME name reused on two existing structs
    (R23), the identical posture `Param.mutable`/`keyword_only`/etc. take
    on one struct: a `coop for`/`coop while` loop's marker lives in
    `node->flag`, never previously reflected at all, so reify always
    produced an ordinary, non-cooperative loop. **Naming-freeze note, not
    itself a naming question**: adding a field to `For`/`While` breaks
    every existing POSITIONAL `case While(...)`/`case For(...)` pattern in
    any macro matching on these structs -- `stdlib/autograd.velo` needed a
    trailing `_` added to its own pattern to keep compiling, and the
    identical breakage reaches any user `@macro` body matching on either
    struct positionally. Not a reason to withhold the field (the round-trip
    bug it fixes is real), but the kind of cost DEC-MACRO-4's "additive
    field" contract does not make free: additive to the STRUCT's
    *construction* arity, not to every *positional pattern* matching it.
  - `Type.errors: List[Type] = []`, `Type.qualifier: List[Type] = []`,
    `Type.is_func: bool = False`, `Type.func_ret: List[Type] = []` -- R2
    lowercase field names on R20's existing `Type`, following `Type.
    extents`'s own R29 precedent exactly (a 0-or-1-element `List[Type]` as
    the "optional child" idiom, never ambiguous with `args`). Each closes
    an identical class of misreading `reflect_type` had before these
    fields existed: a fallible return (`T ! E`), a dotted `module.Name`
    type, and a function type (`(T) -> R`) were each read as if they were a
    plain named type, producing a wrong value silently rather than failing
    loudly. `is_func`/`func_ret` are listed as one pair (like `has_default`/
    `is_vararg` in R31): `is_func` is the presence bit, `func_ret` the
    0-or-1-element payload, the same split `has_type`/`type_ann` already
    uses elsewhere on this module.
  - The printer tasks (`type_to_source`, `binop_to_source`, `unop_to_
    source`, `assignop_to_source`, `expr_to_source`, `stmt_to_source`,
    `block_to_source`, `params_to_source`, `task_to_source`) -- R3
    snake_case task names, the established `_to_source` suffix naming what
    each produces (a `str`) from what it takes (its own first parameter's
    type), no new pattern: the same shelf `json.parse`/`json_to_str`-shaped
    names already sit on elsewhere in the stdlib. No struct/module rename;
    `ast` already named the module (R23).
  - No new struct or module names anywhere in this slice -- R20/R23 already
    coined `Type`/`Param`/`TaskDecl`/`For`/`While`/`ast`; this widens only
    field sets and adds ordinary snake_case tasks to an existing module,
    per DEC-MACRO-4's additive-stability contract.
  - Enforcement: review only, same as R28/R29/R31 -- `api_documented`
    covers the stdlib docstrings; every new field's own default keeps it
    out of any positional-ARITY check (construction), though not out of
    the positional-PATTERN breakage `is_coop` calls out above.

- **R62 — `timeout` on `read_tls`/`write_tls`, and `tls.last_error_is_timeout`
  (gitea #253/#330; extended to `handshake_tls(c, timeout=<duration>)` by
  gitea #481 -- the same keyword on the third waiting TLS operation, no new
  name)** *(SHIPPED)*: `read_tls(c, max, timeout=<duration>)` /
  `write_tls(c, data, timeout=<duration>)` -- the SAME `timeout=<duration>`
  keyword R52/R58 already established, extended a THIRD time rather than
  duplicated, but over a materially different recognition path: `read_tls`/
  `write_tls` are ORDINARY DECLARED `@native` tasks (`tls.velo`), not ambient
  compiler builtins with no declaration at all the way `sock_read`/
  `sock_write`/`accept` are, so the untimed 2-argument form already
  type-checks through the generic declared-call machinery with no bespoke
  arm at all. `timeout` still cannot be a REAL parameter name (R52's own
  reason -- a hard-reserved token), so a timed, 3-argument call needs a
  bespoke typecheck.c/compiler.c arm exactly where `sock_read`'s own lives,
  but keyed on resolving the callee to the GENUINE native registry row
  (`sig_lookup` + the park kind, the checker's own twin of codegen's
  `tls_park_kind_of`) rather than on a bare builtin name with no declaration
  to tell a real call from a shadow.
  `tls.last_error_is_timeout` / `velo_tls_last_error_is_timeout` /
  `velo_tls_mark_timeout` (`velo/tls.h`) -- R3 snake_case, and `last_error_
  is_timeout` follows `last_error_is_peer_close`'s own R46-census entry
  above EXACTLY: SUBJECT-FIRST (`last_error_is_...`, matching the sibling
  predicate it sits beside rather than `is_timed_out`/`timed_out()`, which
  would read as an event rather than a property of the failure in hand),
  one structured bit rather than a reason to match `error_string()`'s prose
  (here the FIXED text `"operation timed out"`, `velo_tlslang_timeout_
  detail()` -- never anything OpenSSL produced, since nothing fails inside
  it when a deadline merely passes). `mark_timeout`, not `set_timeout`
  (which would read as CONFIGURING a duration, the meaning `timeout=` itself
  already owns) and not `note_timeout` (weaker than what it does: it is the
  ONE write site `last_error_is_timeout` ever reads back) -- R2 lowercase,
  a plain verb-first mutator paired with its own plain query, the same
  `mark`/`is_`-prefixed-query shape this codebase has no prior instance of
  because every other boolean-flag pair here (`tl_tls_peer_close`'s own) is
  written by the SAME step that classifies the failure rather than by a
  caller from outside the file; `mark_timeout` is NOT `@extern`-exposed to
  velo (only `last_error_is_timeout` is) since no velo program ever decides
  a timeout itself -- only the two language backends do, right after their
  own `read_tls`/`write_tls` park's step call answers a WANT_* they have
  decided not to wait out. No new grammar beyond R52's own `parse_call_arg`
  widening (already shipped, reused verbatim); enforcement: parser (R52's
  token-widening, unchanged) + checker (the new bespoke read_tls/write_tls
  arm, typecheck.c) + `api_documented` (the new stdlib row's docstring).

- **R63 — the `tensoropt` module + `@tensor_opt` (gitea #204, docs/
  tensor-macro-design.md section 17)** *(SHIPPED)*: no new pattern, the
  same module/public-task shape `elementwise`/`autograd` already
  established (R26/R30) applied again. `tensoropt` -- R3 snake_case
  module name (a compound noun, following `elementwise`'s own precedent
  of naming the OPERATION rather than an abbreviation; `tensor_opt` was
  considered and rejected for the MODULE specifically since a module name
  here is conventionally one unbroken word, e.g. `autograd`, not
  underscored). `tensor_opt` -- R3 snake_case for the single exported
  task-decorator item macro, verb-shaped the way `grad`/`elementwise`
  are not (those name what they PRODUCE; this one names what it DOES to
  its argument, matching the issue's own text, "tensor graph
  optimizations"). The `<name>_opt` sibling-naming convention (every
  decorated task `foo` gets a sibling `foo_opt`) mirrors `@grad`'s own
  `<name>_grad` suffix exactly -- same TM-S3 contract (a task-decorating
  item macro's output is always an ADDED sibling, never a replacement),
  same reason for the suffix (the caller chooses which one to call; both
  stay reachable). Every internal helper (`_topt_*` tasks, `_ToptBinding`/
  `_ToptCseCand`/`_ToptCsePlan` structs) carries the `_topt`/`_Topt`
  leading-underscore module-private marker uniformly, the same posture
  `elementwise.velo`'s own `_elementwise_*`/`_exprs_as_list` family and
  `autograd.velo`'s `_ag_*` family already established (R26/R27) -- no
  struct/task there needed its own naming decision beyond that one
  convention. Enforcement: review only, same as R26/R27/R30 --
  `api_documented` covers the one PUBLIC docstring (`tensor_opt` itself);
  every private name is exempt by the leading underscore.

- **R64 — `sock_read_bytes` / `sock_write_bytes` / `read_tls_bytes` /
  `write_tls_bytes` (gitea #356 S4, DEC-B-7, docs/bytes-design.md section
  10)** *(SHIPPED)*: the BYTE-typed twins of R11's raw-stream socket pair and
  R62's TLS pair -- a `_bytes` SUFFIX in the `<verb>_<qualifier>` contextual-
  suffix shape R14/R50/R52 already use, rather than an overload: a read
  cannot be overloaded on its RESULT type, so the byte-typed read is a new
  name whatever else is decided, and the write follows for symmetry (a
  reader of `sock_write_bytes(s, x)` sees x's type from the call, and
  `write_tls` is a declared `@native` row that could not overload without a
  second row anyway). Everything but the type is the twin's: the SAME
  optional `timeout=<duration>` keyword (R52/R58/R62, extended a FOURTH time
  rather than duplicated), the SAME error family with the SAME codes
  (`IoError` 1504/1505 for the socket pair; `TlsError` with
  `last_error_is_timeout()` for the TLS pair), a partial read normal, `b""`
  the peer's clean close, a non-positive `max` a FAULT. `str` and `bytes`
  never convert implicitly (the design's section 3), so a str into a
  `_bytes` write and a bytes into the str write are both refused, each
  naming the type the call it was SPELLED as requires. The socket pair are
  ambient special forms beside their twins (one checker arm parameterised
  on the name); the TLS pair are two more `@native` rows in `tls.velo` bound
  to the SAME two registry rows (`name="read_tls"`/`name="write_tls"`), so
  both backends' park machinery is shared by construction and only the
  declared signature differs. Enforcement: checker (the shared sock arm, the
  tls bespoke-timeout arm, `check_native_park_signature` admitting `bytes`
  on the READ ok half and the WRITE data parameter) + `api_documented` (the
  two tls.velo rows) + the codegen-parity pins (`native_bytes_sock_*`,
  `native_sock_*_bytes_*`, `tls_*_bytes_*`).

- **R65 — the `bytes` type, `b"…"` literal, and `encode`/`decode`/`hex`
  (gitea #356 S1–S3, DEC-B-1/2/14, docs/bytes-design.md sections 2, 5, 6,
  9)** *(SHIPPED; R64 above landed first in this file but covers the LATER
  slice, S4 — this entry closes the gap the design's own §9 left, which
  named "R63" for these before R63 was taken by the unrelated tensoropt
  entry above)*: `bytes` — lowercase, joining `int float bool char str
  range` as the SEVENTH lowercase builtin (R2 names six; this entry
  records the extension rather than editing R2's own text, the same
  posture R12 takes for a new scalar-shaped name). It is reserved in
  `is_builtin_type_name` for TYPE positions and generic type-parameter
  names exactly as `str` is, and (DEC-B-14) the CALL `bytes(...)` resolves
  through its own checker arm beside `chars()`'s (after the generic
  `shadowed` check every builtin-name call already goes through, not a
  bytes-specific exception to it — probed: a local named `bytes` and a
  local named `str` behave identically under shadowing, both blocking the
  CALL `bytes(5)`/`str(5)` with `'<name>' is not a function` once a
  non-function local of that name exists, so DEC-B-14's own text framing
  this as "unlike a local named `str`" does not hold as literally stated;
  a bare, uncalled local of EITHER name is an ordinary usable value in
  every form probed). The one pre-existing corpus use
  (`modules/wc/wc.velo`'s local) was renamed `nbytes` as hygiene
  regardless. Literal prefix `b"…"` — Python's spelling, a single bare
  ASCII letter immediately before the opening quote, the same shape
  `f"…"` and `r"…"` already use (R1 governs
  singleton VALUE literals — `True`/`False`/`None` — and does not reach a
  string prefix letter; there is no separate R-entry for `r"…"`/`f"…"`
  either, so this is the first time the prefix shape itself is named).
  The body is ASCII-only with escapes `\n \t \r \0 \\ \" \xHH` (DEC-B-2)
  — stricter than str's own escape set, which (until gitea #484, now a
  compile error) kept `\x` meaning the
  literal letter `x` unchanged in part 1 (DEC-B-3, filed as its own
  future widening with a corpus census) — because a byte literal has no
  "probably meant the letter" reading for an unrecognised escape the way
  str's does. `encode`/`decode`/`hex` — Python's method spellings (R3's
  borrowed-name principle), METHODS rather than free functions since each
  is a type-specific operation on the receiver (the existing
  `str_method_kind` split already draws this line for str's own
  operations), each rewritten to its own free internal call kind
  (`VELO_AST_CALL_BUILTIN_*`) the way `chars()` already is, so a bare
  `decode` name by itself is refused with `'decode' is a method; call it
  as <bytes>.decode()` rather than silently resolving to nothing.
  **AMENDED 2026-11-16 (user ruling "both", gitea #1273):** the free
  `hex(n)` / `oct(n)` / `bin(n)` ALSO exist, on an `int`, Python's prefixed
  text (`'0xff'`, `'-0x1'`, `'0o17'`, `'0b101'`), rewritten by the checker to
  `format(n, "#x")` (`#o`, `#b`); the method `<bytes>.hex()` above is kept
  beside the free `hex(int)`: the receiver's type picks the meaning, and a
  free `hex(b)` on a bytes is refused with a pointer to the method.
  Enforcement: checker (`is_builtin_type_name`; the `bytes(...)` /
  `encode()` / `decode()` / `hex()` call-site arms; the lexer's
  ASCII-only / escape-table rules for the literal body) — these are
  language builtins, not stdlib declarations, so `api_documented` does
  not reach them; the codegen-parity pins named in the S1–S3
  implementation notes above are the enforcement for the runtime
  behaviour.
- **R66 — `Break`/`Continue`/`Char`/`Bytes`/`Duration`/`Cond`/`SetLit`/
  `DictLit`/`Slice`/`Sleep`/`Defer`, `Call.kwargs`/`KwArg` (gitea #184),
  and `TaskDecl.metas`/`Meta` (gitea #323 S3, the corpus-wide reflect/
  reify round-trip's second curation pass — see docs/lang/resolved-
  ast.md's S2 section for S1/S2)** *(SHIPPED)*:
  - Ten new curated `Expr`/`Stmt` variants, each named after the
    `velo_ast_kind_t` it reflects (`Break`/`Continue`/`Sleep`/`Defer` on
    `Stmt`; `Char`/`Bytes`/`Duration`/`Cond`/`SetLit`/`DictLit`/`Slice` on
    `Expr`) — R2 CapWords struct names, the same shelf `Let`/`If`/`While`/
    `Propagate`/... already sit on, no new naming pattern. `Char`/`Bytes`/
    `Duration` join the existing `Int`/`Float`/`Str` "raw source text,
    quotes/prefix included, nothing parsed" group (one lowercase `text:
    str` field each) — `astvalue.c`'s own `text_literal_astval`/
    `ast_kind_from_text_literal` give that six-member group ONE shared
    lookup pair rather than six independent reflect/reify arms, so the two
    directions cannot drift on which kinds belong to it. `Break`/
    `Continue` share the `has_label: bool` / `label: str` pair R23's
    `For`/`While` already coined (gitea #63's loop-label convention,
    applied to the SAME two statements that can name a loop to affect).
    `SetLit.elements: List[Expr]` mirrors `ListLit`/`TupleLit` exactly.
    `DictLit.keys: List[Expr]` / `values: List[Expr]` are PARALLEL lists
    (same length, same order) rather than a single `List[(Expr, Expr)]`
    tuple-pair list or a dedicated `DictEntry` struct — velo has no tuple
    *type* literal to spell the former with here, and a dedicated entry
    struct would be one more name for no reader benefit over two
    same-length lists walked in lockstep (the reflect/reify code and the
    printer's own `while di < len(keys):` loop both read this way
    naturally). `Cond.cond`/`then_expr`/`else_expr` mirrors `If`'s
    `cond`/`then_body`/`else_body` triple field-for-field, read as a VALUE
    instead of run as a statement (gitea #177's own ternary) — no `elif`-
    style normalization is needed the way `If.else_body` has, since a
    chained `a if c1 else b if c2 else d` already reflects with
    `else_expr` itself a plain nested `Cond`. `Slice.has_start`/`start`/
    `has_stop`/`stop`/`has_step`/`step` is the `has_type`/`type_ann`
    presence-bit idiom (R61) applied three times over, once per optional
    bound.
  - `Call.kwargs: List[KwArg] = []` (gitea #184) and the new plain
    (non-sum) struct `KwArg` — `name: str` / `value: Expr`, the obvious
    two-field shape for `name=value`. Additive and defaulted, so every
    existing `Call(callee, args)` construction still compiles unchanged.
    Before this field existed, a `Call` with ANY keyword argument
    reflected as `Opaque` outright (the single largest row in the gitea
    #323 S2 baseline, CALL 67) — `args`/`kwargs` splits the parser's own
    interleaved `items` (positional, then `VELO_AST_KWARG`) into two
    lists, never ambiguous about order since the checker refuses a
    positional argument following a keyword one for every call in the
    language (`ast_bind.c`'s `velo_ast_bind_call`), so `args` followed by
    `kwargs` always reconstructs the original order exactly. The SAME
    `KwArg` struct is reused for a decorator's own bracket keyword
    arguments (`Meta.kwargs` below) rather than a second, differently-
    named twin — one shape, one name, used wherever the language's
    `name=value` keyword-argument grammar appears.
  - `TaskDecl.metas: List[Meta] = []` and the new plain (non-sum) struct
    `Meta` — `name: str` / `args: List[Expr]` / `kwargs: List[KwArg] =
    []`, the DECORATOR form only (`@name` / `@name[args]`): a task's own
    `metas` list never holds the INVOCATION form (`@compile_error(...)`
    lives in a PROGRAM's separate `actions` list, never a task's
    `metas`), so `Meta` needs no bit to tell the two apart. Additive and
    defaulted, so every existing `TaskDecl(name, params, has_ret,
    ret_type, body, ...)` construction up through the full nine-argument
    positional form (R61) still compiles unchanged. Before this field
    existed, a DECORATED task was a documented, unconditional reflect/
    reify DECLINE (gitea #323 S2's own `check_one_task`) — most of the
    stdlib's own `@extern`/`@native`-heavy modules. **DEC-ns323-metas-
    default (a naming/default decision, not purely a naming matter,
    recorded here for the same reason R31/R61's field defaults are):**
    `metas` defaults to `[]` on REIFY, meaning a macro-constructed
    `TaskDecl` carries NO decorators unless its own construction passes
    `metas=` explicitly — a sibling built from the existing
    `TaskDecl(td.name + "_x", td.params, ..., body)` shape (every call
    site in this tree, `@tensor_opt`'s own included) therefore never
    inherits the ORIGINAL task's decorators. This is deliberate, not an
    oversight: a sibling that silently inherited its own invoking
    decorator (`@tensor_opt` on `foo` producing `foo_opt`, itself still
    carrying `@tensor_opt`) would recurse when the sibling is later
    checked — the safe default closes that trap structurally, and no
    existing sibling-construction site needed to change to keep it.
  - No new struct or module names beyond the ten variants/two plain
    structs listed above; `Expr`/`Stmt`/`TaskDecl`/`Call` are R23's own
    names, widened per DEC-MACRO-4's additive-stability contract.
  - **Additive-field hazard (R61's own precedent, restated): widening
    `Call` to three fields breaks every existing POSITIONAL `case
    Call(...)` pattern matching only two.** Six sites across the tree
    needed a trailing `_` added to keep compiling: `stdlib/
    elementwise.velo` (`_elementwise_subst`), `stdlib/autograd.velo`
    (three sites — `_ag_const_call_ok`, and two arms of
    `_ag_classify_rhs`), `stdlib/tensoropt.velo` (two sites —
    `_topt_expr_has_opaque`, `_topt_collect_idents`), and `tests/
    lang_cases/codegen.velo`'s own `call_kind_name` case. **A SECOND,
    sharper hazard this widening exposed, found only by RUNNING the test
    suite (not by the positional-pattern grep alone): a pattern that
    BINDS the new field as `_` rather than merely tolerating its
    presence can still silently change BEHAVIOUR**, because a shape that
    used to be `Opaque` in its entirety (any call with a keyword
    argument, reflected as one opaque blob BEFORE this slice) now
    reflects as a real, inspectable `Call` whose `kwargs` a `_`-pattern
    discards. Four call sites were examined and found to assume "a call
    reaching here has no keyword argument" as an invariant the OLD
    Opaque-swallowing enforced for free: `_ag_classify_rhs`'s kernel-call
    arm misclassified `w.sum(axis=0)` as a plain, admitted `sum()`
    reduction once the `axis=0` kwarg stopped forcing the whole call to
    Opaque (caught by `test_meta_autograd_refusals`'s own
    `autograd_body_sum_axis_refused` case expecting a different
    message); `_ag_const_call_ok` had the identical latent gap for
    `len()`/`float()`/`int()`; `elementwise.velo`'s `_elementwise_subst`
    would have silently DROPPED a kwarg on reconstruction (its own
    docstring already states the general principle — "carrying \[an
    Opaque node\] forward would silently drop whatever operation it
    stood for" — now restated as an explicit `len(kwargs) != 0` refusal
    reusing that same message, since this module's own curated surface
    was never meant to admit a keyword argument); `tensoropt.velo`'s
    `_topt_expr_has_opaque`/`_topt_collect_idents` walkers (hygiene/
    safety walkers with a documented "every subexpression is walked"
    contract) silently stopped reaching a kwarg's own VALUE, which could
    have hidden a real `Opaque` node or a real `Ident` reference a
    rename collision check needed to see. Each fixed by checking/walking
    `kwargs` explicitly rather than widening the admitted surface — the
    point every one of these modules' own headers already make (scope
    down rather than silently admit more). The general lesson, worth
    stating once rather than per-module: **a node kind that used to be
    swallowed into `Opaque` as a single unit, once curated, can expose
    an invariant some OTHER, unrelated macro module was quietly relying
    on that unit-ness for — grep finds the compile errors, but only the
    test suite finds the silent behavioural ones.**
  - Enforcement: review only, same as R28/R29/R31/R61 — `api_documented`
    covers the stdlib docstrings; every new field's own default keeps it
    out of any positional-ARITY check (construction), though not out of
    the positional-PATTERN breakage this entry's own hazard note covers
    (the same carve-out R61's `is_coop` note already states for `For`/
    `While`).
- **R67 — the `@export` C-boundary name families `velo_export_str_t`,
  `velo_export_arena_t` / `velo_export_arena_create` / `_reset` / `_destroy`,
  `velo_export_str_empty` / `velo_export_str_from_cstr` /
  `velo_export_str_copy`, and the wrapper parameters `velo__out` /
  `velo__eout` (gitea #350 S1, closing #200; docs/export-structured-design.md
  DEC-X-1/2/12)** *(SHIPPED)*: every PUBLIC C name a host sees in
  `velo/lang/cgexport.h` opens `velo_export_` — the family `velo_export_err_t`
  (EMB1) already established, and the one shared by every generated library
  (DEC-X-12: a host linking two velo libraries hands one arena to both, so the
  arena type cannot be per-`<stem>`). The string mirror is `velo_export_str_t`
  for a velo `str` AND a velo `bytes` (one representation, one mirror;
  DEC-X-2), with members `bytes`/`len` — plain C words, not the `velo__`
  prefix, because a HOST writes them (`r.bytes`, `r.len`) and the reserved
  prefix marks what a host must NOT touch. The arena is `velo_export_arena_t`
  with the trio `_create` (allocates AND initialises) / `_reset` (keep chunks,
  drop values — `velo_arena_reset`'s own word) / `_destroy` (NULL-safe
  teardown that frees): CLAUDE.md's `create`/`init`/`destroy` policy applied
  as written — the design round's draft spelling `_new`/`_free` was renamed
  in review BEFORE shipping, since the freeze makes a later rename expensive.
  Its one member is `velo__arena`, reserved-prefixed BECAUSE a host must not
  read it. The three string helpers are `_empty` (the zero value `{"", 0}`),
  `_from_cstr` (a borrowing view of a C string) and `_copy` (the out-copy into
  an arena). In a generated signature the arena parameter is `velo__out`
  beside the existing `velo__eout` — both carry the `velo__` prefix the lexer
  cannot forge, so neither can collide with a velo parameter named `out`.
  Enforcement: review (the names are minted by codegen_export.c's export emitter
  and pinned as TEXT by `test_emit_lib_str_exports_take_the_result_arena`;
  `api_documented` does not reach a C header).
- **R68 — the `@export` C MIRROR name families `struct <stem>_<Type>` /
  `enum <stem>_<Type>` / `<stem>_<Type>_<MEMBER>`, the imported-module form
  `<stem>_<module>_<Type>`, the header macro `VELO_EXPORT_ALIGNAS`, and the
  unit-private converter family `<stem>__in_<Type>` / `<stem>__out_<Type>` /
  `<stem>__enum_ok_<Type>` / `<stem>__in_str` (gitea #350 S2;
  docs/export-structured-design.md DEC-X-3/4)** *(SHIPPED)*: a velo struct or
  enum an export signature reaches is mirrored in the generated header under
  the export STEM — the axis the surface already uses for `<stem>_<task>` and
  `<stem>_init` — with a SINGLE underscore and the velo type name verbatim;
  an imported module's type carries the module between stem and name
  (`passlib_ast_Binary`), never the internal `___M___` mangling joint and never
  the `@abi[prefix=]` (which names the unit's INTERNAL linkage, DEC-X-4). Field
  names are the velo names (a reserved C name (a C keyword, a runtime or C-library name such as `VELO_SUCCESS`, `size_t` or `errno`, or a C-library function the generated C calls bare, such as `free`) gets `cx_ident`'s suffix (`_`, or `___` after a runtime or `_X` prefix), and the
  header comments the velo spelling beside it — the one place a host-visible
  name differs). An enum member is `<stem>_<Enum>_<MEMBER>` with the velo
  member's value. The converters are UNIT-PRIVATE (`static`) and open with a
  DOUBLE underscore so they cannot collide with an export: `<stem>_in_Point`
  would be the export of a velo task named `in_Point`. `VELO_EXPORT_ALIGNAS`
  joins the `velo_export_` / `VELO_EXPORT_` family of cgexport.h (R67).
  **SUPERSEDED for the unit-private converters by R103** (the double
  underscore did not keep them apart from an export named `_in_<Type>`).
  Enforcement: review; pinned as TEXT by
  `test_emit_lib_struct_exports_mirror_the_declaration` and
  `test_emit_lib_imported_struct_mirrors_carry_the_module`.
- **R69 — the `@export` LIST mirror family `struct <stem>_List_<T>` (`<T>` =
  `int` / `float` / `bool` / `str` / `bytes`, or a struct's / enum's own
  mirror tail — `Point`, `ast_Ident`), the unit-private list converters
  `<stem>__lin_<T>` / `<stem>__lout_<T>`, and the generated-code
  runtime's `velo_cgptrmap` / `velo_cgptrmap_find` / `velo_cgptrmap_set` /
  `velo_cglist_i64_blank` (gitea #350 S3; docs/export-structured-design.md
  DEC-X-5)** *(SHIPPED)*: a velo `List[T]` an export signature reaches is
  mirrored as a plain `{<elem> *items; int64_t len;}` struct named under the
  export STEM with the element's mirror tail after `List_` — the tail reuses
  R68's spelling for a nominal element, so a host reads `mathkit_List_Point`
  beside `mathkit_Point` and `passlib_List_ast_Binary` beside
  `passlib_ast_Binary`; `List[str]` and `List[bytes]` are distinct velo types
  and so distinct C types (`_List_str` / `_List_bytes`), although their
  elements share one mirror. The converters follow R68's DOUBLE-underscore
  rule with the `l` GLUED to the direction (`__lin_` / `__lout_`, never
  `__in_list_`): a struct converter is `<stem>__in_<tail>` and a tail may open
  with any module name, so `__in_list_Point` would have been the converter of
  a `Point` imported from a module called `list` (review finding — gcc:
  "conflicting types"); `__lin_` / `__lout_` open with a segment no struct
  helper (`__in_`, `__out_`, `__enum_ok_`) can. The PUBLIC names stay
  readable rather than unforgeable (DEC-X-4), so two velo types can still
  spell one C mirror (`struct List_int` beside `List[int]`; a module `List`
  beside a list; S2's `ast_Binary` beside `ast.Binary`) — the emitter now
  REFUSES such a program by name (`export_types_check_collisions`) instead of
  letting the host's compile report a redefinition. The two cgobj.h
  helpers join the `velo_cg*` generated-code runtime family (the hashed
  pointer map that replaced the converters' `velo_cgdict_ii`, and the
  zeroed-slots list constructor the in-converter fills). **SUPERSEDED for
  the list converters' spelling by R103.** Enforcement: review;
  pinned as TEXT by `test_emit_lib_list_exports_mirror_the_element`.

- **R70 — `SourcePos` (`path`/`line`/`col`) and the new `pos: List[SourcePos]
  = []` field on all 37 `Expr`/`Stmt` curated members (gitea #358)**
  *(SHIPPED)*: a runtime fault inside a macro-generated task used to blame
  the macro's own invocation/decorator line for every statement in the
  sibling — `reify` minted every node at that one anchor, whether or not
  the node was a reflected (real-position) one — so this adds a position a
  macro-built node can carry its source coordinates through.
  - **`SourcePos`, not the design's original `Pos`.** `Pos` collides: a
    refinement type and a struct share ONE FLAT NAMESPACE program-wide
    (`VELO_TC_ANY_MODULE`, typecheck.c), and `type Pos = int where self > 0`
    is the language's own flagship refinement example (this doc's and
    README's running example for refinements) — found by review, which
    reproduced `error: 'Pos' is already declared as a struct; a refinement
    type cannot share its name` from any program that imports `ast`
    directly OR transitively (`autograd`/`tensoropt`/`elementwise`/
    `queryas` all do). R2 CapWords on R23's `ast` module; `SourcePos` reads
    as "the position of something in SOURCE", spelling the qualifier out
    rather than abbreviating it (R3's velo-original-names-spell-out-words
    rule) — a one-word collision-prone name was the whole problem, so the
    fix is a name specific enough not to recur, not a shorter one.
  - **`path: str`, `line: int`, `col: int`** -- R2 lowercase field names,
    the conventional trio: `path`/`line`/`col` already name the SAME three
    things on `velo_lang_diag_t` (the runtime's own fault-reporting
    struct), so a macro author who has seen one fault message recognises
    the field names on sight. `path = ""` means "the file being compiled",
    the same NULL-means-main-file convention `velo_lang_diag_t.path` uses
    on the C side, translated to `str`'s own empty-string sentinel since
    an `ast` value has no NULL `str`.
  - **`pos: List[SourcePos] = []`, not a bare `pos: SourcePos`** -- the
    0-or-1-element-`List` idiom R61's `Type.errors`/`qualifier`/`func_ret`
    already established for "this struct-typed field is OPTIONAL and there
    is no in-band sentinel value to spell its absence with": a node a
    macro's own code constructs (`Ident("x")`) has no original position to
    report, and a bare `SourcePos` field would have no legal way to say
    so.
  - **Every `Expr`/`Stmt` member, all 37 (R23's `Ident`/`Int`/.../`Opaque`
    Expr set and `Let`/.../`Defer`/`Opaque` Stmt set) -- not `Type`/
    `Param`/`Field`/`KwArg`/`Meta`/`StructDecl`/`TaskDecl`.** Scoped to
    exactly the shapes `reflect_expr`/`reflect_stmt` (astvalue.c) dispatch
    on, because those are the only node kinds a runtime fault or a
    debugger stop is ever reported AT; the excluded kinds are reached
    through a different reflect/reify path that has no real position to
    carry in the first place (a TYPE annotation, an item-macro-only
    structural-inspection shape, or a declaration node) and still mint at
    the invocation anchor, unchanged.
  - **Naming-freeze note, repeating R61's `is_coop` finding at ten times
    the scale**: adding `pos` breaks every existing POSITIONAL
    `case Ident(name):`-shaped pattern across all 37 structs, tree-wide —
    `stdlib/{autograd,tensoropt,elementwise,queryas}.velo`,
    `tests/lang_cases/{codegen,typecheck}.velo`,
    `examples/macro_procedural.velo`, and `docs/lang/README.md`'s own two
    procedural-macro examples all needed a trailing capture added. Still
    additive to CONSTRUCTION (`Ident("x")` keeps compiling, the field
    defaults), per DEC-MACRO-4's contract — just not to every existing
    positional PATTERN, the same distinction R61 drew and this slice
    re-confirms at far wider reach.
  - Enforcement: review only, same as R61/R66 — `api_documented` covers
    the stdlib docstring, and the field's own default keeps every existing
    CONSTRUCTION call compiling.

- **R71 — the `@export` SUM mirror family `struct <stem>_<X>` / `enum
  <stem>_<X>_tag` / `<stem>_<X>_NONE` / `<stem>_<X>_<Variant>` (the tag
  constants, `<X>` the sum's own mirror tail — `Shape`, `ast_Expr`), the
  mirror's members `tag` / `as.<Variant>`, and the unit-private sum
  converters `<stem>__sin_<X>` / `<stem>__sout_<X>` (gitea #350 S4;
  docs/export-structured-design.md DEC-X-6)** *(SHIPPED)*: a velo sum `type
  X = A | B` an export signature reaches is mirrored as a tagged union of
  POINTERS to its variants' mirrors, named under the export STEM with R68's
  tail rule — so a host reads `astpass_ast_Expr` beside `astpass_ast_Binary`
  — and its tag enum carries `_tag` after the mirror name, with one member
  per variant spelled `<stem>_<X>_<Variant>` (the variant name AS WRITTEN in
  the declaration, 1-based in declaration order) plus `<stem>_<X>_NONE = 0`
  — DEC-X-6's numbering, never the unit-local `struct_index`. The two members
  are the plain C words `tag` and `as` (a HOST writes `e.tag`, `e.as.Binary`
  — R67's rule: the reserved prefix marks what a host must not touch), and
  the union's members carry the variant names, so `as.<Variant>` reads as the
  velo `match` arm it corresponds to. The converters follow R69's glued-letter
  rule (`__sin_` / `__sout_`, never `__in_sum_`): every struct helper opens
  `__in_`, `__out_` or `__enum_ok_` and a tail may open with any module name,
  so a segment no struct helper can produce is what keeps the family apart. A
  `List[X]` is R69's `struct <stem>_List_<X>` with the by-value mirror as its
  element. **SUPERSEDED for the sum converters' spelling by R103.**
  Enforcement: review; pinned as TEXT by
  `test_emit_lib_sum_exports_mirror_the_variants`.

- **R72 — the `@export` SHAPE TABLE families: the shared types
  `velo_export_shape_t` / `velo_export_field_t` / `velo_export_sum_t` /
  `velo_export_enum_t` / `velo_export_list_view_t` and the kind enum
  `velo_export_kind_t` with members `VELO_EXPORT_KIND_<KIND>` (cgexport.h);
  the generated PUBLIC tables `<stem>_shape_<Type>` (a struct) /
  `<stem>_sum_<X>` (a sum) and their unit-private arrays
  `<stem>__fields_<Type>` / `<stem>__variants_<X>`, plus the unit-private enum
  tables `<stem>__enum_<E>` / `<stem>__enumvals_<E>` (nothing public points
  at an enum table but a field row of the same unit); the compiler-side
  converter `velo_exportvalue_ctx_t` / `velo_exportvalue_ctx_init` / `_fini`
  / `velo_exportvalue_to_mirror` / `_to_mirror_sum` / `_from_mirror` /
  `_from_mirror_sum` and `VELO_EXPORTVALUE_MAX_DEPTH` (exportvalue.h; the two
  typedefs `velo_exportvalue_entry_t` / `velo_exportvalue_bind_t` are ctx
  INTERNALS — public only because the ctx is a complete type, never named by
  a caller); and the astvalue bridge wrappers
  `velo_astexport_reflect_expr` / `_stmt` / `_taskdecl` and
  `velo_astexport_reify_expr` / `_stmt` / `_taskdecl` (astvalue.h) (gitea #350
  S5; docs/export-structured-design.md §4, DEC-X-9)** *(SHIPPED)*: the shared
  types join R67's `velo_export_` family in cgexport.h, since every generated
  library spells its tables in them; a table's members are plain C words
  (`offset`, `size`, `kind`, `fields`, `variants`, `tag_offset`, …) because the
  READER — the compiler, not the generated unit — writes them. The generated
  tables are PUBLIC objects (a host names `&passlib_shape_ast_TaskDecl`), on
  R68's single-underscore rule with the mirror tail after `shape_` / `sum_`
  — and because an object shares C's ordinary identifier namespace with the
  exports, an `@export` task named `shape_<Type>` or `sum_<X>` is REFUSED by
  the emitter's collision guard (`export_types_check_collisions`) rather than
  left to redefine the table in the host's compile. The arrays behind them
  follow R68's DOUBLE-underscore rule; `fields_` / `variants_` / `enum_` /
  `enumvals_` are segments no struct, list or sum helper (`__in_`, `__out_`,
  `__enum_ok_`, `__lin_`, `__lout_`, `__sin_`, `__sout_`) can open with
  (`__enum_` is a PREFIX of `__enum_ok_`, but a tail never begins with `ok_`
  followed by nothing a module name would — the two cannot spell one
  identifier unless an enum is literally named `ok_<X>` beside an enum `<X>`,
  the same naming-rule-breaking edge R69 already records for mirrors;
  **SUPERSEDED for the unit-private arrays and enum tables by R103**).
  `velo_exportvalue_*` is a new
  stem on the `velo_<module>_` rule — the module file is `exportvalue.c`, named
  after what it converts (an EXPORT VALUE) the way `astvalue.c` is named after
  what IT converts; `velo_astexport_*` is the one family spelled on the OTHER
  side of that pairing: `ast` first because the wrappers are declared in
  astvalue.h and compose its reflect/reify, `export` second because the mirror
  is where they end up. Enforcement: review; pinned as TEXT by
  `test_emit_lib_struct_exports_mirror_the_declaration` /
  `test_emit_lib_sum_exports_mirror_the_variants`, and by name in
  tests/integration/test_lang_astexport.c.

- **R73 — a CHECKED-IN generated unit's FILE names: `<x>.gen.c` for the C
  unit of either packaging, and `<x>.gen.h` for the header of a `--emit-lib`
  unit, both beside `<x>.velo` (gitea #350 S6;
  docs/export-structured-design.md "S6 as shipped", docs/modules.md "Where
  the generated C comes from")** *(SHIPPED)*: the `.gen` infix is the ONE
  mark every rule about generated text in this tree keys on —
  `.clang-format-ignore`'s globs (`modules/*/*.gen.c`, `modules/*/*.gen.h`),
  which is what the formatter rungs of `tools/verify.sh` and the pre-commit
  hook honour (they act through clang-format on every modified `.c`/`.h` and
  skip exactly what that file lists), the `.claude/settings.json` read-deny
  (`*.gen.c`/`*.gen.h`), and `tools/check_gen_fresh.sh`'s scan, which also
  reads a unit's KIND off the pair: a `.gen.c` with a `.gen.h` sibling is a
  library unit, one without is a module unit. The header is therefore NOT
  the emitter's default `<x>.h` — that default is right for a build
  directory, where nobody formats or commits the header, and wrong for a
  checked-in one, which a plain `.h` name (matching no glob) would hand to
  the formatter; a unit checked in outside `modules/` brings its own glob.
  The emitted unit `#include`s the header by whatever basename it was
  emitted under, so the spelling is free — but the SOURCE path is not: a
  library unit embeds it as passed, so the pair is emitted from its own
  directory with bare basenames (`cd <dir> && velo --emit-lib
  --emit-lib-header <x>.gen.h <x>.velo`). The
  C name families INSIDE those files are R67–R72 (`velo_export_*` shared
  types and arena, `<stem>_<Type>` / `<stem>_<module>_<Type>` mirrors,
  `<stem>_List_<T>`, `<stem>_<X>_tag` / `<stem>_<X>_NONE`, the shape tables)
  — this row adds no C name. Enforcement: the gate itself (a header under
  any other name is not paired, so its unit is re-emitted as a module and
  the emit fails loudly) and `check_gen_fresh_tooling` cases 7–13.

- **R74 — compiler passes written in velo: the directory
  `src/velo/lang/passes/`, one `<pass>.velo` per pass with its checked-in
  `<pass>.gen.c` / `<pass>.gen.h` (R73); the first pass `opaque_census`
  (export `opaque_census_collect`, `@abi[prefix="ocpass"]`); the switch
  `--ast-census-impl=<velo|c>` (env `VELO_AST_CENSUS_IMPL`) and its C enum
  `velo_ast_roundtrip_census_impl_t` with `VELO_AST_ROUNDTRIP_CENSUS_VELO` /
  `VELO_AST_ROUNDTRIP_CENSUS_C` (gitea #351; docs/lang/passes.md)**
  *(SHIPPED)*: `passes/` names what the directory holds the way `stdlib/`
  does — compiler passes, not modules (`modules/` is the shell's module
  units, a different packaging and a different consumer). A pass's FILE stem
  is the stem of every public C name its unit mints (R68's `<stem>_`), so
  the stem names the pass's QUESTION (`opaque_census`), and its `@export`
  tasks are verbs (`collect`), giving `<stem>_<verb>`. The `@abi` prefix
  (R13) is mandatory for a pass, not optional: the unit merges all of `ast`
  and links into `velo_lang`, which links into every program the C backend
  emits, so under the default `velo_user_` a user task sharing a name with
  one of the pass's internal tasks could collide; the prefix is short
  (`<initials>pass`) because it is internal linkage nobody spells. The
  switch is a `cli_options.spec` row so the env twin comes for free;
  `-impl` because it selects an IMPLEMENTATION of an unchanged answer, and
  the values are the language each one is written in. The enum follows
  R-rule `velo_<module>_` with the module `ast_roundtrip`, beside its
  `velo_ast_roundtrip_census_entry_t`; the default member is 0, so a
  zero-initialised caller gets the velo pass. Enforcement: review, and the
  agreement gate (`test_lang_opaque_census_pass`) names both members.

- **R75 — the scoped-pool rewind primitives (gitea #228 S0;
  docs/scoped-pools-design.md §2.1): `velo_lang_<kind>_pool_rewind` for the
  seven value pools (`string`, `list`, `struct`, `dict`, `set`, `range`,
  `array`) and `velo_lang_future_pool_rewind`; the VM scope-mark module
  `velo/lang/scope_mark.h` with `velo_lang_scope_mark_t` /
  `velo_lang_scope_pools_t` / `velo_lang_scope_slots_t`,
  `velo_lang_scope_mark` / `velo_lang_scope_mark_unset` /
  `velo_lang_scope_rewind` and `velo_lang_scope_slots_init` / `_mark` /
  `_rewind`; and the arena's `VELO_ARENA_ASAN` / `VELO_ARENA_POISON` /
  `VELO_ARENA_UNPOISON` (velo/arena.h)** *(SHIPPED)*: `mark`/`rewind` is
  the pair the arena already spells (`velo_arena_mark` / `velo_arena_rewind`),
  taken verbatim rather than a second vocabulary (`save`/`restore`,
  `truncate`, `pop`) for the same savepoint idea; the pool rewinds sit beside
  each pool's existing `_pool_free` under the R-rule `velo_lang_<kind>_pool_`
  stem, and the future one is `_pool_rewind` (not `_rewind_settled`) because
  the settled-only release is the ONLY sound rewind a future pool has — a
  qualifier would imply an unqualified twin. `scope` names the thing a mark
  brackets (the design's word, and #339's), `slots` the per-frame table
  (`slots` not `stack`: the design rules out push/pop — a slot is
  OVERWRITTEN by its depth's `mark` and never popped, review finding S4);
  `_init` follows the naming policy (caller-owned storage, no allocation).
  The `velo_lang_scope_mark_t` member for the struct pool is `structs`
  because `struct` is a C keyword; the pools bundle uses the same spelling so
  the two read as one table. The arena macros are `VELO_ARENA_` + the ASan
  verb (`POISON`/`UNPOISON`, ASan's own words, R3 borrowed spelling).
  Enforcement: review.
- **R76 — the scoped-pool escape predicate and its trace (gitea #228 S1;
  docs/scoped-pools-design.md §3): the module `velo/lang/escape.h`;
  `velo_lang_scope_value_escapes_carrying` (`carries == NULL`: a caller that copies nothing) with `velo_lang_scope_kind_t`
  (`VELO_LANG_SCOPE_ITERATION` / `VELO_LANG_SCOPE_INSTANCE`), the reason enum
  `velo_lang_escape_reason_t` (`VELO_LANG_ESCAPE_<RULE>`, each with a
  kebab-case rule id from `velo_lang_escape_reason_id` and a sentence from
  `velo_lang_escape_reason_text`) and `velo_lang_escape_why_t`;
  `velo_lang_scope_trace`; the copy-class table `velo_lang_cross_class_of` with
  `velo_lang_cross_edge_t` (`VELO_LANG_CROSS_SPAWN_ARG` /
  `VELO_LANG_CROSS_CHAN_ELEM`; since gitea #563 S7 the edge enum lives in
  `velo/lang/crossing.h` with all eight edges, R89) and
  `velo_lang_cross_class_t`
  (`VELO_LANG_CROSS_WORD` / `_COPIED` / `_SHARED`); the interprocedural
  discipline `velo_lang_escape_callee_visit` with `velo_lang_callee_admit_t`
  (`VELO_LANG_CALLEE_WALKED` / `_TRUSTED` / `_UNRESOLVED` / `_EXTERN` /
  `_CYCLE` / `_DEPTH`), `velo_lang_escape_body_fn` and
  `VELO_LANG_ESCAPE_MAX_DEPTH`; and the CLI flag `--why-not-rewind`**
  *(SHIPPED)*: `escape` is the word the design, codegen's region-slot gate
  (`binding_value_escapes`) and the issue already use for "reachable past the
  boundary", so the module takes it rather than a second word (`leak`,
  `outlive`); `scope` is R75's word for what a mark brackets, so the predicate
  is `scope_value_escapes` (the design's own spelling, §3.1). The flag mirrors
  `--why-not-native` (same `why-not-` stem, same "say why it refused" job), and
  its rule ids are kebab-case like the decline census's stable rule ids
  (gitea #326). `cross` / `crossing` is codegen's crossing-table vocabulary
  (`cg_crossing`, docs/crossing-table-design.md), lifted to the language
  level under the `velo_lang_` prefix; `COPIED`/`SHARED` match its
  `CG_CROSS_MODE_COPY`/`_SHARE` modes as past participles describing a
  value's fate. `callee_visit` / `admit` describe entering a callee's body
  under the visited path, the job codegen's `callee_param_safe` did alone
  before S1. Enforcement: review.
- **R77 — the native loop-iteration scope (gitea #228 S3;
  docs/scoped-pools-design.md §2.2): codegen's `cg_loop_rewinds` with the bit
  set `CG_SCOPE_REWIND_ARENA` / `CG_SCOPE_REWIND_FUTURES`,
  `cg_scope_loop_ordinal` and `lower_scope_rewind`; the emitted C names
  `velo__amarkN` (a sync loop's C-local arena mark) and
  `velo__scopeN_amark` / `velo__scopeN_fmark` (an async loop's persisted
  task-struct marks); and `tools/extract_cases.sh`** *(SHIPPED)*: `rewind` is
  R75's verb and `loop` the scope kind, so the predicate reads as the
  question it answers ("does this loop rewind?") under codegen's `cg_` prefix,
  beside the `velo_lang_` predicate it adapts; `scope_loop_ordinal` is the
  number that names a loop's fields. The emitted names stay in the reserved
  `velo__` namespace (never a user identifier): `amark`/`fmark` are the ARENA
  and FUTURE-pool marks, and an async field carries the loop's SCOPE ordinal
  (`scopeN` — the preorder index over every loop of the task body, R75's
  word for what a mark brackets; deliberately NOT `loopN`, whose number in
  the `velo__<task>_loopN_*` label family counts something else) because the
  struct and run emitters must agree on it, while a sync local only needs to
  be unique, so it takes a program-wide counter like `velo__matchN`.
  `extract_cases` says what it does to a `@case` group (velo_case's
  vocabulary). Enforcement: review.
- **R78 — the generator-INSTANCE scope (gitea #228 S4;
  docs/scoped-pools-design.md §2.3): codegen's `cg_instance_rewinds`, the
  VM compiler's `instance_rewinds` / `emit_scope_leave_rewind` /
  `emit_return_gen_frees` and its loop-frame flag `instance`,
  `sync_loop_ctx`'s `inst_rewind` / `inst_amark`, `lower_sync_edge_rewinds`'
  `target_instance` parameter, and cg_t's `recv_loop_amark`**
  *(SHIPPED)*: `cg_instance_rewinds` is R77's
  `cg_loop_rewinds` with the scope kind swapped — the same question ("does
  this INSTANCE rewind?") asked of the predicate's `VELO_LANG_SCOPE_INSTANCE`
  kind, so the two read as a pair. `leave` names the edge that LEAVES a loop
  level for an outer target (the one edge that ends an instance early), and
  `return_gen_frees` says what a `return` / `fail` now emits (the VM's
  `GEN_FREE`, retention class (b)). `recv_loop_amark` is the persisted
  `velo__scopeN_amark` expression of the recv loop being lowered, `recv_loop`
  being the shape's own name (`emit_async_recv_loop`, `CG_STMT_LOOP_RECV`);
  `inst_` abbreviates INSTANCE beside the frame's existing `rewind` / `amark`
  (the iteration scope's), and `target_instance` asks whether an edge's
  TARGET level owes its instance rewind.
  No new emitted name: an instance's mark is a sync `velo__amarkN` and a
  recv loop's is an async `velo__scopeN_amark`, both R77's. Enforcement:
  review.
- **R80 — the HTTP client (gitea #160 pass 1; `src/velo/lang/stdlib/
  httpclient.velo`):** module `httpclient` (R9: one lowercase word, the client
  twin of `http`); tasks `get`, `request` (the HTTP verb is the `method`
  argument), `response_header`; structs `ClientResponse`, `ClientError` (an
  `error struct`, R2/R3); consts `default_timeout_ms`, `max_response_bytes`
  and the error codes `err_bad_url` .. `err_bad_request` (lowercase, `http`'s
  const spelling). **`response_header`, not `header_get`, and why:** `http.
  header_get(req, name)` takes the server's `Request`; the client's lookup takes
  a `ClientResponse`, and a same-named task would shadow one with the other in
  any program that imports both (the `close_conn` lesson, tls.velo). R33's
  `_get` suffix is the lookup convention for a getter on a collection; this one
  is named for the thing it reads, the response header (USER RULING
  2026-10-12: kept as the documented exception to R33's `_get` lookup
  convention). **Pass 2 (gitea #160), same entry:** the keep-alive pool is a
  TASK, `client_session(calls, replies, max_idle, idle_ms)`, spoken to through
  the free tasks `client_request` / `client_get` / `client_stop` (the `client_`
  prefix groups what drives a session, the way `close_conn` / `close_context`
  group `tls`'s; a `Client` struct with methods was rejected -- a struct that
  holds sockets cannot cross a parking call natively, and a method cannot take
  default arguments); the two message structs are `ClientCall` and
  `ClientReply` (`Client` + what they carry, beside `ClientResponse` /
  `ClientError`); `default_max_idle` / `default_idle_ms` follow
  `default_timeout_ms`; `ClientResponse.reused` is a bool named for the
  property; private helpers keep the leading underscore. Enforcement: review.
- **R79 — the shared cancel plan and its trace (gitea #154 S1;
  docs/defer-on-cancel-design.md §4.6): the module `velo/lang/cancel_plan.h`;
  `velo_lang_cancel_plan_t` built by `velo_lang_cancel_plan_create` /
  released by `velo_lang_cancel_plan_destroy`, looked up by
  `velo_lang_cancel_plan_find`, printed by `velo_lang_cancel_plan_print` /
  `velo_lang_cancel_plan_trace`; the obligation `velo_lang_cancel_ob_t` with
  `velo_lang_cancel_ob_kind_t` (`VELO_LANG_CANCEL_OB_DEFER` / `_ERRDEFER` /
  `_SCOPE_JOIN` / `_CALL_JOIN`) and the park point `velo_lang_cancel_park_t`
  with `velo_lang_cancel_park_kind_t` (`VELO_LANG_CANCEL_PARK_<KIND>`, each
  with a kebab-case id from `velo_lang_cancel_park_kind_id` /
  `velo_lang_cancel_ob_kind_id`) and the backend bits
  `VELO_LANG_CANCEL_ON_NATIVE` / `_ON_VM`; the private `velo/lang/waits.h`
  query `velo_lang_waits_t` (`velo_lang_waits_create` / `_destroy` /
  `_call`) with `velo_lang_wait_mode_t` (`VELO_LANG_WAIT_MODE_CHECK` /
  `_NATIVE` / `_VM`) and `velo_lang_wait_reach_t` (`VELO_LANG_WAIT_NONE` /
  `_DIRECT` / `_CALLEE`); and the CLI flag `--dump-cancel-plan`**
  *(SHIPPED)*: `cancel plan` is the design's own term (§4.6, DEC-DC-6) — the
  module is the PLAN, so it takes `create`/`destroy` (it allocates) rather
  than the bare `velo_lang_cancel_plan(...)` the design sketched, and the
  files take the `cancel_plan` spelling beside `scope_mark` / `region_pool`
  rather than the design's `cancelplan`. `_create` returns a
  `velo_error_code_t` and fills an out-pointer (rather than returning the
  pointer like most `include/velo` creates) because it has two distinct
  failures a caller reports differently — an invalid declaration and OOM. `obligation` (abbreviated `ob`, the
  member name of the design's chain) and `park` are §4.1's words; a park's
  `head` is the chain head and an obligation's `prev` the next landing,
  §4.2's edge. `defer_top` / `scope_depth` / `joining_scope` are §4.3's
  explicit triple verbatim. `wait` is S0's word (DEC-DC-1, "a defer body
  cannot wait"), so the shared query is `waits`; `reach` says how a call
  reaches one (directly or through a callee). The flag is `--dump-` like
  `--dump-tokens`, not `--why-not-`: it reports a structure, not a refusal.
  Enforcement: review.
- **R81 — `http.request_body_bytes` / `response_bytes` /
  `response_stream_bytes` / `serialize_response_bytes` / `write_chunk_bytes`,
  the `Response` fields `body_bytes` / `chunks_bytes` / `binary`, and
  `httpclient.response_body_bytes` / `request_bytes` / `client_request_bytes`
  (gitea #363, docs/http-server-design.md section 10, DEC-363-7)**
  (**SUPERSEDED for the `Response` fields `body_bytes` / `chunks_bytes` /
  `binary` by R180**, naming-rulings.md)
  *(SHIPPED; DEC-363-1..7 confirmed by the user 2026-10-13)*: R64's `_bytes`
  SUFFIX for the byte-typed twin of an existing `str` operation, applied to
  the HTTP layer -- each name is the `str` form's own name plus `_bytes`
  (`response` -> `response_bytes`, `write_chunk` -> `write_chunk_bytes`,
  `request` -> `request_bytes`). The two accessors name what they return
  from what (`request_body_bytes(req)`, `response_body_bytes(r)`), free
  tasks beside `header_get(req, name)` / `response_header(r, name)` (the
  modules' "free-task API, not struct methods" convention). The fields are
  the `str` fields' names plus `_bytes`, and `binary` names the property the
  flag records, like `chunked` beside it. Enforcement: `api_documented`
  (every public task carries a docstring) + review.
- **R82 — request channels (gitea #207 S1; docs/http-resources-design.md
  §3.2, §9): the type spelling `Chan[Req, Resp]`; the builtins `ask` and
  `reply`; the C runtime module `velo/lang/reqchan.h` — the call cell
  `velo_lang_call_t` (+ its slot destructor `velo_lang_call_slot_dtor`), the
  per-task state `velo_lang_reqstate_t` (`asking`, the owed table of
  `velo_lang_owed_t`) with `velo_lang_reqchan_ask_post`,
  `velo_lang_reqstate_ask_ready` / `_ask_take` / `_owes` / `_accept` /
  `_reply_take` / `_fini`; the one predicate `velo_lang_chan_type_is_request`
  (`velo/lang/chan.h`, beside `velo_lang_chan_elem_is_byref`) and the scalar
  slot codec `velo_lang_chan_pack` / `_unpack`; the VM opcodes `CHAN_ASK` /
  `CHAN_REPLY` / `CHAN_RECV_CALL`; codegen's `node_is_chan_ask` /
  `node_is_chan_reply` / `node_chan_is_request` /
  `node_has_reqchan_op` / `node_is_reqchan_obligation_op` /
  `chan_op_payload_type` / `stmt_is_chan_reply`, `CG_STMT_CHAN_REPLY`,
  `lower_chan_reply`, the latch `native_has_reqchan`, the emitted member
  `velo__rq`, and (gitea #1638) a called callee's borrow of its caller's
  owed table: the predicate `task_borrows_caller_owed`, the member
  `velo__borrow_rq` (the `velo__borrow_<pool>` family) and the run_fn alias
  `velo__owed`** *(SHIPPED)*: `Chan[Req, Resp]` is R2's container spelling
  with two parameters, `Dict[K, V]`'s; `ask` / `reply` are R11's
  free-function concurrency family beside `send` / `recv` (a verb each, no
  `chan_` prefix — the channel is the first argument, as for `send`).
  `reqchan` abbreviates REQUEST CHANNEL the way `cgchan` names the C
  backend's channel runtime; a `call` is one in-flight ask (the design's
  word), `owed` / `owes` are §3.2's obligation ("a reply is now OWED"), and
  `accept` is the recv-side take that records one — distinct from a
  socket `accept`, which no reqchan name collides with (the prefix scopes
  it). `_fini` settles a zero-initialised embedded state (the `init`-less
  `destroy`-less pooled-state idiom of the task pools; nothing is
  allocated by a create). The VM opcodes keep the `CHAN_` family prefix;
  `RECV_CALL` says the recv takes a call. `Resource`, `mount`,
  `serve_resource`, `path_tail`, `max_queue` are S2's (§9). S2a:
  codegen's `cg_chan_field_share_set` (whether a struct's `Chan` field is
  shared across a boundary — `cg_crossing` suspends it on the edges out of
  a child) and the placement walk's `pw_satisfier` / `reach` (a protocol's
  REACHABLE satisfiers, prune.h's set). Enforcement: review.
- **R83 — the WebSocket family (gitea #206; docs/websocket-design.md §4,
  DEC-206-13, USER RULED 2026-10-13): modules `hashlib`, `base64`,
  `websocket`; tasks `sha1`, `sha1_hex`, `b64encode`, `b64decode`, `ws_recv`,
  `ws_send_text`, `ws_send_binary`, `ws_ping`, `ws_close`, `ws_connect`,
  and `http`'s `is_upgrade` / `accept_key` / `pass_through`; types
  `WsHandler`, `WsMessage`, `WsError`, `NoUpgrade`; consts `TEXT` / `BINARY`
  / `CLOSE`, `default_max_message_bytes` / `default_recv_timeout_ms` /
  `default_send_timeout_ms`; S2's TLS twins
  `ws_recv_tls` / `ws_send_text_tls` / `ws_send_binary_tls` / `ws_ping_tls`
  / `ws_close_tls` / `ws_connect_tls`** *(SHIPPED: S1a `hashlib`/`base64`,
  S1b the rest, S2 the twins -- R44/R45's `_tls` suffix on each plain
  name)*: module names are R9's one lowercase
  word, `hashlib` / `base64` and their task names borrowed from Python under
  R3's "borrowed names keep" clause (`sha1_hex` is Python's `hexdigest()`
  folded into a free task, since a digest here is plain `bytes`, not an
  object). The `ws_` prefix is R11's free-function I/O family over a
  BORROWED `Socket` (the `sock_` precedent): the handle has no method
  surface, and a struct holding a `Socket` with parking methods does not
  lower natively today (design §7, fence 1). `WsHandler` / `NoUpgrade` live
  in `http` beside `Handler` because they reference `Request`, and so does
  `pass_through` (it builds the `Response` `NoUpgrade.accept` returns;
  `websocket` imports `http`, never the reverse). `ws_connect(host, port,
  path, host_header, timeout_ms) -> Socket ! WsError` (SUPERSEDED:
  `io_timeout`) is the design's
  shape (a `Socket` result crosses a parking call since gitea #238). The
  three `default_*` consts follow
  `http`'s `default_read_timeout_ms` spelling. Keyword parameters:
  `timeout_ms` (the unit in the name, `httpclient.get`'s precedent -- not
  `http`'s older unsuffixed `read_timeout`; SUPERSEDED by R208,
  naming-rulings-2.md: `io_timeout`), `max_message_bytes`,
  `expect_masked` and `mask` (the ROLE, DEC-206-9), and `closing` (this side
  already sent its Close, so `ws_recv` does not echo the peer's). Fields:
  `WsError{msg, close_code, io_code}`, `WsMessage{kind, text, data,
  close_code, close_reason}` -- `close_code` names the RFC 6455 status in
  both, `io_code` the `IoError` code.
  `TEXT`/`BINARY`/`CLOSE` are ALL_CAPS module consts (the one exception to
  `http`'s lowercase consts, ruled with DEC-206-13): they ARE the RFC 6455
  opcode table, and read as one. `b64decode`'s error struct is R164's
  `Base64Error`. Enforcement: review.
- **R84 — `http.ChunkSource` / `BytesChunkSource` / `EmptySource`, their
  methods `next_chunk` / `next_chunk_bytes`, `response_source` /
  `response_source_bytes`, and the `Response` fields `pulled` / `source` /
  `source_bytes` (gitea #257, docs/http-server-design.md section 12)**
  (**SUPERSEDED for `EmptySource` and the fields `pulled` / `source` /
  `source_bytes` by R180**, naming-rulings.md)
  *(SHIPPED; DEC-257-1..9 await the user)*: the protocols are R2 CapWords
  nouns for what they ARE (a source of chunks), the binary twin taking R64's `bytes`
  qualifier as a PREFIX because a type name has no `_suffix` form
  (`BytesChunkSource`, spelled as the `bytes` type itself, cf. Python's
  `BytesIO`); `EmptySource` names its one
  behaviour (ends at once), like `NoUpgrade`. `next_chunk` is a verb phrase
  on the source (R3), `next_chunk_bytes` its R64 twin -- distinct names, so
  one struct may satisfy both protocols. `response_source` extends the
  `response_<what>` constructor family by the body's KIND (`response_json`,
  `response_stream`), `_bytes` per R81. `pulled` says how the body is
  obtained, beside `chunked`/`binary`. Enforcement: review.
- **R85 — the socket-readable `select` arm (gitea #461): the arm spelling
  `case readable(<Socket or TlsConn name>):`; the AST kind
  `VELO_AST_READABLE`; the VM opcodes `SELECT_READABLE` /
  `SELECT_READABLE_TLS` and outcome `VM_OUTCOME_SELECT_IO`; the core park
  `velo__io_wait_receive` (+ `_checked`, the macro
  `VELO_TASK_IO_WAIT_RECEIVE`) and the scheduler counter
  `io_receive_waiters`; the readiness seams `velo_lang_socket_select_ready`
  / `velo_tlslang_select_ready` and the shim's `velo_tls_conn_pending`;
  codegen's `select_is_futureless`, `lower_select_readable_fd`,
  `emit_select_io_park`, `emit_domain_deadline_park_on`; the checker's
  exported `tc_type_is_extern_handle`** *(SHIPPED)*: `readable` is a
  CONTEXTUAL word (no lexer row, `priority`'s precedent), recognised only as
  `case readable(` -- `case readable = await f:` still binds a variable
  named `readable` -- so it reserves nothing in user scope. It is an
  adjective naming the CONDITION the arm waits for, the way `timeout` names
  its arm's condition, and the call-like parentheses mark the handle as the
  arm's operand (no binding: the arm body does its own read, R11's
  free-function I/O). Python's `select.select` readable-list is the
  borrowed meaning. `SELECT_READABLE[_TLS]` keep the `SELECT_` opcode family
  prefix beside `SELECT_TRY`; `_TLS` is R44/R45's suffix for the TLS twin.
  `velo__io_wait_receive` is the `velo__io_wait` family + `receive`, the
  mailbox half it adds (`velo_task_receive_timeout`'s word); the macro is
  `VELO_TASK_IO_WAIT` + `_RECEIVE`. `select_ready` names the question
  (`is this arm ready`) on each handle's own module prefix;
  `velo_tls_conn_pending` is OpenSSL's `SSL_pending` on the shim's
  `velo_tls_conn_` prefix. `futureless` says what the select lacks (a
  future arm) and so why it needs no Domain. Enforcement: review.
- **R86 — `http.serve_tls` / `http.serve_ready_tls` (gitea #460)**
  *(SHIPPED)*: R45's `_tls` SUFFIX on the plain name, as every TLS twin in
  `http`/`websocket` takes it (`read_request_tls`, `ws_recv_tls`) --
  `serve_ready_tls`, not `serve_tls_ready`, because the twin is of
  `serve_ready` as a whole. The new parameter is `ctx: TlsContext`, second,
  right after `port` (what the listener needs, then what each session
  needs, then the `Handler`); every other parameter is `serve`'s, same
  names, same order, same defaults. Module-private helpers
  `_serve_loop_tls` / `_handle_conn_tls` follow the same suffix rule.
  Enforcement: review.
- **R87 — the shared exit plan, its walk and the bytecode listing (gitea
  #563 S0; docs/convergence-root-cause-design.md §5): the module
  `velo/lang/exit_plan.h`; `velo_lang_exit_plan_t` built by
  `velo_lang_exit_plan_create` / released by `velo_lang_exit_plan_destroy`,
  looked up by `velo_lang_exit_plan_find`, printed by
  `velo_lang_exit_plan_print` / `velo_lang_exit_plan_trace`; the escape
  `velo_lang_exit_t` with `velo_lang_exit_kind_t`
  (`VELO_LANG_EXIT_RETURN` / `_FAIL` / `_PROPAGATE` / `_BREAK` /
  `_CONTINUE` / `_FALL_THROUGH`) and the obligation `velo_lang_exit_ob_t`
  with `velo_lang_exit_ob_kind_t` (`VELO_LANG_EXIT_OB_DEFER` / `_ERRDEFER` /
  `_JOIN` / `_GEN_FREE` / `_REWIND`), each with a kebab-case id from
  `velo_lang_exit_kind_id` / `velo_lang_exit_ob_kind_id`; the Debug-only
  recorder `velo_lang_exit_rec_sink_t` (`velo_lang_exit_rec_install` /
  `_begin` / `_note`, the macros `VELO_LANG_EXIT_REC_BEGIN` / `_NOTE`, the
  backend ids `VELO_LANG_EXIT_REC_VM` / `_NATIVE`) and the backends' key
  fields `exit_rec_key` (helpers `exit_rec_enter`, `cg_exit_rec_enter` /
  `cg_exit_rec_stmt`); the private `velo/lang/plan_walk.h` walk
  `velo_lang_plan_walk` with `velo_lang_plan_escape_t` /
  `velo_lang_plan_loop_t` / `velo_lang_plan_escape_fn`; the listing
  `velo/lang/bytecode_dump.h`'s `velo_lang_bytecode_dump`; and the CLI flags
  `--dump-exit-plan` / `--dump-bytecode`** *(SHIPPED)*: R79's shape
  verbatim with `exit` for `cancel` — `exit plan` is the design's own term
  (§3.4: "first table: exit edges"), the module is the PLAN so it takes
  `create`/`destroy`, and `_create` returns a `velo_error_code_t` with an
  out-pointer for R79's reason. An escape is an `exit` (the noun the design
  and the emitters already use: `emit_exit_defers`); `ob` is R79's
  abbreviation of obligation; `propagate` names the `!` edge (the
  checker's word for it); `fall_through` is the Domain body's own end, the
  word compiler.c and codegen_async_domain.c's comments use. `rec`
  abbreviates the recorder, which RECORDS what a backend emitted; `begin` /
  `note` are its two events. `plan_walk` is the walk BOTH plans share, so it
  takes the family's `velo_lang_plan_` prefix rather than either plan's.
  `--dump-bytecode` follows `--dump-tokens` / `--dump-cancel-plan` (`dump`
  + the thing printed); `bytecode_dump` is the module that prints it.
  Enforcement: review.
- **R88 — `With`, `Match` / `MatchArm` / `Pattern` / `PatKind` (gitea
  #372, the `ast` module's third curation pass)** *(SHIPPED)*: `With` and
  `Match` are `Stmt` variants named after the `velo_ast_kind_t` they
  reflect (R2 CapWords, R66's shelf). `With.name` is the domain variable
  (`as d`); `has_deadline`/`deadline` and `has_isolate`/`isolate` are R61's
  presence-bit idiom, once per optional argument of `Domain(...)`.
  `MatchArm` (`pattern`, `has_guard`/`guard`, `body`) is the curated
  `case` arm, named for what it is in `Match.arms` rather than after the
  internal `MATCH_CASE` kind (a `case` is also a `select` arm, which this
  is not). `Pattern` is a plain recursive struct like `Type` (`kind`,
  `name`, `literal`, `subpatterns`), not a sum, mirroring the compiler's
  one PATTERN kind with a kind tag; `literal` is R66's 0-or-1 `List` idiom
  (`Type.qualifier`/`func_ret`). `PatKind` members `WILDCARD`/`CAPTURE`/
  `LITERAL`/`STRUCT`/`OR` are R3 UPPER_CASE enum members whose ordinals
  equal the compiler's own pattern kinds. Enforcement: review only, as for
  R61/R66.
- **R89 — the crossing table's semantic half (gitea #563 S7 / #344;
  docs/crossing-table-design.md "S3 as built"): the module
  `velo/lang/crossing.h`; the edge enum `velo_lang_cross_edge_t` (R76's,
  extended to all eight edges: `VELO_LANG_CROSS_SPAWN_ARG` /
  `_SYNC_ASYNC_ARG` / `_METHOD_RECEIVER` / `_SYNC_ASYNC_RESULT` /
  `_AWAIT_RESULT` / `_SELECT_CAPTURE` / `_CHAN_ELEM` / `_PFOR_BUFFER`); the
  row enum `velo_lang_cross_row_t` (`VELO_LANG_CROSS_ROW_SCALAR` / `_CHAR` / `_ENUM` /
  `_STRING` / `_CHAN` / `_SOCKET` / `_FILE` / `_STRUCT` / `_SUM_PROTOCOL` /
  `_TUPLE` / `_CONTAINER` / `_ARRAY` / `_ERRUNION` / `_OTHER` /
  `_UNRESOLVED`) and its classifier `velo_lang_cross_row_of`; the mode enum
  `velo_lang_cross_mode_t` (`VELO_LANG_CROSS_MODE_SHARE` / `_COPY` /
  `_BORROW` / `_MOVE` / `_REFUSE`); the proof enum `velo_lang_cross_req_t`
  (`VELO_LANG_CROSS_REQ_NONE` / `_READ_ONLY` / `_RW_DIRECT` /
  `_CHECKER_MOVE` / `_NO_FURTHER_SPAWN`, codegen's former `CG_CROSS_REQ_*`
  verbatim); the cell `velo_lang_crossing_t` and the lookup
  `velo_lang_crossing`; `velo_lang_chan_elem_is_byref` moved here from
  `velo/lang/chan.h` unchanged; the checker's `tc_project_kind` and codegen's
  `cg_cross_row`** *(SHIPPED)*: R76 already took `velo_lang_cross_` for the
  crossing vocabulary, so the table extends that stem rather than opening a
  second one, and R76's two-edge enum becomes the full one (its enumerator
  spelling kept, so no reader of the copy-class table changed). The type
  axis is a ROW (the table's own word: "rows = type classes", the crossing
  design) because R76's `velo_lang_cross_class_t` already names the
  copy-class FATE (WORD / COPIED / SHARED); `_row_of` follows
  `velo_lang_cross_class_of`. Modes keep codegen's verbs (`SHARE` / `COPY` /
  `BORROW` / `MOVE`, R76's past participles describe a value's fate, the
  verbs a crossing's action); `REFUSE` is the semantic "does not cross"
  where codegen's `DECLINE` stays the native answer (`CG_CROSS_MODE_DECLINE`,
  which also covers a native capability limit). `crossing` (the cell, the
  lookup) is codegen's `cg_crossing` / `cg_crossing_t` lifted under the
  `velo_lang_` prefix. `tc_project_kind` exposes the checker's existing
  `project_kind` under the checker's `tc_` prefix. Enforcement: review.
- **R91 — `.copy()` (gitea #808, docs/mutability-design.md 2.1; 2026-10-24).**
  `copy` is a lowercase, R3-borrowed method (Python's `list.copy()` /
  `dict.copy()` / `set.copy()` spelling, which is also a SHALLOW copy), and a
  method per R11 (methods are for container ops). Its twin `deepcopy`
  (#809) borrows the `copy.deepcopy` word the same way. Because `.copy()` is
  the builtin on every list, dict, set, struct, sum, protocol and array, a
  struct method or protocol slot NAMED `copy` is refused by the checker
  (DEC-802-5); a free task named `copy` is unaffected. Enforcement: the
  checker.
- **R92 — `.deepcopy()` (gitea #809, docs/mutability-design.md 2.3;
  2026-10-24).** `deepcopy` is the R3-borrowed `copy.deepcopy` word (one word,
  no underscore, as Python spells it), a method per R11, the twin of R91's
  `copy`. A struct method, protocol slot or function-typed field NAMED
  `deepcopy` is refused by the checker, as for `copy`. Enforcement: the
  checker.
- **R93 — the `@extern` boundary names `c_long` / `c_ulong` (gitea #649,
  2026-10-29; ruled by the user).** The `c_` prefix marks a C-ABI
  TARGET-WIDTH type: C's own `long` / `unsigned long`, whose width is the
  target ABI's (8 bytes on LP64, 4 on Windows LLP64). `i8`..`u64` /
  `f32` / `f64` stay the fixed-width family (R3), so a name with `c_` is
  never a fixed width. Future target-width rows (`c_int`, `c_size_t`)
  follow the prefix. The bare `long` / `ulong` are not accepted (an
  unknown type, no alias). Reserved in the `@extern` signature path only,
  as the family is. C side: `VELO_EXTERN_LONG` / `VELO_EXTERN_ULONG` (the
  row IDs name the C type, beside `VELO_EXTERN_I64`) and
  `VELO_EXTERN_LONG_SIZE` keep their names. Enforcement: review.
- **R94 — the curated `Ident` gains `builtin` (gitea #445, 2026-10-29;
  user-ruled).** `Ident(name, pos, builtin)`: `builtin: bool = False`,
  appended AFTER `pos` (a defaulted trailing field; `pos` stays the
  field a positional pattern names second). `builtin` is the lowercase noun
  the front end's own docs use for the pinned callee (#442, `velo_ast_pin_
  builtin_callee`): True = this name is the builtin of that name and a user
  binding in scope does not capture it. Reflect sets it from the pin, reify
  re-pins. BREAKING for a macro with a positional `case Ident(name, pos):`.
  Enforcement: review.
- **R95 — `read(f, n)`, the bounded chunk read on a File (gitea #298).** The
  existing free-function `read` (R11's I/O family) takes an optional second
  argument: `read(f)` is the whole remainder, `read(f, n)` at most `n` BYTES as
  a `str` (raw bytes, like `read(f)` and `sock_read`), `""` only at EOF, a
  short read normal, `n <= 0` a fault. One name, an arity overload, rather
  than a `read_chunk`: the result type is the same `str` either way (unlike
  R64, where the result type differs), and `n` is the `max` of `sock_read`.
  The `bytes`-typed twin, if wanted, is `read_bytes` on R64's `_bytes` suffix
  (not added: file I/O is #123). Enforcement: checker (the `read` arm) +
  the codegen-parity pins `read_chunk_*`.
- **R99 — the `signals` module (gitea #936, 2026-11-02).** `signals`, not
  Python's `signal`: Python's module installs handlers that run code, this one
  hands Ctrl-C to a channel, and a borrowed name would promise the borrowed
  behaviour (the R18/R24 precedent). `interrupts()` is a plural noun for what
  the channel carries. `catch_interrupts(ch)` / `release_interrupts(ch)` are a
  verb pair over a channel the program owns, not an R7 getter/setter (nothing
  is read back), with `release` as in a held resource. The value sent is 2,
  SIGINT's number, which is also Windows' Ctrl-C under velo's mapping
  (`VELO_STOP_SIGNAL_INT`), so the value means the same on every platform.
- **R98 — the `subprocess` module (gitea #266, 2026-11-01).** `run`, `call`,
  `wait` and the fields `stdin`/`stdout`/`stderr` are the Python spellings (R3).
  `spawn` is a keyword, so the start of a command is `start`. `Process` and
  `Completed` name what they hold; `Completed` drops Python's `CompletedProcess`
  prefix because the module already says process. The global builtin
  `subprocess_socket` is module plumbing: it takes a descriptor out of the
  module's spawn table, never an fd from a program (C16 stands).
- **R96 — `listen_shared` and `accept_loops=` (gitea #913, 2026-10-31).**
  `listen_shared(port)` keeps R11's bare verb family with a trailing
  qualifier; `shared` says what the caller gets (a port others share), not the mechanism
  (`SO_REUSEPORT`). `accept_loops` on `serve`/`serve_ready` counts what it
  starts, in the plural of `max_conns`. C side:
  `velo_ipc_listen_tcp_shared`. Enforcement: review.
- **R97 — `@module_task`, a further entry of a `--emit-module` unit (gitea
  #338, RULED 2026-11-01).** R5 governs it: an attribute, lowercase, its two
  words joined by `_` as `compile_error` joins its own. It names what the task
  becomes, not what the emitter does to it. Argless. The manifest's lookup key
  is the task's velo name, as it is for `main`. `@export` was not reused
  because the same text would then mean a C function under `--emit-lib` and a
  task here, and an unmarked rule (every public task of an entry shape) would
  let a new helper widen the ABI silently.
- **R90 — the `cuda` module, `sys.has_library` and the uncounted `@extern`
  `Array[T]` (gitea #426 / #748, 2026-10-23).**
  - `cuda` — R9, the vendor API's own lowercase name, the `sqlite3` / `pq`
    shelf. Surface: `is_available` (R5 predicate; PyTorch's borrowed
    `torch.cuda.is_available` spelling, R3), `open_device` / `close_device`,
    `compile`, `unload`, `alloc` / `free_buffer` (`free` alone would read as
    the C allocator), `upload` / `download`, `args` + the `Args` methods
    `buffer` / `i32` / `f32` (the C parameter type each appends), `launch`;
    structs `Device` / `Kernel` / `Buffer` / `Args`, error `CudaError`
    (`code` / `message`, R3). The `_`-prefixed bindings keep the C names'
    words (`_mem_alloc`, `_nvrtc_compile`).
  - `sys.has_library` — R5 `has_` predicate, beside `args` / `getenv`.
  - C side: `velo_cuda_args_*` in `include/velo/cuda_args.h` (create /
    destroy / set_<type> / params / cell / cstr, the init-create-destroy
    policy), `velo_os_has_library` beside `velo_os_getenv`, and
    `VELO_EXTERN_ARRAY_PTR` beside `VELO_EXTERN_U8_BUF` (a shape named by
    what crosses: the array's pointer). Enforcement: review.

## Rulings from R100 on

The rulings R100 onward live in [naming-rulings.md](naming-rulings.md) (R100-R199)
and [naming-rulings-2.md](naming-rulings-2.md) (R200 on) and are as normative
as the rules above; new rulings are appended to the last one. R numbers are
unique across all the naming files (gate `naming_rules_unique`).
