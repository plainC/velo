<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.0 — pre-tag checklist

The version triplet is already `0.1.0` (`include/velo/config.h`), but the release
is **not tagged**. This file is the gate: before tagging 0.1.0, walk every open
item below and give it a verdict —

- **RESOLVE** — fix it for 0.1.0 (link the commit), then check it off; or
- **DEFER → 0.2.0** — decide it is out of scope for 0.1.0, note *why*, and move it
  to the "Deferred to 0.2.0" section.

An item is not "done" until it is either resolved or explicitly deferred with a
reason. Nothing should be silently dropped. Add new items here as they surface
(the boxing census and `docs/backlog.md` are the usual sources).

---

## Open — triage before 0.1.0

### Codegen: the last container `==` boxes

The native C backend lowers almost every container equality/membership by value;
two shapes still fall back to the VM (a valid, correct box — the program runs,
just not natively). Each needs a decision, not a bug fix.

- [x] **Float-valued container `==`** — `List[float] == List[float]` and
  `Dict[*, float] == …` decline to native and box. Lowering needs a per-element
  **double** compare (`slot_to_f64(a) == slot_to_f64(b)`), NOT the raw int64-slot
  compare used for int/bool/str — because a slot compare is *bit*-equality, which
  diverges from the VM's *double*-equality on **`-0.0` vs `+0.0`** (different bits,
  equal doubles) and **`NaN`** (equal bits, unequal doubles). So the real decision
  is the **semantics**: does `[NaN] == [NaN]` follow IEEE (false) or
  value-identity (true)? Pick that, then the lowering is a small helper family
  (`velo_cglist_f64_eq` / `velo_cgdict[_ii]_f64_eq`) mirroring the str ones.
  Effort: small once the semantics are decided.
  *Verdict: DONE (2026-08-06) — IEEE per-element double compare, decided
  BY the VM (no-drift): [nan] != [nan], [-0.0] == [0.0]. Helpers landed;
  pinned by float_container_eq (r = 110 exact; a bit compare scores
  1111) + the VM absolute float_eq_ieee_vm (10).*

- [x] **Same-sum `==`** — comparing two values of the *same* sum type
  (`x == y` where `x, y: Animal`) boxes. It is reference identity, so the native
  form is `a.tag == b.tag && a.obj == b.obj` — straightforward — but the value is
  low (comparing two sum values by identity is rare, and the workaround is a
  `match`). Effort: small.
  *Verdict: DONE (2026-08-06) — reference identity, exactly the VM's
  semantics (probed: the __eq__ dunder never fires through a sum);
  velo_cgproto_ident_eq emitted usage-scanned; pinned (sum_ident_eq,
  r = 101 isolates dunder-vs-identity).*

### Codegen: the async blanket

Promoted from the candidates list on pickup (2026-08-06); the entry was
stale — the work had already happened.

- [x] **Async blanket (B) deferrals** — a program with an `async`/spawned task boxes
  *whole* if it also declares a **sum type**, a **protocol**, a **lambda**, or a
  **task-value** (the 4 remaining `program_is_native` terms). Each is native in a
  sync-only program; un-deferring is the per-family blanket-subset pattern
  (`sum-in-async` is the highest value — the static `any`-replacement most async
  programs want).
  *Verdict: DONE (2026-08-06) — resolved before it was triaged: all four
  terms were closed by the boxing-census arcs (sum 0e41c2f, protocols
  eeba529, lambdas 108f5c2, task-values e40b291), and the last
  program-wide term (`async_has_any_param`) was dropped by a1769b2 —
  "no async blanket left". Re-verified by probe; the four named terms
  are held by the consolidated parity pin `async_blanket_all_clear`
  (one async program declaring all four at once), and the a1769b2
  residue by the boundary-crossing pins.*

### Candidates to triage (from the boxing census / backlog)

Not yet worked; list them here so the pre-release sweep is one pass. Promote to a
full entry above when picked up, or record a DEFER verdict.

