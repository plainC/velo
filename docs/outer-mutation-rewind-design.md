<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Rewinding loops that mutate outer state (gitea #1756)

## Current state (RULED 2026-12-02: DEC-1756-1..7 all (a); S1, S2, S3 in)

**Base.** This extends `docs/mm-v4-design.md` (MM v4, DEC-MM4-1..9 ruled:
tiers T0-T3 and the long-lived region, LL). Slices A and C of MM v4 landed;
B (T3) and D (the carry guard) remain. S1, S2, S3 built (7.1, 7.2, 7.5);
S4 next. The slices' as-built histories (7.1 to 7.12) are in
`docs/outer-mutation-rewind-history.md`.

**The goal (user, 2026-12-02): one memory mechanism.** Regions (arenas,
marks, rewinds, copy-out, per-container compaction) are the default and the
preferred design. Reference counting is admitted for a shape only where a
benchmark shows it clearly better than the best region alternative, and
never for a type that could form a cycle. The known failure of region-only
systems, a long-lived container with churn, is present today (section 4).
Its region answer is per-container compaction. Section 5 measures counting
against that answer shape by shape.

**The census at `91a3e81ad`** (section 1): 2151 scopes, 648 refuse,
`outer-mutation` first in 333 (M144 / D109 / m44 / S36). The residue is
mostly about WHERE a value goes, not about what is stored. 184 loops (55%)
have no region to keep into: a method's loop or a loop calling a method
(139), or a task that parks (45). Field receivers add 26 (`self.items`).
Value-side shapes (a named record 23, a factory's result 17, a constructor
with a fresh list 18, a list of lists 16) are 74. Lifting every
`outer-mutation` site admits 298 loops; 35 move on to another rule.

**MM v4 B and D.** As ruled (no `CLS_REACH`, last use), T3 admits at most 6
loops; with an evacuating copy (section 3.2) it admits 22. D admits no
`outer-mutation` loop: it bounds carries.

**Measured** (section 6; Debug VM, `-O2` native, caged, box loaded, so
times are provisional). Each fixture below has a stand-in for the change
it needs. A loop in a method: 98 / 65 MB today, 14 / 5 MB with a per-call
region. `Element.text` in a loop: 79 / 71 MB today, 47 / 25 MB through a
destination. A factory's result: 117 / 86 MB today, 44 / 23 MB placed. A
named record (T3): 57 MB native today, 39 MB with the evacuating copy (76
MB with the generated copier as it is). Churn (5M insert+evict, 1000 live,
native): 159 MB today, 3.0 MB compacted (+15% time), 2.8 MB counted.
An owner-kind word check costs +0.15 ns a store; an atomic count +8 ns.

**Recommendation: no reference counting.** Regions win or tie on every
measured shape (section 5.7). Counting admits no census loop that regions
cannot. On churn it is 7% smaller and about 15% faster than compaction
(provisional timings), below the proposed bar of 2x memory or 25% time
(DEC-1756-1). Build the destination side first (up to 215 loops), then
the value side (evacuating T3, factory results, LL lists), then
compaction. 4.2's two shapes have no corpus program yet.

**Built.** S1 (7.1) methods get per-call regions, 672 -> 648 refused.
S2 (7.2) a direct method call names `self`'s destination, a field path its
root's, 652 -> 607. #1795 (7.3) a VM store copying a call's `str` gives the
call back. #1798 (7.4) a `str` field a confined method replaces is
carried; #1854 (7.6) on a receiver a fresh factory made too, #2098 also
one returning an unaliased local of its own. S3 (7.5) a parking callee's
child keeps into a per-call region, 613 -> 555. #2074 (7.7) a confined
callee may park, and may be a free task's parameter, #2102 one tested
`is None`. #2080 (7.8) a pass that calls a frame borrower rewinds its
region pool. #2006 (7.9) a free call's DEEP return class follows its
arguments. #2070 (7.10) a field reached through struct fields
(`o.inner.last`) is carried. #2104 (7.11) a parking callee takes its
caller's destination for a `mut` parameter. #2121 (7.12) the carry cap is
eight, and a scope past it refuses (`carry-cap`). #2156 (7.13) a frame
borrower's own loop rewinds the region pool it adopts into.
**Slices** (7): S1-S3 built, S4 nested owners, S5 evacuating T3 + result
destinations + LL lists, S6 compaction. **DECs:** 8. **To file:** the VM's
`await` copy of a returned `List[str]` is quadratic (6.3). **Reading
order.** 1 census, 2 blockers, 3 options, 4 churn, 5 counting, 6 numbers,
7 slices, 8 DECs.

## 1. The census

### 1.1 Method

`tools/rewind_census.sh --rows` at `91a3e81ad` (the brief's `2527b6f12`
count is the same: 648 refused, 333 `outer-mutation`). Each refusal's
first `outer-mutation` site was then described by a throwaway probe in
`escape.c`'s `escape_refuse()` and `--why-not-rewind`. The probe printed the site,
the frame (the scope's task or a callee), each task's LL region and why it
has none, the receiver, the destination and value types, the value's node
kind and escape class, and the MM v4 shape, keep and kept answers. Every
probe verdict matched the census row (0 mismatches over 2151 scopes).
**Lifts.** The probe can also lift a category, treating its sites as no
escape. A lifted run gives each loop's NEXT rule: a loop counts as gained
only when it turns eligible. Section 9 gives the paths.

### 1.2 By what blocks the store

| category | loops | M | D | m | S | what it is |
|---|---|---|---|---|---|---|
| callee is a METHOD (no region) | 94 | 32 | 43 | 19 | 0 | `self.children.append(t)` in html's `text`/`add`, tui's `_unwide`, json's `_bump` |
| the loop is IN a method | 45 | 21 | 4 | 0 | 20 | `out.append(...)` in `to_json` (20, generated), tui `Buffer.lines`, loopboard `Board.*` |
| the loop's task PARKS (called, not spawned) | 45 | 26 | 10 | 9 | 0 | vsh commands, landq selftests: `args.append(words[k])` |
| receiver bound in an ENCLOSING pass | 25 | 8 | 12 | 4 | 1 | `row = []` per outer pass, `row.append(...)` in the inner loop |
| receiver is a field or an index (`x.f`, `x[i]`), in scope or callee | 26 | 12 | 9 | 5 | 0 | http `_parse_chunked_body`, vsh `_feed` |
| callee receiver a non-`mut` parameter | 3 | 2 | 1 | 0 | 0 | |
| fresh NAMED record (T3) | 23 | 3 | 5 | 0 | 15 | the generated `__jsonin` decoders (15), `t = Tok(...); out.append(t)` |
| fresh CALL result (a factory) | 17 | 10 | 6 | 1 | 0 | `out.append(dec_from_row(r))` |
| constructor with a fresh list or non-leaf default | 18 | 6 | 7 | 5 | 0 | `_Prop(p, LENGTH, [])`, gen.velo's AST builders |
| element is itself a list (`List[List[T]]`, a list field) | 16 | 11 | 5 | 0 | 0 | tui `wrap_spans`, landq `estimates` |
| a value that may be fresh OR outer (`FO`) | 6 | 4 | 2 | 0 | 0 | `held.append(Held(...))` joined with an outer `Held` |
| callee frame without the destination bit | 6 | 2 | 3 | 1 | 0 | argument not the caller's root local |
| receiver a local that is no root local | 5 | 4 | 1 | 0 | 0 | rebound in the task (`reqs = ...` twice) |
| other (extern handle 2, tuple 1, outer word 1) | 4 | 3 | 1 | 0 | 0 | |
| total | 333 | 144 | 109 | 44 | 36 | |

By value kind: `str` 113, struct 107, sum 70, word 20, list 20, handle 2,
tuple 1. By site: `append` 276, an index store 37, a field store 14,
`extend` 6. 118 of the 333 sites are in a callee frame. In 28 loops the
receiver is written inside an enclosing loop.

### 1.3 Upper bounds (lifts)

Each row lifts the named categories in the walk only. "gained" counts loops
that turn eligible; "refused" is the whole census after the lift.

| lift | gained | M / D / m / S | still `outer-mutation` | moved on | refused |
|---|---|---|---|---|---|
| everything | 298 | 130 / 94 / 38 / 36 | 0 | 35 (outer-binding 23) | 350 |
| M1: loops in methods get a region | 44 | 20 / 4 / 0 / 20 | 289 | 0 | 604 |
| M2: method callees and field receivers | 102 | 35 / 47 / 20 / 0 | 223 | 8 | 546 |
| M = M1 + M2 | 150 | 59 / 51 / 20 / 20 | 175 | 8 | 498 |
| P: parking tasks get a region | 44 | 26 / 9 / 9 / 0 | 289 | 0 | 604 |
| N: nested owners | 22 | 7 / 11 / 3 / 1 | 309 | 2 | 626 |
| M + P | 194 | 85 / 60 / 29 / 20 | 131 | 8 | 454 |
| M + P + N (the destination side) | 215 | 92 / 70 / 32 / 21 | 107 | 9 | 430 |
| B: T3 named values (no class rule) | 22 | 3 / 4 / 0 / 15 | 310 | 1 | 626 |
| R: factory results | 16 | 9 / 6 / 1 / 0 | 316 | 1 | 632 |
| L: LL lists (fresh list args, `List[List]`) | 21 | 11 / 5 / 5 / 0 | 307 | 5 | 627 |
| B + R + L | 65 | 26 / 18 / 6 / 15 | 261 | 7 | 583 |
| B + R + L + M + P | 261 | 113 / 78 / 35 / 35 | 52 | 20 | 387 |
| B + R + L + M + P + N | 283 | 120 / 89 / 38 / 36 | 27 | 23 | 365 |

These are upper bounds: a lift admits a site whatever its value's tier.
Under M, 17 of the 45 in-method sites store a value of class FO, which the
tier rules still refuse. So a real M1 slice gains about 25-30 loops, not 44.
**B's class split.** Of B's 22 gained loops, 16 carry `CLS_REACH`: the
record's interior may reach storage from before the mark. T3 as ruled
(DEC-MM4-4 (a), no `CLS_REACH`) refuses them, so B as ruled admits at
most 6. Of R's 16, 10 carry `CLS_REACH`.

### 1.4 The 27 that no lift above admits (`B + R + L + M + P + N`)

`callee-nodest` 10: vsh `_fields` / `_script_lines` / `_run_text`,
httpclient, opaque_census `collect`. The caller's argument is no root local
(a field, or a name that is rebound). Value class FO, 8: landq
`pass_locked` `held`, chart `_draw_line`, gen `num_cmp_expr`. A rebound
receiver, 5: the bench `batch_client` `reqs`. An extern handle element, 2:
opencl. One tuple element (safetensors). One outer word joined into a
growing list (landq). Each needs a fact of its own; none blocks the plan.

## 2. What blocks, in MM v4's terms

MM v4 answers how a store KEEPS a value (the tier) once the store has a
DESTINATION region. Today a destination exists when the scope task is a
region root (`VELO_LANG_LL_TASK`), when it is a top-level non-parking task
(`VELO_LANG_LL_CALL`), or when a callee's `mut` parameter names one
(slice C). The census says the destination is what is missing:

- **A method has no region.** `velo_lang_task_ll_region` answers
  `VELO_LANG_LL_NONE` for any non-top declaration, and the native wrapper
  asserts it (`emit_ll_call_wrapper`: "a method has no per-call region").
  A spike that let methods through stops in the two-stage build on that
  assertion (section 9). 139 loops, the largest group.
- **A method's `self` is no destination.** Slice C's destinations are `mut`
  parameters whose argument is a root local. `self.children.append(t)`
  stores through `self` (a field path). The caller's `body` is a root local,
  so the store is sound when `self` is a destination and the field path
  reaches a container that only `self` owns.
- **A parking callee has no region.** Natively it runs as a task of its
  own, so no C frame can wrap a per-call region. On the VM it is a frame.
  45 loops.
- **A nested owner.** The receiver is made per pass of an enclosing loop.
  The value must outlive the inner pass but only until the outer pass ends,
  so LL (the task's lifetime) over-keeps. The arena cannot keep below the
  inner mark: it bumps one pointer. 25 loops.

The value-side residue is MM v4's own: B (T3), the constructor arguments
T2 refuses (a fresh list, a non-leaf default), and `List[List[T]]`, which
needs a long-lived list pool natively. Factories are a variant of T2 across
a call: the callee builds the result in the caller's destination.

## 3. Options

### 3.1 (a) Copy at the write (MM v4 T2/T3, generalised)

The store copies the pass-minted value into the destination's region, so
the pass can rewind. It is sound when no other reference to the fresh
value survives the pass: the escape walk proves that, because every other
sink still refuses. Identity changes, so T3 needs the store to be the
value's last use. It costs a copy per store, proportional to the value. It
admits B, R and L: 65 loops (upper bound).

### 3.2 The evacuating copy (the T3 form recommended here)

The generated copier (`velo_cguser_<S>___I___copy___I___rec`) already keeps
a forwarding table (`velo_cgseen_*`), so it preserves sharing inside the
copied value. Two changes make it the T3 copy:

1. **Share only what the destination cannot outlive.** A kept value lives
   as long as its destination (LL, a slice-C destination), which outlives
   EVERY enclosing rewind, not only the pass's own. One mark is not
   enough: `velo_cgstr_carry_out` can use one because a carried binding is
   carried again at every enclosing rewind, and a keep is not. A part
   minted in an enclosing pass sits below the inner mark, yet that pass's
   rewind frees it. So the copy shares a part only when it lies in the
   destination region itself or in an older long-lived region. Any part in
   the scratch chain above the OUTERMOST mark the destination outlives is
   copied. That chain includes the adopted-region pool, a callee's per-call
   region adopted into the caller's arena, and S4's per-level regions. The
   alternative is a static rule: the walk proves the part OUTER to every
   enclosing rewinding scope, else the copy takes it. Either replaces
   DEC-MM4-4's "no `CLS_REACH`" rule and admits the 16 REACH loops whose
   outer parts are long-lived. Identity is kept for every shared part, and
   nothing fresh is reachable from outside the value (the walk proves
   that).
2. **The forwarding table lives in scratch**, not in the destination. As
   generated, `velo_cgseen_put(velo__arena, ...)` grows the table in the
   arena the copy goes to. Measured on the T3 fixture, that is 76 MB
   against 39 MB with the table in scratch, and worse than today's 57 MB.

The last-use rule stays: a name used after its store refuses. The VM's
twin is `lang_value_deepcopy` with the same two rules (its owner test is
`lang_vm_owner`).

### 3.3 (b) Copy at the rewind (carry, the #1746 / #1752 model)

The pass records its outer writes, and the rewind carries them out
(`velo_cgstr_carry_out` generalised). It costs the same as (a) but runs at
the rewind, and it needs a per-pass write log. A write the pass later
overwrites is copied once rather than twice, the one case where (b) beats
(a). No census row is like that: every refused store is an `append`, an
`extend`, or an index or field store that is read later. (b) gives up (a)'s
locality (a copy next to its store) and adds a log, so it is not
recommended. It stays the right tool for carried bindings (D's guard
applies to it).

### 3.4 (c) Per-container ownership

Each long-lived container owns its own region, and its elements are built
or copied there. MM v4's LL is this at task granularity: one region per
task, not per container. Per-container regions matter for churn
(section 4): a container can then be compacted alone. For the census
loops, per-container regions admit nothing beyond LL. The admissions are
set by the destination side either way.

### 3.5 (d) Admit the leaves first

MM v3 / v4 already admit `str` and words in any loop that has a region.
The 113 `str` rows that remain are destination rows (in methods, parking
callees, field receivers). Leaves-first is done; what remains is the
destination side.

### 3.6 (e) Destinations first (what the census asks for)

Make the missing regions exist:

- **Methods get per-call regions** (S1). They become `VELO_LANG_LL_CALL`
  when they do not park; the native wrapper takes the receiver as its
  first parameter. A method called through a protocol or a sum dispatch
  has one C signature per satisfier, so the hidden destination parameters
  must be uniform across satisfiers, or such calls refuse (first cut:
  refuse them).
- **Destinations through `self` and field paths** (S2). A store through
  `p.f1...fk` keeps into the destination of `p` (a root local, or a
  destination parameter). This holds when every container on the path was
  built in that destination or is outer. The walk already classes each
  `ATTR` read, so the condition is a class test: the path's value is not
  `CLS_FRESH`. A mutating method's `self` is `mut` (the checker requires
  it; `__setitem__`'s is implicit), but slice C's machinery does not cover
  it as it is. `velo_lang_store_dest_param` accepts only an IDENT receiver
  (`mut_param_index`), so S2 adds a field-path receiver there.
  `escape_call_lldest` binds only a call's IDENT arguments to `mut`
  parameters (`res->fixed`), so S2 also adds the method's receiver as a
  destination argument, giving `self` an `lldest` bit.
- **Parking callees** (S3). A parking callee is natively a child task with
  its own arena. If its result reaches the caller by a copy (the await
  copy), that arena can carry an LL of its own, as a region root's does.
  The VM side is a frame and takes the per-call rule. The child's own LL
  serves only its root locals: a keep through a `mut` parameter targets
  the caller's object and would dangle when the child's arena dies, so it
  needs a destination from the caller (or refuses). S3 starts with a probe
  of how the native parking call hands its result back, covering both
  kinds of keep. If the result is shared rather than copied, S3 becomes a
  destination parameter instead.
- **Nested owners** (S4). A second bump region per loop nesting level,
  marked and rewound with the enclosing pass. A store into an owner made
  in the outer pass keeps into the outer pass's region. That holds only
  while the owner does not escape the outer pass. The common census shape
  is `row = []`, inner appends, then `rows.append(row)`: that outer store
  copies `row` out of the per-level region (3.2's rule treats the
  per-level region as scratch), or the outer loop keeps refusing. This is
  the region version of MM v3's per-request region, at the loop boundary.

### 3.7 Interactions (every option)

- **Aliasing.** Two outer owners sharing one fresh value: the second store
  is a second sink of the same fresh object, which the walk refuses (T3's
  rule). Evacuation keeps the sharing within one copied value through the
  forwarding table. Across two stores it would duplicate, so it refuses.
- **The VM.** Values live in per-kind pools; LL is `ll_string_pool`,
  `ll_struct_pool` and the frame twins. Every option above has a VM arm of
  the same shape: an `LL_*` op that mints or copies into the LL pools,
  chosen from the same plan fact. Both backends read one exit-plan entry.
- **spawn / shared collections.** A value that crosses a spawn or a
  channel is copied (`velo_lang_cross_class_of`), and a shared collection
  stores copies. No option changes either.
- **Generators / lazy pulls.** An instance scope is not an iteration scope
  (`escape_store_long_lived` answers only `VELO_LANG_SCOPE_ITERATION`). No
  option widens instance scopes.
- **`defer`.** A deferred store runs at the scope's exit edge, after the
  pass's rewind point only on the edges the exit plan orders. The keep
  rides the store node, so the same plan entry applies.
- **Nested rewinding loops.** An inner pass's LL keep survives the outer
  rewind, since LL is outside the arena's mark chain. So everything it
  shares must survive it too: a part minted in the outer pass is copied, not
  shared (3.2 item 1), and S5 pins that case under ASan. S4's per-level
  region is rewound by its own level only, and counts as scratch to an LL
  keep.
- **REGION2 (the async-loop region rewind).** A pass that rewinds the
  adopted-region pool (#1746, #1752) must copy a kept value out of an
  adopted region before the rewind. S5's evacuation test therefore checks
  "above the mark" against both the arena and the region pool, as
  `velo_cgstr_carry_out` does today.

## 4. Churn: the region-only failure, present today

A long-lived container that inserts and deletes forever keeps every dead
element in its region until the container dies. The ML Kit added a
collector for this. MM v3 / v4 already admit churn loops (all three
fixtures rewind today). LL never shrinks, so they grow without bound:

| churn, native, 1000 live | 1M ops | 3M ops | 5M ops | growth |
|---|---|---|---|---|
| `Dict[int, str]`, insert one, pop the oldest | 33.8 MB | 96.5 MB | 159 MB | ~31 B / op |
| `List[str]` ring, index overwrite | 34.2 MB | 96.5 MB | | ~31 B / op |
| `List[Entry]` queue, append + `pop(0)` | 49.1 MB | 143 MB | | ~47 B / op |

The VM grows too: 65.8 / 66.7 / 97.3 MB at 1M (a trivial program is 10.7
MB). MM v4 T3 does not change this: the churn rows are already `str`
copies into LL, which is what T3's copy is.

### 4.1 Per-container compaction (a per-container semispace)

A long-lived container that is a churn candidate owns its region. At a
rewind point (the pass is over, so scratch holds nothing), a region whose
size passes `2 x live-after-last-compaction + 64 KiB` is compacted. A fresh
region is made, the container and everything it owns are copied into it
(the evacuating copier of 3.2, from the container's region to the new one),
and the old region is freed. The static types make the copy precise. There
are no counts on hot paths and no cycle problem, and the amortised cost
is O(1) per operation (each compaction copies the live set and follows at
least as many dead bytes).

**The precondition: nothing else points into the region.** After a
compaction, a pointer into the old region held by anything but the
container dangles. The walk must rule out four sources of one:

- **An element read out and kept**: a value read from the container,
  stored in an outer binding or another long-lived owner, that survives a
  pass. This is a new PROVENANCE class (a fourth bit beside FRESH / OUTER /
  REACH).
- **Provenance through construction**: a fresh record built from
  `cache[k]` and kept elsewhere reaches the region too. So the provenance
  bit propagates through literals, constructors and returns, as REACH
  does. 3.2's share rule must also treat the compacting region as scratch.
- **A second reference to the container**: `c = self.cache` in an outer
  binding, or the same container under two fields. Either the container's
  header stays outside the compacted region (only its storage and elements
  move), or the container has a single owning reference.
- **An enclosing iteration over the container**: an outer `for x in
  cache` around an inner rewinding loop holds the old storage across the
  inner rewind point where compaction runs.

Any of these refuses compaction for that container (not the loop). A
refused container keeps today's behaviour: it grows.

**Measured (hand spike, `churn_dict`, native, 5M ops):** today 159 MB /
0.43 s; compacted at 2x 3.0 MB / 0.50 s (1216 compactions); at 4x 3.9 MB
/ 0.48 s. At 1M ops: 3.1 MB / 0.13 s against 33.8 MB / 0.09 s. The time
cost on a loop that does nothing but churn is about +15% at 5M ops and
+44% at 1M (short runs, a loaded box). No VM spike was
built. The VM pools have no per-container identity (`ll_string_pool` is
per task), so the VM arm needs per-container pools, the bulk of S6.

### 4.2 Shapes compaction cannot cover (honest list)

- **An element shared by two long-lived owners** (the same record in a
  cache and an index). Compacting one owner would move the other's
  element. Either both owners share one region (and compact together), or
  the pair stays uncompacted.
- **An element borrowed past a pass** (`last = cache[k]` kept in an outer
  binding): refused by the provenance fact, so the container grows.
- **A recursive structure that is rewired forever** (a mutable tree or
  graph whose nodes are relinked). The region is compactable when the
  container's type owns the nodes exclusively, which the provenance fact
  checks. A graph whose nodes are also held by an outer index is the first
  bullet.
- **Containers shared across tasks** (`SharedDict`) store copies and have
  their own allocator. They are out of scope and unaffected.

Every census shape is covered by regions (sections 1-3). Churn is covered
except for these three, and each falls back to today's behaviour (bounded
by the container's lifetime, never unsound).

## 5. Where regions might lose: reference counting, measured (DEC-1756-1)

Regions are the default (sections 1-4). This section asks, shape by shape,
whether a counted representation beats the best region alternative by a
clear margin. If it did, the type would stay `Dict[K, V]` / `List[T]` / a
struct, and the REPRESENTATION would be a compiler decision per allocation
site, invisible to the user. Still binding: no boxing, static types, both
backends agree, the shared plan is the one source, and never a type that
could form a cycle. Admitting it would revisit MM v3 / v4's non-goal "no
refcount on values" for that shape only.

### 5.1 One use site, two kinds (the representation question)

- **Containers already have a header** (`velo_list_i64`, `velo_cgdict`):
  one owner-kind field fits there. A store then branches on it, and the
  branch is predictable, since a site sees one kind in practice. Measured
  (a cache-resident microbench, 2x10^8 stores): plain store 1.01 ns,
  owner-word store 1.16 ns, non-atomic count 1.21 ns, atomic count 9.4 ns.
  A read with an inc and a dec: 0.98 against 0.95 ns.
- **Records have no header** (a velo struct is a plain C struct). A counted
  record needs its count somewhere, and a field store into a record must
  know the record's kind. The options are a prefix word on every record
  (+8 B: +30-35% on the census records measured, a 16-24 B `Entry` / `Tok`),
  per-representation compilation (each function taking a record compiled
  once per kind it may receive, as generics are: code growth exponential in
  the record parameters), or a tag bit in the pointer.
- **Owning slots only.** If only container slots and record fields OWN a
  count, and locals only borrow (a borrow ends with the pass, which the
  escape walk already proves for every fresh value), then a counted
  container's elements are always counted: a region value stored into it
  is promoted, so the container's kind word decides its elements' kind.
  This removes the per-local inc/dec and leaves no obligation on locals at
  exit edges (5.4).

**Not boxing.** The element layout is the static type's, and no value
carries a type tag. Only the owner differs, as `velo_cgstr` today points
at bytes in any arena. The kind word says who frees, never what the value
is.

### 5.2 Crossing rules

- A region value stored into a counted owner is PROMOTED. It is copied out
  of scratch into counted heap objects by the evacuating copier (3.2),
  with shared outer parts taking a reference if they are counted. This
  replaces T3's deep copy at the same site and has the same identity rule
  (the store is the last use).
- A counted value stored into a region owner takes a reference, released
  at the region's death. The region needs a release list. That is new
  state on every region (arena chunks today have no finalizers), and the
  rewind must walk it.
- Returns, spawn arguments, channels and shared collections copy today
  (`velo_lang_cross_class_of`). A counted value crossing them is copied
  the same way, so counts never cross a scheduler, and owner-local
  non-atomic counts suffice. An atomic count measured 8x a plain store
  (5.1).

### 5.3 Cycles

Count only types that cannot reach themselves in the type graph (no field
path from `T` back to `T`). The census values split as follows. `str`,
words, `List[str]` and `List[float]` (145 rows) are acyclic. The other 8
list rows hold structs and need the type-graph test. The recursive sums (`Html`,
`Expr`, `Json`, `Stmt`, `Constraint`: 70 rows) can form a cycle only
through a mutation, but the type graph cannot tell, so they stay in
regions (or compaction). Struct rows need the type-graph test per type; a
grep-level classifier was too noisy to count them, and the slice's
predicate will.

### 5.4 Exit, fault and cancel edges

With owning slots only, a count changes at a container store, overwrite,
delete or clear, and at an owner's death (its elements are released). No
local holds a count, so the exit plan gains one arm, not one per local: a
REGION RELEASE at every region death the plan already orders (the pass
rewind, the per-call adopt, task end, the cancel edge's arena fini). It
lives in `exit_plan.c` next to the rewind entries both backends read. A
counted container's own death is a store of its owner.

### 5.5 The VM

`velo_lang_value_t` is a tagged union over per-kind pools. A counted
representation is a second pool family (malloc'd, counted) beside the
pools, chosen per site by the same plan fact, with `LL_*`-like ops that
mint or promote into it, plus COW and owner tests that know the new family.
That is the engine-drift risk the project's rules name: two ownership
models in the VM. The region-plus-compaction route adds per-container
pools, which is one model.

### 5.6 Where counting could win, and the selection rule

- **Admissions: none extra.** The 333 refusals are mostly destination
  shapes. A counted owner still needs a site that decides to count, which
  is the same destination question. On value shapes, promotion has the
  same last-use rule as T3. Counting admits the same 283 (upper bound)
  as B + R + L + M + P + N.
- **Churn: about equal.** Counted 2.8 MB / 0.42 s against compacted 3.0 MB
  / 0.50 s (5M ops, native, single-owner values).
- **It wins** where an element is shared by two long-lived owners, and
  where a churning container's element is borrowed past a pass: the two
  shapes 4.2 cannot compact. No census loop has the first; the second was
  not counted, since it needs the provenance fact to find it.
- **Selection rule (only if a shape ever clears the bar):** region for every pass-scoped
  and loop-local value (today's rule, unchanged). Counted only for the
  elements of a container that the plan marks as a churn candidate
  (delete, pop, overwrite or clear inside a rewinding loop) AND that
  compaction refuses (4.2), AND whose element type is acyclic (5.3). It
  would live in `escape_region.c` beside `velo_lang_store_long_lived_keep`,
  as a new keep (`VELO_LANG_KEEP_COUNTED`) read by both backends from
  `ll_keeps`.

### 5.7 The verdict per shape

The bar for admitting counting on a shape (DEC-1756-1): at least 2x less
peak memory or 25% less time than the best region alternative, measured
A/B on an idle box, on a type proven acyclic.

| shape | best region alternative | counted | margin | verdict |
|---|---|---|---|---|
| census loops (the 333) | destinations + T2 / evacuating T3 (sections 2-3) | the same admissions, plus promotion's copy | none | regions |
| churn, single owner (`churn_dict`, 5M ops) | compaction: 3.0 MB, 0.50 s | 2.8 MB, 0.42 s (atomic 3.0 MB, 0.41 s) | 1.07x memory, about 15% time (provisional, loaded box) | regions (below the bar) |
| churn of a recursive type (`Html`, `Expr`, `Json`) | compaction | not allowed (may cycle) | | regions |
| an element shared by two long-lived owners | one region for both, compacted together | wins if the owners churn apart | not measured: no corpus program | regions until a program shows it |
| an element borrowed past a pass from a churning container | no compaction (grows as today) | wins | not measured: the provenance fact (S6) will count them | revisit after S6 |

Regions win or tie everywhere measured. The recommendation is no
reference counting. The last two rows are the only places it could come
back, each behind a measurement on a real program.

## 6. Measurements

### 6.1 Method

Desktop (32 threads), load average 30-38 throughout (other lanes): every
TIME below is provisional. Peak RSS is the measure that decides. VM: the
lane's Debug `velo`. Native: `--emit-c` plus `tests/system/codegen_driver.c`,
`-O2` with `tools/codegen_parity.cflags`, linked against the lane's runtime
archives. Every run caged (`systemd-run --scope -p MemoryMax=4G -p
MemorySwapMax=0`, `timeout` outside), `/usr/bin/time` peak RSS. The VM's
and the native output agree on every fixture (the native driver prints
`main`'s `None` on an extra line). Each "after" is a STAND-IN, a rewrite in
today's language with exactly the region the slice would give. No compiler
was changed except the hand-edited C of the spikes.

### 6.2 Census shapes, today vs the slice's stand-in

| fixture (shape, census bucket) | today VM | today native | after VM | after native | stand-in |
|---|---|---|---|---|---|
| `m_loop_in_method`: 20k rows x 64 cells, the loops in a method (M1) | 98.3 MB 3.80 s | 65.5 MB 0.08 s | 14.1 MB 3.06 s | 4.9 MB 0.06 s | the method as a top-level task |
| `m_callee_html`: 200k `Element.text` calls in a loop (M2) | 78.9 MB 2.84 s | 71.3 MB 0.06 s | 46.6 MB 2.82 s | 24.7 MB 0.04 s | `add_text(mut kids, s)`, a slice-C destination |
| `p_parking_callee`: 300k appends in a parking task (P) | 79.9 MB 1.28 s | 83.9 MB 0.05 s | 32.7 MB 1.37 s | 14.8 MB 0.04 s | the same task without its park (a per-call region) |
| `r_factory`: 200k `out.append(dec_from_row(row))` (R) | 116.9 MB 1.48 s | 85.5 MB 0.05 s | 43.8 MB 0.98 s | 23.0 MB 0.02 s | the record built at the store (T2) |
| `b_named`: 200k `t = Tok(...); t.tags.append(..); out.append(t)` (B) | 94.9 MB 1.25 s | 57.3 MB 0.03 s | | 38.6 MB 0.04 s | hand T3 spike, forwarding table in scratch |
| the same, generated copier as is | | | | 76.2 MB 0.04 s | its table grows in the destination |

The stand-ins show the floor each slice reaches: what remains is the live
data. One control: `m_loop_in_method` with only its inner loop moved into
a task (still a method) is already 14.5 / 5.0 MB. The inner loop's
per-cell garbage is most of the waste, so a user can work around M1. The
census loops cannot, as they are library code.

### 6.3 A VM performance bug found on the way (to file)

A spawned task that returns a `List[str]` of n elements takes time
quadratic in n on the VM at the `await`: 100k in 8.2 s, 300k in 61-67 s.
The same task returning `len(out)` takes 0.39 s, and natively the whole
program takes 0.03 s. This is the await copy of the result (DEC-SP-10's
holder), not the loop. Repro: `$VELO_SCRATCH/outermut2/fx/p_spawn_100k.velo`
and `p_spawn_nosleep.velo`.

### 6.4 Churn and the representation microbench

Section 4's table and 4.1's compaction numbers. Counted spike
(`churn_dict` with each value a malloc'd counted `str`, released at
`pop`): 5M ops 2.8 MB / 0.42 s, atomic counts 3.0 MB / 0.41 s. The
microbench is 5.1's.

## 7. Slice plan (smallest sound first)

Each slice: one plan fact in `escape*.c` / `exit_plan.c`, read by both
backends (never restated in an emitter). Pins: codegen parity for every
newly rewinding shape, `tools/parity-asan.sh` on each, the VM under
`build-asan`, a `tests/rss/` pin with teeth on both arms (neuter the keep:
ASan fails; neuter the rewind: the cap fails), `--why-not-native`
unchanged over the corpus, and the census baseline lowered in the slice.

| slice | what | plan change | census (upper bound) | pins |
|---|---|---|---|---|
| S1 | methods get per-call regions (not through a protocol or sum dispatch) | `velo_lang_task_ll_region` admits a non-parking method; `emit_ll_call_wrapper` takes the receiver; the VM frame rule | 44 (about 25-30 after the tier rules) | `ll_method_loop.velo` (M1 fixture), a protocol-dispatched method that must still refuse |
| S2 | `self` and field paths as destinations (built, 7.2) | a field-path receiver in `velo_lang_store_dest_param`; the method receiver as a destination argument in `escape_call_lldest` (an `lldest` bit for `self`) | 102 (45 built) | `ll_receiver_dest.velo` (html `text`), `ll_field_path.velo`, a field path whose container is fresh (must refuse) |
| S3 | parking callees (built, 7.5) | a probe of the native parking call's result hand-off first, then a region per callee (child arena or destination) | 44 (58 built) | `ll_parking_callee.velo`; cancel mid-loop under ASan |
| S4 | nested owners | a per-level region marked and rewound with the enclosing pass; the plan names the level | 22 | `ll_nested_owner.velo`, a three-deep nest |
| S5 | value side: evacuating T3 (supersedes DEC-MM4-4's REACH rule), result destinations for factories, LL lists | `VELO_LANG_KEEP_COPY` with 3.2's share rule (only what the destination cannot outlive); a result destination on `velo_lld_` entries; a long-lived list pool natively | 65 | MM v4's B pins plus `ll_factory.velo`, `ll_list_of_lists.velo`, a REACH record sharing an outer list (identity kept), a nested loop whose kept value holds an outer-pass part (must copy it; ASan) |
| S6 | per-container compaction for churn | a churn-candidate fact plus the provenance class; per-container region natively, per-container pools on the VM | admits none; bounds churn | `ll_churn_dict.velo`, `ll_churn_ring.velo`, `ll_churn_queue.velo` (flat RSS at 10x the ops); each of 4.1's four sources (a kept element, a wrapped element, an aliased container, an enclosing iteration) refusing compaction |

MM v4 D (the size guard) stays as ruled, after S5. Counting has no
slice: a shape that clears DEC-1756-1's bar after S6 gets its own design.

### 7.1 to 7.13 The slices as built

Each slice's history (what was built, the pins, the measurements) is in
`docs/outer-mutation-rewind-history.md`, under the same numbers: 7.1 S1, 7.2
S2, 7.3 a call's result kept twice on the VM (#1795), 7.4 a field a method
replaces (#1798), 7.5 parking callees (S3), 7.6 a receiver a factory made
(#1854), 7.7 a confined method that parks (#2074), 7.8 a pass that calls a
frame borrower (#2080), 7.9 a free call's return class (#2006), 7.10 a field
reached through struct fields (#2070), 7.11 a parking callee's destination
(#2104), 7.12 the carry cap (#2121), 7.13 a frame borrower's own loop
(#2156). A reference to `7.N` of this design means that section there.

## 8. Decisions for the user (DEC-1756-n)

- **DEC-1756-1, the memory mechanism and the bar for counting.**
  - (a) **Regions only, no reference counting**: region plus per-container
    compaction (section 4). A shape may later be admitted to counting by
    its own DEC, only when it clears the bar: at least 2x less peak memory
    or 25% less time than the best region alternative, A/B on an idle box,
    on a type proven acyclic. Today no shape clears it (5.7). 4.2's shapes
    grow as today.
  - (b) A hybrid now: region or counted per allocation site, invisible to
    the user (section 5). It covers 4.2, but costs a second ownership model
    in the VM, a release list on every region and a count word on every
    counted record.
  - (c) (a) with a lower bar (for example 1.5x memory or 10% time), which
    single-owner churn would still not clear on memory.
  - Recommended: (a). Regions win or tie on every measured shape, and the
    census gains nothing from counting.
- **DEC-1756-2, slice order.**
  - (a) Destinations first: S1, S2, S3, S4, then S5, then S6.
  - (b) MM v4's order first: B (as S5), then D, then the destination
    slices.
  - Recommended: (a). The destination side is 215 of the 298 loops
    (measured lift), and its stand-ins cut peak RSS 1.7-13x (2.9-13x
    native).
- **DEC-1756-3, T3's form.**
  - (a) An evacuating copy: below-mark parts shared by a runtime test, the
    forwarding table in scratch. It supersedes DEC-MM4-4 (a)'s "no
    `CLS_REACH`", which admits at most 6 loops; this admits 22, plus R's 16.
  - (b) Keep DEC-MM4-4 (a) as ruled.
  - Recommended: (a).
- **DEC-1756-4, the compaction policy.**
  - (a) At a rewind point, compact when the region exceeds 2x its live
    size after the last compaction plus 64 KiB. Only a container the
    provenance fact proves exclusively owned is compacted.
  - (b) A 4x factor: about 3% less time, about 30% more memory measured.
  - (c) Compact only on a user hint (a decorator).
  - Recommended: (a). It is invisible, measured at +15% time on a pure
    churn loop at 5M operations (+44% at 1M), and 50x less peak memory at
    5M operations.
- **DEC-1756-5, if a shape ever clears DEC-1756-1's bar: the representation.**
  - (a) Owning slots only: a container header word, a count prefix on
    counted records, locals borrow.
  - (b) Per-representation compilation, as generics are.
  - (c) A prefix word on every object.
  - Recommended: (a). Measured at +0.15 ns a store, with no per-local
    edge obligations.
- **DEC-1756-6, release split.**
  - (a) 0.1.5: S1 and S2 (the largest groups, pure destination work, no new
    runtime). 0.1.6: S3, S4, S5. 0.1.7: S6. No counting (DEC-1756-1).
  - (b) 0.1.5: S1 only.
  - Recommended: (a), if S1's protocol-dispatch fence is accepted; else
    (b).
- **DEC-1756-7, where the design lives.**
  - (a) This companion doc, naming `docs/mm-v4-design.md` as its base,
    with a pointer from mm-v4's Current state.
  - (b) A new section of mm-v4.
  - Recommended: (a). mm-v4 is ruled and complete as a round, and this
    round has its own census, options and DECs (about 650 lines).

## 9. Method notes and scratch (outside the repo)

- The probe: `$VELO_SCRATCH/velo_outermut-probe_4EfE8A` (an `escape_refuse()` hook
  plus `escape_probe_describe` in `escape_region.c`; `VELO_LIFT_OM=<fnmatch
  list>` lifts categories). The scripts are
  `$VELO_SCRATCH/outermut2/scripts/` (`sweep.sh`, `parse.py`, `tab.py`,
  `gain.py`, `lifts.sh`), and each lift's rows are under
  `$VELO_SCRATCH/outermut2/probe/`.
- The fixtures are in `$VELO_SCRATCH/outermut2/fx/`, the measurements in
  `.../m/today/`, and the hand C spikes in `.../spike/` (`compact/` for
  compaction and counts, `t3/` for T3, `micro/owner.c`).
- The method-region spike (`$VELO_SCRATCH/velo_outermut-spikeM_63cPXr`)
  let `velo_lang_task_ll_region` answer `VELO_LANG_LL_CALL` for methods.
  The two-stage build then failed on `emit_ll_call_wrapper`'s assertion
  (`dap.velo`), which confirms S1 needs the wrapper change and not only the
  predicate.
- The S3 probe of the parking call's hand-off (7.5):
  `$VELO_SCRATCH/omut3/probe/` (`p1.velo` a returned list, `p2.velo` a keep
  through a `mut` parameter, `p3.velo` both plus a struct result, `p4.velo`
  a non-parking task called and spawned) with their emitted C, and the
  census rows and lifts under `$VELO_SCRATCH/omut3/census/`.
