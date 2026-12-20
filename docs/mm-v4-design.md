<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Memory management v4, slice 1: survivors beyond `str` (gitea #1526)

## Current state (RULED, 2026-11-27)

DEC-MM4-1..9 are ruled, all (a) (section 9). Slice A is in: T0
(`BI_SHRINKS`; 590 -> 588 refused, `ll_stack_pop.velo`); T1
(`VELO_LANG_KEEP_SHARED`, the plan's `ll_keeps`; an optional or tuple
element still refuses; -> 550, `ll_struct_restore`, `ll_sum_restore`); T2
(`VELO_LANG_KEEP_BUILT`: the constructor and its nested ones in `ll_placed`,
natively `velo_new_<S>(velo__ll, ...)`, on the VM `LL_MAKE_STRUCT` into a
never-rewound `ll_struct_pool`; -> 546, `ll_struct_append`,
`ll_struct_nested`, `ll_struct_index_ring`, `ll_lexer_tokens`). Slice C is
in (7.1). Next outer-mutation-rewind-design.md's S2 (S1 is in), then B, D.

**C1, a callee's word and `str` stores** (DEC-MM4-8 (a)). A per-call task's
`mut` parameter that a `KEEP_STR` store keeps into (anywhere in the body) or
that a call passes on is a destination parameter; each call names its
region (the caller's own LL for its root local inside a rewinding pass, its
own destination when it forwards one). Natively a hidden `velo_arena_t
*velo__dst<i>` through a `velo_lld_<name>` entry; on the VM a hidden local
holding a frame index. -> 491 refused (`outer-mutation` 254),
`ll_callee_param`, `ll_callee_chain`. Natively a call naming no region
borrows one only when the helper rewinds, is a CALL scope or forwards
(`ll_call_borrows`, #1736).

**C2, a callee's records** (section 7.1). A destination store may keep
any record: T1's shared value (natively its sum or protocol cell minted in
the destination) and T2's constructor, built in the destination; T2 is
admitted in a per-call region too, so veloscan's `scan` (it builds its
`Token`s into its `mut` parameter) rewinds. On the VM each frame index has
a struct-pool twin (`ll_frame_structs`), adopted into the struct pool at
the frame's exit. -> 462 refused (`outer-mutation` 220; `extern-arg` 22 ->
27, loops that now get past outer-mutation stop there); velodump on 1.28
MB 98 / 70 -> 40 / 16 MB (VM / native); `ll_callee_build`,
`ll_scan_call`, `ll_frame_twin_reuse`. T2 still refuses a non-leaf omitted
field default, a minted argument that is no word, `str` or nested
constructor, and a constructor a value-first temporary holds (T3's case).
A twin first fills the pool's chunk behind lent at frame entry (#1791, 7.1).

**The census** (section 1). `outer-mutation` refused 356 of 589 loops: the
VALUE's kind blocks 114 (a struct 76, a sum 27, a list 8); the DESTINATION
blocks 242, mostly plain `str` stores: 157 in a CALLED task's frame
(`cov_add(seen, key)`), 54 in a task with no LL region, 31 into a receiver
that is no plain local.

**The design** (sections 2-7). One plan rule, read by both backends, picks
how a store keeps its value from the value's escape CLASS: T0, a shrinking
mutator, is no escape; T1, an OUTER value, is stored as it is (only the
growth and, natively, a sum element's cell go to LL); T2, a fresh
CONSTRUCTOR at the store, is BUILT IN LL; T3, a fresh NAMED value, is
deep-copied into LL at its last use; slice C keeps a callee's store into
the region its caller names.

**Measured.** Peak RSS before (VM / native): velodump 1.28 MB 97 / 69 MB;
spike shapes 122-192 MB / 127-268 MB (section 1.4); the slice-A and C1 pins
run at about 14 / 2.5 MB.

**Slices** (section 8): A = T0+T1+T2; C = callee destinations; B = T3; D =
the carried-value size guard. Each with parity, parity-asan, the VM under
build-asan, a `tests/rss/` pin with teeth on both arms and the census
baseline lowered. **Reading order.** Sections 1 (census), 2 (tiers), 3
(cost), 4-6 (plan, arms), 7 (callees), 8 (slices), 9 (DECs). **Non-goals**
(MM v3's): no GC, no refcount on values, no boxing, no new user-visible
annotation.

## 1. The census

### 1.1 Method

`tools/rewind_census.sh --table` over the tree at `babaf724c`: 1612 scopes,
1023 eligible, 589 refused; `outer-mutation` 356 (MATTERS 161, DATA 112,
MINOR 32, SYNTH 51). Each refusal's store site was then classified by a
throwaway probe in `--why-not-rewind` (saved outside the repo as
`$VELO_SCRATCH/notes/outermut-census-probe.patch`, with its scripts, the
per-lift rows and the spike fixtures under `$VELO_SCRATCH/notes/outermut-census/`): the node that refused, the destination's type,
the stored value's type, node kind and escape class, and why
`escape_store_long_lived` said no (the frame, the task's LL region, the
receiver).

### 1.2 The table

By the stored value's kind (MATTERS / DATA / MINOR / SYNTH):

| value | loops | M | D | m | S |
|---|---|---|---|---|---|
| `str` | 151 | 78 | 41 | 16 | 16 |
| struct | 102 | 53 | 25 | 5 | 19 |
| sum | 75 | 19 | 31 | 9 | 16 |
| word | 20 | 7 | 11 | 2 | 0 |
| list | 8 | 4 | 4 | 0 | 0 |
| tuple, nested Dict/Set | 0 | | | | |

By destination: `List.append` 302, a List index store 35, a field store 16,
`pop` 3. (Dict and Set stores refuse as `dict-set-store`, 24, a separate
rule; the design applies to them unchanged, section 4.)

By what blocks the store (the destination side of `escape_store_long_lived`):

| blocker | loops | M | D | m | S | the stored values |
|---|---|---|---|---|---|---|
| none: only the value's kind | 114 | 60 | 34 | 5 | 15 | struct 76, sum 27, list 8, `pop` 2, str 1 |
| the store is in a CALLED task's frame | 157 | 62 | 60 | 20 | 15 | str 107, sum 31, struct 10, word 9 |
| the task has no LL region (a method, a parking callee) | 54 | 23 | 7 | 4 | 20 | str 26, sum 17, struct 8, word 3 |
| the receiver is no plain local (a field, a loop name, a non-`mut` parameter) | 31 | 16 | 11 | 3 | 1 | str 17, struct 8, word 6 |

The 114 value-only rows by the value's escape class and shape:

| class / shape | loops | M | tier |
|---|---|---|---|
| fresh struct or sum constructor at the store | 38 | 29 | T2 |
| OUTER value (read from another outer container) | 43 | 18 | T1 |
| fresh, interior may reach outer mutable storage (`FR`) | 23 | 5 | refused, except the 8 constructors (T2) |
| fresh or outer (a join, `FO`) | 3 | 2 | refused |
| fresh, named | 5 | 4 | T3 |
| `pop` of an outer stack | 2 | 2 | T0 |

The in-callee rows concentrate: `tools/fuzz/gen.velo`'s `cov_add` (36),
`tui.velo`'s `_unwide` (22: tui.velo 14, bench 4, its users in tui_top / vsh 4), `opaque_census.velo`'s `_expr`
(7), the html builders' `add` / `text` methods (29; their receiver is a
field of `self`, which slice C alone does not admit), the generated
`__jsonw` writers (15).

### 1.3 Upper bounds (the fence lifted in the walk only)

Each lift ran only inside `--why-not-rewind` (a procedural macro's own VM
run with the fence lifted mislowers, which is the point of the fence):

| lift | refused | outer-mutation | loops gained (M / D / m / S) |
|---|---|---|---|
| none | 589 | 356 | |
| T0 alone | 587 | | 1 / 0 / 0 / 0 |
| T1 (outer values) | 550 | 314 | 18 / 20 / 0 / 0 |
| T0 + T1 + T2 | 516 | | 45 / 23 / 3 / 0 |
| any value kind (T3 without its last-use rule) | 480 | | 59 / 28 / 5 / 15 |
| callee `str`/word stores into a `mut` parameter | 532 | 294 | 17 / 22 / 1 / 15 |
| T0-T2 + callee | 459 | | 62 / 45 / 4 / 15 |
| everything above | 419 | | 78 / 52 / 6 / 30 |

A loop that a lift moves to its next rule is not counted as gained (4-10
move to `outer-binding`, 5 to `budget`, 5 to `extern-arg`). The T3 row is
an upper bound: its last-use and reach rules (section 2) will refuse some.
"Loops gained" counts `outer-mutation` loops; the refused column also drops
the `dict-set-store` loops a lift frees (1 for T0 and T1; 2 for T0-T2, any
kind and callee; 4 for the last two rows). The rows also hold 4 `UNCHECKED`
files' scopes (1616 rows, 593 not eligible), which these totals leave out.

veloscan's `scan` needs T0 and T2 both (`indents.pop()` beside
`toks.append(Token(...))`): with them its four refused loops rewind.
The MATTERS files T0-T2 reach: `tools/fuzz/gen.velo` (15), `loopboard*`
(11), veloscan (4), `ls` (3), tui_top / vsh_top / vsh_top_view (5), htmltemplate (2),
sed, vsh `_truncate`, vsh_syntax, http `_parse_headers`, json `_path_steps`.

### 1.4 Peak RSS today

Debug build, caged, `/usr/bin/time`, VM then native (`-O2`). Expected
figures are ESTIMATES until phase 2 measures them.

| program | today VM | today native | expected after |
|---|---|---|---|
| velodump (veloscan) 0.32 MB of source | 48 MB, 3.1 s | 27 MB, 0.06 s | |
| velodump 1.28 MB | 97 MB, 9.5 s | 69 MB, 0.26 s | the tokens and the source: about 30 / 15 MB |
| velofmt 0.32 MB | 53 MB | 30 MB | |
| velofmt 1.28 MB | 112 MB | 80 MB | velofmt's own loops refuse on other rules (`yield-in-scope`, `outer-binding`, `lazy-pull`) |
| 1M passes, 1 in 1000 appends a fresh `Tok(i, s)` (T2) | 192 MB, 2.8 s | 268 MB, 0.12 s | about 11 / 2 MB, as `ll_list_append` |
| 1M passes, 1 in 1000 re-stores an outer `Row` (T1) | 176 MB, 3.2 s | 206 MB, 0.08 s | about 11 / 2 MB |
| 1M passes push / pop an outer stack (T0) | 122 MB, 2.5 s | 127 MB, 0.05 s | about 11 / 2 MB |

velodump grows about 51 MB (VM) and 43 MB (native) per MB of source. The
kept tokens are about 120k per MB, at roughly 60-80 B each natively, so
the per-character scratch is most of the growth. (The issue's 217 MB for
1.28 MB was measured differently; these figures come from this tree.)

## 2. The tiers, and why each is sound

The escape walk already knows each value's class (escape_internal.h):
`CLS_FRESH` (minted in the pass), `CLS_OUTER` (may be storage from before
the mark) and, in DEEP mode, `CLS_REACH` (fresh, but its interior may
reach mutable storage from before the mark). The store's tier is read off
that class and the value's node. The tier is a plan fact (section 5), so
both backends lower the same store the same way.

**T0, a shrinking mutator.** `pop`, `remove`, `clear`, `discard`,
`popitem` on an outer container store nothing into it and never grow it.
The rule is a new builtin flag, `BI_SHRINKS`, beside `BI_MUTATES`, and it
changes only the receiver test: the walk classes every builtin result
`CLS_MIXED` (escape.c), so `x = st.pop(); ys.append(x)` stays a refused
join unless the result class is widened too. Each backend's arm is checked for
allocation first: an op that allocates into the receiver (a VM COW copy, a
native compaction into the task arena) cannot take the flag.

**T1, an OUTER value.** A value whose class is `CLS_OUTER` and not
`CLS_FRESH` was allocated before the pass's mark, so the rewind cannot free
it, and it keeps its identity. Only the container's growth must leave
scratch: it goes to LL, as S2 grows a `List[str]`. The element is stored
as it is, except that natively a sum / protocol element's per-store cell is
minted in LL too (section 6.2). A value read back out of an outer container that an earlier
long-lived store filled is in LL and also survives.

**T2, a fresh constructor at the store.** The store's operand is a struct
constructor call (a sum's variant constructor included). Its record has no
other reference: no name holds it, and the constructor returns it straight
into the store. Building it in LL instead of scratch is therefore
invisible. Each argument is judged on its own:
- a word: stored as it is;
- a `str` (`bytes` once LL admits it): a fresh one is copied into LL (S2's `LL_COPY` /
  `velo_cgstr_keep_slot`), or built there when it is a concatenation (S3's
  placement); an outer one is shared (MM v3 copies an outer str too; both
  are invisible, since a str is immutable);
- an OUTER by-reference value: shared (T1's reasoning);
- a nested constructor: the same rule, recursively;
- a field DEFAULT the call leaves out is judged like an argument (the walk
  already classes it, `ctor_default_reaches`): `items: List[int] = []` is a
  fresh by-reference value, refused under this rule unless it is built in
  LL. Phase 2 counts how many constructor rows carry such defaults;
- any other fresh by-reference value (a fresh list, a named struct): the
  store refuses, as today (T3 is the later slice for these).

This placement covers the 8 `FR` rows that are constructors (a `Row(name,
self.cols)` keeps its outer field shared). A copy after construction
(build in scratch, then deep-copy) would break that sharing, which is why
DEC-MM4-2 recommends placement.

**T3, a fresh named value.** `t = Token(...); ...; toks.append(t)`, or a
list built in the pass and stored (`line = []; ...; lines.append(line)`).
A copy at the store changes identity, which is visible when the program
later mutates the original or reads it after a mutation through the
container. T3 copies only when:
- the store is the name's LAST USE on every path in the pass, and the name
  is not live into a nested loop around the store (no second store of the
  same object); and
- the value's class has no `CLS_REACH`: its interior holds nothing mutable
  from before the pass (outer `str` is fine).
The copy is the existing deep copy: `lang_value_deepcopy` into the LL pools
on the VM, the minted copy generator's CROSSING mode into `velo__ll`
natively. A last-use proof does not exist in the escape walk today; T3 is
its own slice (B) for that reason. The candidate to reuse is `gen_plan.c`'s
backward liveness over the checked body, already a shared plan.

**What stays refused.** A fresh value whose interior may reach outer
mutable storage and is no constructor (`FR`, 15 rows, all of them the
generated `__jsonin` decoders); a fresh value stored and then used again;
two stores of one fresh object.

## 3. Cost

- **Bytes.** For T1 and T2 there is no copy of the record at all; only
  fresh `str` arguments are copied, as S2 does today, and the pass's
  temporaries are freed. A T3 copy is never larger than the value itself,
  but it may be larger than what the pass minted: CROSSING mode re-mints
  every by-reference slot, so a small fresh record holding a large OUTER
  `str` copies that str too. Slice B either adds a mode that shares outer
  immutable leaves or accepts the re-mint as a cost.
- **Time.** T1 adds nothing per store but the growth's arena (and a sum
  element's cell, natively). T2 adds one
  `str` copy per fresh `str` argument (natively a `memcpy` and a bump; on
  the VM one `LL_COPY` dispatch). S2 measured the str copy at 1-14% VM time
  and no native cost; T2's record moves arena, it is not copied. T3 pays a
  deep copy per store: proportional to the value, never to the pass.
- **When keeping the pass is cheaper.** Only in time, and only for T3: a
  large value built once per pass and copied once per pass doubles that
  value's allocation work. The acceptance stays MM v3's: at most 10% time
  natively and 20% on the VM on the pinned shapes, measured interleaved
  A/B.
- **Overwrites leave residue.** An index store or a field store that
  overwrites (`rows[i] = Row(...)`, `st.f = Item(...)`) leaves the old
  value in LL: LL grows by one value per overwrite, not by one pass. This
  is W3's accepted residue for `str`. Carrying an overwritten struct field
  (S4's option (c), generalised) removes it at a copy per pass and needs
  the size guard (section 7.2); DEC-MM4-5.

## 4. Destinations

| destination | today (MM v3) | slice A |
|---|---|---|
| `xs.append(v)`, `List[T]` | T a word or `str` | any T, by tier |
| `xs[i] = v`, `List[T]` | T `str` (a word needs no LL: an index store never grows the list) | any T, by tier; the old element stays (section 3) |
| `st.f = v` | f `str`, carried when S4's rule holds; a word field is admitted outright (DEC-SP-6 (b)) | any field type, by tier; struct fields not carried (DEC-MM4-5) |
| `d[k] = v`, `Dict[K, V]` (`dict-set-store`) | K, V a word or `str` | V any, by tier; K stays a word or `str` |
| `s.add(v)`, `Set[T]` (`dict-set-store`) | T a word or `str` | unchanged (a struct element runs its `__hash__` / `__eq__`) |
| `xs.pop()` etc. | refused | T0 |

The receiver rules are unchanged: a plain local of the task that no loop
or lambda rebinds, or a `mut` parameter in a task with a per-call region
(W2). The task rules are unchanged: a region root, or a called task with a
per-call region (W1). Most of slice A's rows are in called tasks (veloscan
`scan` is one: region kind `VELO_LANG_LL_CALL`), so the per-call region
must take records and list objects too, not only strings (sections 5-6).

## 5. The plan rule (one answer, both backends)

- `velo_lang_store_long_lived_shape` (escape_region.c) widens from "a word
  or `str` element" to "an element of any type", and a new
  `velo_lang_store_keep_t velo_lang_store_long_lived_keep(...)` answers HOW
  the store keeps its value: `VELO_LANG_KEEP_STR` (S2's copy),
  `VELO_LANG_KEEP_PLACED` (S3), `VELO_LANG_KEEP_SHARED` (T1: store as is,
  grow in LL), `VELO_LANG_KEEP_BUILT` (T2: the constructor and its
  arguments built in LL), `VELO_LANG_KEEP_COPY` (T3, slice B), or
  `VELO_LANG_KEEP_NONE` (refused). As built, `VELO_LANG_KEEP_STR` covers
  S3's placement too (the plan's `ll_placed` tells them apart), so there is
  no `KEEP_PLACED`. The class it reads is the walk's; the walk calls it
  where it calls `escape_store_long_lived` today, so a refusal still names
  `outer-mutation` / `dict-set-store` at the same node.
- The exit plan (`exit_plan.c`) lists each store with its keep in
  `ll_stores` (a parallel `ll_keeps` array) and, for `KEEP_BUILT`, the
  constructor nodes in `ll_placed` (S3's list, widened from concatenations
  to constructors and their fresh `str` arguments). A backend asks
  `velo_lang_exit_plan_store_keep(plan, node)`; a node absent from the
  plan is a plain store (it is outside a rewinding loop).
- T0 is the walk's alone (`BI_SHRINKS`): no backend change.
- `--why-not-rewind` keeps its verdict lines; `--facts` gains the keep kind
  per long-lived store so a reader can see which tier a store took.

## 6. The two arms

### 6.1 VM

- **LL pools per kind.** Today LL is one string pool (`ll_string_pool`) plus
  the per-call `ll_frame_pool`. Slice A adds a long-lived struct pool and
  list pool (the struct pool is a chunk chain, the list pool an array of
  malloc'd lists), never rewound, freed with the run, plus their per-call
  frame twins adopted at the frame's exit (`vm_frame_ll_adopt` widened from
  strings to the three kinds). Only `velo_lang_string_pool_adopt` exists
  today: the struct pool (a byte-position chunk chain) and the list pool
  (an array of malloc'd lists) each need a new adopt. A list's body is malloc'd by the list, so
  growth needs nothing but the list object being long-lived.
- **T2.** The compiler emits the constructor as `LL_MAKE_STRUCT` (a new
  op: `MAKE_STRUCT`'s operand is its `slayouts` index) when the plan
  places it (`ll_placed`), minting it in the never-rewound
  `ll_struct_pool`, and each `str` field through `LL_COPY`. As built,
  slice A has the struct pool only; C2 adds the per-call frame twins
  (section 7.1).
- **T1.** Nothing changes: the receiver was made before the pass (the
  receiver rule), so its list object sits below the mark, and a VM list
  owns its malloc'd body, so its growth leaves nothing in scratch.
- **COW.** `lang_vm_owner` and `COW_VALUE`'s owned test accept the new LL
  pools as owned (the MM v3 spike's trap: an LL value read as foreign is
  copied back into scratch at the next store). And a FOREIGN value (another
  task's, privatised at a store) that a long-lived store keeps must be
  privatised into the LL pools, not the scratch ones: a T1 store of a
  foreign outer value would otherwise put its private copy above the mark.
  The phase-2 probe for T1 on the VM starts here.
- **T3 (slice B).** `LL_DEEPCOPY`: `lang_value_deepcopy` with the LL pools
  as its destination.

### 6.2 Native

- **T2.** The constructor is emitted with `velo__ll` as its arena (a
  struct constructor already takes one: `velo_new_<S>(velo__arena, ...)`),
  its fresh `str` arguments through `velo_cgstr_keep_slot` or an S3
  placement, a nested constructor the same.
- **T1** (and T2's growth). The append grows the list body in `velo__ll`:
  a struct or sum element is a 64-bit slot, so the body is the same
  `velo_cglist_i64_append` that a word list grows through, given
  `velo__ll` for its arena. A sum / protocol (or optional, tuple) element
  rides a per-store cell (`velo_cgproto_cell`, `ct_slot_cell`): a
  long-lived store mints that cell in `velo__ll` too, or the slot points
  into scratch after the rewind. The same holds for an index store and a
  Dict value, which mint a fresh cell per store, so an overwrite leaves the
  old cell in LL (section 3's residue). The VM needs nothing here: its
  cells live in the list's own malloc'd `cells` arena.
- **Per-call regions.** Unchanged: `velo__ll` is the per-call region in a
  `VELO_LANG_LL_CALL` task, adopted at every exit.
- **T3 (slice B).** The minted copy generator's CROSSING mode into
  `velo__ll` (every by-reference slot re-minted, since scratch dies at the
  rewind).

### 6.3 Soundness checks per slice

Every admitted shape runs under `tools/parity.sh` and
`tools/parity-asan.sh`, and the VM under `build-asan`. The teeth for
soundness: build a T2 record, or mint a sum element's cell natively, in
scratch instead of LL (one line in each backend's arm) and the ASan runs must report a use-after-free.

## 7. Beyond slice A

### 7.1 Callee destinations (slice C, the 157 in-callee rows)

A loop calls a helper that stores into its `mut` parameter:
`cov_add(seen, key)` does `seen.append(key)`. The walk enters the helper
as a frame (`f->scope` false), and a callee frame never admits a
long-lived store, since the helper's per-call region (W1/W2) joins the
CALLER's arena at the caller's current position, which is the caller's
scratch: the caller's rewind would free it.

The fix is a destination region passed with the argument: when the helper's
long-lived store targets a `mut` parameter, it allocates into the region
that parameter's VALUE lives in, which the caller names at the call:
- the caller's own `velo__ll` when the argument is the caller's root local
  in a rewinding pass (a region root's LL, or the caller's per-call
  region);
- the caller's own incoming destination when the argument is the caller's
  `mut` parameter (a chain of helpers forwards it);
- the caller's arena when the argument is private to the caller's pass
  (today's behaviour: the value dies with the pass anyway).
Natively this is one hidden `velo_arena_t *` per such parameter; on the VM
a per-frame pool pointer per such parameter (the same pools as 6.1). The
walk admits the callee's store when the frame's parameter class says the
argument is the scope's root local, and the plan records the call site's
destination. This is MM v3 §3's "borrowed region" idea inside one task,
with no thread or teardown question (the caller's frame outlives the
call). Upper bound: 589 -> 532 alone, -> 459 with slice A (section 1.3).

**As built (C1).** The walk carries a callee frame's destination parameters
(`frame_t.lldest`, `escape_call_lldest`): bit i is set when parameter i is
`mut`, the callee is a per-call task, and the argument is the scope's root
local (`velo_lang_ll_dest_source`'s rule), or a destination parameter of the
calling frame that its body never rebinds. A store in such a frame through a
destination parameter, keeping a word or a `str`, is admitted. A recursive
call covers an open frame only when it names each of the frame's
destinations too (`cycle_covered`). The plan lists every destination store
of a per-call task in `ll_stores` with its region in `ll_dests` (and each
placed value's in `ll_placed_dests`), wherever it is in the body, and every
call naming a region in `ll_calls`; a task with destination parameters
always has a per-call region, the default destination. Natively the task's
own name forwards to its `velo_lld_` entry naming none, which borrows the
per-call region and hands the body each destination (`NULL`: the region). A
task with no rewinding loop that is no CALL scope and names no region at a
call borrows none (the plan's `ll_call_borrows`): nothing rewinds the call's
arena before it returns, so `NULL` is that arena, and a helper called once
per op pays no borrow and adoption (gitea #1736: 15-28% of
`bench_shared_coll`'s Dict floor). An outer region a nested call keeps into
may open after the nested call's own, so `velo_arena_adopt` unlinks a region
from the middle of its lender's tail chain. On the VM a frame's per-call
strings are the top of one pool from its mark: a destination store into an
outer frame's region keeps into the never-rewound pool instead when a frame
above it has opened its own (`vm_frame_ll_dest_pool`), and keeps a string as
it is only when it is already in the never-rewound pool.

**As built (C2).** A destination store keeps any record
(`velo_lang_store_dest_param` takes every keep), and the walk asks a callee
frame's store what it asks a scope's (`store_value_kept`, with the frame's
classes); T2 is admitted in a per-call region and through a destination.
Natively the constructor is `velo_new_<S>(<region>, ...)` with its `str`
fields copied there, and a sum or protocol element's cell is minted there
(`lower_slot_store_in` takes the region's name). On the VM `LL_MAKE_STRUCT`
carries a `VELO_LL_ARG` region operand: a region root's frame keeps into
the never-rewound `ll_struct_pool`; a per-call frame into the struct pool of
its frame index (`ll_frame_structs`, 32 of them, allocated at the first use
in the task), whose frame opens it and adopts it into the task's struct
pool at its exit (`velo_lang_struct_pool_adopt`: the twin's chunks are
relinked past the pool's bump, and the kept chunks trade places, so a twin
adopted once per call reuses what the caller's rewind emptied). Unlike the
per-call strings, a twin is no other frame's, so a store into an outer
frame's region keeps there directly. A struct keeps its twin as its owner
after the adoption, and the COW owner test accepts the twins.

An adoption leaves the struct pool's old current chunk's room as its chunk
behind, kept by a rewind to a mark past it, and each per-call frame's twin
is lent the chunk behind as it is at the frame's entry, before every mark
the frame takes (`velo_lang_struct_pool_lend`; a generator's resumed frame
is lent none). `LL_MAKE_STRUCT` fills it first
(`velo_lang_struct_new_lent`), so a call that keeps a struct or two adopts
nothing. When every call opened a fresh 128-byte twin chunk and its
adoption made that chunk the pool's current, stranding the old one's room
and restarting the pool's chunk doubling, `xml.parse` of an 11 MB catalog
peaked at 387 MB on the VM instead of 331 MB; now 344 MB (gitea #1791).

### 7.2 The size guard (slice D, MM v3 goal 3)

A carried binding or field is copied across every rewind (#1062, S4,
#1232). A carried value that grows every pass makes each copy larger, so
the carry costs quadratic time. The guard: at the rewind, a carried value
over a bound (proposed: 64 KiB, `VELO_CONFIG_CARRY_MAX`) skips this pass's
rewind instead of copying. Skipping a rewind is always sound: the pass's
memory is kept until an enclosing rewind, exactly as if the loop had been
refused for that pass. The same guard then admits carries the plan refuses
today because their size is unbounded (an accumulator that is reset, a
struct field overwritten by a growing value), DEC-MM4-6.

### 7.3 Not in MM4 slice 1

The methods and parking callees with no LL region (54 rows: `to_json`,
tui's `lines`, vsh `_printf`); receivers that are fields (31 rows); the
`dict-set-store` rule's other residue. Each needs a probe of its own.

## 8. Slices and pins

| slice | what | census (upper bound) | pins |
|---|---|---|---|
| A | T0 + T1 + T2, both backends; LL struct and list pools on the VM; `ll_keeps` in the exit plan | 589 -> about 516 | `tests/rss/ll_struct_append.velo` (1 in 1000 `Tok(i, s)`), `ll_struct_restore.velo` (T1), `ll_stack_pop.velo` (T0), `ll_struct_nested.velo` (a constructor holding a constructor and an outer list), `ll_struct_index_ring.velo` (an overwriting index store), each on both arms; plus a veloscan-shaped lexer row |
| B | T3: the last-use proof, `LL_DEEPCOPY` / CROSSING copy | up to 36 more | `ll_struct_moved.velo`, `ll_list_moved.velo`; a divergence pin where the name is used after the store (must still refuse) |
| C | callee destinations | 57 alone, 57 more on top of A | `ll_callee_param.velo` (`cov_add`'s shape), a two-helper forwarding chain |
| D | the size guard | admits growing carries | a carry over the bound (flat time, bounded RSS), a carry under it |

Teeth for every rss pin: neuter the slice's keep (build in scratch) and the
ASan run fails; neuter the rewind and the pin dies 137 over its cap. Each
slice lowers `tools/rewind_baseline.txt` in its commit and records an
interleaved A/B timing (provisional on a loaded box, docs/bench-method.md).

## 9. Decisions (DEC-MM4-1..9, RULED)

**Ruled (user, 2026-11-27): all (a).** The slice order is A, C, B, D;
a constructor at the store is placed in LL; T0 covers all five shrinking
mutators; T3 copies at a last use with no `CLS_REACH`; an overwriting
index or field store is admitted with its residue; the guard skips the
rewind and admits growing carries; the VM gets one long-lived pool per kind
plus frame twins; a callee destination is one per `mut` parameter; this
file is the epic's design doc.

The options as posted on the loop board, (a) recommended:

- **DEC-MM4-1, slice order.**
  - (a) A (T0+T1+T2), then C (callee destinations), then B (T3), then D.
    A is the issue's slice 1 and the cheapest (71 outer-mutation loops,
    45 MATTERS); C is the next biggest (55 outer-mutation loops, 57 in all,
    17 more MATTERS on top of A) and is mostly
    `str` stores the backends already copy.
  - (b) A, B, C, D (the issue's "survivors beyond str" first, all of it).
  - (c) A and C in one slice.
- **DEC-MM4-2, how a fresh constructor at the store is kept.**
  - (a) Built in LL (placement): the record allocated there, its fresh
    `str` arguments copied there, outer arguments shared. No copy of the
    record; keeps sharing for an outer field.
  - (b) Built in scratch and deep-copied at the store (one mechanism with
    T3; breaks the sharing of an outer field, so those 8 rows refuse).
- **DEC-MM4-3, the shrinking mutators (T0).**
  - (a) `pop`, `remove`, `clear`, `discard`, `popitem` on an outer
    container are no escape (a new `BI_SHRINKS` flag), after each backend
    arm is checked to allocate nothing into the receiver.
  - (b) Only `pop` (the one veloscan needs).
- **DEC-MM4-4, T3's guard.**
  - (a) A fresh named value is copied only when the store is its last use
    and its class has no `CLS_REACH`; otherwise it refuses.
  - (b) Copy whenever the value's type is deeply immutable after the store
    (no mutable field or element): needs no liveness, admits fewer.
  - (c) Leave T3 out of MM4.
- **DEC-MM4-5, an overwriting index or field store of a struct.**
  - (a) Admit it and accept the residue: the old value stays in LL, one
    value per overwrite (W3's rule for `str`).
  - (b) Refuse it until carrying covers struct fields (slice D).
  - (c) Carry the field (S4 generalised) in slice A.
- **DEC-MM4-6, the size guard.**
  - (a) Slice D: a carried value over 64 KiB skips that pass's rewind
    instead of copying (sound: keeping is always safe), and the guard then
    admits growing carries.
  - (b) A guard that only skips (no new admissions).
  - (c) No guard.
- **DEC-MM4-7, the VM's long-lived pools.**
  - (a) One long-lived pool per kind the stores need (struct, list, plus the
    existing string pool), with per-call frame twins adopted at the frame's
    exit.
  - (b) One long-lived pool SET mirroring every value pool (dict, set,
    range and array too), so T3 can copy any shape.
- **DEC-MM4-8, the callee destination's form (slice C).**
  - (a) A hidden destination per `mut` parameter whose callee stores into it
    long-lived (natively an arena pointer, on the VM a pool pointer per
    frame), named by the caller at each call site from the plan.
  - (b) One destination per call (the caller's LL), only for calls whose
    every `mut` argument is the caller's root local.
- **DEC-MM4-9, where this design lives.**
  - (a) This file, `docs/mm-v4-design.md`, as the epic's design doc
    (slices 2-5 of #1526 add sections); `memory-management-v3-design.md`
    §0 points here.
  - (b) A new section of `memory-management-v3-design.md`.
