<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Teeth checks, parity tools, test-gate rules

## The park-count check

- **The park-count check is RELEASE-SAFE and UNDER-count only.** It was an
  `assert` alone, which compiles out under NDEBUG. What that costs is narrower
  than it first appears: the count comes FROM the emitting walk, so labels and
  dispatch cannot disagree — the real consumer is the `VELO_CG_MAX_TASK_STATES`
  ceiling that keeps a task inside C11's 1023-case limit, so an UNDER-count can
  pass that ceiling while an OVER-count only makes the gate conservative. Hence
  one-sided. **Assert FIRST on a saved predicate, then `cg_fail`** — written the
  other way round the assert is DEAD, because `cg_fail` sets `cg->failed` and
  satisfies the assert's own first disjunct (that shipped, and a review caught
  it). Pinned by a plant, which is the only pin this path can have since no
  `.velo` program reaches it: drop `VELO_AST_FAIL` from
  `node_count_escape_joins`, emit `examples/domain_escape_error.velo` — Debug
  aborts (134), Release declines (1).

## parity.sh takes VELO_PARITY_STDIN

- **`tools/parity.sh` takes `VELO_PARITY_STDIN`**, and BOTH runs open it
  INDEPENDENTLY — never share one descriptor, or the native run drains a finite
  fixture and the VM run gets EOF (a phantom DIVERGE, the false signal the tool
  exists to prevent). An unusable fixture is FATAL (exit 2): both runs reading
  nothing produced identical empty output and reported `PARITY ok`, and a
  DIRECTORY (which is `-r`) read as EISDIR differently on each side and surfaced
  as a DIVERGE. `parity-asan.sh` takes the same variable with the same
  validation — the two must never disagree about what a run is fed.

## Teeth-check with teeth_run.sh

- **Teeth-check with `tools/teeth_run.sh`, never an in-tree `git stash`.** A
  teeth-check proves a new test fails without the fix it pins. Both scripts
  copy the worktree to the scratch root, revert the named files to a
  tree-ish *in the copy* (removing paths that did not exist yet there),
  configure a build there, and run your command — the real tree is never
  touched. (Only `teeth_run.sh` *performs* the build; in `teeth.sh` the
  build is part of your `-r`, which is exactly why it cannot offer the
  freshness guarantee below.) In-tree stash/restore during
  verification is this project's costliest recorded failure class; a copied
  `build/` dir is also useless (its paths are baked to the original tree and
  has produced a false "no teeth" reading). Both revert to **HEAD by
  default**, so they only prove anything about UNCOMMITTED fixes — a
  teeth-check run AFTER its own fix already landed needs
  **`--from=<a commit before the fix>`** (gitea #318; often `<fix-sha>^` —
  note the `=`: a bare `--from <value>` as two separate tokens is refused
  with exit 2 rather than guessed at, because a review found the guessed
  reading silently swallows the next token, which can be another flag or
  one of the trailing revert-target files, leaving nothing reverted and no
  error at all), or the revert is a no-op and BOTH scripts now REFUSE it
  outright rather than build an un-neutered binary and report a confident
  but meaningless verdict: `teeth_run.sh` exits **97**, `teeth.sh` exits
  **4**, and the refusal's own message names `--from`. A file absent at
  the given tree-ish (whether that is HEAD or an older `--from` commit) is
  removed in the copy exactly as a worktree-new file is.
  **`tools/teeth_run.sh` is the one to reach for**, because it OWNS the build
  and can therefore enforce what `teeth.sh` cannot:
  `teeth_run.sh -t <target> -r '<command>' <file-to-revert>...`. It builds at
  **-j8 max and never concurrently with the run**, then **REFUSES to run
  (exit 92) unless every binary the command needs is newer than the revert** —
  the STALE-BINARY TRAP took two scalps, a restore that preserved mtimes
  making the rebuild a silent no-op so the run tested an UN-NEUTERED binary
  and reported "no teeth" — and it runs the command **inside a memory cage**
  (`systemd-run --user --scope -p MemoryMax -p MemorySwapMax=0`, else
  `ulimit -v`; 8G/600 s, both flags), reporting a cage kill as **93,
  DISTINCT** so that a run the box killed is not scored as an answer — under
  the cgroup cage that verdict comes from the cgroup's own `oom_kill`
  counter, so it holds for a runaway grandchild too; under the `ulimit`
  fallback it is best-effort (see the memory bullet above).
  `teeth.sh` remains the VERDICT tool ("has teeth" / "no teeth" in one
  sentence) and is caged too, but it cannot see the stale-binary trap because
  its `-r` owns the build. `tools/teeth_run_selftest.sh` (ctest case
  `teeth_run_tooling`) replants every one of those guards into a failure,
  including the `--from` revert and the no-op refusal.

## A native slice's inner loop is parity.sh and parity-asan.sh

