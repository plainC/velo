<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Memory management v3 — two regions per task (gitea #1185)

## 0. Current state (lazy per-call regions, 2026-11-27)

MM v3 is the next step after scoped pools (`scoped-pools-design.md`, MM v1)
and MM v2 (gitea #675, §1 below). MM v1 and v2 give back a scope's memory
(a loop pass, a generator instance, a call) only when nothing it minted
outlives it. The loops that still grow store a value they made into a plain
container or struct that outlives the pass, so the whole pass is kept until
the task ends: 120-270 MB per million passes on the four shapes of §2.

MM v3 gives each task a LONG-LIVED region (LL) beside the per-pass scratch,
so a value that escapes goes to LL and scratch still rewinds. The region
decision is a fact of the shared escape plan, read by both backends and never restated in one. The user ruled "go" on 2026-11-13.

**Slices** (one commit each; each with parity, parity-asan, the VM under ASan, a `tests/rss/` pin with teeth and the census baseline lowered):

| slice | status | what |
|---|---|---|
| S1 | landed | this document |
| S2 | landed | the LL region per task; COPY-ON-STORE (copy-on-insert for keys) of a fresh `str`/`bytes`/value stored into an OUTER plain `Dict`/`Set`/`List`/struct field; an outer container grows in LL; the VM's COW treats LL values as owned. Acceptance: the four §2 shapes run flat, at most 10% time over today natively and 20% on the VM |
| S3 | landed | destination placement: where the plan knows the destination at the allocation site, allocate in LL directly (no copy) |
| S4 | landed | an overwritten `str` field (shape 4) is CARRIED across the rewind instead of kept in LL (option (c) below), when nothing else reaches the struct |
| W1 | landed | long-lived stores inside a CALLED task: a per-call region, adopted by the caller's arena at every exit of the call (§2.2) |
| W2 | landed | ... into a `mut` PARAMETER of a called task: the same per-call region (§2.2) |
| W3 | landed | a `str` stored into an INDEX of an outer plain `List` (`xs[i] = v`): S2's copy-on-store; the overwritten element stays behind (§2.2) |
| W4a | landed | a `str` ACCUMULATOR (`s = s + e`, set once before every loop, otherwise only appended to) appends in the long-lived region (§2.2) |
| #1223 (a) | landed | a loop that calls back into its own task: the call is walked as an ordinary callee frame (§2.3) |
| #1223 (b)+(c) | landed | recursive call groups whose argument classes widen: a fixpoint on a frame's parameter classes and on DEEP mode's return class (§2.3) |
| §2.4 | landed | a `return` / `fail` / `!` out of a loop's pass is no escape of that loop: no rewind runs on a frame-ending edge (§2.4) |
| §2.5 | landed | loops over a TLS session: a timed `tls` call binds its base operands, and an opaque `@extern` handle is no shared argument (§2.5) |
| §2.6 | landed | a File or Socket minted in a pass (a pool handle) is no escape: its record lives in the task's handle pool, which no rewind touches; `open` and `connect` copy their operands (§2.6) |
| #1231 | landed | `stdin()` / `stdout()` / `stderr()` answer one File per slot and task, so a pass reaching them mints no record and dups no descriptor (§2.6) |
| extern-arg | landed | the stdlib's and vsh's `@extern`s proved to keep no argument are `borrows=True` (each with its C proof beside it, every platform arm); a carried binding's refusal names the rule that refused the carry |
| #1300 | landed | an append onto a stored place (`b.s = b.s + e`, `xs[1] = xs[1] + e`, `d["k"] = d["k"] + e`) appends like an accumulator, in the long-lived region when the store is a long-lived one; a called task's region adoption leaves the caller's own open tail open (§2.2) |
| copy | landed | `.copy()` reads its receiver (a whitelist row) and answers a fresh value; neither copy runs user code, so an outer receiver whose type reaches a dunder is no `outer-receiver` escape (§2.2) |
| #1407 | landed | an arena and a string pool keep four open tails, most recently used first, so up to four accumulators appended to in turn each extend their own buffer; an append that outgrows its buffer closes the spent tail (§2.2) |
| #1373 | landed | `.deepcopy()` reads its receiver (a whitelist row) and answers a fresh value, so a pass that copies an outer value rewinds (§2.2) |
| #1232 | steps 1 and 2 landed | step 1: a generator's yield-free loop CARRIES a binding it rewrites every pass (a pass holding a `yield` is never eligible, so a carry never crosses one) (`tests/rss/gen_carry_loop.velo`: a million rewrites, 13 MB VM / 2.3 MB native, cage-killed at 32 MB before). Step 2: a generator INSTANCE scope (the whole `for` over a generator) carries a binding or `str` field it writes across its one rewind, where the instance ends: the loop table's `carries` serve the instance verdict too, and every rewind of it (the end, its own `break`, an outer `break` / `continue` leaving it) copies them, on the VM (emit_carried_rewind) and natively (sync and async, lower_scope_rewind); `return` / `fail` / `!` rewind no instance and owe no carry. An accumulator is carried only by an instance inside no loop of its task (one copy per activation: velofmt `render`) (`tests/rss/gen_instance_carry.velo`: 200k instances, 23 MB VM / 8 MB native, 266 MB VM before) |
| #1221 | this commit | a native per-call region opens at its first allocation: a call that keeps nothing long-lived pays a few stores, not the region's set-up and adoption (§2.2) |
| S5 | | borrowed regions R1 (`task_borrows_caller_frame` / `_memory` lifted into a shared plan fact) and R2 (the borrowed-region record: owner, borrower count, leak on give-up, free on settle), §3 |
| S6 | | R3: zero-copy awaited results (a child allocates its result into the parent's LL) |
| later | ask first | R4 per-request regions (#1164), R5 session regions (#566), survivors beyond `str` (§1 item 2; MM v4, gitea #1526: `mm-v4-design.md`), the predicate's residue (§1 item 3) |

**Where it lives.** The store shape and the task's region kind
(`velo_lang_task_ll_region`: a region root's, or a called task's per-call
region) are escape_region.c's; the exit plan lists the stores (`ll_stores`),
the values built straight in LL (`ll_placed`) and the carried fields (the loop
table's `carries`); the VM lowers them with `LL_COPY` / `LL_CONCAT` into a
never-rewound string pool, the C backend with a second task arena `velo__ll`
(`cgll.h`). What each slice admits, and its numbers: §2.1.

**Soundness is the bar.** A value left in scratch that escapes is a
use-after-free that parity cannot see. Every shape a slice admits runs
under `tools/parity-asan.sh` and the VM under `build-asan`.

**Non-goals.** No GC, no refcount on values, no boxing, no new user-visible
annotation (`@extern[borrows=True]` stays the one promise a user writes).

**Reading order.** §1: what MM v2 left; §2: the two-region design (S2-S4);
§3: borrowed regions (S5-S6); §4: the issue text.

## 1. Where MM v2 left off (2026-11-13)

MM v2 keeps the model MM v1 built. A task's pools (VM) or arena (native) are
freed when the task ends. A loop pass or a generator instance gives back what
it minted when one shared proof, `velo_lang_scope_value_escapes`
(`escape.c`), shows that nothing it minted outlives it. v2 adds no new memory
model. It makes that proof precise enough for the long-running loops that
servers and pipe tools are made of, and it fixes the growth paths that sat
outside the proof.

**Landed under #675** (NEWS has the measurements):

| issue | commit | what |
|---|---|---|
| #502 | `2adc048f` | a growing list body no longer leaves the old body behind in the arena |
| #418 | `1c1a8b5d` | `s = s + piece` appends into a shared buffer on both backends |
| #910 | `281cd867` | a fallible lazy pull is an instance rewind scope |
| #1083 | `8fa736a5` | a store into a `shared Dict` / `Set` copies, so it no longer keeps the pass |
| #1146 | `574d83be` | VM: a `for` header's own range is freed when the loop runs out |
| #968 | `2e14117d` | callees are walked with their arguments' classes; `@extern[borrows=True]`; sed runs flat |
| #1062 (1) | `b38b384e` | outer receivers, protocol satisfiers and covered recursion are walked; socket I/O and `bytes()` are whitelisted |
| #1062 (2) | `8cd8e627` | DEEP mode (the interior of a fresh value is followed); CARRIED `str`/`bytes` bindings; keep-alive HTTP runs flat (at 20k requests: VM 140 to 21 MB, native 235 to 3.5 MB) |
| #1160 | `348c8f76` | the CALL scope: a call gives back what it made when it returns (params OUTER, a word or str/bytes result, the str copied); 1M helper calls under a Dict-storing loop: VM 556 to 11 MB, native 454 to 1.7 MB |

**What remains, in order:**

1. **Two regions, destination-driven allocation (below).** This is the last
   large class. The corpus census (#1158, 1179 scopes: 513 rewind, 666
   refuse) puts it first: `outer-mutation` 243 and `outer-binding` 70 lead the
   refusals, followed by `outer-receiver` 99, `unknown-callee` 44 and
   `callee-cycle` 40. The shape: a pass that stores into a plain `Dict`, `List`, `Set` or
   struct that outlives it keeps the whole pass (`dict-set-store`,
   `outer-mutation`). The spike measured all four shapes on both backends.
   MM v3 (gitea #1185) is this item.
2. **Survivors beyond `str`/`bytes`.** Carrying generalises to any value with
   a deep copy, at one copy per pass. That is cheap for a small struct and
   expensive for a large one, so it wants a size bound, or the two-region
   design for the large ones.
3. **The predicate's residue.** Still refused:
   - an implicit dunder on an outer receiver (`outer-receiver`);
   - a call through a function value;
   - recursion whose classes widen;
   - an inner-Domain spawn with a `str` argument;
   - a pure string accumulator, which is not carried because its copy would
     grow every pass. A runtime size guard would admit the bounded ones.
4. **Smaller leaks.**
   - A loop left by `break` / `return` keeps its VM header range (#1146
     residue).
   - About 70 bytes per keep-alive request natively (#1062 residue, not yet
     located).
   - The handle pools: a File or Socket record (and a File's buffers) stays
     until the task ends (§2.6).

## 2. The two-region design

**The idea.** Each task gets a long-lived region (LL) beside its per-pass
scratch, which is today's pools / arena, marked and rewound per pass.

- The escape plan, extended from "may this rewind" to "which region", picks a
  region per allocation site.
- A value whose only escape is a store into an outer container is placed in
  LL.
- Container growth of an outer container always goes to LL. Natively that
  means `velo_cgdict_set(<LL>, ...)` and the list / set bodies.
- Everything else stays in scratch. Scratch then rewinds every pass even when
  the body stores into an outer plain container.

The region decision is a fact of the shared plan, as carried bindings are
(the exit plan's loop table). No backend restates it.

**Copy-on-store, the fallback.** Where the destination is unknown at the
allocation site (a value a callee returns, a value built several statements
before its store), the store itself copies the value into LL. Copy-on-insert
is the right grain for keyed containers: copy the key only when it is new,
since an existing key keeps its own copy. The spike implements exactly this
fallback for all four shapes, because it is the general case. Placing the
value at its allocation site is the optimisation the plan adds afterwards.

**Measured: the spike.** The spike was a throwaway patch; MM v3's
`tests/rss/` rows are its four programs.
- Each program runs 1M passes in one task.
- VM: a `STR_PIN` op copies the stored str into a never-rewound string pool,
  for a dict or set only when the key is absent, and the predicate admits
  those stores when `VELO_SPIKE_LL` is set.
- Native: the emitted C is rewritten so that the pass rewinds the arena,
  stores go through a second arena, and keys are copied on insert.

Every admitted shape is clean under ASan on both backends: the VM ran under
`build-asan`, the native programs against the instrumented libs.

| shape (1M passes) | today VM | today native | shared (#1083) VM / native | spike VM | spike native |
|---|---|---|---|---|---|
| 1. `Dict[str, int]` f-string keys, 1000 distinct | 119.4 MB, 1.75 s | 126.6 MB, 0.06 s | 11.7 MB, 1.90 s / 3.2 MB, 0.57 s | 11.2 MB, 2.01 s | 2.0 MB, 0.05 s |
| 2. `List[str]` append of a fresh str (1 in 1000 kept) | 189.2 MB, 2.60 s | 267.2 MB, 0.11 s | n/a | 10.8 MB, 2.95 s | 1.7 MB, 0.08 s |
| 3. `Set[str]` add, 1000 distinct | 119.6 MB, 1.69 s | 126.9 MB, 0.06 s | 11.4 MB, 1.55 s / 2.8 MB, 0.18 s | 11.3 MB, 2.06 s | 1.7 MB, 0.05 s |
| 4. fresh str into an outer struct's field (overwritten each pass) | 119.0 MB, 2.08 s | 126.4 MB, 0.05 s | n/a | 65.3 MB, 2.76 s | 32.6 MB, 0.05 s |

**What the numbers say.**
- **Shapes 1-3 run flat on both backends.** Natively the two-region store is
  as fast as today's (the arena copy of a new key is free next to the hash
  insert). It is 3-11x faster than the shared-collection route for the same
  memory, because it pays no trie commit.
- **The VM pays 15-20% time** for the copy, plus a lookup for a keyed store.
  The time is the VM's own per-op cost (the spike is an extra op). A fused
  store op would remove most of it.
- **Shape 4 is the design's hard case.** An overwritten field leaves its old
  value in LL, so LL grows by one value per pass (65 / 33 MB here, half of
  today's). LL needs reclamation for overwritten values. A carried-binding
  copy does not help, because a field may be aliased.
  - Option (a): LL values owned by their slot. Free the old value on
    overwrite when the plan proves the slot is the value's only reference,
    the same proof a carried binding gets. Refuse otherwise.
  - Option (b): a per-container LL region compacted when the container is
    rebuilt.
  - Option (c): leave shape 4 to carrying, extended to struct fields of a
    private outer struct.
- **The VM's COW path must know LL.** The VM privatises a FOREIGN value at a
  store (`COW_VALUE`), and in the spike a pinned str read as foreign: the
  first draft pinned before the COW copy, which then copied it back into
  scratch. That gave a wrong set size and a crash, both found by the spike.
  In the real design LL values are owned values for COW.
- **The VM set's growth must also go to LL.** A set whose index grew in
  scratch misbehaved in the first spike draft.

### 2.1 As built

**S2 as built.** The shape is escape_region.c's
`velo_lang_store_long_lived_shape`: `d[k] = v` into a `Dict` whose key and
value are words or `str`, `xs.append(v)` / `s.add(v)` into a `List` / `Set` of
words or `str`, `st.f = v` of a `str` field, each into a plain local of the
task that no loop or lambda binds and that is no parameter. The task must be
a REGION ROOT (`velo_lang_task_ll_region`: top level, no generic, no
generator, no `@export`, never called directly, its name spelled nowhere
else: a function value, an import list),
so its LL lives exactly as long as its arena: a called task's container is
made per call, and an LL copy would outlive the caller's rewinds. The exit
plan lists the qualifying stores inside a rewinding loop (`ll_stores`); the VM
copies a kept `str` with `LL_COPY` into a never-rewound string pool (its
containers own their growth) and treats that pool as owned for COW; natively
the task holds a second arena `velo__ll` and the store grows its container
there (`velo_cgdict_set_ll`, `velo_cgset_str_add_ll`,
`velo_cgstr_keep_slot`). Measured (1M passes, peak RSS / wall, VM then
native): shape 1 119.6 MB 1.64 s / 126.6 MB 0.06 s before, 11.2 MB 1.83 s /
2.0 MB 0.04 s after; shape 2 189.4 / 267.2 MB before, 11.4 MB 2.58 s / 1.7 MB
0.07 s after; shape 3 120.0 / 126.4 MB before, 11.1 MB 1.82 s / 1.7 MB 0.04 s
after; shape 4 (S4's) 119.9 / 126.6 MB before, 65.1 / 32.7 MB after. The
census: 634 refused loops before, 594 after. Not yet: `bytes`, a value with
an interior (a struct or a list stored into a container), a List index
store (W3), an augmented store, a store inside a called task (W1, W2).

**S3 as built.** A long-lived store's own value operand that is a fresh
`str` concatenation (`a + b`, an f-string; not an append-shaped `s + x`) is
built in LL: the exit plan lists it (`ll_placed`,
`velo_lang_exit_plan_value_placed`), the VM compiles its final fold as
`LL_CONCAT` (a concatenation minted in the long-lived pool) and the C
backend passes `velo__ll` to the outermost `velo_cgstr_concat`; the store
then copies nothing. Its operands stay in scratch, since the concatenation
copies their bytes. A Dict key and a Set element keep copy-on-insert: a
present key keeps its own copy, which only the store can know. A value bound
to a name first and stored later (shape 2) is not placed, since the binding
may be stored on few passes and placing it would grow LL every pass.
Measured (3M passes, best-of-5 user time, VM then native, on a loaded box):
a struct field 0.62 / 0.16 s before, 0.55 / 0.11 s after; a `Dict[str, str]`
value 0.90 / 0.27 s before, 0.75 / 0.26 s after; a `List[str]` append 0.52 /
0.13 s before, 0.51 / 0.12 s after. Peak RSS is unchanged: the copy that S3
removes was scratch, rewound every pass.

**S4 as built.** Option (c): a `str` field stored in a rewinding pass is
CARRIED, as #1062 carries a `str` binding, when its struct is a plain local
of the task from before the scope (`escape_root_local`) and every use of
the struct's name is a field access or a write of the binding: no second
name, no method call, no argument, so nothing else can hold a field's old
value. A field the pass only appends to (`st.f = st.f + x`) is not carried
(its copy would grow every pass) and stays a long-lived store. The walk
(escape_carry.c) lists the field in the loop's `carries` with its ATTR
(`velo_lang_scope_carry_t.field`); a read of it is FRESH and OUTER both, so
every sink of the read is judged (a long-lived append copies it, a placed
concatenation copies its bytes, an outer binding carries it). The exit plan
leaves a carried field's stores out of `ll_stores`. The VM carries it
through a temporary (LOAD, GET_FIELD, STORE, SCOPE_CARRY before the rewind;
SET_FIELD after); the C backend carries `(st)->field` with
`velo_cgstr_carry_out` / `_in`. Measured, 1M passes of shape 4: 65.1 /
32.7 MB before (VM / native), 10.9 / 1.7 MB after. The copy's cost, a 4 KB
field rewritten 200k times: VM 0.70 s against 0.43 s for the same work
without the field (about 1.3 us a pass), natively 0.22 s against 0.23 s;
before S4 the same program kept 800 MB in LL.

**Not (d), an in-place overwrite.** Writing the new bytes into the field's
old buffer when they fit (a recorded capacity, a fresh doubled buffer when
they do not) was spiked natively against (c) (Release, best-of-3 user time;
peak RSS 1.7 MB on every native row of both):

| shape | VM (c) | native (c) | native (d) |
|---|---|---|---|
| short f-string, 1M / 3M passes | 0.17 / 0.53 s | 0.04 / 0.12 s | 0.03 / 0.11 s |
| 4 KB field, 1M / 3M | 0.28 / 0.82 s | 1.22 / 3.51 s | 1.16 / 3.35 s |
| length 0-4000 B, 1M / 3M | 2.45 / 7.31 s | 2.68 / 7.76 s | 2.63 / 7.66 s |
| only grows to 10 KB, 1M / 3M | 5.80 / 17.66 s | 6.52 / 21.53 s | 6.59 / 19.95 s |

(d) saves at most 7% native time and no memory: building the new value
dominates every row, and (c) costs only one more copy and a malloc a pass.
It also needs a stronger proof than (c): an overwrite changes the old bytes
under anyone still holding them (`x = st.line` before the store, an
f-string hole mid-concatenation, a container value that is the field's
buffer), which is a silent change to an immutable `str`, so no read of the
field may be live across a store. (c) leaves every old value intact until
the rewind, and the VM would need a capacity scheme in its string pool too.

### 2.2 W1, W2: long-lived stores inside a called task

**The shape.** A task that is CALLED (no region root) fills a plain local
made before its loop, in its own body (`out = []; for ...: out.append(..)`,
and the same task's Dict / Set / field stores). Before W1 its loop refused:
S2's region lives as long as the task's arena, and a called task's arena is
its caller's, so an S2 copy would outlive the caller's rewinds.

**A per-call region, adopted at exit.** `velo_lang_task_ll_region` answers
`VELO_LANG_LL_CALL` for a top-level, non-generic, non-generator task that is
no region root, no `@export` / `@module_task`, not `main`, and that cannot
park on either backend. The walk then admits its long-lived stores as S2
does, and the exit plan marks them `ll_per_call`.
- Natively the task's body is a static `velo_llb_<name>` function taking
  `velo__ll`; the function of the task's own name is a wrapper that brings
  the region up (`velo_arena_borrow_spare`: no allocation; a chunk the
  region needs comes from the caller arena's empty spares before a fresh
  one, and fresh ones start at 1 KB and double), calls the body and ADOPTS
  the region (`velo_arena_adopt`: its chunks are spliced in after the
  arena's current chunk and the last one becomes current). One adoption
  site covers every way the body returns: a `return`, the fall-off end,
  `fail`, a propagated `!`, a latched fault's bail. A region that allocated
  nothing leaves the arena where it was.
- The old current chunk's room is not stranded: the arena remembers it as
  the chunk BEHIND (`velo_arena_t.behind`), where an allocation that misses
  the current chunk goes next; a region fills the chunk behind its lender
  as it was at the borrow (one set during the call, by a nested call's
  adoption, can lie past the call's own pass mark).
  What lands behind the current chunk is never freed early: only a rewind
  to a mark at or before that chunk frees it, and every such mark was taken
  before the adoption that moved past it. A rewind to a mark taken since
  keeps it (a leak bounded by that chunk's room). Without it a caller loop
  that never rewinds stranded a chunk's room per call (89 MB for 20k calls
  of a three-pass helper, 12 MB with it), and taking every spare chunk up
  front made the callee malloc a chunk per call, which `sed` over 200k
  lines turned into quadratic time.
- A rewind to a mark past the chunk behind keeps it, for regions only
  (`behind_for_regions`): what a region keeps outlives the call anyway,
  while the caller's own pass garbage there would outlive every pass. When
  every rewind forgot it, a call made from a loop that rewinds after an
  earlier adoption took a fresh region chunk, then the caller a fresh chunk,
  stranding most of each: `xml.parse` of an 11 MB catalog peaked at 683 MB
  natively instead of 264 MB (gitea #1790).
- Position is then no longer allocation order, so a carry across a rewind
  (`velo_cgstr_carry_out`) asks the header and the bytes of a `str` one by
  one: a large str's bytes can fill a fresh chunk past the mark while its
  header lands behind, before it (gitea #1222).
- On the VM a frame of such a chunk (`ll_per_call`) keeps into a per-call
  string pool (`ll_frame_pool`), its mark taken at its first long-lived
  store; when the frame leaves (its return, a cancel's unwind) those
  strings are appended to the task's string pool
  (`velo_lang_string_pool_adopt`), so they count as minted at the return.
  The VM's containers own their growth, so only strings move.
- A CALL scope (#1160) ADOPTS BEFORE its rewind (the VM's `LL_ADOPT`, the
  C backend's lower_call_rewind): its proof says nothing the call made
  outlives it but the copied result, and the region is part of what the
  call made, so the rewind frees it too. A `str` result that lives in the
  region is then in the rewound range and is carried like any other.

**Why the position is sound.** Adopted memory sits at the arena's current
position when the call returns, so it is exactly as old as anything the call
allocated last. A caller mark taken before the call frees it; one taken
after keeps it; no caller mark is taken during the call. The caller's own
walk already judges what the call returns or stores outward (#968's callee
walk with argument classes): a pass that keeps the result past its rewind
refuses, or keeps it through its own long-lived store, which copies it.
Recursion and nested helpers need nothing more: each activation has its
own region and adopts it at its own exit, inside the outer activation's
pass. A fault in the VM ends the task, whose run frees the per-call pool.

**W2: a `mut` parameter receiver.** In a task with a per-call region the
store shape also admits a receiver that is a `mut` parameter no loop or
lambda of the body rebinds (`velo_lang_store_long_lived_shape`'s
`param_receiver`: the exit plan passes it only for `VELO_LANG_LL_CALL`,
the walk re-asks without it for a region root). The value and the growth go to the call's region as
in W1; nothing else changes in either backend. Sound by the same position
argument: the region joins the caller's arena at the call's exit, and the
caller's walk descends into the call with the parameter as its argument's
class, where a callee frame never admits a long-lived store, so a caller
pass around the call whose argument it did not make itself refuses
(`outer-mutation` / `dict-set-store`); a pass that made the argument frees
it together with the region. A region root's parameter is refused
conservatively; it is outside W2's scope.
Measured (peak RSS / user time, VM then native): a helper keeping 1 in 1000
of 1M passes in its caller's list (`tests/rss/ll_param_list.velo`), 135 MB /
1.3 s and 142 MB / 0.03 s before, 11 MB / 1.3 s and 1.9 MB / 0.03 s after;
a one-pass helper adding to its caller's `Set`, called 3M times, 337 MB /
9.0 s and 376 MB / 0.12 s before, 11 MB / 9.3 s and 1.8 MB / 0.14 s after.
Census: refused 532 -> 524.

**W3: a `str` stored into a List index.** `xs[i] = v` into an outer plain
`List[str]` (a plain local, or a `mut` parameter in a per-call region) is
a long-lived store: the value is copied into the region (the VM's
`LL_COPY`, natively `velo_cgstr_keep_slot`), or built there when it is a
fresh concatenation (S3). An index store never grows the list, so only the
element moves; the element it overwrites stays where it was, kept until
the region goes (the same residue as shape 4 before S4). Only a `str`
element: a word element was already admitted (DEC-SP-6), and a nested
container or struct element stays refused. A ring of the 100 most recent
of 1M rows, one written every 1000 passes (`tests/rss/ll_index_ring.velo`):
135 MB / 1.4 s and 142 MB / 0.02 s before, 11 MB / 1.5 s and 1.9 MB /
0.04 s after (VM / native). Census: refused 524 -> 521 (among them
`modules/tail`'s per-line loop).

**W4a: a `str` accumulator.** `s = s + e` (and `s += e`, which the checker
rewrites to it) whose target is an ACCUMULATOR of the task, a `str` name of
the body (no parameter) set exactly once outside every loop and lambda and
otherwise only appended to, is a long-lived store: every `+` of the append's
spine is placed (`ll_placed`), so the append builds on the accumulator's
buffer in the region (natively `velo_cgstr_append(velo__ll, ...)`, on the VM
`APPEND_STR` with arg 1 into the long-lived pool). The append extends the
buffer in place while it ends at the region's open tail and doubles it
otherwise, so the region keeps the accumulator plus the buffers it outgrew
(geometric, at most about twice its size, unless a tail close forces a copy:
below) and, natively, a 16-byte header
per append. The one-set rule is what keeps that bounded: a reset (`s = ""`,
`s = t`) anywhere in the task would strand every old buffer until the task
ends, so such a name stays a carried buffer or refuses (`outer-binding`).
Reads of the accumulator in the pass see a long-lived value (an alias, a
callee, a store into an outer container). A str handed to C or across a
spawn must keep the byte past its end, so the long-lived region's open tail
is closed then like the scratch one: natively the region is LINKED into the
task arena's tail chain (`velo_arena_tail_link`, a per-call region from
its first allocation until its adoption), and `velo_cgstr_cstr` and a
spawn's close reach it; on the VM the scratch pool links the long-lived
pools (`velo_lang_string_pool_t.tail_peer`) for `velo_lang_string_cstr`,
and `SPAWN` closes all three. A tail query takes only its own arena's tail
and `velo_arena_tail_at`); `velo_cgstr_cstr` closes only the tail ending
the value it hands out (`velo_arena_tail_close_at`). An accumulator's append
(`velo_cgstr_append_ll`) uses its open tail only when the arena it hands
values out through links `velo__ll`, and otherwise copies exactly. A body
that borrows its caller's frame natively (a parking callee with a written
struct borrow) allocates in the caller's arena, whose chain would not link
it, but no such body has a long-lived region: it is reached by a sync call,
so it is no region root, and it parks, so it has no per-call region. The
hidden spawn refuses that pairing loudly (`lower_native_async_spawn_call`).
Residue: a spawn closes every tail, so a
loop that spawns every pass re-copies its accumulator each pass (as the
scratch append always has); a VM dunder's sub-VM (`__str__`) starts its
own chain, so a dunder handing a long-lived str to C that keeps it is not
covered.
1M passes appending 1 in 1000 in a region root plus a called task's 200k
passes (`tests/rss/ll_accumulator.velo`): 157 MB / 2.1 s and 167 MB /
0.05 s before, 11 MB / 2.2 s and 1.9 MB / 0.06 s after (VM / native).
Census: refused 521 -> 485, `outer-binding` 64 -> 26. Not covered: a
`bytes` accumulator, an accumulator that is also cut or reset (carried, as
before), and a loop that returns the accumulator's value (`return`).

**Appends onto a place (gitea #1300).** The parser's append stamp
(`velo_ast_stamp_str_append`) takes any target the leftmost operand spells
the same way: a name, a field chain (`b.s`, `b.inner.s`) and a subscript by
a name or a literal (`xs[1]`, `d["k"]`, `xs[i].s`). The stamp stays a hint:
an append writes only past the value's end, into its arena's open tail, so
it is sound for any operands (an alias or an older value keeps its bytes).
Where the store is a long-lived one (a field of a root local or `mut`
parameter, a `List[str]` element, a `Dict` value), the exit plan places
every `+` of the spine (`ll_placed`), as for an accumulator, so the append
builds on the value's buffer in the region; before, the top `+` was placed
as a fresh concatenation, a full copy kept per pass. A called task's
region adoption (`velo_arena_adopt`, `velo_lang_string_pool_adopt`) closes
only the region's open tail now: the caller's own tail stays open (a rewind
that reclaims its buffer still closes it), so an append run in the caller
goes on across a call. json's `JsonWriter` appends to `self.out` around
`_escape_str`, whose accumulator adopts a region every call: that closed
the writer's tail, and each append then copied the whole text. 60k
appends of 9 B to a field, 100k to a `mut` parameter's field, 60k to a
list element and `json.serialize` of a 20k-row document
(`tests/rss/field_append.velo`): each arm alone over 1 GB before on both
backends, 53 MB / 32 MB peak after (VM / native). Residue: a subscript by
an expression (`xs[i % 2]`) is no append.

**Several open tails (gitea #1407).** With one open tail per arena, two
appends interleaved in one loop (`a = a + x; b = b + y`, locals or fields)
stole it from each other and each copied, quadratic. An arena
(`velo_arena_t.tails`) and a VM string pool (`velo_lang_string_pool_t.tails`)
now keep `VELO_CONFIG_APPEND_TAILS` (4) open tails, one per buffer, most
recently used first, the open ones a prefix of the array. A take moves its
tail to the front; opening one fills the first closed slot or evicts the
last (least recently used); an append that outgrows its buffer closes that
buffer's spent tail first, so a spent tail never holds a slot a live
accumulator needs. A close (`velo_arena_tail_close`, a spawn's) closes
every tail; a C hand-off (`_close_at`, `velo_lang_string_cstr`) closes the
one ending the value; a rewind closes the tails over the bytes or strings
it frees; an adoption closes the adopted region's tails only. A fifth
accumulator evicts one each pass and copies, as before. Two accumulators
of 540 KB, four, a short loop of five and three appended twice a pass
(`tests/rss/interleaved_appends.velo`): over 1 GB before on both backends,
37 MB / 26 MB peak together after (VM / native). A take that hits a slot
other than the front costs a few ns more (a measured 0.9 ns per take with
one accumulator, 3 ns with two to four, against 0.7 ns before, on a loaded
box).

**`.deepcopy()` in a pass (gitea #1373).** A copy of a value from before the
loop refused the pass as a shared argument (the builtin was not on the
whitelist), so every pass's copy was kept: 3000 copies of a 20k-element list
held 480 MB on both backends. `deepcopy` is a reading builtin now and its
result is FRESH (REACH unless its type is a leaf: the copy shares its
conduits, handles and immutable leaves with the original), so the copy can grow and be read in
the pass, and the pass rewinds (`tests/rss/deepcopy_loop.velo`: 14 MB VM,
3 MB native). Residue, measured for #1373: a pass that does not rewind for
another reason keeps every value it mints, and a VM spawn argument copied
early (#1369's copy point, when a later argument can run code) is such a
value: `spawn child(xs, push1(ys, 1))` in a loop whose `push1` grows the
caller's `ys` through a `mut` parameter (outer-mutation) keeps a 160 KB copy
per pass on the VM (3000 passes 482 MB, 20000 passes 3.1 GB), while native
copies straight into the child's region and stays at 3 MB. Since MM v4 slice
C1 (a helper's `mut` parameter store keeps into the region the caller's pass
names) that pass rewinds and the VM's copy dies with it: 16 MB VM, 3 MB
native (`tests/rss/spawn_copy_mut_call.velo`).

**`.copy()`, and copies of dunder-bearing values.** The shallow copy is a
reading builtin too: its result is FRESH, plus REACH when its type is no
leaf and the receiver reaches outer storage (the copy shares the receiver's
members). Neither copy runs user code (a dict or set copy re-appends each
entry with its cached hash, a struct copies its slots and runs no
invariant), so their whitelist rows carry `BI_NO_USER_CODE` and skip the
implicit-dunder check on their receiver: a copy of an outer value whose
type reaches a struct with a dunder no longer refuses as `outer-receiver`
(`tests/lang_cases/escape/copy.velo`, codegen case 104). Residue: every
builtin without that flag, `len` and `append` included, still treats the
shared elements of such a copy as an outer receiver. The escape case of a
`.deepcopy()` of a local `List` or `Set` of a struct pins the verdict; its
native run is pinned by codegen case `deepcopy_local_struct_containers`.

**Not yet.** A task that can park (natively it runs as a task of its own,
whose frame no wrapper can bracket), a method (no top-level task), a
region root's parameter. A field the pass only appends to (`st.f = st.f +
x`) is placed in the region every pass, as in a region root (§2.1, S4).

**Measured** (peak RSS / user time, VM then native, Debug VM, a loaded box):
one call whose loop runs 1M passes and keeps 1 in 1000 (`tests/rss/
ll_call_list.velo`): 190 MB / 2.2 s and 266 MB / 0.06 s before, 11 MB /
2.2 s and 1.7 MB / 0.07 s after. A helper called 2000 times from a
rewinding loop was already flat (11 MB / 2 MB) and stays so. The hot-call
row, a helper whose one-pass loop keeps one f-string, called 3M times:
VM 10.2-10.6 s before, 10.8-11.1 s after (+5%); native 0.15-0.16 s before,
0.19-0.20 s after (about 15 ns a call: the pass's own mark and rewind,
which the loop did not have before, about half of it, the borrow and
adoption the rest). A loop with more than one pass amortises both.
Since then the pass's mark and rewind cost nothing when the pass allocates
nothing (the rewind's fast path), and the region opens at its first
allocation (#1221): `velo_arena_borrow_spare` only records the lender and
its chunk behind, and the first allocation sizes the region and links it
into the lender's tail chain, so a call that keeps nothing never joins the
chain and its adoption is one test. Release, 200M calls of a helper whose
one pass keeps a value once in 1000 calls: 3.3 to 2.4 ns a call (without
any region and mark, 1.4 ns), interleaved A/B on a loaded box.

### 2.3 #1223: recursive call groups

**What refused.** `callee-cycle` (37 loops of the tree) had two causes in
the walk (escape_callee.c `escape_walk_callee`):
1. **A call back into the loop's own task.** The task whose loop is judged
   was on the walk's path from the start, so any recursive call from inside
   its loop was a CYCLE, and `cycle_covered` knows only callee frames
   (`c->active`), never the root. All 37 were this: a recursive printer or
   walker whose loop over children calls itself (`ast.velo`'s
   `type_to_source`, `expr_to_source`), a recursive-descent parser, vsh's
   arithmetic and test evaluators, `nqueens`.
2. **A cycle whose argument classes widen.** A recursive call that hands
   the callee a value made in the callee (`probe(s + f"{n}", n - 1)`) is
   not covered by the classes the open frame was entered with (parameters
   OUTER), so the coinductive argument does not apply.

**(a) The root task is not on the path** (landed). A call from the loop
back into its own task is walked as an ordinary CALLEE FRAME (scope false,
its parameters entered with the call's argument classes) and pushed on
`c->active`; a deeper recursive call is then covered by that frame as for
any callee (`cycle_covered`'s induction: the deepest activation is safe, so
is each above it). Nothing about the loop's own pass changes: the nested
activation's allocations happen inside the pass and are judged like any
callee's, by what it returns or stores outward through its parameters. A
callee frame never admits a long-lived store (`escape_store_long_lived`
needs the root frame), so a nested activation that appends to the list its
caller handed it (a `mut` parameter the root's own pass may keep into,
W2) refuses `outer-mutation`: at run time that append would go to the
nested call's per-call region, adopted INSIDE the outer pass and freed by
its rewind. A recursive task is never a region root (every call of a root
is a spawn), so the loop's task has a per-call region or none. Both
backends keep a loop's mark per activation (the VM's per-frame slot table,
`scope_mark.h`; a C local natively), so a loop re-entered by its own
recursion nests its marks like any callee's. A CALL scope's root (#1160)
stays on the path, entered with OUTER arguments, as before.
In DEEP mode the RESULT of a call (a self call included) is classed by
`returns_cls`, not by the walked frame. It entered the callee's parameters
OUTER, so a task handing back its own parameter answered OUTER where the
call site passed a FRESH value: `keep = ident(t)` with `t` made in the pass
was admitted, a use-after-free on both backends that a loop calling a
helper already reached, and that (a) would have opened to every recursive
printer returning its argument. The parameters are now entered MIXED|REACH,
which covers any argument (pins: `esc_returned_param_binds_outer`,
`esc_self_call_returns_param`, `scope_rewind_self_call_returns_param`,
whose `str` twin is carried instead).
Measured (peak RSS / user time, VM then native): a task whose own 1M-pass
loop makes a temporary per pass and recurses on two of them
(`tests/rss/self_call_loop.velo`), 190 MB / 5.0 s and 267 MB / 0.12 s
before, 11 MB / 5.1 s and 1.9 MB / 0.13 s after; the escape walk's cost is
unchanged on the largest files (`vsh.velo` 3.0 s, `gen.velo` 1.5 s for
`--why-not-rewind`). Census: refused 485 -> 466, `callee-cycle` 37 -> 0
(the other 18 now stop at their next rule: `outer-mutation`, `extern-arg`,
`outer-binding`, `mints-handle`, `return`, `propagate`).

**(b) A fixpoint on a frame's parameter classes** (landed). When a cycle
call is not covered, the open frame records the join of the classes the
call needs (`active_t.want`, `cycle_widen`) instead of refusing; when that
frame's walk ends with a widened want, `callee_body` walks it again with
the joined classes, until no call widens it (monotone over a finite bit
lattice: at most bits x parameters + 1 rounds; past `ESCAPE_CYCLE_ROUNDS`,
8, the call is refused `callee-cycle`). A refusal found in any round
stands. Mutual recursion is the same: the frame the cycle re-enters is
wherever it is on the active path. A CALL scope's root is walked once
(`want` NULL), so a recursion widening it still refuses.

**(c) DEEP mode's `returns_cls`** (landed) answered MIXED for a task whose
answer was being computed (a recursion). It is now solved from the bottom:
a query into a task being computed reads its approximation so far (none
at first), and the group is iterated chaotically: every answer that grows
starts a new epoch (`ret_gen`), and a task re-joins its `return`s until a
round adds no bit anywhere. A task that read an answer still being computed
further out on the stack (the test is the computation's nesting depth, not
its memo slot) is left STALE: reused within the epoch (its reader then
stale too), joined again from where it was after it. Answers only grow, so
the epochs are bounded by the memo's bits times its slots, and the joins
polynomially in it; they are charged to a budget of their own (the answer
is everything once it runs out), so the callee walk keeps its budget.
Recomputing a stale answer on every query was exponential in the group's
size (`esc_ok_precedence_parser` pins a 12-level parser).
A recursive builder (`Node(make(d - 1), make(d - 1))`) is then deep-fresh,
so a pass may edit the tree it built.

Measured (peak RSS / user time, VM then native): a loop that builds a
15-node binary tree per pass and walks it recursively, 200k passes
(`tests/rss/cycle_widen_trees.velo`), 104 MB / 8.2 s and 48 MB / 0.03 s
before, 11 MB / 8.0 s and 1.9 MB / 0.04 s after; either (b) or (c) alone
admits it. Census: unchanged (466): after (a) no loop of the tree stopped
at `callee-cycle` first; these are the shapes (b) and (c) reach in
programs (the binary-trees benchmark's loop).

**Soundness.** (a) is the existing callee discipline applied to one more
frame; the induction in `cycle_covered` is unchanged, and the call's result
class comes from `returns_cls`, whose MIXED|REACH parameters keep the call
site's freshness. (b) is the standard
greatest-solution argument: the final round's classes cover every call in
the group, so the induction holds for that round's walk, and a refusal in
any round is kept (never retracted). The escape walk stays the single
source; the exit plan and both backends read only its verdict, so nothing
is restated per backend.

**What it does not do.** A generator or generic recursion stays refused
(no callee frame). (b)'s rounds count against the walk budget (`budget`
rule when it runs out).

**Pins** (`tests/lang_cases/codegen/78_recursive_loops.velo`, each with
parity, parity-asan and the VM under ASan; `test_lang_escape` rows): a
tree printer and a weight walk over a recursive sum, a recursive-descent
parser over a token list, mutual recursion through the loop's task, a
fault four activations deep, a recursive task appending to the list
its caller handed it (refused; every kept value read back), and one
returning its parameter into a binding that outlives the pass (refused for
a `List`, carried for a `str`); for (b) and (c), a tree built and walked
per pass, a str-building recursion entered with an outer value, freshness
moving one parameter per level (within the cap, and past it: refused), a
recursion handing C its argument (admitted in the first round, refused in
the second), and a chain a recursive builder made, edited in the pass. Teeth: the
root back on the path moves the census and the RSS pin back; a self call
trusted without a walk admits the appending task, whose kept values are
then a parity-asan use-after-poison; without (b) the widening rows refuse,
without (c) the edited chain does, without both the tree pin dies at its
cap; accepting (b)'s first round admits the capped and the C-handing rows.

### 2.4 `return`, `fail` and `!` as exit edges

**What refused.** The `return`, `fail` and `propagate` rules refused a loop
whose pass can leave the task carrying a value it made: a find-first loop
returning its hit, a parser failing with an error naming the input, a `!`
on every read. 62 loops (48 MATTERS), among them `b64decode`, the model
loaders, `argparse.parse`, `sed`'s `_delimited` and `httpclient`'s
`_parse_head`. Such a loop kept every pass until the task ended (1M passes
before a `return` of the last one: 136 MB on the VM, 142 MB natively).

**The rule.** In an ITERATION scope, a `return`, `fail` or `!` of a value
made in the pass is no escape. The rules stay for the CALL scope (#1160:
its rewind runs at a normal exit, so a returned value must be a word or a
carried `str`) and for the INSTANCE scope (a lazy pull, whose `GEN_FREE`
runs on the frame-ending edge).

**Why it is sound.** No backend rewinds a loop on these edges. The exit plan
owes a `return` / `fail` / `!` its `GEN_FREE`s, defers, errdefers and joins,
never a `REWIND` (exit_plan.h; scoped-pools-design.md §2.2 item 3): the
pass's mark is the activation's own (a C local, a persisted field of a
parking task, the VM frame's slot), and the edge ends the activation. So the
value sits past a mark that nothing rewinds to again, and only an enclosing
scope (the caller's pass, a CALL scope, the task) can free it. Each of those
already judges the value where it lands: the caller's walk classes the
call's result (`returns_cls` in DEEP mode, the error value of a `match` on
it included), a CALL scope keeps its own `return` rule, and a per-call
region (W1) is adopted at every exit, the error exits included. A value
from an EARLIER pass reaches the edge only through a name or a store that
outlives the pass, and those are judged where they happen (`outer-binding`,
the store rules). `fail` and `!` leave the task: the language has no `try`,
and a lambda is an expression (a minted closure, `mints-handle`).

**Plan fact.** "A frame-ending edge rewinds no loop" is the exit plan's,
named by one predicate in exit_plan.h, `velo_lang_exit_rewinds_loops(kind)`
(`break` and `continue` only). The plan's frame-ending arm refuses to build
a plan if the predicate ever answers true for its kind (it owes no `REWIND`
by construction), and the escape walk reads the same predicate.
`test_lang_exit_plan`'s `ep_frame_edges_rewind_nothing` pins a rewinding
loop left by all three edges: no `rewind` on them, one on its `continue`,
cross-checked against what both backends emit.

**Measured** (peak RSS / user time, VM then native): three loops of 1M
passes, one returning, one failing with the last pass's value and one
propagating a `!` out of its last pass (`tests/rss/exit_edge_loop.velo`):
370 MB / 5.4 s and 408 MB / 0.07 s before, 11 MB / 5.7 s and 2.0 MB /
0.08 s after. Census: refused
466 -> 421 (`return`, `fail`, `propagate` 13 + 35 + 14 -> 0; 17 loops stop
at their next rule: `outer-mutation` 12, `outer-binding` 4,
`unknown-callee` 1).

**Pins.** A codegen-parity case (each with parity, parity-asan and the VM
under ASan) where each value leaves a loop after hundreds of rewound passes
and the caller allocates before reading it (a premature rewind then shows
in plain parity too): a `List`, a `str` from a nested loop, a struct, a
`fail` with an error holding a list, a `!` out of the pass, a parking loop
returning out of a Domain, a per-call region failing and returning, and a
defer reading the pass at the edge. `test_lang_escape`: the three rows read
`none`; a CALL scope's list result keeps `return`, an INSTANCE scope's
`fail` keeps `fail`. Teeth: the rule back
moves the census and the RSS pin.

### 2.5 Loops over a TLS session

**What refused.** The TLS server and client loops (`http.velo`'s
`read_request_tls`, `write_response_tls`, `_handle_conn_tls`,
`_write_all_tls`; `httpclient.velo`'s `_read_response` and `_write_all`;
`websocket.velo`'s `_write_all_tls` and `ws_recv_tls`: 14 MATTERS loops) stopped at
`unknown-callee`, and their untimed twins at `shared-arg`:
1. A TIMED call (`read_tls(c, n, timeout=t)`, `write_tls[_bytes]`,
   `handshake_tls`) is a call of its `@native` declaration with one
   `timeout=` keyword past the signature, which the checker admits on its
   own (`check_tls_timed_call`). The walk bound the call against the
   signature, failed, and answered `unknown-callee`.
2. The session `c: TlsConn` is an OUTER mutable by-reference value handed to
   a callee, DEC-SP-9's shared-argument hazard.

**The rules.** (1) A timed call binds its base operands; how many, per park
kind, is one predicate, `velo_nat_park_timed_operands` (native.h), read by
the checker, the C gate (`tls_park_bind_ok`) and the walk. The keyword is an
int. (2) An opaque `@extern` handle (`velo_lang_type_is_extern_handle`) is
immutable to the walk, as a File, Socket or Chan is: velo never reads its
pointee, so nothing a callee stores there reaches a velo value again. A
fresh ARGUMENT a C function might keep is the `extern-arg` rule's, unchanged
(a `@native` is trusted, a plain `@extern` refuses unless `borrows=True`).

**The runtime keeps no velo buffer.** Every `SSL_CTX` is made by
`velo_tls_server_ctx_new` / `velo_tls_client_ctx_new` (the cache only takes
references), both set `SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER`: on `WANT_WRITE`
OpenSSL keeps the encrypted record in its own buffer and the caller's
pointer only for the same-buffer test that mode turns off, so a timed
give-up or a TERMINATE while parked leaves no velo pointer behind. A read
lands in a buffer per attempt (natively the caller's arena, on the VM a
`malloc` freed on every path). Windows builds the same OpenSSL file.

**Measured** (peak RSS / user time, VM then native): a client writing 200k
lines through a timed write-all loop to a server counting them through a
timed read loop (`tests/rss/tls_write_loop.velo`, ctest
`scoped_pools_rss_tls` in a TLS build; `tools/rss_pin.sh`'s `rss-args`
header hands it the fixture certificate): 87 MB / 1.8 s and 154 MB / 0.35 s
before, 17 MB / 1.8 s and 11 MB / 0.34 s after. Census: refused 421 -> 413
(`unknown-callee` 48 -> 37, `shared-arg` 8 -> 3; 5 TLS loops rewind, and
`httpbench`'s `tls_conn`, `cuda.launch` and an `sqlite3` loop with them; the
other TLS loops stop at `outer-binding` / `outer-mutation`, their buffers).

**Pins.** `tls_rewind_loops` (tests/lang_cases/codegen/80_tls_rewind.velo:
timed reads and writes over a loopback session, parity, parity-asan and the
VM under ASan), `test_lang_escape` rows (a timed and an untimed loop, an
outer extern handle with word arguments, the dotted spelling with a timed
`handshake_tls`: `none`; with a fresh `str` beside the handle:
`extern-arg`), the RSS pin. Teeth: with escape.c reverted the timed row
answers `unknown-callee` and both RSS arms die at the cap; the handle rule
alone reverted, the handle rows answer `shared-arg`.

### 2.6 Pool handles: Files and Sockets minted in a pass

**What refused.** DEC-SP-5 (a) refused a scope that mints a file, socket,
channel or closure (`mints-handle`, 38 loops, 19 MATTERS): a server's accept
loop, a tool opening each file it names, vsh's loops reaching `stdout()` or
`stderr()` on an error path. 5000 accepted connections with 20 KB of garbage
each kept about 100 MB on both backends.

**Why it is sound.** A File or a Socket (a POOL HANDLE) is a record calloc'd
into the task's handle pool by the same runtime calls on both backends
(`velo_lang_file_new`, `velo_lang_socket_new`). No scope mark covers the
handle pools (scope_mark.h; natively a rewind touches only `velo__arena` and
the future pool), the record's buffers are malloc'd, its path and address
are copies, and only the task's teardown frees it; a spawn MOVES it to the
child's pool. So a rewind frees nothing a pool handle points at, and nothing
it frees is reached through one. DEC-SP-5's option (c): admit the scope and
leave the handle pools alone, so no close moves (option (a)'s footprint,
without its decline; the user ruled (c) on 2026-11-14). A channel and a
closure still refuse: a closure's record lives in the arena a rewind
reclaims.

**The rule.** One predicate, `t_pool_handle` (escape.c), at three sinks: a
File or Socket mint is no `mints-handle`; a File or Socket argument to any
builtin is no `retaining-builtin` (`read`, `close`, `pipe_writer`,
`set_stdin` keep nothing of the scope); a fresh one moved into a spawn is no
`spawn-shares` (a coroutine `@extern` spawn still refuses). `open` and
`connect` join the read-only builtins: both copy the path or host into a C
buffer before they mint (`velo_cg_open` and native_io.c's open;
`velo_lang_socket_connect_begin` keeps its own copy). A builtin call's result
stays `CLS_MIXED`, so an `IoError` sharing the path is judged where it lands.

**What it does not bound.** Each record (about 130 bytes, plus a File's read
or write buffer) stays until the task ends: a loop that opens a file every
pass still grows by one record a pass. A loop that moves each Socket into a
spawn is flat, since the child frees it. `stdin()`, `stdout()` and
`stderr()` answer the task's one File per slot (gitea #1231,
`velo_lang_file_slot`: re-minted after a close or once the slot holds
another stream, the pool keeping a reference to the one it bound; a stdin()
File past its end of input reads its descriptor again, into a fresh buffer
once it has handed out bytes, since a native `read()` result points into
the old one), so a pass reaching them mints nothing:
1M passes of `write(stdout(), f"...")` peak at 11 MB on the VM and 2 MB
natively, where a record per call held 143 MB and 134 MB (298 MB and
305 MB before the pass rewound). A slot bound to a descriptor was dup'ed at
every call; it is dup'ed once per slot change. A File replaced by a `set_*`
keeps its dup until the task ends (a caller may still hold it), so a
long-lived task that redirects per command (the vsh repl) holds one
descriptor per redirect; the pool's reference keeps a replaced stream open
until the task's next call of that slot.

**Measured** (peak RSS / user time, VM then native): the accept loop of
`tests/rss/accept_spawn_loop.velo`, 5000 connections: about 99 MB / 0.3 s and
88 MB / 0.1 s before, 11 MB / 0.3 s and 2.5 MB / 0.1 s after. Census:
refused 413 -> 390 (`mints-handle` 38 -> 2; 23 loops rewind, 11 of them
MATTERS, among them vsh's `_read`, `_kill`, `_unset` and `_wait`,
`classifier_serve`'s two servers and `httpbench`'s TLS server; 13 stop at
their next rule, `http.velo`'s serve loops at `outer-receiver`).

**Pins.** `scope_rewind_pool_handles` (tests/lang_cases/codegen/
81_pool_handles.velo: a pass opening, reading and closing a file from a path
it made, a dial with a host it made, an accept loop spawning a handler per
Socket; parity, parity-asan and the VM under ASan), `test_lang_escape` rows
(a File mint, `open` with a fresh path, `pipe` / `pipe_writer`, a Socket
moved into a spawn, `connect` with a fresh host: `none`; a fresh `str` to an
unlisted builtin beside a Socket: `retaining-builtin`; a channel and a
closure: `mints-handle`), the RSS pin. Teeth: with escape.c reverted the rows
answer `mints-handle` and the RSS pin's arms exceed the cap.

## 3. Multiple regions per task, and borrowed regions

The user asked: "could a task have multiple regions, and one or some of them
be borrowed?" Yes. Most of the pieces already exist, each with its own name.
This section names them as one model and says what a general version would
cost.

**1. The regions a task holds.**
- **Its own long-lived region (LL):** the arena (native) or the pools (VM),
  freed when the task ends. With the two-region design above, outer
  containers grow here.
- **Scratch regions, nested LIFO:**
  - one per loop pass (the ITERATION scope);
  - one per generator instance;
  - one per call (#1160's CALL scope).
  Each is a mark into the same arena, rewound at its scope's end. A scratch
  region is a stack discipline over one allocator, not a second allocator.
- **Borrowed regions, zero or more:** owned by another task. The borrower
  allocates into one and never frees it; the owner frees it when the owner
  ends.

**2. The soundness rule.** Everything the borrower allocates in a borrowed
region must be dead, or owned by the owner's live data, by the time the
owner frees the region. In practice: the owner outlives every allocation the
borrower makes.
- **Proved by structured concurrency:**
  - a caller parked in an `await` on the callee it spawned (the hidden
    sync-call-to-async spawn): the caller cannot resume, let alone end,
    before the callee returns;
  - a nursery / `with Domain()` whose join cannot complete before its
    children.
- **Not proved:**
  - a detached spawn;
  - a child whose future escapes the scope that spawned it;
  - a task handed a region through a channel;
  - any child of a scope left by the deadline give-up (point 4).
- **A shared plan fact.** Like call_rewinds, it is computed once and read
  by both backends: for each spawn site, "the child may borrow the
  spawner's region R". It extends escape.c's walk: the child's allocations
  that outlive the child must die before R's owner frees R.
  - Today's `task_borrows_caller_frame` / `task_borrows_caller_memory`
    (codegen_borrow.c) are native-only versions of this fact. The VM
    reaches the same effect through its copy at the await. Lifting them
    into the plan is step one.

**3. Threads.** The bump allocator has no locks, so two tasks must never
allocate into one region at the same time.
- **(a) Stay on the owner's scheduler.** This is what the chan-pool borrow,
  (d) / DEC-68-30, does today.
  - Cost: none on the allocation path.
  - Price: the borrower cannot be stolen or run under `--cores N` on
    another core. That serialises a fan-out that would otherwise go
    parallel.
- **(b) Carve a chunk.** At spawn the borrower takes a chunk of its own
  out of the owner's region (one atomic or locked take on the owner's
  chunk list) and bump-allocates into that chunk, lock-free.
  - Each chunk is freed with the owner, so no cross-task free is needed.
  - Cost: one chunk per borrower, which wastes the chunk's unused tail
    (bounded by the chunk size; the arena's chunks are 4-64 KiB), plus the
    take.
  - It keeps work stealing.
  - Complexity: the owner's mark/rewind must skip carved chunks (a rewind
    must not hand a carved chunk back while its borrower lives). In
    practice a borrowed region's owner does not rewind across the
    borrow's lifetime: the scope that proved point 2 is the bracket.
- **Recommendation.** (a) for the first slice, since it already exists for
  channels. (b) once a measured fan-out needs stealing.

**4. Early teardown.** The shutdown-deadline give-up
(`velo_engine_set_shutdown_deadline_ms`) may end an owner while a borrower
is still running. The owner must then leak the region rather than free it.
- This generalises (d)'s fix:
  - the borrower holds a keepalive on the owner's frame
    (`velo__frame_keepalive`);
  - the owner learns of the give-up through the report
    `task_borrows_caller_memory` arms (`velo__frame_leak`, folded into
    `velo__joined`).
- In the general model:
  - every borrowed region carries a borrower count;
  - the give-up edge leaks any region whose count is nonzero (the
    existing "bounded shutdown, not bounded cleanup" rule);
  - a settle that proves no borrower can run again frees it (the
    `velo_task_settle_register` exception).
- One rule for every region kind, read from the plan.

**5. Existing mechanisms as instances.**

| mechanism | region kind | owner | borrower |
|---|---|---|---|
| (d) chan-pool borrow, DEC-68-30 | borrowed (the owner's channel pool) | spawning task | spawned children |
| frame borrow (`task_borrows_caller_frame`) | borrowed (caller's arena + pools) | caller | hidden-spawn callee |
| #566 stateful module entry | borrowed state region, in/out per call | the host / session | each entry call |
| #1160 CALL scope | scratch, LIFO | the task | one call |
| per-iteration rewind, generator instance | scratch, LIFO | the task | one pass / instance |
| carried bindings | survivor copied out of scratch into the enclosing region | the task | the next pass |
| #675 "scheduler hands a ready region to a task" | borrowed, scheduler-owned pool of regions | the scheduler | the task it dispatches |

**6. What it buys.**
- **Zero-copy results across tasks.** A child builds its result directly
  in the parent's region. This is destination-driven allocation (the
  two-region design) across a task boundary. Today the VM copies a child's
  result at the await, and natively a by-ref result crosses COPIED. Both
  copies disappear when the plan proves the parent outlives the child,
  which an awaited child always does.
- **Per-request regions (#1164).** A server's handler task borrows a
  region the accept loop hands out and returns at the response. One rewind
  per request, with no escape proof inside the handler beyond "nothing
  outlives the request".
- **Sessions (#566).** The session's state region is owned by the host and
  borrowed by each entry call. State survives between calls without the
  copy-in/copy-out the design round settled for.

**7. VM side, parity, risks.**
- **VM.**
  - The pools are per task; a borrowed region is a second pool set the
    frame allocates into. That needs an allocation-target pointer per
    frame, set at the spawn.
  - The VM's COW_VALUE treats a value in another task's pools as FOREIGN
    and copies it at a store. A borrowed region must count as OWNED for
    COW, or every store copies. The two-region spike hit the same trap
    with LL values.
  - Parity is unaffected (memory is not observable). Both backends must
    take the same plan verdict, as for rewinds.
- **Risks.**
  - A wrong "owner outlives" is a use-after-free on both backends, and
    parity cannot see it. Every admitted shape needs parity-asan and the
    VM under ASan, as the rewinds do.
  - The give-up edge is the subtle one (point 4). Its pins are the
    existing teardown tests (`test_parked_task_teardown.c`), extended per
    region kind.
  - Option (a) silently pins work to one core. The plan must say so in
    `--why-pinned` (placement.c already reports pins).

**8. Slice plan** (§0 maps it onto MM v3's slices).
- **R1.** Lift `task_borrows_caller_frame` / `_memory` from codegen into a
  shared plan fact (no behaviour change; the VM reads it and ignores it).
  Pins: the existing borrow tests.
- **R2.** The borrowed-region record: an owner, a borrower count, and the
  give-up leak, generalised from (d). Unit pins on the teardown paths.
- **R3.** Zero-copy awaited results. The child allocates its result into
  the awaiting parent's region (option (a): the child stays on the
  parent's scheduler). Measure the copy saved on spawn_await_str_loop.
- **R4.** Per-request regions for the HTTP serve loop (#1164), on R2.
- **R5.** #566's session region on the same record.
- **R6 (later).** Carved chunks (option (b)) when a fan-out needs
  stealing.

R1-R2 do not depend on the two-region change. R3 needs LL (the parent's
long-lived region is the destination).

## 4. The MM v3 issue text (gitea #1185)

**Title:** Memory management v3: two regions per task (destination-driven
allocation), survivors, and the predicate's residue

**Body:**

MM v2 (#675) made a long-running loop's per-pass garbage die with the pass
when nothing the pass minted outlives it. Keep-alive HTTP connections, pipe
tools and shared-collection stores run flat on both backends. The loops that
still grow are the ones that store a value they made into a plain container
or struct that outlives the pass. Every pass is then kept until the task
ends: 120-270 MB per million passes, measured on four shapes in the MM v2
design note.

Goals, in order:
1. **Two regions per task.** A long-lived region beside the per-pass
   scratch. The escape plan picks the region per allocation site; container
   growth of an outer container goes long-lived; copy-on-store (copy-on-insert
   for keys) is the fallback where the destination is not known. The region
   decision is a shared plan fact, never restated per backend.
   - Acceptance: the four MM v2 spike shapes (a plain `Dict[str, int]`, a
     `List[str]` append, a `Set[str]` add, a struct str field) run flat on
     both backends, with no more than 10% time over today natively and 20% on
     the VM.
   - Every admitted shape gets parity-asan and a VM run under ASan.
2. **Reclaim overwritten long-lived values** (shape 4): free on overwrite
   where the plan proves sole ownership, else refuse.
3. **Survivors beyond `str`/`bytes`.** Carry a small struct or list across
   the rewind (a deep copy per pass) under a size bound, and add a runtime
   guard for a carried string that grows (today a pure accumulator is never
   carried).
4. **The predicate's residue**: an implicit dunder on an outer receiver,
   function-value calls, widening recursion, an inner-Domain spawn of a
   `str`, a `break`/`return` loop's VM header range, about 70 B per
   keep-alive request natively.

Non-goals: no GC, no refcount on values, no boxing, no new user-visible
annotations (`@extern[borrows=True]` stays the one promise a user writes).
Pins: one bounded-RSS row per shape in `tests/rss/`, on both arms, each with
teeth.
