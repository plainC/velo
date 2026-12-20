<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Recursive `List[<sum>]` lowering and a real JSON library (gitea #69) — design round

## Current state (2026-10-10): epic COMPLETE (gitea #69, JL-S1..S5 all landed)

Status: SHIPPED 2026-09-11 per the doc's STATUS banner and git log. The body
below the RULINGS section is the original report-only design round and is
now a record, not a plan. Line numbers cited inside it (`:24369` etc.) were
against `af4acc9b` and are stale.

Landed (hashes seen in git log, gitea #69), in the RULED run order
S1 -> S3 -> S2 -> S4 -> S5 (DEC-JL-6), not the section 6 numbering:
- a05ffedc design round, DEC-JL-* ruled
- JL-S1 96d6204e cycle guard on the boundary-copyability walk: recursive
  List[<sum>] / List[<protocol>] lowers, crossing declines by name
- JL-S3 3edb551b map-threaded cgproto copy: recursive value crosses a
  spawn/await/Chan boundary, cycles terminate, sharing preserved
- JL-S2 8cd34453 json v2 as a real recursive DOM; DAP server migrated in
  the same commit (also fixed 3 compiler gaps: bare sum/protocol OK type in
  `T ! E`, eu_emits_same_typedef, loader.c mod_id on SUM_DECL variants)
- JL-S4 308efdb1 ast module un-cons-listed (FieldList -> List[Field] etc.)
- JL-S5 1c7c7df8 docs closer (STATUS: SHIPPED)

Decisions: DEC-JL-1..8 all ruled (DEC-JL-3 identity-map graph copy, no
depth cap; DEC-JL-5 full consumer scope; DEC-JL-6 order). Nothing open.

Residue (section 7 "Follow-ups found by this round (NOT this epic)"); I did
not verify any of these as fixed or filed:
- List identity not tracked by container copies (a List shared by two
  fields copies twice); no velo surface observes it today.
- Deep same-type chain overflows the C stack on copy (a JSON document
  nested ~100k deep); fix sketched as an iterative explicit-stack walk like
  @derive[iter]. Later commit 0f87405c mentions "iterative converters" for
  @export lists only; whether the copy walk changed: unverified.
- tools/parity.sh driver assumed `main` returns (async `task main():` with
  no `-> int` gave exit 4); doc itself says unverified precondition-vs-gap.
- json v2 and the DAP server may have had later changes (e.g. gitea #142
  commit 6d44ada7 touches lib/json, the C parser, not the velo stdlib
  module); relation unverified.

**Next slice reads:** "RULINGS (user, 2026-09-10)"; "3. The mechanism today,
in one page"; "DEC-JL-2 - The emitter: the cgproto edge becomes a graph
edge" and "DEC-JL-3 - Soundness on a cyclic VALUE graph" if touching the
copy helpers; "7. Follow-ups found by this round (NOT this epic)" for any
residue slice. Companion: docs/lowering-gaps-design.md section 3.1.


**STATUS: SHIPPED (2026-09-11) — the whole ruled ladder landed on master:
JL-S1 the analysis cycle guard `96d6204e` (recursive `List[<sum>]`/
`List[<protocol>]` LOWERS, crossing declines by name; also fixed a pre-existing
`struct_satisfies_protocol` soundness bug); JL-S3 the map-threaded cgproto copy
`3edb551b` (the recursive value now CROSSES a spawn/await/Chan boundary — cycles
terminate, sharing preserved — closing the live p4c divergence); JL-S2 `json`
v2 as a real recursive DOM + the DAP migration `8cd34453` (the flagship dogfood,
which itself found+fixed three compiler gaps — a bare sum/protocol OK type in a
fallible `T ! E`, the `eu_emits_same_typedef` mislowering that admission
exposed, and a `loader.c` `mod_id`-on-`SUM_DECL`-variants gap); JL-S4
un-cons-listed the `ast` module outright `308efdb1` (`FieldList`/`ExprList`/… →
`List[Field]`/`List[Expr]`/…, every macro walk now an ordinary `for`-in);
JL-S5 this docs closer. The original design round below was report-only.**

## RULINGS (user, 2026-09-10)

All DEC-JL-\* ruled AS RECOMMENDED, with ONE change to execution order:

- **DEC-JL-3 (cyclic values): RULED — identity-map graph copy.** Cyclic
  recursive values are a first-class capability; the native deep-copy threads
  an identity map exactly as struct graph-nodes do, so a cycle copies to a
  cycle, terminates by construction, native matches the VM, and the p4c
  divergence is closed. No runtime depth cap, no refusal.
- **DEC-JL-5 (consumer scope): RULED — FULL scope.** The epic removes every
  workaround the gap caused: the lowering fix, then `json` v2 as a real
  recursive DOM with the DAP migration in the same commit, then un-cons-listing
  the `ast` module (JL-S4). Per the fix-don't-go-around policy (user
  2026-09-10). Nothing stays on a workaround.
- **DEC-JL-6 (order): RULED — S1 → S3 → S2 → S4 → S5** (NOT the doc's original
  S1→S2→S3). Both halves of the lowering land FIRST — JL-S1 the analysis guard
  (crash gone, named decline), then JL-S3 the map-threaded crossing copy
  (admits `List[<sum>]` across a spawn + closes p4c) — BEFORE JL-S2 rewrites
  `json` into a recursive DOM, so the new DOM works across spawn boundaries
  from day one. Then JL-S4 un-cons the `ast` module, JL-S5 docs closer. The
  slice IDs below are unchanged (JL-S3 is still "the threaded copy"); only the
  run order is S1, S3, S2, S4, S5. JL-S3 keeps the full independent review
  (riskiest). NOTE the JL-S1 two-step (DEC-JL-1): S1 answers a cgproto
  re-entry as NOT-copyable (named decline); JL-S3 flips it to assume-copyable
  in the same commit that threads the identity map — never a commit where the
  analysis promises a copy the emitter cannot make.
- **DEC-JL-1, -2, -4, -7, -8: RULED as recommended** (analysis guard threads
  the visited-path stack across the sum boundary; the cgproto edge becomes a
  map-threaded graph edge; scope = `List[<sum/protocol>]` at any wrapper depth,
  deferring dict-values/`Set[sum]`/tuples-at-boundary/select-capture; naming per
  §DEC-JL-7; doc lives here per §DEC-JL-8).

This is the self-recursive extension of the lowering-gaps epic
(`docs/lowering-gaps-design.md`, SHIPPED) and is written as its own document
rather than an LG-S8 section because its deliverable is wider than one
lowering slice: the lowering fix, a rewrite of `src/velo/lang/stdlib/json.velo`
into a recursive DOM, the DAP server's migration, and the un-cons-listing of
the `ast` module. Decisions are numbered **DEC-JL-\***, slices **JL-S\***.

## 0. Headline

- **Every root-cause claim in the brief verifies against the code**, with two
  corrections that SHRINK the work (§2): the emitter has no emit-once problem
  (its copy helpers are emitted by flat loops over declarations, forward-
  declared already — the only recursion is in the ANALYSIS), and a bare
  sum/protocol struct field is not merely "safe" but makes its struct
  non-boundary-copyable (a stale exclusion from before `velo_cgproto_copy`
  existed).
- **The crash is reproduced** (probe p1: VM prints `6`, `--emit-c` dies with
  SIGSEGV, rc 139) and **a cyclic VALUE is constructible on the VM** (probe p2:
  `c.args.append(c)` builds `Call` → `args[0]` → the same `Call`; probe p3 the
  same through a bare sum field). So the runtime deep-copy WOULD need a cycle
  guard once the shape is admitted — and it already has one for struct edges
  (the `velo__seen` map); the design threads it through the sum edge.
- **A pre-existing, live backend DIVERGENCE was found on the way** (probe p4c,
  `tools/parity.sh` exit 5): a `List[Shape]` holding the SAME object twice
  loses that sharing when it crosses a `spawn` natively — the VM's same-sum
  `==` (reference identity) answers `True` in the child, native answers
  `False`. Cause: LG-S6's per-element dup copies each element through the
  PUBLIC `velo_cguser_copy_<V>` wrapper, which seeds a FRESH `seen` map per
  element (`codegen.c:23016`, `:22962-22972`, `:21750-21773`). This is the
  costliest defect class (`feedback_backend_divergence`), it is exactly the
  mechanism that would loop forever on p2's cycle, and DEC-JL-3's fix closes
  both at once.
- **Recommended ladder (5 slices, single lane):** JL-S1 the analysis cycle
  guard with a NAMED boundary decline for the recursive case (tiny; unblocks
  both dogfoods) → JL-S2 `json` v2 as a recursive DOM + the DAP migration in
  the same commit → JL-S3 the map-threaded cgproto copy (admits the recursive
  crossing, retires the bare-field exclusion, fixes the p4c divergence —
  the riskiest slice, full independent review) → JL-S4 un-cons-list the `ast`
  module → JL-S5 docs closer. §6.

## 1. The ask

Gitea #69: "Fix JSON package" — make the C backend lower a `List[<sum>]`
field reachable from a member of that same sum, so `json.velo` can be a real
recursive library instead of the flat node table it is today, and (standing
FIX-don't-go-around policy, user 2026-09-10) remove the workarounds that
exist only because of the gap: the flat `JsonDoc` table and the `ast`
module's `Nil`/`Cons` lists. The backlog row (`docs/backlog.md:5345-5363`)
already names the pin: `Call.args: List[Expr]` must lower and run VM==native,
plus `tools/parity-asan.sh`.

## 2. Verification of the root-cause claims (file:line against `af4acc9b`)

| # | Claim in the brief | Verdict | Evidence |
|---|---|---|---|
| 1 | The `CT_SUM`/`CT_PROTOCOL` list-element arm of `container_crosses_boundary_ok_rec` calls `cgproto_type_boundary_copyable(cg, t->elem)` WITHOUT the `path`/`depth` guard | **VERIFIED** | `codegen.c:7496-7510`; the sibling struct arms at `:7479`, `:7493`, `:7523` DO pass `path, depth` |
| 2 | `cgproto_type_boundary_copyable` → `sum_decl_boundary_copyable` → the PUBLIC `struct_decl_boundary_copyable`, which resets to a fresh `path` at depth 0, so the guard at `:7753-7757` never fires | **VERIFIED** | `:8253-8269` → `:8170-8184` (`:8179` calls the public entry) → `:7811-7848` (`:7813` fresh `path[]`, `:7847` depth 0). The protocol twin is identical: `:8228-8244`, `:8239` |
| 3 | Reached from an always-on emit path — `program_has_struct_graph_copy` runs `struct_decl_boundary_copyable` on every struct, so declaring + building the type crashes emit with no spawn/await | **VERIFIED** | `:8115-8120`, called at `:24155` (prelude decision); the same public entry is also called per struct by the forward-decl loop `:24645`, the copy loop `:24680`, `emit_native_sum_copy` `:22957` and `:22840`. Probe p1 has NO spawn and crashes |
| 4 | Asymmetry — a bare `ExprCons.tail: ExprList` field is `CT_SUM`, hits the `return false` at `:7528` and stops; only the LIST element arm recurses | **VERIFIED, and STRONGER than stated** | `struct_decl_boundary_copyable_rec` `:7764-7805`: a `CT_SUM`/`CT_PROTOCOL` field is not scalar/string/struct, so it goes to `container_crosses_boundary_ok_rec`, whose final `return false` (`:7528`) makes the WHOLE STRUCT non-boundary-copyable. So a struct with a bare sum/protocol field lowers (probe p3, `--why-not-native` silent) but can never cross a spawn/await today. The exclusion is the pre-cgproto "Chan / Func / Protocol / range / any field: a fat pointer whose env/obj can … dangle" bullet at `:7687-7689` — stale since `velo_cgproto_copy` (`:22933`) can deep-copy exactly that pair. **Also: a `Dict[K, <sum>]` field does NOT crash** — the dict arm (`:7513-7526`) returns false for a cgproto value before recursing. The crash is exactly and only `List[<sum/protocol>]` |
| 5 | The `velo_cgproto` cell already covers the REPRESENTATION; the per-element deep copy terminates on finite data; only the cycle-guarded analysis + emit-once discipline is missing | **VERIFIED for the representation; CORRECTED for "emit-once"** | Representation: `docs/lowering-gaps-design.md` §3.1, DEC-LG-1/6/7; `velo_cgproto_slot_get` `:24369-24377`. **There is no emit-once problem**: the copy helpers are emitted by FLAT loops over `cg->prog->items` — forward decls `:24636-24672`, bodies `:24677-24699`, `velo_cgproto_copy`/`velo_cglist_proto_dup` once each at `:24721-24724`, forward-declared in the prelude at `:24389-24395` — none of them recurses over the type graph. Mutually-recursive C already compiles (the `:24636` comment says so for `A <-> B`, `List[Tree] <-> Tree__rec`). What IS missing at run time is a cycle guard across the cgproto edge — see claim 6 |
| 6 | (implicit in DEC 3) The deep copy terminates on a tree; whether a cycle can exist is open | **A cycle CAN be built, and sharing is ALREADY lost** | p2: `mut c = Call("f", []); c.args.append(c)` runs on the VM (`len == 2`, `args[0]` matches `Call("f", 2 args)`). p3: `n.inner = n` through a bare sum field runs on the VM. p4c: `[c, c]` across a spawn — VM `True`, native `False` (`parity.sh` exit 5, **DIVERGE**). Mechanism: `velo_cglist_proto_dup` (`:23014-23019`) → `velo_cgproto_copy` (`:22962-22972`) → the public `velo_cguser_copy_<V>` (`:21750-21773`), which seeds a fresh `velo__seen` per call; the sum edge is not a graph edge (`field_ref_struct` `:7857-7879` returns NULL for a cgproto element, so `struct_is_graph_node` `:8064` never sees it) |

Empirical runs (all caged, `build/src/velo` as built at HEAD, nothing
rebuilt): p1 VM `6` / emit-c **SIGSEGV rc 139**; p2 VM `2`, `f 2` (the cycle)
/ emit-c SIGSEGV; p3 VM `cyclic` / emit-c rc 0 (lowers); p4c **DIVERGE**
native `True False` vs VM `True True`.

## 3. The mechanism today, in one page

Three layers, and only the first is recursive:

1. **Analysis** (pure predicates over declarations). `struct_decl_boundary_
   copyable[_rec]` (`:7735`/`:7811`) walks a struct's fields with a
   `path[VELO_CG_MAX_STRUCT_COPY_DEPTH]` stack of decls; a struct already on
   the path is "assumed copyable" (`:7753-7757`) — sound because every field
   of that struct is still checked on ITS OWN frame, so a bad field is found
   there. Containers go through `container_crosses_boundary_ok_rec` (`:7463`)
   with the same stack — except the cgproto element arm (§2 claim 1).
   `sum_decl_boundary_copyable` / `protocol_decl_boundary_copyable` / `cgproto_
   type_boundary_copyable` (`:8170`/`:8228`/`:8253`) have NO `_rec` form and
   re-enter the public struct entry. Graph-ness: `struct_is_graph_node`
   (`:8064`) = has a struct edge (`struct_has_struct_field` `:7884`) OR is a
   ref target (`struct_is_ref_target` `:7898`) OR is a boundary container
   element (`:8033`); all three read struct edges through `field_ref_struct`
   (`:7857`), which knows STRUCT, `List[struct]` and `Dict[*,struct]` only.
2. **Emission** (flat loops). Per copyable struct: a `__rec` forward decl if a
   graph node (`:24660`), then the body — `emit_native_struct_copy_one`
   (`:21824`) dispatching to the map-threaded graph copy (`:21745`, wrapper
   seeds `velo__seen`, worker records src→copy BEFORE recursing) or the flat
   copy (`:21681`). Field arms in `emit_native_struct_copy_fields` (`:21599`):
   struct → `<S>__rec(arena, src, seen)`; `List/Dict[struct]` → the per-struct
   container helper `__rec`; everything else → `container_dup_fn` (`:7584`),
   which names `velo_cglist_proto_dup` for a cgproto list element (`:7591`).
   After all struct copies: `velo_cgproto_copy` (`:22934`, a tag `switch` over
   every copyable non-generic struct calling its PUBLIC wrapper) and
   `velo_cglist_proto_dup` (`:22999`), both forward-declared in the prelude
   (`:24389`) when `program_needs_proto_copy` (`:22820`).
3. **Runtime** (emitted C). Cells: `velo_cgproto_cell` / `velo_cgproto_slot_get`
   (0 slot ⇒ None pair, DEC-LG-7). Copies are recursive C — the documented
   deep-chain stack limitation at `:21585-21589` is inherited unchanged.

The two-line diagnosis: **the analysis lacks a guard on one edge kind, and
the runtime copy lacks map-threading on the same edge kind.** Both are the
same edge — sum/protocol → variant/satisfier — and the fix is to make that
edge a first-class graph edge in both layers.

## 4. Decisions — DEC-JL-\*

Each has a RECOMMENDATION; rule "as recommended" or pick an alternative.

### DEC-JL-1 — The analysis cycle guard (and what "on the path" answers)

RECOMMENDATION: **thread the existing `path`/`depth` stack across the cgproto
edge, and — in JL-S1 — answer a re-entry through a cgproto edge with
"NOT copyable" (a named boundary decline), flipping it to the struct walk's
"assume copyable" convention only in JL-S3, when the emitter can honour it.**

Concretely:

- `sum_decl_boundary_copyable_rec(cg, sumdecl, path, depth)` and
  `protocol_decl_boundary_copyable_rec(cg, proto, path, depth)`: push the
  SUM/PROTOCOL DECL NODE itself onto `path` (it is a `velo_ast_node_t *`, the
  stack's element type), then check each variant / each satisfying struct
  through `struct_decl_boundary_copyable_rec(…, path, depth + 1)`. Pushing the
  sum node catches the sum→variant→list→sum re-entry one level earlier and
  keeps a sum with many variants from re-walking them per variant.
- `cgproto_type_boundary_copyable_rec(cg, t, path, depth)`: the `_rec` twin of
  `:8253`, dispatching to the two above. The public three become one-line
  wrappers that seed a fresh stack — the same shape the struct pair already
  has (`:7811` vs `:7735`).
- Callers that pass the stack in: the list arm `:7509`; and (JL-S3) a new bare
  cgproto FIELD arm in `struct_decl_boundary_copyable_rec` (before the
  container fallthrough at `:7799`). The dict-value analogue stays `return
  false` (DEC-JL-4).
- The generic per-instantiation loop now inlined in the public struct entry
  (`:7814-7845`) moves to a `struct_decl_boundary_copyable_insts_rec(cg,
  sdecl, path, depth)` helper the `_rec` protocol walk can call for a GENERIC
  satisfier with the shared stack (one copy of the loop; the public entry =
  fresh stack + that helper). A sum variant is always concrete (`:22947-
  22954`), so the sum walk passes `inst == NULL`.
- **The convention, two-stepped.** The struct walk's "already on the path ⇒
  assume copyable" is sound only because the EMITTER threads a `seen` map
  through struct edges, so the cycle the analysis assumes away terminates at
  run time. Through a cgproto edge the emitter does not thread that map today
  (§2 claim 6). So in JL-S1 the guard returns **false** on re-entry through a
  cgproto edge (`path[k] == sumdecl` / `== proto`): the recursive type LOWERS
  (the crash is gone, `program_has_struct_graph_copy` terminates), and every
  boundary gate that consults copyability DECLINES the crossing exactly as it
  declines a handle-holding struct — with a `CG_DECLINE` whose text names the
  recursive-sum case beside the existing reasons. JL-S3 flips the answer to
  **true** in the same commit that threads the map (DEC-JL-2/3), so at no
  commit does the analysis promise a copy the emitter cannot make — the
  gate/emitter-agreement rule of CLAUDE.md, applied to a predicate.
- Depth accounting: a sum edge now costs two frames (the sum, then the
  variant); `VELO_CG_MAX_STRUCT_COPY_DEPTH` (64) stays — a chain of 32 DISTINCT
  sums nested through distinct structs is pathological and declines
  conservatively, as the cap already does for structs.

*Alternatives:* (a) assume-copyable on re-entry from JL-S1 with the copy
machinery unchanged — compiles (forward decls exist), but the runtime copy
LOOPS FOREVER on p2's cycle and keeps losing sharing (p4c); a hang on a legal
program is worse than a named decline — rejected. (b) Guard + threaded copy
in ONE slice — the sound single-step; rejected only for size and review
calibration (the guard is ~40 lines with a crash for teeth; the threaded copy
is the risky part and deserves its own independent review), and because both
dogfoods (DEC-JL-5) need only the guard. Acceptable if the user prefers one
commit. (c) A separate `visited` set instead of the path stack — a second
guard mechanism beside the existing one; rejected (`feedback_coherent_no_
forks`).

### DEC-JL-2 — The emitter: the cgproto edge becomes a graph edge

RECOMMENDATION: **no new emit-once machinery (there is nothing to add — §2
claim 5). Instead: (i) `__rec` twins of the two program-wide cgproto helpers,
map-threaded; (ii) the graph-node predicates learn the cgproto edge; (iii)
`emit_native_struct_copy_fields` gains two threaded arms (a cgproto field, a
List-of-cgproto field); (iv) the tag `switch` dispatches per variant to the
variant's `__rec` worker when it is a graph node, else its flat copy.**

Concretely (all in `codegen.c`, JL-S3):

- **Helpers.** `velo_cgproto_copy__rec(arena, self, seen)` and
  `velo_cglist_proto_dup__rec(arena, list, seen)` — the bodies of today's
  `emit_native_sum_copy` (`:22934`) and `emit_native_proto_list_dup`
  (`:22999`) with `velo_cgdict_ii *velo__seen` threaded: the list dup calls
  `velo_cgproto_copy__rec` per element; the tag switch's `case` for a
  GRAPH-NODE variant calls `velo_cguser_copy_<V>__rec(arena, obj, seen)`, for
  a flat variant the existing `velo_cguser_copy_<V>(arena, obj)`. The public
  `velo_cgproto_copy` / `velo_cglist_proto_dup` become the wrappers every
  existing caller keeps calling (`codegen_async.c:1599`, `:1663`, `:2680`,
  `:2710`; `container_dup_fn`'s name at `:7591`): seed an empty map exactly
  as `emit_native_struct_copy_graph`'s wrapper does (`:21764-21767`), then
  call `__rec`. All four are forward-declared in the prelude block at
  `:24389-24395` (extend the one `cx_text`), so the mutual recursion
  `<V>__rec → velo_cglist_proto_dup__rec → velo_cgproto_copy__rec → <V>__rec`
  compiles in any body order — the bodies stay where they are (after every
  struct copy, `:24721-24724`).
- **The map key** is the OBJ pointer (`velo__self.velo__obj`), which is the
  struct address the struct `__rec` workers already key on
  (`:21795`), so a struct reached directly through a struct edge AND through
  a sum edge copies ONCE — the same node, one key, one copy. A None pair
  (`obj == NULL`) returns itself before any lookup, as today (`:22941`).
- **Graph-ness.** A struct that has a cgproto field, or a List-of-cgproto
  field, is an OUT-edge holder; every VARIANT of that sum (every SATISFIER of
  that protocol) is a ref TARGET. Implement as one new named predicate
  `field_cgproto_type(cg, sdecl, f)` (the sum/protocol type a field carries
  bare or as a list element, else NULL) read by `struct_has_struct_field` and
  `struct_is_ref_target` (`:7884`, `:7898`) beside `field_ref_struct`; its
  doxygen lists both readers. The invariant the `:8055-8062` comment states —
  "every struct reachable from a graph node is itself a ref-target, so it is
  also a graph node — hence the recursion always targets a `__rec` worker and
  no sharing is lost" — then holds across cgproto edges, which is precisely
  what p4c shows it does not today. `struct_is_graph_node_inst` (`:8079`),
  `program_has_struct_graph_copy` (`:8115`), the forward-decl loop
  (`:24659`) and the body loop (`:24689`) all read the one predicate, so
  they stay in lockstep with no edit.
- **Field arms** (`emit_native_struct_copy_fields`, `:21599`), under
  `threaded`: `ft` is cgproto → `velo__o->f = velo_cgproto_copy__rec(arena,
  src->f, seen)`; `ft == CT_LIST_I64` with a cgproto element → `velo__o->f =
  velo_cglist_proto_dup__rec(arena, src->f, seen)`. Unthreaded (a flat struct
  with a cgproto list field, no cycle possible by the predicate above) keeps
  today's `container_dup_fn` route. The bare cgproto field arm is the one
  that retires the `:7687` exclusion (DEC-JL-4).
- **Per-variant dispatch on graph-ness** uses `struct_is_graph_node` — the
  SAME predicate `emit_native_struct_copy_one` dispatches on (`:21839`), so a
  variant's `case` and its body cannot disagree about which worker exists.
  A sum used ONLY as a bare boundary value (no struct holds it) keeps flat
  variants and flat `case`s — the generated text for `examples/
  sum_await_result.velo`-class programs changes only by the wrapper's map
  seed.
- **Churn.** No checked-in `modules/*/*.gen.c` references
  `velo_cgproto_copy` or `velo_cglist_proto_dup` today (grep: only
  `dap.gen.c` matches, and only through `JNode__rec`), so the wrapper's new
  text regenerates nothing at JL-S3 — but JL-S2 regenerates `dap.gen.c`
  anyway (`check_gen_fresh` finds every `*.gen.c`, `tests/system/
  CMakeLists.txt:83-89`).

*Alternatives:* (a) keep `velo_cgproto_copy` unthreaded and instead add a
per-boundary "pre-pass" that detects cycles/sharing and refuses — a second
walk, still loses sharing, still diverges; rejected. (b) Make EVERY variant
a graph node unconditionally whenever the program has any cgproto crossing —
simpler dispatch, but adds map lookups to programs with no cycle-capable
shape and changes every sum-crossing program's text; rejected as unneeded
once the predicate is right. (c) Track list IDENTITY too (a `List[Json]`
shared by two `JArr`s copies once) — the existing struct-container helpers do
NOT track the list itself either (only elements, `:21631-21646`), so this is
a pre-existing residue for `List[struct]` as well; out of scope, §7.

### DEC-JL-3 — Soundness on a cyclic VALUE graph (the key one)

VERDICT: **a cyclic value CAN be constructed, and sharing across a sum edge is
ALREADY lost at a boundary (a live divergence).** Velo structs are
by-reference arena objects (the alias store `mut p = ps[1]; p.x = 30` has
reference semantics, `lowering-gaps-design.md` §2.1); a struct→sum widening
happens at `append`, at a sum-typed field store and at an index store
(`typecheck.c:2599` via `struct_in_sum`); the cgproto CELL is immutable
(DEC-LG-6) but its `obj` is the mutable struct. So `c.args.append(c)` (p2)
and `n.inner = n` (p3) both build a cycle on both backends, and the checker's
immutability of pattern-captured fields (probe p4's refusal: "cannot mutate
'tags'") does not prevent it — the cycle is built through the mutable
OWNER, not through a pattern. The VM shares the object across a spawn, so it
needs no guard; native deep-copies and must terminate.

RECOMMENDATION: **the map-threaded copy of DEC-JL-2 — no runtime depth cap,
no refusal, no cycle pre-pass.** It is the mechanism the struct copy already
uses for the identical problem (`:21737-21743`), it terminates on a cycle by
construction (src→copy is recorded BEFORE the fields are copied, so the
back-edge finds the in-progress copy), and it restores the VM's sharing (p4c
becomes `True True`). The inherited deep-CHAIN stack limitation
(`:21585-21589`, a ~100k-node same-type chain) is unchanged and irrelevant at
JSON/AST depths; it stays the documented follow-up it already is.

*Alternatives:* (a) a runtime depth cap that FAULTS — diverges from the VM
(which handles the cycle) and still loses sharing; rejected. (b) Refuse at
the boundary gate any type that CAN form a cycle — that is every recursive
sum, i.e. exactly the shapes #69 exists to admit; rejected. (c) Document
"do not build cyclic JSON" — a silent hang on a legal program; rejected.

### DEC-JL-4 — Scope of admitted shapes

RECOMMENDATION: **LOWERING (JL-S1): everything the one guarded walk reaches —
a self-recursive `List[<sum>]` and `List[<protocol>]` field, through any
depth of wrapper structs, and the bare sum/protocol field (already lowers).
CROSSING (JL-S3): `List[<sum>]`/`List[<protocol>]` recursive or not, PLUS the
bare cgproto field (retiring the stale `:7687` exclusion — the same
`velo_cgproto_copy__rec` arm serves both). OUT, unchanged: `Dict[K, <sum>]`
values at the boundary (no dup helper exists, `container_dup_fn` `:7578`
names the decline; the dict arm never recurses so it cannot crash), tuple
positions at the boundary (LG-S6's residue), `Set[<sum>]` (checker-rejected),
`select` capture of any container future (`native_select_ok`, pre-existing).**

Why the bare field is IN for crossing: a JSON object entry `JEntry{key: str,
value: Json}` and the `ast` module's `ExprCons.head: Expr` / `Binary.left:
Expr` are bare sum fields; without the arm a recursive DOM lowers but its
root cannot cross a `spawn`/`await`/`Chan`, and DEC-JL-5's DAP consumer is
"a sum-list crossing a task boundary" in `docs/dap-design.md`'s own words
(DEC-LG-8). It is one emitter arm and one analysis arm on the same predicate.

Protocols ride the same walk (the `_rec` protocol form visits every
satisfier under the shared stack); the pins include one recursive-protocol
shape so the branch is exercised, not assumed.

*Alternatives:* (a) List only, bare field deferred — leaves `JEntry` and every
`ast` node non-crossing under a widened predicate that admits their siblings;
rejected. (b) Dict values too — a `velo_cgdict_proto_dup` family; a separate
small slice if a consumer appears (a JSON object as `Dict[str, Json]` loses
key order, so `json` v2 does not want it — DEC-JL-5).

### DEC-JL-5 — Consumer scope: `json` v2, the DAP server, the `ast` module

RECOMMENDATION:

- **(a) JL-S1 ships the lowering fix with the `Call.args: List[Expr]` pin and
  the guard's teeth (a crash), nothing else.**
- **(b) JL-S2 rewrites `json.velo` as a recursive DOM and migrates the DAP
  server IN THE SAME COMMIT.** Shape: `type Json = JNull | JBool | JNum | JStr
  | JArr | JObj`; `JArr.items: List[Json]`; `JObj.entries: List[JEntry]`,
  `JEntry{key: str, value: Json}` — a `List`, not a `Dict[str, Json]`,
  because JSON object order must survive a round trip (the flat table keeps
  `keys: List[str]` for the same reason) and because DEC-JL-4 keeps dict
  values out of the crossing. `JNum` keeps the ORIGINAL source text plus
  `as_int`/`as_float` accessors (the flat design's wrap-on-overflow and
  exact re-emission arguments in `json.velo:9-46` carry over unchanged). An
  explicit `JNull` variant, never `None`: a `None` in a `List[Json]` is a
  programmer error and `serialize` FAULTS on it, the module's existing
  "wrong kind faults, never a silent zero" contract. `JsonWriter`/`make_
  writer` and `JsonError` stay. Access is `match` first (the sum's own
  dispatch — `JsonDoc`'s `obj_get`/`arr_at` handle-queries were the flat
  table's substitute for it) plus a small free-task query set for the
  common paths (`obj_get(v: Json, key: str) -> Json`, `arr_len`, …), since a
  sum type carries no methods. **The DAP server migrates in the same
  commit**: `json` has ONE consumer (`modules/dap/dap.velo`, 28 `doc.`/
  `JsonDoc`/`json.` sites over 953 lines), `dap.gen.c` must be regenerated
  under the freshness gate anyway, and keeping the flat API alongside the
  DOM would be the workaround surviving. Naming needs an R-entry
  (`docs/lang/naming.md`): the R18 rejection of `loads`/`dumps` was argued
  from the FLAT shape ("returns a flat handle whose values are read back
  through typed queries") — the DOM's `parse` still returns a typed sum, not
  Python's dynamic values, so `parse`/`serialize` stay and the R18 text is
  re-argued, not reversed. `docs/dap-design.md` fact 3 gets the "now lowers"
  annotation.
- **(c) JL-S4 un-cons-lists the `ast` module as a SEPARATE slice after
  JL-S2**: `ExprList`/`StmtList`/`ParamList`/`FieldList`/`DeclList` (five
  Nil/Cons pairs, `ast.velo` 23 refs) become `List[Expr]`/`List[Stmt]`/…;
  `astvalue.c`'s reflect (build a chain) and reify (walk a chain) sides for
  each of the five (13 refs, e.g. `:1217`, `:1322`) become list build/walk;
  every macro body's `match cur: case FieldCons(head, tail)` walk becomes
  `for f in fields` — `tests/lang_cases/codegen/` (38 refs across ~8
  `macro_*` cases), `typecheck.velo` (6), `test_lang_codegen.c` (9),
  `examples/macro_item.velo` (8), `docs/lang/README.md` (27), `naming.md`,
  `docs/backlog.md`. This is a USER-VISIBLE change to the shipped macro v1
  surface (a macro author matches `FieldCons` today), so it is its own
  ruling: REMOVE the cons types outright (recommended — pre-1.0, every
  consumer is in-tree, FIX-don't-go-around) rather than keep both spellings.
  Ordering after JL-S2 because JL-S2 is the smaller, single-consumer
  dogfood that proves the lowering on a real library first, and because
  JL-S4 touches `typecheck.c`-adjacent marshalling that the macro-hardening
  lane (MHF-S2, in flight) is serialised behind — it must wait for that lane
  to clear the file.

*Alternatives:* (b′) migrate the DAP in a follow-up, keeping the flat
`JsonDoc` as a compatibility layer — rejected above. (c′) fold the `ast`
rewrite into JL-S1 — the emitter slice would then carry a macro-surface
change; rejected for review calibration. (c″) keep `ExprList` as an alias
around `List[Expr]` — no such alias mechanism exists for a sum; and it keeps
the cons-match boilerplate the rewrite exists to delete.

### DEC-JL-6 — Sequencing and review calibration

RECOMMENDATION: **JL-S1 → JL-S2 → JL-S3 → JL-S4 → JL-S5, single lane.**
S1 is tiny and unblocks everything; S2 proves the lowering on the library #69
names; S3 is the riskiest (emitter recursion, graph-node predicate, the p4c
divergence fix — FULL independent review); S4 is the wider but mechanical
surface change; S5 closes docs. *Alternative:* pull S3 forward to second
place because p4c is a live divergence — acceptable; it has been live since
LG-S6 (`ac0fb99c`, 2026-09-07) and needs the same object twice in a sum list
across a boundary plus an identity compare to observe, so it is not urgent
enough to displace the dogfood that #69 asks for. Either order is fine;
S3 must not be skipped.

### DEC-JL-7 — Naming

RECOMMENDATION: **one R-entry for `json` v2 (the DOM's type and query names,
re-arguing R18 as above); no R-entry for JL-S1/S3 (internal names only:
`*_boundary_copyable_rec`, `field_cgproto_type`, `velo_cgproto_copy__rec`,
`velo_cglist_proto_dup__rec` — all follow the emitter's `_rec`/`__rec`
conventions); JL-S4's removal of the `*Nil`/`*Cons` names is recorded in the
same naming freeze log as a REMOVAL.**

### DEC-JL-8 — Where the design lives

RECOMMENDATION: **this document, `docs/json-lowering-design.md`, cross-
referenced from `docs/lowering-gaps-design.md`'s SHIPPED header ("self-
recursive extension: see json-lowering-design.md") and from the backlog row
at `docs/backlog.md:5345`; flipped to SHIPPED by JL-S5.** *Alternative:* an
LG-S8 section — rejected because three of five slices are consumer rewrites
outside the lowering-gaps epic's scope.

## 5. What the emitted C looks like after JL-S3 (sketch, not code)

```c
/* prelude (extends the block at codegen.c:24389) */
static velo_cgproto velo_cgproto_copy(velo_arena_t *, velo_cgproto);
static velo_cgproto velo_cgproto_copy__rec(velo_arena_t *, velo_cgproto, velo_cgdict_ii *);
static velo_list_i64 *velo_cglist_proto_dup(velo_arena_t *, const velo_list_i64 *);
static velo_list_i64 *velo_cglist_proto_dup__rec(velo_arena_t *, const velo_list_i64 *, velo_cgdict_ii *);

/* per graph-node struct (unchanged shape; new field arm) */
static struct velo_user_Call *velo_cguser_copy_Call__rec(velo_arena_t *a, const struct velo_user_Call *src, velo_cgdict_ii *seen)
{   /* NULL check; seen lookup; alloc; record src->copy FIRST */
    velo__o->name = velo_cgstr_dup(a, src->name);
    velo__o->args = velo_cglist_proto_dup__rec(a, src->args, seen);   /* NEW arm */
    return velo__o;
}

/* after every struct copy */
static velo_cgproto velo_cgproto_copy__rec(velo_arena_t *a, velo_cgproto self, velo_cgdict_ii *seen)
{   if (self.velo__obj == NULL) return self;
    switch (self.velo__tag) {
    case 0: return (velo_cgproto){0, velo_cguser_copy_Num(a, obj)};          /* flat variant */
    case 1: return (velo_cgproto){1, velo_cguser_copy_Call__rec(a, obj, seen)}; /* graph variant */
    default: return self; } }
static velo_cgproto velo_cgproto_copy(velo_arena_t *a, velo_cgproto self)
{   velo_cgdict_ii *seen = velo_cgdict_ii_new(a, 0, 0, 0); return velo_cgproto_copy__rec(a, self, seen); }
```

On p2's cycle: `Call__rec(c)` records `c→c'`, dups `args`, element 0 is
`{tag 1, c}` → `Call__rec(c)` finds `c'` in `seen` and returns it — the copy
is a cycle of the same shape, one node. On p4c: element 1's obj is already
in `seen` from element 0 → the same copy → `xs[0] == xs[1]` is `True`.

## 6. Slice ladder (if all DEC-JL-\* rule as recommended)

Every gate/analysis change lands **in the same commit** as the emitter arm
it admits. All of S1/S3 touch `codegen.c` (and `codegen_gate.c` for the named
decline); they are serial with each other and with anything else on that
file. **None touches `typecheck.c`, `parser.c` or `compiler.c`** — the VM
already runs every shape (p1/p2/p3). S4 touches `astvalue.c` and the macro
tests; it waits for the macro-hardening lane to be off those files.

- **JL-S1 — the analysis cycle guard + named decline.** Step 0 (CLAUDE.md's
  fence-lift rule, in a `tools/scratch_copy.sh` throwaway): add the guard
  only, emit p1/p2 and READ what the compiler says — the expectation is that
  p1 lowers with no other recursion in the way (no other decl walk reads a
  cgproto element: `field_ref_struct` and `struct_fields_native` do not
  recurse), and the fence-lift is what turns that expectation into a
  finding. Then: the three `_rec` forms, the public wrappers, the
  `insts_rec` helper, the list arm passing the stack, re-entry ⇒ false, the
  `CG_DECLINE` text at the boundary gates. Pins (`tests/lang_cases/
  codegen.velo`, `assert_codegen`): `Call.args: List[Expr]` build + walk +
  `match` (p1 verbatim); the wrapper shape (`Call.args: ArgList` with
  `ArgList.items: List[Expr]`); a recursive PROTOCOL list (`struct Group:
  kids: List[Node]` where `Group` satisfies protocol `Node`); a cyclic value
  BUILT and walked with a visited guard in velo (p2 shape, no spawn); a
  `spawn` with a recursive `Expr` arg and a `Chan[List[Expr]]` — both must
  DECLINE (parity 3) with the new named reason, never a wrong answer. An
  `examples/expr_tree.velo` (recursive sum, lowers → `examples_lower_
  natively` grows by one). Teeth: `tools/teeth_run.sh` reverting `codegen.c`
  — the p1 pin must SIGSEGV the emitter (the unit harness runs codegen
  in-process, so a crash kills the test binary: loud, not a skip). Files:
  `codegen.c`, `codegen_gate.c`.

- **JL-S2 — `json` v2 + DAP migration.** The DOM of DEC-JL-5(b);
  `modules/dap/dap.velo` rewritten over it; `dap.gen.c` regenerated in the
  same commit (`echo_module_generated_fresh`-family gate); the R-entry;
  `docs/dap-design.md` fact 3 annotated; the module header's "WHY THIS IS
  NOT A RECURSIVE TREE" block replaced by the DOM's own argument. Pins: the
  existing `json` cases in `codegen.velo` re-expressed over the DOM (parse →
  serialize round trip incl. key order, nested arrays/objects, escapes, a
  wrong-kind accessor faulting, `serialize` faulting on a `None` element),
  the DAP system rows unchanged (`tests/system/run_tests.py` already drives
  the server). `tools/parity-asan.sh` over `examples/` (the DOM is a cell
  chain; a dangling cell is an ASan-only class). No spawn of a `Json` yet
  (S1 declines it) — the DAP does not cross a boundary with a document
  today (no `spawn`/`await` in `dap.velo`), so nothing is lost.

- **JL-S3 — the map-threaded cgproto copy (DEC-JL-2/3/4 crossing).** Step 0
  in a throwaway: flip S1's re-entry answer to true, emit p2 with a spawn,
  run it — it must hang/overflow, proving the map is load-bearing before it
  is written. Then: `field_cgproto_type` + the two graph-node readers; the
  two `__rec` helpers + wrappers + prelude decls; the two field arms; the
  per-variant dispatch; the bare cgproto FIELD analysis arm (retire the
  `:7687` text); S1's named decline retired; re-entry ⇒ true. Pins: p2's
  cycle CROSSING a spawn and awaited back (both backends print the same
  walk); p4c verbatim (`[c, c]` → `True True` — the divergence fix, and the
  teeth for the map: neuter the `seen` record in `velo_cgproto_copy__rec`
  → `False`); a `JEntry`-shaped bare field crossing an `await` (the
  toothed direction — a child's arena dies, DEC-LG-8's argument); a struct
  reached BOTH through a struct edge and a sum edge (one copy); a recursive
  protocol crossing; `Chan[List[Expr]]`. `tools/parity-asan.sh` on every pin
  (neuter the list dup's cell re-mint → `heap-use-after-free in
  velo_cgproto_slot_get`, LG-S6's proof, re-run). **FULL independent
  review** (the riskiest slice: recursive emitted C, a predicate whose
  omission is a silent divergence, and `.gen.c` regeneration).

- **JL-S4 — un-cons-list the `ast` module. SHIPPED** (this slice's own
  commit — the doc-wide SHIPPED header with every slice's hash is still
  JL-S5's job, DEC-JL-8). DEC-JL-5(c). Pins: every
  `macro_*` case rewritten to `for`-walks; a macro that builds a `Call` with
  `List[Expr]` args and one that reflects a struct's `List[Field]`; `test_
  lang_codegen.c`'s reify/reflect rows. Teeth by construction (the old
  names no longer parse). Files: `ast.velo`, `astvalue.c`, the tests,
  `examples/macro_item.velo`, README/naming. `queryas.velo` (MC-S2's flagship
  dogfood, predating this design doc) was the one consumer the doc's own
  census did not name — its `FieldList`/`ExprList`/`StmtList` walks and
  cons-builds are rewritten too (`_fields_as_list` is gone outright: a
  `StructDecl`'s `fields` is already `List[Field]`, so the identity-shaped
  helper had nothing left to do), and its own `for f in row.fields`/
  `.append()`-built `List[Stmt]`/`List[Expr]` bodies replace every backward
  Nil/Cons-prepend walk — the same final statement order up to one
  per-column detail (review-caught, not a defect: a Nullable column's two
  independent, infallible raw reads swap places, get_value then is_null
  rather than the old is_null then get_value), ascending `.append()`
  instead of descending prepend, confirmed by `tools/parity.sh`/`examples/
  query_as_demo.velo` and the `query_as_full_body`/`query_as_expands` unit
  pins (call-count and positional clear-before-convert assertions, both
  unaffected by the container's internal shape or that one swap).

- **JL-S5 — docs closer** (`tools/verify.sh --fast`): this doc → SHIPPED with
  hashes; `docs/lowering-gaps-design.md` header cross-reference; the backlog
  row at `:5345` closed; `docs/lang/ref-06-parallel-loops-parallel-for-the-no-c.md:456` (the `List[Expr]`
  workaround note) rewritten; memory update.

## 7. Follow-ups found by this round (NOT this epic)

- **List identity is not tracked by any container copy** — a `List[struct]`
  or `List[sum]` shared by two fields copies twice (elements once, the list
  itself twice), so `a.xs is b.xs`-style sharing is lost for lists on both
  the existing struct-container helpers and the new proto dup. Pre-existing;
  no velo surface observes list identity today (no `is`, list `==` is
  refused for sum elements), so it is a residue to record, not a divergence.
- **The deep same-type chain overflows the C stack** (`:21585-21589`) —
  already a documented follow-up; a JSON document nested ~100k deep would hit
  it. The iterative explicit-stack walk `@derive[iter]` uses is the fix.
- **`tools/parity.sh`'s driver assumes `main` RETURNS** — an async `task
  main():` with `with Domain()` and no `-> int` emitted C whose driver read
  `t->velo__result` (exit 4, "GENERATED C DID NOT COMPILE"); every shipped
  example spells `main() -> int`. Unverified whether this is a documented
  precondition or a driver gap; one line either way.
- The stale `:7667-7694` comment block (it predates graph copies AND cgproto
  copies: "a STRUCT field … a later slice", "any field … dangle") — rewritten
  by JL-S3, noted here so a reader of HEAD is not misled meanwhile.

## 8. Pins & teeth summary, and the risk ranking

| Slice | The exact-crash pin | Teeth | ASan |
|---|---|---|---|
| S1 | `Call.args: List[Expr]` (p1) lowers, VM==native | revert `codegen.c` → SIGSEGV in the emitter | `parity-asan.sh` on the new example |
| S2 | JSON round trip over the DOM; DAP system rows | a DOM case that fails on the flat table by construction | `parity-asan.sh` over `examples/` |
| S3 | p2's cycle across a spawn; p4c `[c, c]` → `True True` | neuter the `seen` record → hang (caged, `teeth_run.sh` 93) / `False` | neuter the cell re-mint → UAF in `velo_cgproto_slot_get` |
| S4 | every `macro_*` case over `List[Field]` | old names fail to parse | n/a |

Risk ranking for review calibration: **S3 highest** (DEC-JL-2/3 — a
predicate whose omission is a SILENT divergence, recursive emitted C, and
`.gen.c` regeneration; full independent review), S2 medium (a library
rewrite with one consumer and a naming ruling; standard review), S4 medium-
wide (mechanical but touches the macro surface; standard review), S1 low
(~40 lines whose teeth is a crash; spot-check review is enough).

## 9. Method — the probes

Under `…/scratchpad/probes/` (never the repo; nothing built): `p1_call_args`
(the crash shape: VM `6`, emit-c SIGSEGV 139), `p2_cycle` (`c.args.append(c)`
— VM builds and walks the cycle; emit-c SIGSEGV), `p3_cycle_field` (`n.inner
= n` through a bare sum field — VM ok, emit-c rc 0), `p4_share` (refused by
the checker: pattern captures are immutable — the reason sharing must be
observed through identity `==`, not mutation), `p4c_share_eq` (`[c, c]` across
a spawn — **DIVERGE**, VM `True True 0`, native `True False 0`). Their sources
are the S1/S3 parity cases nearly verbatim.