- **A NATIVE slice's inner loop is `tools/parity.sh` and `tools/parity-asan.sh`.**
  A codegen-parity case cannot be written until a shape LOWERS, so every native
  slice starts with a stretch of "does this shape even emit, compile, run, and
  agree with the VM?" over programs that are not yet tests.
  `tools/parity.sh <prog.velo> ...` is that loop in one command (emit →
  concatenate `codegen_driver.c` → compile → run → diff against `velo --quiet`),
  and its exit codes keep the classes apart on purpose: **3 = the backend
  DECLINED** (safe), 4 = the generated C did not compile, 5 = native and the VM
  DISAGREE (never safe). **The comparison is stdout + exit status, PLUS the
  stderr fault line whenever either side faults** (gitea #361: a native fault
  used to carry no message, so a VM/native text mismatch there was invisible
  to this tool) — matched only on the `^velo: .*runtime error` line itself, so
  ASan/compiler noise on stderr never joins the comparison. `tools/parity-asan.sh`
  runs the SAME emit → compile → run pipeline against an instrumented lib set,
  and, once a run is sanitizer-clean, DIFFS it against
  the VM with the same rule (stdout, exit status, the `runtime error` fault
  lines; exit 5): a second copy of this comparison, so a change to the fault-line
  rule here is made there too (`VELO_PARITY_ASAN_DIFF=0` turns it off for a
  memory measurement) (both skip a main-less
  `.velo` as a MODULE, so either can be pointed at a directory).
  **Use the ASan one on every shape a gate-widening newly admits**: the parity
  suite compiles without a sanitizer, so an emitted-C leak or use-after-free
  prints the right answer and passes — #60 slice 3 shipped two such defects past a
  fully green ladder. The `codegen_parity_asan` ctest case now runs it over all of
  `examples/` and SKIPS (visibly, exit 77) when there is no `build-asan/`, so build
  it once:
  `cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address`.
  **`tools/parity-ubsan.sh` is the UndefinedBehaviorSanitizer twin (DEC-548-5)
  and runs BOTH sides**: the emitted C compiled with the parity cflags plus
  `-fsanitize=undefined,float-cast-overflow` against the instrumented libs of
  `build-ubsan/`, run; then the same program on `build-ubsan/`'s own velo (the
  VM side). A `runtime error:` line from either side is the finding (exit 5,
  parity.sh's vocabulary otherwise). Neither parity nor ASan can see this
  class -- a signed overflow, a negated INT64_MIN, a `(int64_t)` cast of an
  out-of-range double print the right answer on every box the suite runs on
  and are the optimiser's to change; the #548 hunt found seven such sites on
  the two backends only this way. The VM side is load-bearing, not a
  convenience: the velo binary is built WITHOUT `-fwrapv`, so its UB is a
  report there, whereas the generated C (and the static-inline runtime
  headers it compiles) carries NO `-fwrapv` since gitea #789 (runtime int
  arithmetic wraps through the `int_ops.h` helpers), so the signed-overflow
  check is live on the native side too and a raw signed operator that comes
  back is a finding there. HISTORY: before #789 the check was disabled for the
  generated TU, and the #585 plant (the slice walk's `1 + INT64_MAX` in
  `cgkeyed.h`) fired on the VM side only.
  The `codegen_parity_ubsan` ctest runs it over `examples/` and the `numeric_`
  corpus of `tests/lang_cases/codegen/` (its first plants) after the
  `ubsan_build` fixture (`tools/ubsan_rebuild.sh`, the one writer of
  `build-ubsan/`, `asan_rebuild.sh`'s twin), and SKIPS (77) without the tree:
  `cmake -B build-ubsan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-fsanitize=undefined,float-cast-overflow -fno-omit-frame-pointer -g" -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=undefined`.
  **Exit 6 = the EMITTER ITSELF CRASHED** (a signal), kept apart from 3 because
  a decline is the one class a caller may ignore and an aborted compiler is not;
  and a run that TIMED OUT on either side is a 5, not a pass — two identical
  hangs satisfied the equality test and were reported as `PARITY ok (both '')`
  until a gate was pointed at `apps-velo/`, whose programs read stdin.
  Both scripts and the CI harness read their compile flags from the ONE file
  `tools/codegen_parity.cflags` (every `-Wall`/`-Wextra` class is fatal there, with
  four measured demotions documented in it), so a hand run can be neither laxer
  nor stricter than the suite.

## Every harness that compiles generated C reads the cflags file

- **EVERY HARNESS THAT COMPILES GENERATED C READS THAT FILE — the unit one
  included (H1).** `tests/unit/test_lang_codegen.c` used to spell
  `-std=c11 -pedantic-errors -fwrapv` inline at a dozen `snprintf` sites and
  got no `-Wall`, no `-Wextra`, no `-Werror`, which made it **structurally
  blind to the class a pin written there was pinning**: EMB5's
  `-Werror=unused-variable` pin PASSED in the unit harness while `parity.sh`
  returned exit 4 on the same program. It now reads the file through
  `tests/test_cflags.h` (the path injected as `VELO_CG_CFLAGS_FILE`, read at
  RUN time so a deleted or gutted file is loud rather than a stale baked
  copy — the reader also refuses a file that has lost `-Werror` or
  `-pedantic-errors`). **So a warning-class pin may now be written as an
  ordinary `assert_codegen` case**, and the old workaround — reaching for
  `tools/parity.sh` because the unit harness could not see the class — is
  gone. Cost: +0.9 % on `test_lang_codegen` (51.3 s -> 51.8 s standalone),
  well inside the suite's own floor. The `-shared -fPIC` fixture compiles in
  that file are deliberately NOT switched: they build hand-written C
  fixtures, not emitted C, and the file is about how EMITTED C is compiled.
  **The fallout was 3 of 850**, and how each was settled is the pattern for
  the next one: two real emitter findings (a `(void)velo__t;` now emitted in
  BOTH entry prologues — the container-of recovery is dead when a void,
  non-fallible entry declares no member, and each struct's member set is a
  five-way disjunction that must not be recomputed on a sixth axis), and two
  cases whose OWN text self-compared (`a >= a`, `a == a`) — rewritten to an
  equal second value and an alias, which pins the identical property and
  **keeps `-Wtautological-compare` fatal**, rather than demoting a class an
  emitter that collapsed two identities onto one C variable would trip.
  Demote only when the warning cannot be a message about the emitter.

## A test that nothing names is not coverage

- **A TEST THAT NOTHING NAMES IS NOT COVERAGE, and two ctest gates now say so.**
  `cases_registered` (`tools/check_cases_registered.sh`) requires every `@case`
  in `tests/lang_cases/*.velo` to be named by some test: a case block is inert
  data that runs only when a helper is passed its name, so an unregistered one
  looks exactly like coverage — comment, program and all — while asserting
  nothing. It found SEVEN dead cases on its first run, one documenting a
  rejection that had since stopped happening. `apps_velo_codegen_parity`
  compiles and runs the velo-written apps: `apps_velo_lower_natively` only
  checked that C came *out* of the emitter, and **`--emit-c` exits 0 on C that
  does not compile**, so an emission check cannot see that class by
  construction — two such Blockers reached review before this existed.

## Two cheap rules

- **Two cheap rules that each cost a debugging round-trip when skipped:**
  write commit messages via a quoted heredoc (`git commit -F - <<'EOF'`) —
  backticks in a `-m` string are command-substituted by the shell and
  silently eaten; and **grep the actual spelling before writing test rows or
  calling an API from memory** (velo bools are `True`/`False` — lowercase
  `true`/`false` lex as the rejected tombstones `KW_TRUE_OLD`/`KW_FALSE_OLD`,
  a parse error; the arena teardown is `velo_arena_fini` not `_destroy`).

## A flake fix is proved under load with flake_hunt.sh

Landings run beside several lane ladders at load 15-20 and above, so a test
must pass under load by construction: it synchronizes on events, never on
elapsed time; it has no "sleep N then check" and no wall-clock threshold; a
timeout is only a generous hang guard. `tools/flake_hunt.sh <ctest-regex> [N]`
runs the case N times (default 20) with the load average held near
`FLAKE_HUNT_LOAD` (default 1 x nproc) by the box's ONE load governor,
`tools/velo_load.sh` (apps-velo/velo_load.velo): the hunt requests
`FLAKE_HUNT_LOAD / nproc`, owned by its pid, and releases it at the end.
Several hunts' requests combine as their maximum, never their sum (hunts
that each burned blind once stacked a box to load 63-127); what the box
carries counts, the command's own threads included (a TSan or many-thread
test is its own load and gets no burners), and the governor adds at most
nproc burners, re-sized every 5 s; each run caged; a skipped case and a
cage kill are never counted as a pass. The summary prints the load each run
saw and the governor request; a killed hunt's request ends at the
governor's next tick, and the governor stands its burners down while a
landing holds a landq lease on the box. `velo_load.sh status` shows the
target, the load, the burners and every request.
`--lease` runs the hunt inside a landq lane lease, so hunts cannot pile up on
the box. A fix is proved when the case fails some runs there
before the fix and passes N of N after it (`flake_hunt_tooling` tests the
harness).

`tools/stress_nightly.sh` (gitea #1622) turns the same harness on the suite:
each night the next slice of a fixed rotation (the concurrency, io,
subprocess, shell and served cases first; `--nights N`, default 7, covers
everything every N nights) runs as one ctest under flake_hunt at 2 x nproc,
inside a landq lease of kind `stress` (one per box; its load holds the box
past `load_max`, so no lease but a landing starts beside it: it belongs in
the nightly window). A case that fails, and
fails again on one retry under the same load, is FOUND UNDER LOAD; one that
passes the retry is reported flaky. FILING IS OPT-IN: only `--file` (or
`STRESS_FILE=1`) files the issue, every other run prints it. `--plan` shows
tonight's slice. A ctest that did not run every case it was given is no
verdict, never a green. Not scheduled yet: enabling it is the user's switch.
