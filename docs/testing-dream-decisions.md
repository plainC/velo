<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Testing in the dream dialect: the decisions as put (gitea #13)

Sections 12.2 to 12.4 of `docs/testing-dream.md`, moved here whole so that file stays under its size limit; section numbers and DEC-TEST numbers are unchanged. The rulings table (12.1) stays in `docs/testing-dream.md`.

### 12.2 The decisions as put (DEC-TEST-1..21)

Each was put on the board with these options; (a) was the recommendation.

1. **How a test is declared.** (a) `@test` on a task. (b) A `test "name":`
   block keyword (Zig): free-text names, but a new keyword and no name for
   `--slice` or `--only`. (c) No marker: any `test_*` task in a `_test`
   module (Go).
2. **Where tests live.** (a) Both: inline `@test` (own module's imports
   only) and a sibling `x_test.velo` that may import `x`'s `_` names. (b)
   Inline only, with test-only imports allowed. (c) Sibling only.
3. **When tests are checked.** (a) Parsed always, checked and lowered only
   under `--test`. (b) Always checked, dropped before the backend (tests
   cannot rot, every compile pays).
4. **The runner's spelling.** (a) `velo --test [path...]`. (b) A `velo
   test` subcommand, the first subcommand in the CLI.
5. **Assertions.** (a) One `assert`, made to print both operands. (b) Add
   a soft `check` that records and continues. (c) Library tasks
   (`assert_eq`).
6. **Mocks.** (a) `testing.Recorder` now, then `Mock[P]` synthesized by
   the checker. (b) `@derive[mock]` above a protocol minting `MockP` (needs
   decorators on protocols and a minted name). (c) `Recorder` only;
   mocks stay hand-written.
7. **Fallible protocol slots.** (a) Build them before `Mock[P]`. (b) Ship
   `Mock[P]` on sum returns and add `!` later.
8. **The seam for ambient effects.** (a) The session; nothing else in v1.
   (b) Also `@replace[task]` per test program. (c) Also context
   parameters (`using Clock`).
9. **The World (simulate mode).** (a) Build it as designed: overlay,
   journal, discard by default, `commit()` by validated replay,
   `--dry-run`. (b) Discard only: no commit, tests and `--dry-run` only.
   (c) No overlay: a World refuses writes outside a temp directory.
10. **Effects that cannot be undone.** (a) Refused by default; fake, tape
    or pass-through by grant; an outbox only for one-way sends. (b)
    Pass through by default and journal as escaped. (c) Journal every
    send in the outbox and fail any read of a reply.
11. **`@extern` in a World.** (a) Refused unless declared
    `@extern[contained]`. (b) Allowed, journaled as escaped. (c) A World
    cannot be bound in a program with any `@extern`.
12. **A test's default world.** (a) Its own World: overlay, `net` and
    `proc` refused, seeded entropy; `@test[real=[...]]` opts out. (b) The
    real world, a World on request.
13. **Virtual time.** (a) An engine mode, on under `--test`, jumping when
    every task waits on a timer. (b) A manual test clock only
    (`w.advance(5s)`), no auto-jump. (c) No virtual time.
14. **Schedule exploration.** (a) Seeded and PCT schedules at one core,
    shrunk, replayable; the one-core hypothesis validated in the slice.
    (b) Also bounded exhaustive search (DPOR) in v1. (c) None.
15. **The capability fact.** (a) A capability column on every `@native`
    row, `uses:` in `--facts`, a gate for unclassified rows. (b) No
    static fact; a World discovers capabilities at run time.
16. **`@facts` contracts.** (a) A decorator on any task, checked by
    `--test` and `--emit-c`. (b) Only as a call in test modules
    (`testing.facts("m.t", parks=0)`).
17. **Properties.** (a) A parameterised `@test`, generators derived from
    types, tape shrinking, `cases=`. (b) An explicit generator library
    and per-type shrinkers.
18. **Backends.** (a) `--test` runs the VM; `--native` and `--both` opt
    in. (b) Both always.
19. **Fault injection.** (a) Typed: only an error the callee declares,
    scripted (`w.fail`) or seeded (`w.chaos`). (b) Scripted only.
20. **Golden files, tapes, doctests.** (a) Golden files and tapes in v2,
    doctests in v3. (b) Golden files only. (c) None in this epic.
21. **`--changed`, mutation, coverage.** (a) `--changed` in v2,
    `--mutate` and VM `--coverage` in v3. (b) `--changed` only.

### 12.3 The four choices inside the World, as put (DEC-TEST-22..25)

Ruled (a), each (12.1). Each is a detail DEC-TEST-9 (a)
left to this doc's text, put separately because it is a real choice.

22. **How a World is bound.** (a) `with Domain(session=w.session):`, the
    binding DEC-OS-34 designs, with no new `Domain` keyword. (b) A keyword
    of its own, `Domain(simulate=w)`. (c) A block of its own outside
    `Domain`, `with sim.world() as w:`.
23. **What `commit()` validates.** (a) Every lower file the World read or
    copied up must still have its identity (inode, size, mtime); a
    conflict refuses the whole commit (5.2). (b) Only the files it wrote.
    (c) Nothing: the last writer wins.
24. **The journal's grain for files.** (a) One entry per file and kind,
    writes coalesced, content by `w.read(path)` (5.3). (b) One entry per
    write call, with offset and length.
25. **Methods or free functions.** (a) Methods on the World value, a
    named R11 exception (section 13). (b) Free functions, `sim.commit(w)`,
    as `os.chdir` is.
36. **How a World refuses an `@extern` call** (put while S6.1 was built:
    DEC-TEST-11 (a) refuses it unless `@extern[contained]`, but an `@extern`
    has no error channel for IoError 1412). (a) The call faults its caller,
    `@extern: '<symbol>' is refused in a World (declare it contained=True to
    run it there)`, a TaskFault a `Domain(isolate=True)` catches, journaled
    `Refused("extern", <symbol>)`; the check sits before the call in both
    backends (the VM's EXTERN_CALL, the emitted wrapper or direct call),
    after the arguments; `@extern[contained=True]` opts a declaration out.
    (b) Refuse at the binding: `Domain(session=w.session)` faults at its
    open when the program declares any non-contained `@extern`. (c) Pass
    through, journaled as escaped, until `uses:` (S3) refuses statically.
    **Ruled (a)** by the user 2026-11-29.

### 12.4 Put while S4's `@test` keys and S3's leftover were built, ruled (a) 2026-12-01 (DEC-TEST-41..44)

- **DEC-TEST-41: what `@test[memory=]` bounds on the VM.** L6 and G5 say
  the budget is approximate per backend. (a) As designed: `memory=` is the
  native budget, the VM run is unbounded unless `memory_vm=` is given (a
  two-word R6 key naming the backend, adjudicated as `emit_cast` was).
  (b) `memory=` bounds both backends, no `memory_vm`; the user picks a
  number loose enough for both. Recommended (a).
  **Ruled (a)** by the user 2026-12-01.
- **DEC-TEST-42: a test's default memory budget.** 8.5 names one without a
  number. (a) None: only the 10 s virtual deadline is a default.
  (b) A fixed default (e.g. 256MB native), opted out with `memory=0`.
  Recommended (a). **Ruled (a)** by the user 2026-12-01.
- **DEC-TEST-43: how `--test` reports a broken `@facts`.** (a) Each
  contract that does not hold in a selected module (or its `x_test`) is a
  failing row `<module>.<task> @facts` with the reason, counted in the
  summary; the tests still run; `native=` runs the C backend once, on every
  backend's run. (b) A compile error that stops the run, as `--emit-c`
  does. Recommended (a): L6 calls a decline "a failing test".
  **Ruled (a)** by the user 2026-12-01.
- **DEC-TEST-44: what `fails=` means.** (a) An upper bound, as `uses=` is:
  `fails=none`, `fails=IoError` or `fails=[IoError, JsonError]`; the task
  may fail only with errors in the set. An error is named by its bare
  name, as the `--facts` row prints it (`json.JsonError` is `JsonError`),
  so a same-named error of another module matches too. (b) The exact set,
  as `parks=` is exact. Recommended (a). **Ruled (a)** by the user
  2026-12-01.
