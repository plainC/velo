<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# A struct a parking callee mutates crosses by BORROW (design round, gitea #967)

## Current state (2026-11-06): DEC-967-1..7 ruled (a); S1-S4, #991, #988 landed

**The problem.** In a program with a pipe, `term.put` parks, so `tui.draw_screen`
and `tui.draw` are parking callees, and their `mut` struct argument was refused
at the sync-call-to-async edge: the RW-borrow tier admitted only a DIRECT
scalar/enum/str field write, and `draw_screen` calls a `mut self` method and
appends to a List field. The whole program fell back to the VM.

**The finding (§2, §3).** With the fence deleted, 26 of the 31 corpus programs
the rule declined, and 10 of the 15 probes, give parity and are ASan-clean.
The real hazards are three: **H1** a value shared with the borrow escapes
through the COPIED result; **H2** a COPIED argument shares a value with the
borrow (stale, or stored past its per-argument region); **H3** what the child
adopts, mints or opens lives in the CHILD's pools and dies with it.

**Ruled 2026-11-06 (§7): every recommendation.** The proof is the
escape-and-resource proof (DEC-967-1), the child works in the caller's
"borrow frame" (DEC-967-2), H1 is a type-level overlap (DEC-967-3), container
arguments are S2 (DEC-967-4), tui's API stays (DEC-967-5), COPY stays
preferred for a read-only copyable parameter (DEC-967-6), with borrow-always
planned as S4 (below).

**S1 as built (§8, §8.1).** `param_rw_borrow_ok` replaces the write whitelist:
a struct parameter borrows unless a handle field of it moves into a further
spawn or its result type may share a value with it (H1, a type-level reach
overlap; the old direct-write walk is a fast path that skips H1/H2).
`copied_arg_aliases_borrow` declines a copied argument that may share a value
with a written borrow (H2). `task_borrows_caller_frame` hands the child the
caller's arena and region / Chan / File / Socket pools (H3); a copied
argument's region joins them only when the copy can hold a str, bytes or
tuple; the caller's Domain join keeps a Chan pool a borrower may have minted
into; a give-up on either side leaks the frame (`velo__frame_leak`), and the
borrower keeps the frame's owner alive with `velo_task_keepalive` (DEC-967-7
ruled (a)). 25 pins graduated; the cases are in `50_borrow_frame.velo`.

**S2 as built (§9).** A List/Set/Dict ARGUMENT borrows in the same frame
when written through, or when read beside a written borrow
(`container_param_cross_mode`, gate and emitter); 6 more pins graduate and
H2 now guards only the classes that still copy (sum/protocol, tuple, Array,
function value).

**Slices (§6).** S1-S4 landed. S4 (§13): every struct parameter of a parking
callee borrows (no per-call deep copy) unless H1 holds; every borrower,
read-only included, keeps the memory's owner alive and reports a give-up to
it, and an owner that gave up leaks its argument regions too. #991 made H1
flow-precise (§11); the #988 census (§12) finds `tui` and `model` newly
native under a pipe.
#1387 made the reach of a protocol its program's satisfiers (§8), so an
`http.Response` result no longer overlaps every receiver.

**#967 item 2** (`term.events` in vsh_top) does not reproduce on 78a1d243: a
driver calling `vsh_top.top` (with and without a pipe), `spawn
term.events(ch)` under a pipe, and `vsh.velo` itself emit with no decline.

**Why its own doc:** `crossing-table-design.md` records cell-sized widenings;
this changes the PROOF behind E3's `RW_DIRECT` plus an emitter mechanism,
with its own DECs. That doc's #454 census rows 5 and 6 point here.

---

## 1. Census

**Corpus** (master 78a1d243, `velo --emit-c --why-not-native`, each run
caged at 2 GiB): 276 programs (examples, apps-velo, modules, tests/system)
plus 7,129 lang cases extracted by `tools/decline_census.py extract-cases`,
7,405 in all. `src/velo/lang/stdlib/*.velo` has no `main`. Its parking tasks
with a `mut` struct parameter were listed with `--facts` instead (below).

| rule (decline site) | lines | programs | where |
|---|---|---|---|
| struct argument "beyond field reads" (`codegen_classify_call.c:332`) | 32 | 27 | all lang-case decline pins |
| receiver twin "method uses self beyond field reads" (`:262`) | 7 | 4 | all lang-case decline pins |
| adjacent: List/Set/Dict argument "beyond reads" (`:418`; its 3 Array and 1 sum/protocol lines not counted) | 16 | 14 | all lang-case decline pins (S2) |

**Zero hits in examples, apps-velo, modules.** That is not because no program
needs this. `term.put` parks only under the pipe latch
(`cg->native_has_pipe`). Without a pipe, `draw_screen` is a plain C function
(tui_top.velo lowers natively). vsh_top avoids `tui.draw` and writes
`term.put(tui.redraw(f, level))` itself. The census cannot see a
pipe-dependent decline in a library: `p11_tui` (any program with a `pipe()`
that calls `tui.draw`) reproduces #967's decline exactly.

**Stdlib.** Of the 96 stdlib tasks and methods with a `mut` parameter on
their signature's first line (a `mut` on a continuation line was not
grepped), those that park: `tui.draw_screen` (parks through `term.put`), `tui.draw` (through
`draw_screen`), and `http.serve_resource` (spawned, never sync-called). The
two tui tasks are the whole stdlib exposure.

**The 31 programs (27 + 4), grouped by what the callee does with the
struct,** and what each did with the fence deleted (`tools/parity.sh`, then
`tools/parity-asan.sh` on every parity pass):