- **Runtime-receiver `chars()` boxes natively (backlog #44)** — misfit-#6
  commit B made a runtime str's `chars()` return `List[char] ! ValueError`;
  the VM runs it, the C backend declines the whole task (the eu machinery
  has no list ok half — the decline is pinned, and #44 records the widening
  work incl. the await-gate hazard). LITERAL receivers stay native, so every
  in-repo example lowers; the gap is larger than the boxed-container items
  above, so it is on this gate, not just the backlog.
- **Escape-copy deep-graph recursion depth** — the cycle/sharing-safe struct-graph
  boundary copy is recursive C (one frame per node along a same-type chain), so a
  ~100k-node linked list overflows the C stack where the VM succeeds. The user's
  standing call: "solve it when we self-host in velo." Confirm that is the 0.2.0+
  stance for 0.1.0.
- **`Dict[int,int]` as a `match` subject** — RESOLVED (stale row): the sync
  match gate dispatches `CT_DICT_II` subjects (`native_dict_pattern_ok`), pinned
  by the `native_match_dict_ii` parity case. Struck during the dict-key
  unification slice, which also fixed the real render gap it hinted at
  (`print(Dict[int,int])` silently declined — now a native render arm).

### Runtime hygiene

- [ ] **Generator-instance pool garbage lives to task end (aliasing model).**
  Since the pool-aliasing rework (lazy-generators slice 3a), values an
  instance mints and never yields accumulate in the consuming task's pools
  until the task ends — measured 137 MB over 200k short-lived string-minting
  instances vs 30 MB pre-aliasing; native is 58 MB for the same program, so
  retention-to-task-end is the SHARED model and the VM was previously the
  outlier (as it also was on fd retention, where aliasing CONVERGED the
  backends). Per-instance reclaim would need scoped pools — same family as
  the 0.2.0 future-pool item. *Verdict: ____*
  **Update (gitea #228, COMPLETE):** a lazy generator instance is now a
  scoped-rewind scope on both backends (VM 136 -> 10.5 MB, native 45.5 -> 1.7 MB
  for 200k instances); see docs/scoped-pools-design.md and "When memory is
  reclaimed" in docs/lang/README.md.

- [x] **Native skips a `finally` on an early `return` (VM/native divergence).**
  RESOLVED BY REMOVAL (error-model slice 4, 2026-08-03): `try`/`except`/
  `finally`/`raise` are parse errors — the construct whose emulation carried
  this miscompile no longer exists. No finally survives at all: the
  file-`with` close is a block defer, riding the ordinary defer edges on
  both backends and pinned by the `with_return_closes` parity case. This item
  seeded the error-model epic (docs/lang/error-model.md).

- [x] **Future-pool leak on the fallible-await fault path.** When a spawned child
  FAILS and the Domain owner is awaiting its result, the owner's
  `goto velo__terminate` (emitted by the async codegen) skips
  `velo_lang_future_pool_free`, leaking the future pool (~64 B direct + ~160 B
  indirect per `velo_lang_future_new`, `src/velo/lang/future_pool.c`).
  **Pre-existing** — reproduces with a scalar-returning fallible child too, not
  specific to any one result type; surfaced during the await-`str`-result review.
  *Verdict: **DEFER → 0.2.0.*** **Weight note (2026-08-02, coop-in-Domain
  review):** the pool also GROWS unboundedly on the happy path — one future per
  loop iteration, freed only at the drain-join (measured 2M iterations = 361 MB
  RSS, identical for the plain-loop path that already shipped). Admitting coop
  loops in a Domain makes `coop while …:` the canonical long-running shape that
  hits this, so the 0.2.0 fix should cover per-iteration reclaim (an awaited,
  consumed future's slot could be reused — same shape as the per-binding region
  slot), not just the fault path. Confirmed under LeakSanitizer (224 B/future on the
  fault path). The "small" fix (free at terminate) is UNSAFE: freeing the pool
  while a sibling is still live use-after-frees the sibling's pool future. I
  proved this — routing the fault through `velo_nursery_cancel` + the existing
  drain-join (which frees the pool) fixes the single-child case but ASan reports a
  heap-use-after-free on a still-`sleep`ing sibling in the multi-child case, so
  the code's leak-over-UAF choice is deliberate and correct. A safe fix needs
  cancel/join-ordering work (guarantee every cancelled child has SETTLED its pool
  future before the free — `velo_nursery_cancel` only signals) + multi-child ASan
  coverage: medium, not small. Impact is narrow: when the entry `main` faults
  the process exits and the OS reclaims the pool (harmless); it only
  accumulates for a
  long-running, non-`main` Domain owner that repeatedly opens Domains and recovers
  from failures. See the 0.2.0 section. **Happy-path growth RESOLVED
  (2026-08-07): the per-iteration reclaim shipped as
  `velo_lang_future_recycle` + the await-site recycle in the C backend — an
  awaited, consumed future binding whose every occurrence is a spawn-bind LHS
  or plain-await operand (one await per mint, never under a select) is
  unpooled and released at its await — with the pairing rule that each await
  has a spawn-bind of the same name EARLIER IN ITS OWN STATEMENT LIST (a
  mint outside the awaiting loop is one cell feeding N await executions and
  must stay pooled); measured 200k spawn+await iterations at
  1.7 MB RSS (vs ~36 MB pooled). The FAULT-path leak above stays deferred to
  0.2.0 (unchanged: it needs the cancel/join-ordering work).**

  **ROOT CAUSE FOUND AND FIXED (2026-08-09).** That sibling UAF was not a
  join-ordering gap in the nursery at all — it was a CORE reference bug two
  layers down. `velo_task_apply_signal`'s TERMINATE path called
  `velo_scheduler_{io,timer,future}_cancel` and then used the task, but each
  cancel drops the PARKED reference its registry held, which for an
  off-the-ready-list task can be its last. The first cancel released the task;
  the re-queue then ran on freed memory, so the child was queued with a
  corrupted `sched_state`, fell to its run_fn's `default:` arm, and NEVER
  REACHED its terminate label — hence never settling the future its owner was
  waiting on. Fixed with a guard reference across the cancel-and-queue
  sequence, pinned by `test_signal_terminate_timer_parked_task` (the existing
  signal test parks a task with no armed timer, which is why it never caught
  this). With it, a cancelled sibling reaches terminate and settles; the
  cancel -> drain -> free fault edge then runs ASan/LSan-CLEAN on the
  multi-child case. **The codegen half — routing the owner's fault edge through
  a dedicated fault-join instead of straight to `terminate` — is the remaining
  work; this item stays open until it lands.**
  **CLOSED (2026-08-09).** The codegen half landed: an owner with fallible
  futures now emits a FAULT-JOIN — cancel the remaining children, park until
  every one has reported (cancellation joins), free the pool, then continue to
  terminate with the error latched — and ALL SIX fault edges route to it.
  The count is the lesson: the await park prologue and a `select` arm's
  readiness check bail on `velo_future_failed`, but the sleep, send, recv and
  socket park prologues bail on an ALREADY-LATCHED `*velo__err`, so grepping
  for the former finds a third of them. Fixing only the two would have moved
  the leak, not closed it (review Blocker). Measured at the parent commit:
  224 B / 2 allocations on the await edge, 384 B / 3 on the select edge,
  64 B / 1 on the sleep edge, 552 B / 6 on the closed-channel recv edge — that
  last one being the owner recv-loop shape #55 had just made reachable. All
  ASan+UBSan+LSan clean after. NOT routed, deliberately: the OOM /
  spawn-failure edges (explicit acceptable-degradation posture) and the entry
  dispatch's TERMINATING case (an external cancel, not a fault). The block is fenced from the
  normal exit path unconditionally — relying on the source's trailing `return`
  to emit that jump would let a body that falls off its end cancel and drain a
  second time on the SUCCESS path.

  (Both channel items below are staged as step 0 of
  `docs/channel-lifetime.md`, the channel lifetime design doc.)
- [x] **A channel used AFTER its `with Domain()` block segfaults natively.** The
  Domain drain-join frees the owner's channel pool (deliberately — children may
  borrow its channels until they join, and terminate's abort paths would free it
  under still-queued children), but the channel *local* stays live, so a
  post-block use dereferences freed memory. `send(ch, 9)` after the block
  segfaults in `chan_push` (`src/velo/core/chan.c:37`) under ASan; the VM runs
  the same program correctly. **Pre-existing**, and NOT specific to by-reference
  elements — a scalar `Chan[int]` reproduces it.
  Note the shape matters when probing: a post-block variant containing a `recv`
  *declines* natively (a bare non-loop recv does not lower), which masks the
  crash and reads as "fixed". The `send`-only form is the one that lowers.
  *Verdict: **RESOLVED (2026-08-07)** — closed by DECLINE
  (`chan_use_after_join_ok`, codegen_gate_spawn.c): a channel minted before a
  Domain block's end is freed by the drain-join, so any later mention
  refuses to lower (the VM still runs it). Structural minted/retired walk
  (the flow-insensitivity lesson); also declines the loop hole (a chan
  minted outside a loop whose body joins a Domain). Also covers the
  ALIAS and STRUCT-CARRIER escapes (a binding whose initialiser mentions a
  minted channel carries it; spawn/await/recv initialisers excluded so the
  canonical shape stays admitted). Pinned by
  `test_codegen_chan_use_after_join` (7 rows incl. the canonical-shape
  control, both escapes, and the LET-name trap that initially made every
  mint invisible).*

- [x] **A channel minted AFTER a `with Domain()` block is never freed.** Same
  root cause as the item above — the drain-join already ran and reset the pool,
  and an owner has no other free point — so the channel, and any undelivered
  by-reference value in it, leaks. Confirmed under LeakSanitizer: 144 B in 3
  allocations for a minimal case. **Pre-existing**; documented at the drain-join
  free in `src/velo/lang/codegen_async.c`. A second free at terminate would
  cover it (the reset leaves only post-block mints behind), but it should land
  with the segfault above — they are one fix and one slice.
  *Verdict: **RESOLVED (2026-08-07)** — the owner's second, GUARDED chan-pool
  free at terminate (`outstanding == 0`: an abort mid-block with live
  children keeps the deliberate leak-over-UAF posture). LSan-verified clean
  on the repro (was 144 B / 3 allocs), and the ABORT path ASan-verified as
  the intended bounded leak, not a UAF (the guard must precede the
  terminate's velo_nursery_fini, which zeroes the counter — a post-fini
  guard is dead; ORDER-pinned in `test_codegen_chan_use_after_join`).*

- [x] **Exceeding the nursery child cap CORRUPTS THE HEAP instead of failing
  cleanly (both backends).** `velo__nursery_spawn` returned **`void`**, so it
  could not tell a caller it had rejected a child. The core bounds-checked
  against `VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP` (64), warned, and dropped +
  freed
  the child — but both backends then pushed a result future for a child that no
  longer existed. N=63 outstanding was correct; **N=64 gave glibc "corrupted
  double-linked list" on the VM** and a leak natively. It is children
  OUTSTANDING SIMULTANEOUSLY that matters, not fan-out width.
  *Verdict: **RESOLVE.*** (Followed by removing the cliff itself: the child
  array now GROWS — `VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP` is an initial
  capacity
  that doubles, mirroring the per-scheduler registries, so a Domain with more
  concurrent children than that simply works and only an allocation failure
  rejects a spawn. The pre-flights below became `velo_nursery_reserve`.)
  The spawn returns `bool` (and is
  `VELO_MUST_CHECK`, which flagged four unchecked callers where a manual
  sweep had found three). Both backends PRE-FLIGHT the cap before building
  anything and
  raise at the `spawn`; the rejection path also settles the orphan future, so a
  caught error cannot later park forever awaiting a child that never existed.
  The coroutine-`@extern` spawn arm now checks `velo_module_spawn_v` too — it
  was silently dropping at the cap while the VM raised, and no parity case can
  reach it. Documented in `docs/lang/README.md`.

  **Residual, measured under ASan/LSan, deliberately NOT folded into the
  future-pool entry above** — they are distinct:
    - **VM: none.** The pre-flight (now a `velo_nursery_reserve`) avoids
      constructing the child at all. Before
      it, a rejection leaked the child's whole `vm_state` (67,360 B), and
      *unboundedly* — the error is catchable, so a catch-and-retry loop leaked
      it per attempt (336,800 B over 5).
    - **Native: ~9-11 KB** (program-shaped — measure, do not quote it as a
      constant; the figure is for a 65-spawn Domain, which is what the parity
      case `spawn_past_initial_child_cap` uses). Every byte traces to
      `velo_lang_future_new`, so it IS the deferred future-pool leak above,
      skipped by the `goto velo__terminate`. The load-bearing claim is the
      EQUALITY: it is now identical for a scalar and a by-reference spawn arg.
      The by-ref case previously leaked ~7× more, because the arg REGION was
      built before the rejection was discovered; the pre-flight removes it.
    - Reaching the *post*-spawn check at all (a full task registry, an unbound
      thread) still leaks the child shell on the VM: the core frees it with a
      plain `free()`, which cannot fini a lang child's `vm_state`, and by then
      ownership is not the caller's to reclaim. Rare and bounded, unlike the
      cap. Fixing it properly means a destructor hook on the task ref, or
      flipping rejection ownership back to the caller — 0.2.0.
    - The coroutine-`@extern` spawn is checked but NOT pre-flighted (it returns
      before that point), so on a rejection it still builds the module instance
      before discovering it. No backend divergence — the VM's
      `OP_SPAWN_MODULE` has no pre-flight either — but the "pre-flight
      everything" story has this one hole.
    - **The spawn-rejection arms are now UNPINNED.** Removing the cap (below)
      removed the only way a test could reach them: the native
      `if (!velo_nursery_reserve(...)) { velo_cgfault(...); goto
      velo__terminate; }` and the VM's raise-plus-orphan-future-settling are now
      reachable only by a real allocation failure. A regression in either ships
      green. Closing this wants an allocation-failure seam (a test hook, or a
      malloc interposer) — 0.2.0.
    - **Two-Domain leak, FIXED here but worth recording as a shape to watch:**
      the native emitter inits a nursery per `with Domain()` block but finid
      only at terminate, so every block but the last stranded its child array
      (256 B each) once that array became heap-allocated. It now finis at the
      drain-join, as the VM always did. Both backends ran the program
      identically before and after — only LSan sees it, and ctest runs no
      sanitizer build.

### (Non-codegen release hygiene — seed as needed)

Placeholders for the usual pre-1.0-ish gates; fill in or delete before tagging.

- [ ] **Windows/MSVC build + `ctest` green (the maintainer's run) — confirm
  current.** Note what "current" turned out to mean: the MinGW cross-build of
  `test_lang_codegen` had been failing to link for a long time (28 undefined
  references) because a `#if !defined(_WIN32)` closed mid-file and every test
  appended after it landed outside the guard — invisible on Linux, where that
  guard is always true. Fixed by moving the `#endif` to just before `main()`,
  which also makes appending at the end of the file (what everyone does) land
  inside it.
  **The gap that let it rot is still open:** neither `tools/verify.sh` nor
  `.githooks/pre-commit` builds `build-win`, so nothing gates Windows and a
  different Windows break would rot just as quietly. An opt-in rung
  (`tools/verify.sh --win`) is the shape; deliberately NOT added yet — the dev
  box is CPU-bound (full ladder ~3m30, commit hook ~9min) and a faster machine
  is on order. Cheaper interim option if it is wanted sooner: this particular
  trap has a textual shape (a call to `assert_codegen` / `assert_case_vm_int`
  outside the guarded region), so a grep costs milliseconds instead of a
  cross-compile. *Verdict: ____*
- [ ] **Release report (gitea #189/#390):** on an IDLE box, in a Release build
  (`-DVELO_BUILD_BENCH=ON`), run `tools/release_report.sh` (the one driver:
  bench, memory, latency, the decline census, compiler speed and static/native
  coverage under one shared preamble, each with a Delta against the previous
  release; docs/reports/README.md) and
  commit `docs/reports/<version>/`. It refuses a loaded box; never check in a
  `--trial` report. This replaces running each reporter by hand.
- [ ] `README.md` / `docs/lang/README.md` accurate for the shipped surface.
- [ ] No `TODO`/`FIXME` that block the release; changelog/notes drafted.

---

## Deferred to 0.2.0

- **Remove the `cuda` -> `gpu.cuda` rename row** (gitea #1430, DEC-PKG-7):
  `k_module_renames` in `src/velo/lang/loader.c` makes `import cuda` resolve
  to `gpu.cuda` with a deprecation warning until 0.2.0. At 0.2.0 delete the
  row, the `cuda_import_renamed_*` rows (`tests/system/systest/lang.py`),
  `tests/system/scripts/cuda_renamed.velo` and
  `test_renamed_module_keeps_its_old_name`; say so in NEWS.
- **Remove the `velo` -> `velo.core` rename row** (gitea #1362, R234):
  `k_module_renames` in `src/velo/lang/loader.c` makes `import velo` and
  `from velo import <member>` resolve to `velo.core` with a deprecation
  warning until 0.2.0. At 0.2.0 delete the row, `from_imports_package_modules`
  if no row needs it, the `velo_import_renamed_*` rows
  (`tests/system/systest/lang.py`),
  `tests/system/scripts/velo_renamed.velo` and the header sentence of
  `src/velo/lang/stdlib/velo/core.velo` naming the old name; say so in NEWS.
- **Future-pool leak on the fallible-await fault path** (Runtime hygiene, above).
  A safe fix is non-trivial — freeing the pool on the fault path
  use-after-frees a still-live sibling child (confirmed under ASan); needs
  cancel/join-ordering work so every cancelled child settles its pool future
  before the free. Impact is narrow (harmless when `main` faults — the process
  exits; only accumulates for a long-running fault-recovering Domain owner).