| group | n | programs (lang case `native_sync_call_…` unless named) | fence-lifted |
|---|---|---|---|
| A. returns it, or a reference into it (result, returned closure, a by-ref field in the result) | 7 | `struct_arg_returns_declines`, `struct_arg_forward_returns_declines`, `struct_arg_forward_parks_escape_declines`, `method_forward_arg_returned_declines`, `struct_field_captured_declines`, `loop_var_outlives_receiver`, `struct_handle_returned_argument_declines` | **5 DIVERGE** (the 2 others never observe the alias) |
| B. forwards it `mut` to a sync callee that writes it (scalar, nested element, a `mut self` method) | 12 | `struct_arg_forward_writes_declines`, `_forward_chain_writes_`, `_forward_mut_param_`, `struct_arg_field_else_after_break_sibling_`, `_if_arm_sibling_`, `_nested_for_sibling_`, `_range_len_bound_sibling_`, `_sibling_use_`, `_sibling_use_struct_elem_`, `_index_write_`, `_index_alias_write_`, `method_on_tracked_receiver_mut_self_declines` | parity + ASan clean |
| C. mutates a container field (append, forwarded `mut List` sort, an alias local of a by-ref field) | 4 | `struct_arg_field_append_declines`, `struct_arg_field_forwarded_mut_sort_declines`, `native_http_serve_handler_byref_field_writes_declines`, `receiver_nested_byref_read_declines` | parity + ASan clean |
| D. reads only, in a shape the read-only walk cannot prove (by-ref field bound to a local, stored in a local list, kwarg forward, comprehension, spawn kwarg, a further spawn of `self`) | 7 | `struct_arg_field_alias_declines`, `_field_loopvar_stored_`, `_forward_kwarg_`, `_field_nested_comprehension_`, `_forward_stores_`, `domain_callee_struct_arg_kwarg_spawn_declines`, `native_async_method_mut_self_further_spawn_declines` | parity + ASan clean |
| E. writes a Chan field | 1 | `chan_field_assign_after_join_declines` | parity + ASan clean (the Chan is used only inside the callee; p13 is the escaping twin) |

No program in the corpus stores the struct somewhere long-lived. Storing it
into another borrowed struct was probed (p8) and agrees.

## 2. Why the rule is what it is

- **#292 (f42d645f)** introduced the receiver BORROW for a direct
  scalar/enum/str field write, on the argument a Socket/File borrow already
  rests on: the caller is blocked on the hidden child for the whole call, so
  a write through the same pointer is the VM's in-place write. It kept
  everything else out on purpose (`node_uses_receiver_beyond_rw`'s doc).
  Each read-only carve-out had been reasoned for a DEEP COPY at the far end
  only. Admitting them under a borrow "would need each proof re-derived for
  'and the far end may also WRITE through it'".
- **#329 (2b066f6f)** MEASURED the first real hazard. An unconditional BORROW of
  a List argument made `append` grow the caller's list into the hidden
  child's arena, freed at the child's terminate (heap-use-after-free under
  parity-asan). Container arguments were admitted by COPY, read-only only.
- **#454 S1 (362fcbab)** removed that hazard for the whole child. The hidden
  spawn stores `velo__borrow_arena`, and the child aliases `velo__arena` to
  the caller's (`task_borrow_arena_needed`). Every allocation lands where a
  sync call's would. Sound because the caller is blocked and the child is
  pinned to the caller's scheduler (#407).
- **#454 S2 (181a1cbd)** extended the RW tier to every struct parameter and
  added the aliasing rule (`decl_has_rw_borrow`: one written borrow makes
  every struct parameter borrow; `copied_arg_reaches_struct` declines a
  copied sum/protocol/container that may reach a struct). Rows 5 (container
  mutation) and 6 (by-ref field write) of the #454 census were left NEXT,
  "the borrow arena removes #329's measured hazard; needs a container-RW
  proof + ASan pins".

**Which hazards are real, per group** (measured, §3):

| hazard | real? | evidence |
|---|---|---|
| the caller's frame or the struct's storage moves during the park | no | a struct value is a `struct T *` into an arena; an async caller's locals live in its heap task struct |
| a write through the borrow is lost or seen stale | no (the borrow is the VM's semantics) | groups B, C, E; probes p1-p6, p8-p11 |
| a container the child grows lands in memory freed with the child | no since #454 S1 | p2 (200 + 50 appends across parks), p3, p4, p6 ASan-clean |
| H1 a reference into the borrow escapes through the RESULT (copied at E4) | **yes** | group A: 5 divergences; p7 (`7 99 1` vs `99 99 1`) |
| H2 a COPIED argument aliases a container the callee writes through the borrow | **yes** | p15 (`0 2` vs `2 2`) |
| H3 a value from a CHILD-OWNED pool is stored through the borrow | **yes** | p14 await result, p16 received element: heap-use-after-free; p13 `Chan()` in a field: native hangs (the VM prints 7) |
| a write through a Socket/File handle field (`s.f = open(...)!`) | not reachable | that statement does not lower natively at all today (the generic statement catch-all, `codegen_gate_stmt.c:1051`, independent of the borrow; probe p12); H3 covers it once it does |

## 3. The probes

Each probe parks (`time.sleep(1ms)`) in the callee. Run with `tools/parity.sh` and
`tools/parity-asan.sh` in a copy where `struct_param_tier` returns
`CG_SPT_BORROW_RW` whenever the read-only tier fails (one-line change; every
run caged).

| probe | shape | fence-lifted |
|---|---|---|
| p1 | `mut self` method writing scalar + str fields | parity, ASan clean |
| p2 | `g.lines.append(...)` 250 times across parks, two calls | parity, ASan clean |
| p3 | `o.inner = Inner([...], ...)`, `o.hist = [...]` (by-ref field replaced) | parity, ASan clean |
| p4 | `o.inner.n = ...`, `o.inner.xs.append(...)` (nested) | parity, ASan clean |
| p5 | tui's shape: `draw(t)` forwards `t.screen` to a parking `draw_screen` that calls a `mut self` method and appends | parity, ASan clean |
| p6 | forwards `mut b` to a SYNC callee that appends and sets a Dict key; `b.xs[0] = …`; `pop()` | parity, ASan clean |
| p7 | appends, then `return b` | **DIVERGE** (H1) |
| p8 | stores borrowed `it` into borrowed `r.items`, then writes `it` | parity, ASan clean |
| p9 | a local lambda captures the borrow, called in the callee | parity, ASan clean |
| p10 | `two(b, b)`, one parameter appends, the other reads | parity, ASan clean |
| p11 | `tui.draw` three frames on a `test_terminal` in a pipe program | parity, ASan clean |
| p12 | `s.f = open(path, "w")!` in the callee (a handle field) | declines at emit (§2), not a borrow question |
| p13 | `h.ch = Chan(4)`, caller sends/receives on it | **native hangs** (H3, the Chan pool); the same program without the park agrees |
| p14 | `r = await h` of a `List[int]`, then `b.xs = r` | parity, **ASan heap-use-after-free** (H3, the region pool) |
| p15 | `two(b, b.xs)`: append through `b`, `len(q)` | **DIVERGE** (H2) |
| p16 | `b.rows.append(recv(ch))` of a `List[int]` element | parity, **ASan heap-use-after-free** (H3) |

## 4. Options

### (a) Widen the RW whitelist one shape at a time

Teach `node_uses_receiver_beyond_rw` method calls on the parameter (asking
the method's `mut self` or FX1's `mutates` fact), `append`/`pop`/index-set/
Dict-set on a field, nested field writes, and a `mut` forward.

- **Admits:** groups B and C, piece by piece. Group D (read-only shapes the RO
  walk cannot prove) stays declined unless each carve-out is copied over.
- **Costs:** a growing walker that restates, per shape, a write proof that is
  not needed (the probes show every write shape agrees). FX1's `mutates`
  fact is the checker's `mut` flag (`fact_mutates` reads `PARAM.flag`), so it
  adds no information the walker lacks.
- **Risk:** it misses H1-H3 just as the current tier does once a shape
  reaches them. A container field write is exactly where H3 starts: append
  an awaited value. Each new shape would need its own H3 reasoning.

### (b) A different crossing mode

- **Copy-in / copy-out** (deep copy into the child, write every field back at
  the end): breaks aliasing (p8 and p10 shapes diverge, and any outside
  alias of `s._out` sees a stale list), and copies the whole `Screen`,
  `_prev` Buffer included, every frame. Rejected.
- **Pin the caller's storage for the call:** nothing moves (§2), so there is
  nothing to pin. The hazards are about lifetimes of what the CHILD makes
  (H3) and about copying edges (H1, H2), not the struct's address.

### (c) No compiler change: restructure tui

Make the parking step take only bytes: `term.put(t.render(frame))` (a sync
`mut self` method returning the diff) or `tui.draw` returning `str`. Any task
that both mutates a struct parameter and parks keeps declining, so `draw`
can't keep its signature. The caller must do the `term.put` itself, as
vsh_top already does.

- **Admits:** tui programs only.
- **Costs:** a tui API change (two calls per frame, or a new name), and a
  user's own `mut` struct + park still declines.
- **Risk:** none to the compiler. It leaves the general gap open.

### (d) Recommended: the borrow is the VM's semantics; prove only what breaks it

The insight from §3: under a BORROW the child works on the caller's own
object, exactly as the VM's shared reference does. A write needs no proof.
The native run departs from the VM in exactly three ways:

1. **H1: a COPYING edge back to the caller.** The result (E4, ok and error
   halves) is copied. The callee is refused when its RESULT TYPE may alias
   the borrowed parameter: a by-ref type reachable from the result type is
   also reachable from the parameter's type, or the result reaches a
   function type (a closure may capture it). The parameter's own type is
   the root of its reach, so `return b` overlaps even for an all-scalar
   struct. For S1 this is type-level, the
   same walk for both sides (`ctype` reach over struct fields, container
   elements and keys, sum variants; a protocol reaches every struct of the
   program that satisfies it). `draw_screen` returns `None`: no overlap.
   Spawns and channel sends inside the child copy on BOTH backends, so they are not escapes.
2. **H2: a COPIED argument at the same edge.** Generalise
   `copied_arg_reaches_struct` to the same overlap test: beside an RW borrow,
   a copied by-ref argument whose type overlaps the borrowed parameter's
   reach declines (p15). (S2 then turns such an argument into a borrow
   instead.) The MEMORY half is not this test's: a deep-copied argument
   lives in a per-argument region the child destroys at terminate
   (`param_needs_arg_region`), and a value read out of it (a str element of
   a copied `List[str]`, which shares nothing in the reach) can be stored
   through the borrow. S1 therefore makes it part of H3: a frame borrower
   hands its argument regions to the caller's pool (review finding: a
   `List[str]` element stored through the borrow was a heap-use-after-free
   under parity-asan, master included).
3. **H3: the borrow frame.** Extend #454 S1 from the arena to every per-task
   owner the child would otherwise hold: the region pool (await / select /
   recv adoption), the Chan pool, the File and Socket pools, and the TLS
   sessions the socket pool carries. Not the future pool: a future is
   never stored through a borrow (the FUTURE row refuses every member
   cell), and the child joins its own. The rule is "the child allocates,
   adopts and opens exactly where a sync call from the caller would". It is
   sound on #454 S1's argument (caller blocked, child pinned to the caller's
   scheduler, so no two tasks touch one pool at once). Conditions:
   - the CALLER must own each pool the child may reach (a named predicate
     forcing it on the caller's task struct when it sync-calls a
     frame-borrowing child; today a caller may have no `velo__regions`);
   - the child's terminate must free only its OWN pools (unused under a
     borrow), never the caller's;
   - the caller's unwind frees its arena, region pool and Chan pool only
     when its nursery joined (`velo__joined`, the async-terminate give-up
     rule: a live child keeps them reachable). Every pool the frame hands
     down must sit under the same guard. The File and Socket pools already
     do for an owner, and a sync-calling caller is always one;
   - a caller's Chan pool is ALSO freed at a Domain drain-join when
     `chan_pool_frees_at_join` holds (`codegen_async_domain.c`), judged by
     `chan_join_walk`, which sees only the caller's own mints. A
     frame-borrowing callee that may mint a Chan must count each borrowed
     struct argument as a carrier in that walk (`with Domain(): fill(b)`,
     then `b.ch` used after the block). S1 checks the region pool for a
     per-Domain free point the same way;
   - the give-up edge on the CHILD's side: the caller's `velo__joined`
     counts only its own nursery, so a frame-borrowing child that abandons
     its own children on a shutdown deadline (`velo_nursery_abandon`) would
     leave live tasks reaching pools the caller then frees. Either such a
     child marks the caller not-joined (the pools leak with it, the
     give-up rule), or a frame-borrowing callee with nursery slots declines
     in S1 (DEC-967-2's half).

What stays from today: COPY is preferred for a read-only, boundary-copyable
parameter (no shipped case's C changes shape, DEC-967-6); the aliasing rule
(one written borrow makes every struct parameter borrow); the read-only
BORROW of a handle-holding struct. What goes: the write whitelist in
`node_uses_receiver_beyond_rw`, which becomes the H1/H2 test. Group D's
read-only shapes become borrows too: the RO walk failing no longer means
DECLINE, only "not COPY".

- **Admits:** groups B, C, D, E (24 of 31 corpus programs; group A's 7 stay
  declined by H1, rightly), all non-hazard probes, `tui.draw` /
  `draw_screen` in a pipe program, and H3 shapes (p13, p14, p16) once
  the frame is handed down.
- **Costs:** gate: one overlap predicate read at two sites (the result
  check, the copied-argument check) and `struct_param_tier`'s RW arm.
  Emitter: the borrow frame. The three sites `task_borrow_arena_needed`
  drives today (task-struct member, run_fn alias, hidden-spawn store) carry
  a frame pointer, and the run_fn aliases each local pool pointer
  (`velo__regions`, `velo__chans`, `velo__files`, `velo__sockets`) once, as
  it aliases `velo__arena` today, so every site that names
  `velo__t->velo__<pool>` directly must move to the local alias (S1
  audits them). Plus the caller-side pool forcing, the Domain-join carrier
  rule, and the terminate guards. Plan: no new exit or fault kind (the hidden spawn's park
  is unchanged). VM: none. The VM already shares the reference on a sync
  call; this is native catching up, so both backends agree by construction.
- **Risk:** an overlap test that is too coarse declines a legal program
  (safe direction). A missed per-task pool is an H3 UAF that parity cannot
  see: every newly admitted shape runs under parity-asan, and the pins
  include one per pool (§6).

## 5. Recommendation

(d), in the slices below. (c) is not needed for tui once S1 lands. Whether
vsh_top drops its workaround is DEC-967-5.

## 6. Slice plan

**S1, the borrow frame + the widened RW tier (one commit).** The frame
handoff alone is unreachable (today's tier admits no shape that reaches a
pool), so per CLAUDE.md the fence comes down in the same commit as the
emitter mechanism it admits.

- Gate: `struct_param_tier`'s RW arm reads the H1 result-overlap test
  instead of `node_uses_receiver_beyond_rw`; `copied_arg_reaches_struct`
  becomes the H2 overlap test. Two new `CG_DECLINE` texts: "the callee's
  result may alias a struct argument it borrows (the result is copied; the
  VM hands back the same object)" and "a copied argument may alias a value
  reachable from a struct the callee writes through a borrow".
- Emitter: `task_borrow_arena_needed` becomes the frame predicate (its doc
  lists all three sites plus the caller-side pool forcing and the terminate
  guards).
- Pins (`tests/lang_cases/codegen/`, the `borrow_` prefix so every one runs
  under `codegen_parity_asan`): p1 method, p2 growth across parks, p3 by-ref
  replace, p4 nested, p5 field forward, p6 forward to a sync writer, p8
  store into another borrow, p10 alias, p13 Chan in a field, p14 awaited
  result stored, p16 received element stored. Declines: p15 (new), group A's
  existing pins keep declining under the new text (rename-free: their names
  already say `_declines`).
- Graduations: the 24 group B-E pins flip to admitted. Each is renamed off
  `_declines` (convention: `borrow_…`), keeps its VM expectation, and gains
  `assert_codegen`. `cases_registered` holds the rename.
- More pins: p13 inside a caller `with Domain()` with `b.ch` used after
  the block (the Domain-join free); a copied `List[int]` stored into a
  `List[List[int]]` field of the borrow (declines: H2's memory half); a
  Domain deadline expiring inside a frame-borrowing callee, under ASan.
- Teeth (`tools/teeth_run.sh`, one term at a time): revert the frame
  handoff and p13 hangs (parity 5) while p14 and p16 report a
  heap-use-after-free under parity-asan; revert the H1 test and
  `struct_arg_returns_declines` diverges (799 vs 9999); revert the H2 test
  and p15 diverges.
- A caller cancelled while a frame-borrowing child is parked (a Domain
  deadline), run under ASan, pins the terminate guards.

**S2, a `mut List/Set/Dict` argument borrows** (#454 row 5) through the same
frame and the same H1/H2 tests, the container class's cell on E2 gaining
the BORROW the struct cell has. The 14 `:418` programs are its census; its
own fence-lift probe first.

**S3, tui.** A codegen-parity case that draws through `tui.draw` in a pipe
program (p11's shape, with parity-asan). If DEC-967-5 says so, vsh_top
returns to `tui.draw`.

**S4, borrow every struct parameter of a parking callee** (DEC-967-6 (b),
ruled the planned default end state, after S3; LANDED, §13): no per-call deep copy of a
read-only struct either. It measures copies avoided and per-call time on tui
at a large Screen, runs the H1/H2 overlap tests on read-only callees too,
and goes ahead unless S1-S3 show a reason against.

**Later (not this epic).** A flow-precise H1 (which `return` expressions
derive from, or were stored into, the parameter: `b.xs = ys; return ys`
aliases too) if the type test declines something real; a
handle-field write (`s.f = open(...)!`) once that statement lowers natively
at all.

## 7. Decisions for the user (ruled 2026-11-06: all (a))

- **DEC-967-1** RULED (a) 2026-11-06. **the proof.** (a, recommended) replace the RW tier's write
  whitelist with the escape-and-resource proof (§4 d): a borrow needs no
  write proof, only H1/H2/H3; or (b) grow the whitelist one write shape at a
  time (§4 a).
- **DEC-967-2** RULED (a) 2026-11-06. **child-owned resources.** (a, recommended) hand the caller's
  pools down with the arena (the borrow frame: regions, Chans, Files,
  Sockets, TLS sessions); or (b) keep the child's pools and refuse a borrowing
  body that may store a pool-backed value (await / recv / select result,
  `Chan()`, an opened handle) through the borrow. That needs a provenance
  walk through sync callees too.
- **DEC-967-3** RULED (a) 2026-11-06. **H1's precision in S1.** (a, recommended) type-level overlap
  between the result type and the parameter's reach (a function-typed or
  protocol result overlaps everything); or (b) a flow analysis of the return
  expressions now.
- **DEC-967-4** RULED (a) 2026-11-06. **container arguments.** (a, recommended) fold the `mut
  List/Set/Dict` argument borrow (#454 row 5, 14 corpus programs) into this
  epic as S2; or (b) leave it to its own issue.
- **DEC-967-5** RULED (a) 2026-11-06. **tui's API.** (a, recommended) keep `tui.draw(t, frame)` as it
  is and fix the compiler; vsh_top may return to `tui.draw` in S3; or (b)
  also add a bytes-returning render step (vsh_top's pattern) as public API.
- **DEC-967-6** RULED (a) 2026-11-06. **the read-only tier.** (a, recommended) keep COPY preferred for
  a read-only, boundary-copyable struct parameter (no shipped case's C
  changes shape); or (b) borrow every struct parameter of a parking callee
  (no deep copy per call, but changes the C of many shipped cases and needs
  the H1/H2 tests on read-only callees too).

## 8. S1 as built (gitea #967 S1)

**Gate** (`codegen_borrow.c`, `codegen_classify_call.c`).
- `param_rw_borrow_ok` is E3's `RW_DIRECT` proof (read through
  `cg_cross_req_ok`); `node_uses_receiver_beyond_rw`, the write whitelist, is
  gone. A struct parameter borrows unless a handle field of it moves into a
  further spawn (`spawn_passes_handle_field`) or `param_result_may_alias`
  holds: `cg_types_may_alias(result type, parameter type)`.
- `cg_types_may_alias` collects each type's REACH (struct decls, a generic by
  its decl; List/Set/Dict/Array/Chan/File/Socket types by
  `velo_lang_type_eq`; struct fields, sum variants, the error half, tuple
  positions, container elements and keys) and answers true on any shared
  member, or when either reach is unbounded (a function value, a future, an
  unresolved type, depth or 64 members) and the other is not empty. A
  protocol reaches every struct of the program that satisfies it: the
  checker admits nothing else into a protocol slot, and the dispatch thunks
  switch over the same set, so an `http.Response` (its `source` is a
  `ChunkSource`) overlaps only a receiver that reaches a satisfier (gitea
  #1387). The parameter's own type is in its reach, so `return b` overlaps.
- `copied_arg_aliases_borrow` (H2) runs beside `copied_arg_reaches_struct`
  for every class that copies (sum/protocol, tuple, container, struct-keyed
  dict, Array, fallible, function value) against every struct parameter.
- Decline texts: "the callee's result may share a value with an
  argument it borrows (the result is copied; the VM hands back the same
  object)" (H1, both the argument and the receiver arm) and "a copied
  argument may share a value with a struct the callee writes through a borrow
  (the VM shares both)" (H2). A parameter failing for another reason keeps
  the historical "beyond field reads" text.

**Emitter: the borrow frame.**
- `task_borrows_caller_frame` (renamed from `task_borrow_arena_needed`, same
  test: `decl_has_rw_borrow`) adds to the child's task struct
  `velo__borrow_regions` (when the child needs a region pool),
  `velo__borrow_sockets` / `_files` / `_chans` (by the program latches) and
  `bool *velo__borrow_leak`, beside `velo__borrow_arena`.
- The run_fn prologue aliases each pool pointer (`emit_pool_alias`):
  `velo__<pool> = velo__t->velo__borrow_<pool> ?: &velo__t->velo__<pool>`.
  The two region-track sites (await, recv) now name the local
  `velo__regions`. The terminate frees still name the OWN pools, which a
  borrowing child leaves empty.
- The hidden spawn stores the caller's EFFECTIVE pointers (its locals), so a
  chain of borrows lands in the frame's owner. The leak pointer is the
  caller's own `velo__borrow_leak` when it borrows a frame itself, else
  `&velo__t->velo__frame_leak`.
- `cg->native_has_frame_borrow` (`program_has_frame_borrow`, over tasks and
  methods whose async run_fn is emitted) gives every owner a region pool
  (`velo_async_needs_regions`) and `bool velo__frame_leak`.
- Give-up: an owner folds `velo__frame_leak` into `velo__joined`, so it
  leaks its arena and pools like a live child's; a frame borrower that gives
  up (`!velo__joined`) sets `*velo__borrow_leak`.
- A frame borrower's per-argument regions (`param_needs_arg_region`) join
  the caller's pool at terminate when it borrows (`velo__borrow_regions`
  set), instead of being destroyed: a value read out of a copy may be stored
  through the borrow. `velo_async_needs_regions` holds for such a task.
- `cg_types_may_alias` walks a generic struct once per distinct
  (decl, instance) pair, so `Box[Acc]` after `Box[int]` still reaches `Acc`
  (review finding: the decl-only guard let that result through, a VM/native
  divergence).
- A frame borrower adopts into the pool, never a per-binding region slot
  (`collect_region_slot_bindings` answers empty: a slot dies at the child's
  terminate).
- `chan_pool_frees_at_join` answers false for a task that calls a frame
  borrower (`node_calls_frame_borrower`): the walk cannot see a Chan minted
  through a borrowed struct whose carrier is a parameter.

**Pins.** `tests/lang_cases/codegen/50_borrow_frame.velo` (registered in
`test_lang_codegen_bytes_async_tls.c`): 19 admitted `borrow_frame_*` cases
(method, list growth across parks, by-ref field replace, nested, tui's
field-forward shape, forward to a sync writer, store into another borrow,
`two(b, b)`, a local lambda, a Chan in a field, the same inside the caller's
Domain and in a spawned owner's Domain, an awaited result stored, received
elements stored, a str from a copied `List[str]` stored, and the four
receiver rows the fence table used to decline), two H2 declines, two H1
declines through a generic struct met at two instances (both field orders),
and `borrow_giveup_frame_str`, which `codegen_parity_asan`
also runs under `VELO_SHUTDOWN_DEADLINE_MS=50` and requires the
`velo_user_giveup_root___I___run` suppression to fire (`lsan_giveup.supp`).
Graduated with absolute values: the census's 24 (groups B-E) plus
`borrow_handle_field_ident` (a handle laundered through an identity call;
the spawn that once crashed natively is now refused by the checker,
"may share its Socket with another name", on both backends). Group A's seven
and `native_http_serve_handler_byref_field_writes_declines` (Request and
Response share `List[Header]`: the type-level H1 is coarse here, DEC-967-3)
still decline.

**Teeth** (each planted alone in a scratch copy, rebuilt, run):
- the frame aliases forced to the own pools: `borrow_frame_chan_field` and
  `_spawned_owner`-style shapes hang natively (parity 5),
  `borrow_frame_await_store` and `_recv_store` give a heap-use-after-free
  under parity-asan;
- `param_result_may_alias` forced false: `native_sync_call_struct_arg_returns_declines`
  and `_forward_returns_` lower and diverge (799 vs 9999),
  `struct_field_captured` diverges (2 vs 51);
- the H2 overlap forced false: `native_sync_call_copied_arg_alias_declines`
  lowers and diverges (2 vs 22). `_stored_declines` still declines (its
  `mut List` argument fails the container's read-only proof first); H2
  becomes its only guard in S2;
- the `velo__frame_leak` fold removed: `borrow_giveup_frame_str` under the
  50 ms deadline gives a heap-use-after-free (the child's late defer reads a
  str the frame's owner freed);
- the Domain-join rule removed: `borrow_frame_chan_field_spawned_owner`
  hangs natively.
- measured by the review on the pre-fix tree: `borrow_frame_copied_str_stored`
  is a heap-use-after-free under parity-asan without the argument-region
  handoff (master admits the shape too), and the generic twin of
  `native_sync_call_generic_twice_result_declines` lowered and diverged
  (7 vs 104) with a decl-only reach guard. (`borrow_frame_chan_field_domain` stays green: its
  constructor binding already marks `h` a carrier.)

### 8.1 S1 follow-up (an independent review of the S1 commit)

- **The owner gives up first (Blocker).** §4(d)'s give-up rule covered a
  borrower giving up on a grandchild, not the frame's OWNER giving up on the
  borrower: an owner cancelled while parked on the sync call can spend its
  own cleanup budget, abandon the borrower and return, and its task struct
  (which holds the arena and the pools the borrower aliases, and the
  `velo__frame_leak` it writes) is freed under the borrower's late cleanup.
  The arena half predates #967 (#454 S1); S1 widened it to every pool.
  Fix: the hidden spawn of a frame borrower, before the spawn, KEEPS
  ALIVE the frame's owner (the caller, or the owner of the frame the caller itself
  borrows) with `velo_task_keepalive` (task.h): a reference on the owner plus a
  `velo_task_keepalive_t` node embedded in the borrower's struct, linked into a
  process-wide list. The keepalive is dropped exactly once, by whichever comes
  first: `velo_task_keepalive_drop` at the end of the borrower's terminate (after
  every touch of the frame), or the borrower's own last `velo_task_release`,
  which drops it before retiring it. That second point is what every teardown
  path reaches (the finalizers, the ready-band drain, the registry sweep all
  free a task through `velo_task_release`), so the reference satisfies the
  termination-cleanup invariant with no new finalizer arm. Whoever unlinks
  the node under the lock releases, so a double release is impossible.
  - DEC-967-7 RULED (a) 2026-11-06: release in the runtime, through a side
    table rather than a header field. The header has no spare bit (the hot
    unit is 16/16, the cold unit 32/32, `tier` / `owner_gen` are immutable
    bytes read cross-thread), so the gate is a process-wide atomic count of
    live keepalives: `velo_task_release` pays one load of it at a task's LAST
    release and takes the lock only while some keepalive is live.
  - The list is global under a spinlock, not per scheduler: a holder's last
    release may run on another thread (a finalizer, the engine's teardown on
    the setup thread). Entries are few and the critical sections a few
    pointer writes. The drop runs in `velo_task_release`, never inside a
    QSBR reclaim (where a retire would mutate the domain being drained).
  - Pins: `borrow_giveup_owner_first` (the owner gives up first; teeth
    without the keepalive: heap-use-after-free in `velo_arena_alloc_aligned`) and
    `frame_giveup_never_reopened` (the borrower never runs its cleanup before
    the engine exits; without the last-release drop the owner's struct
    leaks, allocated in `main`, which no suppression names), both in the
    deadline corpus; `test_frame_keepalive_dropped_when_teardown_frees_the_holder`
    and `test_frame_keepalive_released_exactly_once`,
    `test_frame_keepalive_across_threads` (test_parked_task_teardown.c; the
    last one takes and releases 2000 keepalives on 4 threads, each releasing
    another thread's). The keepalive is taken BEFORE the spawn, while the
    caller still owns the child (a rejected child's last release drops it).
    Named keepalive, not pin, so it does not read as placement's PINNED.
- **Argument regions (memory).** S1 handed EVERY copied argument's region to
  the frame, so a caller looping on the call kept one region per call until
  it ended (measured by the review: 641 MB vs 1.9 MB on master).
  `arg_region_joins_frame` now hands a region over only when the copy can
  hold a str, bytes or tuple (values that cross by pointer and that H2's
  overlap lets through); otherwise it dies with the child as before. Pins:
  `borrow_frame_copied_list_region_dies` (value) and
  `test_codegen_borrow_frame_arg_region` (the emitted C destroys a
  `List[int]` argument's region and tracks a `List[str]` one).
- **Coverage (the type-level tests refused shapes master lowered).** The
  narrow direct-write walk is back as a fast path
  (`node_uses_receiver_beyond_rw`, now static): a parameter it clears skips
  H1 in `param_rw_borrow_ok`, and a decl whose every written borrow clears it
  skips H2 (`decl_rw_borrows_direct`). Pins: `borrow_direct_beside_list`,
  `borrow_direct_returns_fresh_list`.
- `cg_types_may_alias` is static.

## 9. S2 as built (gitea #967 S2)

- `container_param_cross_mode` (codegen_borrow.c) is the List/Set/Dict twin
  of `struct_param_cross_mode`: COPY when the read-only proof holds (the
  E2 CONTAINER cell's ordinary deep copy), BORROW when the body uses the
  parameter beyond reads and `param_rw_borrow_ok` holds (H1 on its own
  type), BORROW also for a read-only container beside a written borrow (the
  struct aliasing rule one class over, so `two(xs, xs)` and `two(b, b.xs)`
  read the write through both names), else DECLINE (with the H1 text when the
  result may share it). A struct-keyed Dict of sum/protocol values
  (`CG_CROSS_DICT_CGPROTO`) is not in the class and keeps its decline.
- `decl_has_rw_borrow` counts a written container, so such a callee works in
  the caller's frame and its struct parameters borrow. The frame is what
  makes a container borrow sound: an emitted append grows the list's buffer
  out of the arena its call site passes, which in a hidden child is the
  child's own unless the frame hands the caller's down (#329's measured
  heap-use-after-free, an unconditional borrow without it).
- A frame borrower keeps its per-binding region slots: the escape gate
  already refuses a slot to a binding stored through a parameter, so the
  blanket exclusion S1 added is gone (a normally spawned container writer
  kept every received region until its end, measured 125 MB vs 7.6 MB).
  Pins `borrow_frame_writer_keeps_region_slot` and its C-text check.
- `async_call_inputs_alias_free` admits a BORROW container before the H2
  check; `copied_arg_aliases_borrow` compares a copied argument against
  borrowed containers too. The emitter's argument loop passes the pointer
  (`arg_borrow`, ARG_COPY_NONE).
- Census (the 14 `:418` programs): 3 lower and are ASan-clean
  (`borrow_container_arg_write`, #329's pin; `_dict_get_alias`;
  `_mut_dict_augmented`); the other 11 return or capture a value their list
  argument reaches and decline by H1, correctly. 3 more pins graduate from
  the struct side: `borrow_rw_beside_struct_list` and S1's two H2 cases, now
  borrows (`borrow_container_beside_written_struct`,
  `borrow_container_stored_into_borrow`). New: `borrow_container_list_append`
  (300 appends across parks), `_dict_set_pop`, `_alias_two_params`,
  `_recv_store`; declines `native_sync_call_container_result_alias_declines`
  (H1) and `native_sync_call_copied_tuple_alias_declines` (H2 on a copied
  tuple).

- Teeth (each alone, scratch copy): a written container not counted by
  `decl_has_rw_borrow` (so no frame) makes `borrow_container_list_append`
  and `borrow_container_arg_write` the #329 heap-use-after-free again under
  parity-asan; the read-only-beside-a-written-borrow rule answering COPY makes
  `borrow_container_alias_two_params` and `_beside_written_struct` decline
  (H2), failing their value pins.

## 10. S3 as built (gitea #967 S3)

- `borrow_tui_draw_pipe` (50_borrow_frame.velo): a program with a `pipe()`
  (so `term.put` parks) draws three frames through `tui.draw` on a test
  terminal, with a resize before the third. `tui.draw` and
  `tui.draw_screen` are frame borrowers (two hidden-spawn keepalive sites in
  the emitted C); the program lowers natively, agrees with the VM (75) and
  is ASan-clean (the `borrow_` corpus).
- vsh_top keeps writing the terminal itself (`term.put(tui.diff(...))`):
  moving it onto a `tui.Terminal` would change how the shell enters and
  leaves terminal modes, which is a shell change, not this epic's. Its
  docstring no longer claims that `tui.Terminal` drawing cannot lower in a
  program with pipes.

## 11. The flow-precise H1 (gitea #991, DEC-967-3 (b))

- `param_result_may_alias` keeps the type-level overlap as its first,
  cheap test and adds `result_flow_may_alias` (codegen_borrow_alias.c), which is
  FAIL-CLOSED: the result may alias unless every `return`, `fail` and
  `yield` value is provably FRESH (`expr_fresh`): a type holding no by-ref
  part; `x.deepcopy()`; an `await` (a child's arguments were copies); a
  list / tuple / set / dict literal or a struct constructor whose by-ref
  parts are fresh; a conditional or `!` of fresh values; a call to a task
  or method whose receiver and arguments hold no by-ref part (a call
  through a function VALUE is never fresh: it may return what it
  captured); or a body local that is not a parameter or loop target, is
  bound only by LETs and plain assignments of fresh values, and is used
  only where nothing else can come to share it (`local_use_walk`: a
  non-by-ref read through it, a store of a non-by-ref value into it, a
  call whose result holds no by-ref part and whose other by-ref arguments
  are rooted at it and whose callee is a task or method, never a function
  value; a result expression is walked for stores hidden in it: a
  condition, a call). A pattern capture, a comprehension variable, a lambda
  parameter or a `with` binding of the same name marks the local not
  fresh. `deepcopy` counts as fresh only as the builtin, not by spelling.
  Any other shape answers "may alias".
- A first draft was a may-analysis (taint the parameter, propagate forward);
  the review found it failed open on backward sharing (a fresh list stored
  into the borrow through an alias, a call, or a wrapping constructor, then
  returned) and on function values (`return f()` of a lambda capturing the
  borrow): five shapes diverged. Each is now a decline pin
  (`native_sync_call_flow_alias_back_declines`, `_wrapped_store_`,
  `_lambda_result_`, `_call_alias_`, and `_stored_then_returned_`). Its
  re-review found three more holes in the first fail-closed cut, now pinned
  too: a match capture shadowing a fresh local
  (`native_sync_call_flow_pattern_shadow_declines`), a store hidden in the
  result expression (`_store_in_result_`), and a module task named
  `deepcopy` (`test_codegen_borrow_flow_module_deepcopy_declines`).
- Admits: `borrow_http_serve_handler_byref_field_writes` (was
  `native_http_serve_handler_byref_field_writes_declines`: Request and
  Response share `List[Header]`, but the handler returns a response built
  from a str) and `borrow_flow_returns_fresh_list`. Every S1 H1 decline
  stays declined (the census's group A, the generic-twice pair, the
  container result alias, the `for k, v` dict-value pins).
- Teeth: the flow test forced to "no alias" lowers and diverges
  `native_sync_call_struct_arg_returns_declines` (799 vs 9999), the
  generic-twice pin (12 vs 104), the container result alias (99 vs 198)
  and the store-then-return pin (104 vs 198); the four new pins diverged
  against the may-analysis draft (reviewer-measured).

## 12. Stdlib census through generated drivers (gitea #988)

Method (scratch tooling, not checked in: `/var/tmp/velo-scratch/borrow-census/c988/tools/`).
For each of the 38 `src/velo/lang/stdlib/*.velo` modules, `--outline` lists
every public task and struct method; a generated driver's `main` reaches
each with arguments of its parameter types (received from a typed `Chan`;
an enum argument is its first member; a `Chan` argument a fresh `Chan(1)`),
so the compiler judges the real call edges. Each callable is first
type-checked alone and dropped if the driver cannot type it (none of 530
was dropped for want of an argument; 61 are generic or private and not
called directly). Two variants per module: plain, and with a `pipe()` (the
latch under which file I/O and `print` park). Each variant ran
`--emit-c --why-not-native` with a pre-#967 binary (807943d9) and with
this branch (c3d41d38).

| module | variant | before #967 | now |
|---|---|---|---|
| `tui` | pipe | declines (`draw_screen`, `draw`) | native |
| `model` | pipe | declines (`save`) | native |
| `http` | pipe | declines (`_handle_conn` x7, `_serve_loop`) | lifted; only the driver's direct call of `serve_resource` declines (below) |
| every module | plain | unchanged | unchanged |

Residuals (none is a borrow-frame gate arm, so nothing was fixed here):
- `http.serve_resource` declines as a SYNC call: "callee replies to, or
  takes, a request-channel call (an owed reply belongs to the caller's
  task)". It is the resource task `serve_resource` documents as spawned,
  never called, so this is a driver artifact. (Lowers since #1638: a called
  replier works on its caller's owed table.)
- `datasets.read_delimited` under a pipe: "a print or File operation outside
  a park position in a program with a pipe" (`for raw_line in lines(f)` over
  a File inside `with open(path) ! as f`). A pipe-latch gap in the lazy
  `lines` pull, unrelated to borrows; bigger than a gate arm. To file.
- Driver artifacts with no verdict: `sort` (a generic `_merge` the driver
  never instantiates is a checker error), `nullable` and `queryas` (notes
  about an unused generic struct; their callables are generic).

## 13. S4 as built (DEC-967-6 (b))

- `struct_param_cross_mode`: the COPY tier (a read-only, boundary-copyable
  struct parameter) answers BORROW unless H1 holds
  (`param_result_may_alias`); an `@extern` handle keeps its pointer COPY.
- H1 / H2 on a read-only callee: H1 is applied (the COPY is kept when it
  holds; pin `borrow_s4_read_only_h1_keeps_copy`). For a read-only borrow
  it is a belt beside the read-only proof, which already refuses every
  escaping use of the parameter; the review found no read-only shape that
  differs in value or memory without a deadline. H2 cannot matter: nothing
  writes through a read-only borrow, so a copied argument beside it cannot
  go stale and nothing is stored into it.
- The give-up role of the frame is NOT about writing: a read-only borrower
  reads the owner's memory too. `task_borrows_caller_memory` (any
  struct / container parameter crossing by BORROW) now drives the
  keepalive on the memory's owner and the give-up report
  (`velo__borrow_leak` / `velo__frame_leak`); `task_borrows_caller_frame`
  (a written borrow) still alone hands down the arena and pools. The
  review's repro (`borrow_giveup_ro_owner_joins`: a read-only middle
  borrower gives up on a Domain deadline while the owner joins) was a
  heap-use-after-free in the borrower's late defer. It also covers the
  pre-S4 `CG_SPT_BORROW_RO` tier (a struct holding a Socket or File).
- Where a give-up report travels: to the IMMEDIATE owner of the memory
  the child borrows. The chain (the leak pointer and the keepalive) skips
  a caller only when that caller works in its own caller's frame
  (`task_borrows_caller_frame`); a read-only borrower owns its arena, so it
  takes the report in its own `velo__frame_leak`, stays un-joined (leaks its
  arena) and passes it up through its own give-up store
  (`borrow_giveup_rw_under_ro_middle`: a writer working in a read-only
  middle's frame; with the report skipping the middle it freed `c` under the
  holder's late defer). Two program latches: `native_has_frame_borrow`
  (an owner's region pool) and `native_has_memory_borrow` (its
  `velo__frame_leak`), so a program with only read-only borrowers carries
  no region pool it never uses.
- An owner that gave up also leaks its ARGUMENT regions (they were
  destroyed unconditionally): a borrower may read a struct that lives in
  one (`borrow_giveup_owner_region_rw` / `_ro`, a heap-use-after-free
  before; the read-write shape predates S4).
- Measured (native -O2, Debug runtime libs, 3 runs): a parking read-only
  callee handed a 200x60 `tui.Buffer`, 2000 calls under a pipe: 0.23 s to
  0.09 s (about 115 us to 45 us per call), 2000 deep copies of a 12,000-cell
  buffer avoided. `tui.draw` itself at 200x60: unchanged (0.51-0.55 s), it
  borrowed every struct parameter since S1.
- `test_codegen_borrow_s4_copy_shape` pins the emitted C (`velo__ch->b = b;`
  for a read-only callee; the copy kept under H1).
- Residue (nit): a borrowed parameter's spawn still declares its unused
  argument region field and destroys / adopts it as NULL.

