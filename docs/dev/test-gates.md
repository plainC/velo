<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Tests and the ctest gate list


## Tests

Unity framework (vendored in `tests/vendor/`). Three suites:
- `tests/unit/` — isolated unit tests (mailbox, pipeline + control signals, ref, task
  stack, SPSC queue, exception, JSON parser, module registry). POSIX-only
  `test_module_dynamic` `dlopen`s a built `.so` (passed in via a
  `$<TARGET_FILE:...>` compile-def) and needs `ENABLE_EXPORTS` on the test exe so the
  plugin resolves `velo_*` from it.
- `tests/integration/` — full engine+scheduler lifecycle tests (fizzbuzz, Collatz
  scheduler system, work-stealing backoff, task mailbox, velo API, nursery
  spawn/join/cancel). A few drive the **real multi-core engine cluster** on OS threads
  (e.g. `test_work_stealing_backoff`, `test_nursery_system`, `test_nursery_cross_core`
  (gitea #447 S0: 3000 placed children's completions counted exactly), `test_lang_cluster`
  (gitea #447 S1: the `--cores N` lang boot — `velo_lang_cluster_boot` with the tier above
  the cores, 400 children placed round-robin on the cores they ran on, the run ending by
  itself at the group's detection, a deadlock ending with the abandoned count)); call
  `velo_scheduler_reset_ids()` in `setUp` so each case's cluster lands at scheduler ids
  0..N-1. `test_nursery_cross_core` also pins (gitea #447 S2) that a cancel of 200 placed
  children on ONE remote core — three bus lanes' worth — lands on every one: a refused
  `velo_task_signal` is owed on the child's record and re-sent by the owner's next drain.
- `tests/system/` — black-box runs of the built `velo` binary via a Python runner
  (`run_tests.py`): CLI/log fixtures + heuristic `--shell` command checks;

  the `cores` group (gitea #447 S1/S4) runs a `parallel for` checksum program at the
  default, `--cores 1/2/4/8` and `VELO_CORES=4` (the same total every time), the
  3000-child burst at 8, 64 placed children printing 50 long lines each at 4 with no torn
  line (the shape a byte-wise-write plant tears; 400 one-liners did not), the boot's INFO
  line plus the join's per-core `ran N task slices` lines with BOTH cores busy (the one
  row that sees placement switched off — every checksum stays green on one core), an
  empty/malformed `VELO_CORES` running single-core, 64 children setting and reading the
  locked session cwd, and `--debug`/`--dap` forcing one core

  — plus, since S1n, the NATIVE twin where the harness has a compiler and the libs
  (`cores_native_*`: the same programs emitted, compiled with the parity flags and run
  with `VELO_CORES` — the checksum at 1/2/4/8, the burst at 8, the print and cwd rows at
  4, and `cores_native_placed_2`, the native discrimination line: `VELO_SCHEDSTATS`'s
  per-scheduler slice counts with core 1 busy, since an emitted binary logs nothing below warning)

  — and, since S2 (the parking children: the stdlib HTTP server's handlers),
  `cores_http_1/2/4` + `cores_native_http_1/4` (`scripts/cores_http.velo`: the server's
  per-connection handlers PLACED under 8 one-shot + 8 keep-alive clients pinned on core 0,
  every reply a checksum the client recomputes, a faulting handler closing only its own
  connection, a graceful stop draining an in-flight request — the same four lines at every
  N),

  `cores_http_placed_2` (the S2 discrimination line: core 1 ran handler slices),

  and `cores_deadline_1/4` + `cores_native_deadline_4` (`scripts/cores_deadline.velo`: a
  `with Domain(300ms)` and a `d.cancel()` each reaching sixteen placed 5 s sleepers on other
  cores, both blocks closing in well under the sleeps — the cross-core signal path and its
  bus-refused retry),

  and, since S3 (the channel across cores), `cores_chan_1/2/4/8` +
  `cores_native_chan_1/4/8` (`scripts/cores_chan.velo`: 500 placed senders into one
  channel the owner drains, struct-with-str elements through the envelope path, eight
  feeders parked on a `Chan(cap=4)`'s per-home send waiters, a close from another core, a
  contained fault, a deadline and a `d.cancel()` reaching senders parked on a full channel,
  a receiver and a sender woken by a remote close — the same eight checksum/clock lines at
  every N),

  `cores_chan_placed_2` (the S3 discrimination line) and `cores_chan_race_4/8` +
  `cores_native_chan_race_8` (`scripts/cores_chan_race.velo`: a `Chan(cap=2)` under eight
  placed feeders for 200 rounds — the checksum and zero overshoots of the cap, the shape
  that raced before the wake claim and the slot reservation),

  and `cores_chan_ask_4/8` + `cores_native_chan_ask_8` (`scripts/cores_chan_ask.velo`:
  #207 request channels across cores — sixteen placed askers on a bounded `Chan[int, int]`
  against one pinned resource, the replies' checksum),

  and `cores_chan_ask_close_1/4/8` + `cores_native_chan_ask_close_4/8`
  (`scripts/cores_chan_ask_close.velo`, gitea #479: a close fails the calls still queued
  on a request channel, and the askers racing it from other cores, instead of parking them
  forever — sixty-four placed askers, eight answered, the program ends),

  and `cores_chan_ask_return_1/4/8` + `cores_native_chan_ask_return_4/8`
  (`scripts/cores_chan_ask_return.velo`, gitea #479 DEC-479-1 (c): a resource that RETURNS
  without closing — once the run is quiescent with main joining, its queued calls fail
  (the termination group's quiescence hook across cores) — and a successor that must still
  drain a queue whose supervisor runs),

  and `cores_deadlock_1/2/4` + `cores_native_deadlock_1/2/4` (`scripts/cores_deadlock.velo`,
  gitea #482: eight placed feeders on a `Chan(cap=1)` nobody drains — a deadlock is
  reported as `velo: runtime error: deadlock: ...` with exit 1 and no stdout, never a
  silent exit 0), and `cores_deadlock_finalize_1/2/4` + `cores_native_deadlock_finalize_1/2/4`
  (`scripts/cores_deadlock_finalize.velo`, gitea #488: the same shape with a `defer` in
  every task — every parked feeder's cleanup runs on its own core, then main's, at any
  core count),

  and (gitea #460) `cores_https_1/2/4` + `cores_native_https_1/4`
  (`scripts/cores_https.velo`: `http.serve_ready_tls` with its handlers PLACED since
  DEC-460-1 (b) — each borrows the `TlsContext` the server loop owns — against HTTPS
  clients placed across cores — checksummed replies over a TLS session each, a contained
  fault, a silent client dropped by the #481 handshake deadline, the accepted count after
  a graceful stop; TLS builds only),

  `cores_https_placed_2` + `cores_native_https_placed_2`
  (`scripts/cores_https_placed.velo`, the #460 discrimination line: main is the only
  client and the server loop is pinned by the context it owns, so core 1 runs slices only
  if the TLS handlers were placed);

  `why_pinned_traces_each_spawn` (diag) pins `--why-pinned`'s rule ids (`body-chan-recv`,
  the parking verdict for a sending child, and that the retired `arg-chan`/`body-chan`
  never print).

  Also registers the UNIX-only ladder gates:

  `examples_lower_natively` / `apps_velo_lower_natively` (`tools/count_native.sh` — every
  program must EMIT native C, the over-decline gate),

  `apps_velo_codegen_parity` (which also COMPILES and RUNS it — emission alone cannot see
  uncompilable C),

  `cases_registered`,

  `stdlib_lister_only` (`tools/check_stdlib_lister.sh` — the stdlib is listed only through
  `tools/stdlib_files.sh`: a flat `stdlib/*.velo` glob or a non-recursive CMake GLOB misses a
  package's modules, docs/packages-design.md section 8),

  `spdx_headers` (`tools/check_spdx.sh` — every tracked source file (`.c` `.h` `.inc` `.spec` `.velo`
  `.py` `.sh` `.cmake` `.awk` `.velosh`, `CMakeLists.txt`; `.md` under `docs/`) in a directory
  `tools/check_spdx.areas` names carries EXACTLY ONE comment-shaped `SPDX-License-Identifier` line
  stating the license the table's first matching row gives it, the whole expression compared,
  within its first 5 lines (a C file: inside its first comment block, and a `//` block must be
  unbroken up to the line; a `.md` file: an HTML comment, so a listing is not a header). `skip` rows
  are third-party code. **A new file under `src/velo/lang/` or `include/` is `tool` by the table's
  last rows; a runtime one needs its own row.** The boundary is checked too: the sources of
  `velo_core`, `velo_lib` (lisp* excepted), `velo_lang_rt` are `runtime` and those of `velo_lang`,
  `velo_apps` are `tool`; every project header a runtime file includes is `runtime`;
  every header generated C can name is `runtime`. A generated file gets its line from its source
  (`emit_source_license`, `tools/check_emit_license.sh`); a table in `tools/tables/` prints it.
  Exceptions are `<path> <reason>` rows in
  `tools/check_spdx.allow` (today: the five `tests/fmt_cases/*.velo` velofmt fixtures,
  whose bytes are the test); a reasonless entry, one naming no scanned file, and one whose
  file now passes all FAIL, so the list only shrinks. Adding a header to a `.velo` fixture
  shifts every position pin on it by the header's two lines — re-pin, do not exempt. Its
  teeth are `spdx_headers_tooling`, `tools/check_spdx_selftest.sh`, which plants each
  defect into a throwaway tree),

`text_eol` (`tools/check_text_eol.py`): a stdio text write to stderr or stdout, or any write in a file whose writes are messages (`src/velo/apps`, the reports, the log), goes through `velo/text_out.h`; data says `text-eol: data` on its line. Checks itself on a planted tree each run.

`win_exports_def` (`tools/win_exports_def.sh`): relinks build-win's `velo.exe` with the `.def` MSVC links in place of `--export-all-symbols`, and resolves a stdlib and a module host `@extern` through it on the VM under wine. `host_exports_complete` reads `modules/` as well as the stdlib.

`ctest_floor_tooling` (`tools/ctest_floor_selftest.sh` -- gitea #883: `tools/verify.sh` and the pre-commit hook refuse a ctest below 3.21 in one line naming the version found; stub ctests on PATH: 3.15, 3.20 and 2.8 must be refused, so must an unreadable version line and a ctest that fails to run; 3.21, 3.28, 4.0, an rc and a vendor suffix pass), `win_unit_tests_tooling` (`tools/win_unit_tests_selftest.sh` — gitea #884: `win_unit_tests.sh` runs only the targets in `build-win/tests/registered_exes.txt`; a stub `wine64` records what ran, a planted orphan must be warned about and not run, an unregistered named integration binary, an unreadable list, an all-skipped run, a binary whose Unity summary counts a failure while wine exits 0, and a binary that exits 0 with NO Unity summary (an output cut short; census 2026-11-02: every runnable binary prints one) must FAIL).

`vm_run_syscalls` (`tools/check_vm_run_syscalls.sh` — gitea #937: a VM run makes the scheduler's wakeup pipe in ONE `pipe2(O_NONBLOCK|O_CLOEXEC)`; under `strace -f` the run holds no flagless pipe and no `F_GETFL`/`F_SETFL`. Counts syscalls, never time; skips 77 off Linux, without strace or when ptrace is refused).

  `faultmsg_census` (`tools/faultmsg_census.sh` — gitea #544 S2: every `faultmsg.h` row is
  read by BOTH backends, no row's wording is spelled again as a literal, every fixed wording
  fits the 160-byte message buffers, and (gitea #575) no native fault latch is TEXTLESS
  unless its `TEXTLESS_OK` allow-list entry says why; `-v` lists the VM-only wordings and
  the allow-listed textless latches; its teeth are `faultmsg_census_tooling`,
  `tools/faultmsg_census_selftest.sh`, which plants a textless latch in a copy),

  `checker_verdict_census_tooling` (`tools/checker_verdict_census_selftest.sh` — gitea #743
  S0, the self-test of a SLICE TOOL, not a gate: `tools/checker_verdict_census.sh [-o out.tsv]
  [-j N<=4] [-r root] <velo>` runs `velo --why-pinned` caged (2 GiB cgroup, 60 s clock, bounded
  output file) over every `# @case` split out of `tests/lang_cases/**` plus every other
  `.velo` under `examples/`, `apps-velo/`, `modules/`, `tests/`, and writes one sorted row
  `path<TAB>rc<TAB>first-error` each; `--diff a.tsv b.tsv` prints changed verdicts and exits 1
  on any. A killed run is a NAMED row (`RUNAWAY(time|memory|output)`, `CRASH(signal N)`) and
  exit 3. Run it before and after a checker change and explain every changed row; the
  baseline lives under the scratch root, never in the tree; a full census is ~4 min on an
  idle box. The self-test uses a stub binary that runs away, on a seven-program fixture),

  `host_exports_complete` (`tools/check_host_exports.sh` — gitea #129/#304: the EXPORTS
  `.def` an MSVC `velo.exe` links, which `cmake/host_exports.cmake` derives from the
  stdlib's host `@extern` task bindings (no `lib=`/`module=`), must equal an independent
  line-based re-scan of the same sources; a missing entry fails only on MSVC, at run time,
  so this is its only Linux-side pin; every run it also proves its teeth: a copy with one
  entry deleted must compare unequal, a throwaway stdlib with comment- and
  decorator-separated bindings must be exported and found by both scanners, and an
  `@extern` on neither a task nor a struct must make the generator refuse),

  `dynamic_exports` (`tools/check_dynamic_exports.sh` — gitea #907: the velo executable's
  dynamic symbol table; a name with no `velo`/`_` prefix, or one a tool archive defines,
  needs a reasoned row in `tools/dynamic_exports_allow.txt`, since a dlopened library binds
  to the executable first; every run a planted name must trip each check;
  docs/dev/architecture-layers.md#what-the-executable-exports),

  `loopback_ports_unique` (`tools/check_loopback_ports.sh` — gitea #137/#456: a loopback
  test case (`raw_socket_*`/`native_http_serve_*`/`tls_*`/an `examples/*.velo` socket
  demo) must bind an EPHEMERAL port (`listen(0)`/`serve_ready(0, …)` + the port over the
  ready channel) — the gate now FAILS on any fixed port literal outside its ALLOWED list
  (only the `listen(5000)` shadowing decoy), since two clones running the suite at once
  collide on a fixed port; it also still requires any remaining literal to be unique
  tree-wide — two DIFFERENT cases sharing a port collide when they run concurrently under
  `-j16` or across two clones, which #137's census found LIVE (two pairs in
  `tests/lang_cases/codegen.velo` shared a port). See `docs/loopback-tests.md` for the
  full rule: the port-uniqueness half, AND the canonical fix for the OTHER half of #137 (a
  one-shot `sleep`-then-`connect` racing the peer's `listen()`) — a `Chan[int]` READY
  SIGNAL the server `send`s right after `listen()` returns and the client `recv`s before
  its one `connect()`, no sleep and no retry, which lowers natively on both backends since
  a channel already crosses a `spawn` boundary by reference; a bounded connect-retry
  (10x20ms, `native_http_serve_incomplete_no_hang`'s own pre-#137 shape) remains only for
  the handful of cases whose server is the stdlib `http.serve()` itself (no test-owned
  hook between its `listen()` and `accept()`) or that declined the channel shape outright
  (`classifier_serve_round_trip` — a `Chan[int]` cannot cross a PLAIN SYNC CALL to an
  async callee today, `docs/loopback-tests.md`'s own decline text),

  `passes_generated_fresh` (`tools/check_gen_fresh.sh` — a CHECKED-IN generated unit
  must match its source: it re-emits the compiler passes under `src/velo/lang/passes/`
  with the just-built velo and diffs. They are checked in because the compiler needs
  them to compile anything (docs/two-stage-build.md), so nothing else in the tree ever
  reads the `.velo` again — an edited source nobody regenerated, OR a codegen fix, would
  both ship silently under a green ladder. It leans on emission being byte-DETERMINISTIC
  — BY CONSTRUCTION since gitea #233 removed the emitter's clang-format pass; if that ever
  stops being true this gate is the DETECTOR, and the fix is the emitter, never a looser
  comparison; `--fix` (gitea #318) regenerates every stale unit it finds in place and the
  gate's own failure message prints the resulting one-line "fix all" command),

  `prelude_tokens_generated_fresh` (`tools/check_prelude_tokens_fresh.sh` — the
  checked-in `src/velo/lang/prelude_tokens.gen.c`, the embedded prelude lexed once so a
  compile copies its tokens instead of lexing it, must be what the just-built
  `velo_prelude_tokens_gen` writes; at run time a stale table is only slow, never wrong
  (the loader checks the source hash and lexes, with a note in a Debug build), and
  `test_lang_prelude` fails on it too; `--fix` rewrites it),

  `docgen_fresh` (`tools/check_docgen_fresh.sh` — every checked-in generated doc listed in
  `tools/docgen/manifest.txt` (`<page> <generator>`, the generator a script that writes the
  page on stdout) must match what its generator writes now; today `docs/cli.md`, rendered
  from `include/velo/cli_options.spec` by `tools/docgen/cli.sh` (`gcc -E -P` over
  `tools/docgen/cli.md.in`); a new generated page is one manifest row; `--fix` rewrites a
  stale page; `docgen_fresh_tooling` replants the stale and failing-generator cases and the tree rows (a row whose output ends in `/`: `docs/api/`, the generated API reference from `tools/docgen/api.sh`, which needs `--velo`; `docgen_api_tooling` pins its cross-check with `api_documented`; **a diff that changes a public header or a stdlib module runs `check_docgen_fresh.sh --fix`**), and
  `test_cli` pins the page's Environment column against `cli_env_exempt`),

  `two_stage_build` (`tools/check_two_stage_build.sh` — the shell and its command modules
  are emitted at build time by `velo_stage1` (docs/two-stage-build.md); an incremental
  build cannot see a missing ordering edge, so this configures a FRESH build directory on
  the scratch volume, builds `velo` alone and runs one caged shell line through it; it
  also refuses a checked-in `modules/*/*.gen.c`. Group `two_stage` of
  `tools/ladder_paths.tsv`),

  `check_gen_fresh_tooling` (`tools/check_gen_fresh_selftest.sh` — the self-test for
  `--fix`'s write path, on the `cases_gate_tooling` pattern: a fake one-line `velo`
  stand-in against a throwaway `modules/` corpus under mktemp, never the real one),

  `emit_deterministic` (`tools/check_emit_deterministic.sh` — the STRUCTURAL proof of that
  same claim, direct rather than incidental: emits a handful of representative programs —
  one with `@extern`, one with generator lowering, one `--emit-module` unit — twice, once
  with the ambient PATH and once with PATH scrubbed to somewhere nothing resolves, and
  byte-compares; teeth-planted by reintroducing a `system("clang-format -i …")` call in a
  scratch copy, which the gate then fails),

  `emit_deterministic_tooling` (`tools/emit_deterministic_selftest.sh` — an emitter that
  prints nothing on both runs byte-compares equal and used to pass the gate above; the row
  pins that an EMPTY emit fails by name, gitea #532),

  `value_tag_reads` (`tools/check_value_tag_reads.sh` — gitea #72: built in S0 to prove no
  bare read of the VM value's runtime tag existed outside `VELO_LANG_VALUE_TAG_READ()`,
  NARROWED by S5 (docs/vm-debox-design.md §R8) to the CELL: the bare value view
  `velo_lang_value_t` has no tag left, so the compiler proves no uniform-tag reader
  exists, and the gate fails on a bare `.tag` read of a `velo_lang_cell_t` in its fixed
  file list (dot form; writes and a same-line write-then-read handled per occurrence) and
  PINS the count of `VELO_LANG_CELL_TAG_READ(` reads (45 at S5) — a slice that adds or
  retires one updates the pin in the same commit),

  `value_tag_reads_tooling` (`tools/check_value_tag_reads_selftest.sh` — its self-test:
  a planted bare `.tag` read in each scanned file goes red, a write / a comment / an
  unrelated struct's `->tag` stays green, a missing or unlisted file fails loudly, the
  count pin fails both ways),

  `ptrie_node_seam` (`tools/check_ptrie_node_seam.sh` — gitea #29, the ptrie's
  node-access seam, docs/shared-collections-runtime.md §7.2 (f):
  `src/velo/lib/ptrie_node.inc` poisons the node field names after its accessors
  (`#pragma GCC poison`), so a walker in `ptrie.c` that reads a field does not
  compile. Compiles `ptrie.c` clean, then a copy with a planted read of each field,
  which must fail on the poison; skips 77 on a compiler that is not GCC/clang),

  `conflict_markers` (`tools/check_conflict_markers.sh` — gitea #1857: fails on an ADDED line
  that is a git conflict marker (`<<<<<<< `, a bare `=======`, `>>>>>>> ` at column 0) in
  any text file; a binary is skipped. Base as `comment_hygiene` (`$VELO_CONFLICT_BASE`, then
  `tools/upstream_base.sh`, `HEAD~`, the empty tree), diff base -> working tree plus untracked
  files; `--cached` judges the staged diff and is what the pre-commit hook runs. A `docs-gates`
  row wakes it in the docs tier. A landing driver runs it too) and `conflict_markers_tooling`
  (`tools/check_conflict_markers_selftest.sh`: planted markers in throwaway repos),

  `comment_hygiene` (`tools/check_comment_hygiene.sh` — gitea #836/#848, the gate behind
  the repository's comment rule. Judges ONLY the comment lines a diff ADDS to `src/` and
  `include/` C comments (`*.gen.c` / `*.gen.h`, `tests/vendor` and `tests/` excluded):
  fails on an added issue number (`gitea #NNN` or bare `#NNN`; `TODO(#N)` / `FIXME(#N)`
  are exempt) or a history phrase from one fixed list — used to, previously, no longer,
  formerly, the old, it turned out, was a regression, before the fix / before #N, was a bug,
  the review found, (re-)review Blocker, slice N (`is used to <verb>` is contract prose
  and is not counted) — printing bounded `file:line` hits. No global pins. The base is `$VELO_COMMENT_BASE`, else
  `tools/upstream_base.sh` (`VELO_LAND_BASE`, else the merge base nearest HEAD among origin/master and the pushed gitea/master, both refreshed from a local-directory origin), else `HEAD~`, else the empty tree; the diff is
  base -> working tree (staged, unstaged and untracked files count), so a clean tree at
  its base adds nothing and passes. `--report <root>` is the whole-tree count (exit 0)
  for the gitea #837 sweep. Reads sources only, writes hits to a temp file and reads back
  a bounded excerpt),

  `comment_hygiene_tooling` (`tools/check_comment_hygiene_selftest.sh` — its self-test over
  throwaway git repos: an added `gitea #N` / bare `#N` / history phrase goes red, `TODO(#N)`
  / `FIXME(#N)`, a removed ref and an unchanged existing ref pass, a string literal,
  `.gen.c` / `.gen.h` and a `tests/` comment are ignored, uncommitted and untracked
  additions count, the `HEAD~`, empty-tree, `origin/master` and `VELO_COMMENT_BASE` bases
  work, `--report` exits 0, a root without `src/` fails loudly),

  `doc_links` (`tools/check_doc_links.py`, user ruling 2026-12-01, gitea #1682 — every
  relative markdown link in `docs/**/*.md`, `CLAUDE.md`, `NEWS.md` and `README.md` names an
  existing file or directory, and a `#anchor` (own page or target `.md`) is a heading of it
  by GitHub's slug rules (lowercase, punctuation dropped, spaces to `-`, a repeated heading
  suffixed `-1`, `-2`) or an explicit `<a id=...>`. Bold text is not an anchor, so a link to
  a `**Term.**` bullet is a finding. Fenced code blocks, inline code spans, URLs and bare
  words (`](d)`) are skipped. Read-only, python3 `-I` only, about 0.3 s; prints
  `BROKEN <page>:<line> -> <target> (<why>)` and a count line. The `docs-read-links` row of `tools/ladder_paths.tsv` wakes it, with
  its self-test, on any `docs/*` / `*.md` diff or a diff to the checker itself, so it runs in the docs tier),

  `doc_links_tooling` (`check_doc_links.py --selftest` — planted fixtures: a broken relative
  link, a broken anchor, a bold-text pseudo-anchor, a broken self anchor and a dead directory
  link each go red; valid links, a duplicate-heading `-1` anchor, an explicit `<a id>` and
  links inside a code fence or code span pass, a root without `docs/` exits 2). Scope: `docs/**`,
  `CLAUDE.md`, `NEWS.md`, `README.md` only; reference definitions and `"title"` links are not read),

  `msvc_hygiene` (`tools/check_msvc_hygiene.py` — what MSVC (cl, `-std:c11`) refuses and GCC,
  clang accept (the MinGW cross-build reproduces only part of it), so it surfaced in the
  maintainer's by-hand MSVC run. Whole tree (tracked `*.c` / `*.h` / `*.inc` under `src/`, `include/`, `tests/`, `bench/`,
  `modules/`; `*.gen.*` and `tests/vendor` excluded), python3 only: (1) an identifier a Windows
  header defines as a macro (`small` from rpcndr.h, `near`, `far`, `hyper`, `interface`
  anywhere in code, and the capitals `IN OUT OPTIONAL CONST VOID ERROR DELETE`
  as a declarator name; comments and string literals do not count; `msvc-ok` on the line
  exempts it), (2) a static-storage aggregate or scalar (`static`, or file scope) initialised from a
  `static const` variable (not a constant expression in ISO C, error C2099; make the
  strings macros, or move the aggregate into a function without `static`). The name list
  is the observed set; untracked files are scanned too. It
  first checks itself on a planted tree, and `msvc_hygiene_tooling` runs that check alone.
  `tests/test_helpers.h` defines `WIN32_LEAN_AND_MEAN` before `<windows.h>` so the rpcndr.h
  macros never reach a test TU either; a TU that includes `<windows.h>` itself (or
  `<winsock2.h>`) before it still gets the full header, which is what the gate covers),

  `velosh_shellcheck` (`tools/check_velosh_shellcheck.sh` — gitea #10: every `.velosh` under
  `tests/` through `shellcheck --shell=sh --severity=warning`; skips 77 without it), and
  `velosh_shellcheck_tooling` (`tools/check_velosh_shellcheck_selftest.sh` — its verdicts over a
  planted shellcheck),
  `bin_size` (`tools/check_bin_size.sh` — gitea #526: every native program links the
  runtime, so its growth is every program's. For each `tools/bin_size_allow.txt` row
  `<program> <build-type> <ceiling> <reason>` naming this build's type it builds the program
  with `velo --emit-exe` (caged; nothing is run) and fails when GNU `size` text + data is
  over the ceiling: trim, or raise the row with the reason. More than 15% under prints a hint
  to lower it (`$VELO_BIN_SIZE_SLACK`; cage `$VELO_BIN_SIZE_MEM_KB`). The rows are Linux
  x86-64 GCC numbers: the emit runs with `CC`/`VELO_CC`/`CFLAGS`/`LDFLAGS` unset, and it skips
  77 on another platform, an instrumented tree (`-fsanitize` in `CMAKE_C_FLAGS`), no build
  type, no row for it, or no GNU `size` and `strings`. It also fails when the tree's absolute
  path is among a program's loadable bytes (`strings -d`; gitea #2097): `__FILE__` is
  repo-relative (build-options.md, "Repo-relative `__FILE__`"), and the program is named from
  the root, so the measurement is the same in every clone. The ladders build Debug, so they
  check only the Debug row; `tools/release_report.sh`'s `binsize` section checks the Release
  row on its Release tree), and `bin_size_tooling` (`tools/check_bin_size_selftest.sh` — the gate's verdicts over
  a fake velo and a throwaway root),
  `file_size` (`tools/check_file_size.sh` — gitea #856, token hygiene: a file too big to read
  in one pass costs every session. Judges ONLY files the diff touches under `src/ include/
  tests/ docs/ tools/` (`*.gen.*`, `tests/vendor/`, `docs/reports/` excluded). Thresholds
  3000 lines for `.c .h .inc .velo .py .sh`, 1500 for `.md` (`$VELO_FILE_SIZE_CODE` /
  `$VELO_FILE_SIZE_DOC`). Fails when a NEW file exceeds its threshold, or an EXISTING file
  over its threshold has more lines than at the base, unless `tools/file_size_allow.txt`
  has a `<path> <ceiling> <reason>` row. The row is a per-file line-count CEILING (user
  ruling 2026-10-30) with a fixed SLACK of 100 lines (`$VELO_FILE_SIZE_SLACK`, user ruling
  2026-11-16, gitea #1290): a listed file at or under ceiling + 100 passes (over the ceiling
  it prints a stderr note), so lanes growing one file by under 100 lines in total never
  edit the same row; the writer who takes it past ceiling + 100 fails and owns the fix:
  shrink the addition or split the file as a pure move. THE LIMIT IS HARD (user ruling
  2026-12-04, gitea #1998): the diff may not RAISE a row's ceiling or ADD a row, compared
  with the base's `tools/file_size_allow.txt` (a lowered or deleted row is fine).
  A shrink passes and prints a stderr hint to lower the
  ceiling (or to delete the row once under the threshold), a row for a missing file fails,
  and a malformed or duplicate row is exit 2; delete the row when the file is split. A
  rename counts as a new file. Shrinking or equal always passes. Base as
  for `comment_hygiene` (`$VELO_FILE_SIZE_BASE`, merge-base, `HEAD~`, empty tree); diff is
  base -> working tree. `--report <root>` lists every over-threshold file and its allow
  state (exit 0)),

  `rewind_census` (`tools/rewind_census.sh` — gitea #1158, NIGHTLY: `velo --why-not-rewind` over
  every velo file in `src/velo/lang/{stdlib,passes}`, `modules`, `apps-velo`, `examples`, `bench`
  and `tools`, caged, `-P4`, ~10 s, against `tools/rewind_baseline.txt`. A scope is
  `<file> <decl> <kind>#<n>`; the baseline holds a `refused` CEILING (all refused loops), a
  count per refusing rule (first escape reason), and one row per loop that rewinds. Fails when a
  baseline-eligible loop no longer rewinds or more loops refuse in all than the ceiling; per-rule
  counts, a shrink and a new eligible loop only hint (a widened rule moves loops to the next rule).
  Lower the
  baseline in the commit that widens a rule (`--write-baseline`), raise `refused` only with a
  reason. A file that does not check alone is an `unchecked <file>` baseline row (a new one fails); a generic task's loops show only where it is instantiated, so a library whose generics are never called concretely shows none. `--table <md>` writes the ranked per-rule table (what blocks the most loops, where);
  the nightly-set row is `nightly-rewind` in `tools/ladder_paths.tsv`),
  `ptrie_kb8`, `ptrie_kb8_asan` (`tools/ptrie_kb_gate.sh` — gitea #1102, NIGHTLY: the ptrie
  K-bucket study build (`-DVELO_PTRIE_KB=8`, off by default so nothing else compiles it) configured
  in `<build>/ptrie_kb8_{plain,asan}`, `test_ptrie*`/`test_qsbr*` built and run there under the
  cgroup cage; `asan` skips (77) without a cgroup scope and leaves out `test_ptrie_heap`, whose
  ASan run is near its ctest TIMEOUT whatever K is; row `nightly-ptrie-kb` has no globs, so no
  diff wakes it in a lane),
  `rewind_census_tooling` (`tools/rewind_census_selftest.sh` — a stub velo: a lost loop, a grown
  total, a stopped-checking file, a runaway fail; a shrink and a new eligible loop hint; 77 without a
  cgroup scope),
  `xml_conformance` (`tools/xml_conformance.sh` — gitea #297 X5, NIGHTLY: fetches the W3C XML
  Conformance Test Suite (`xmlts20130923`, SHA-256 pinned in the script) into
  `$VELO_SCRATCH/xmlconf`, never the tree (DEC-XML-18), curl bounded by clock, size and the memory
  cage; runs `tools/xml_conformance.velo` over xmltest `valid/sa` and `not-wf/sa`, Sun's and
  IBM's not-wf cases and the Edinburgh Namespaces 1.0 tests (plus each case's canonical OUTPUT
  document) on the VM and natively through `tools/parity.sh`, and fails on any row that differs
  from `tools/xml_conformance.tsv` (id, type, ACCEPT / REFUSE / REFUSED-BY-POLICY, the policy, the
  X5 target: `ok`, `miss`, `-`). A parser change that moves a case re-runs it with `--update` in
  the same commit. Offline it skips (77); a download whose checksum differs fails. The nightly-set
  row is `nightly-xmlconf`, woken by `xml.velo` and the census itself),
  `xml_conformance_tooling` (`tools/xml_conformance_selftest.sh` — no network: a `file://` archive
  and a stub velo; an unreachable URL skips, a wrong checksum, a moved case, a failed run and an
  archive without `xmlconf/` fail, `--update` writes a table the next run holds),
  `toml_conformance` (`tools/toml_conformance.sh` — gitea #1597 T3, NIGHTLY: fetches toml-test
  (MIT; tag and SHA-256 pinned in the script) into `$VELO_SCRATCH/tomlconf`, never the tree
  (DEC-TOML-13), curl bounded by clock, size and the memory cage; runs
  `tools/toml_conformance.velo` over every document of the suite's `files-toml-1.0.0` and
  `files-toml-1.1.0` lists on the VM and natively through `tools/parity.sh`, each valid document's
  tree compared with the suite's JSON form, and fails on any row that differs from
  `tools/toml_conformance.tsv` (path, lists, ACCEPT / REFUSE, `match` / `differ`, the target:
  `ok`, `miss`, `-` for an invalid document only the 1.0 list holds). A parser change that moves a
  document re-runs it with `--update` in the same commit. Offline it skips (77); a download whose
  checksum differs fails (on an unchanged tag: GitHub re-compressed the archive; re-verify its
  contents and re-pin). Row `nightly-tomlconf`, woken by `toml.velo`, the modules the census reads
  with and the census itself),
  `toml_conformance_tooling` (`tools/toml_conformance_selftest.sh` — the same teeth as
  `xml_conformance_tooling` over a `file://` archive and a stub velo; row
  `nightly-tooling-toml_conformance`),

  `naming_rules_unique` (`tools/check_naming_rules.sh`: one R<n> numbering across
  `naming.md` and every `naming-rulings*.md`; a garbled row head, a conflict marker or a
  NEWS bullet or heading repeated verbatim fails: what a keep-both merge of two edits to one
  line leaves behind; `naming-rulings*.md` merge with `merge=union`, DEC-1998-1 (2): a union of
  two edits to one row HEAD fails on the repeated number, a union of two edits to one
  CONTINUATION line keeps both versions and is NOT detected, review catches it; NEWS.md stays) and `naming_rules_tooling` (its self-test incl. the real union
  merge through git, gitea #1998),

  `file_size_tooling` (`tools/check_file_size_selftest.sh` — throwaway repos with tiny
  thresholds: new small passes, new big fails, big growing fails, shrinking/equal passes,
  allow-listed growing within the ceiling, within the slack (with the note), at ceiling + slack, past it (says the row cannot be raised), a raised or new row fails, a lowered or deleted one passes, slack 0, slack not excusing a new or unlisted file, the shrink and delete-row
  hints, malformed / duplicate / stale rows, `.gen.c` / `tests/vendor` / other extensions
  ignored, `.md`
  threshold, base override, `--report`, no git -> 77),

  `cases_gate_tooling` (`tools/cases_gate_selftest.sh` — the self-test for the gate above,
  added when it was found to have the SAME hole in a second shape: a DUPLICATE `@case`
  name, which velo_case() used to resolve to whichever copy came first and which the
  registration check cannot see, because a duplicate is "named by a test" exactly as the
  original is and the name list is sorted-unique. Six cases against throwaway corpora
  under mktemp; each replants into a failure, and case 5 pins that the same name in two
  different GROUPS stays LEGAL — the corpus reuses ~110 names across groups),

  `api_documented` (`tools/check_api_documented.sh` — gitea #54 slice a: every PUBLIC
  declaration in `src/velo/lang/stdlib/*.velo` must carry a docstring. The checker's own
  docstring nag never fires for a body-less `@extern`/`@native` row — there is no `:`
  block for a `"""..."""` to live in — so this is the stdlib's existing
  `#`-comment-above-the-row convention (debug.velo is the fullest example) made a hard
  ladder failure, never for a user program; a leading-`_` name is module-private
  (naming.md, #27) and exempt),

  `api_documented_tooling` (`tools/api_documented_selftest.sh` — its self-test on the
  `cases_gate_tooling` pattern, including the mandatory teeth-replant: an undocumented row
  must fail and be named),

  `api_doc_build` (`tools/gen_api_doc.sh` — gitea #54 slice b: builds the Doxygen API
  document, see `docs/apidoc.md` — ONE Doxyfile over BOTH `include/velo`'s existing
  doxygen comments, parsed natively, and `src/velo/lang/stdlib/*.velo` run through
  `tools/velodoc_filter.sh` (EXTENSION_MAPPING parses a `.velo` as Python; the filter
  papers over the rest — `task`/`struct` keywords, `@extern[...]`'s brackets, a fallible
  `-> T ! E`, `mut`, `fail`, postfix `!`). OPTIONAL like `build-asan`/`build-tsan`'s
  compile gates, never a hard ladder dependency: skips 77 without a `doxygen` binary,
  fails loudly only when doxygen itself errors or — doxygen is lenient almost to a fault;
  a missing/renamed `INPUT` is only a WARNING and still exits 0 with a valid empty doc,
  measured directly — when a page from either input set is missing from the generated
  tree. Output goes under `<build-dir>/apidoc`, never checked in),

  `api_doc_tooling` (`tools/api_doc_selftest.sh` — its self-test on the same pattern: a
  throwaway corpus proves the filter reaches the generated HTML for one row per mechanism
  class (an `@extern` row's hoisted comment, a bodied task's docstring, a struct's
  docstring), and the mandatory teeth proof drops the extern row's comment and re-asserts
  the same text is GONE from a fresh run; skips 77 without doxygen),

  `asan_build` (`tools/asan_rebuild.sh` — the ONE writer of `build-asan/`, a
  FIXTURES_SETUP that runs strictly before the three ASan gates so they are READ-ONLY; it
  replaced the RESOURCE_LOCK that merely serialized the in-gate rebuild race; like
  `tsan_build` it fails LOUDLY on a present-but-uninstrumented dir and skips 77 on an
  absent one; it stamps the tree it built, `tools/build_stamp.sh`, which every reader refuses to run without),

  `codegen_parity_asan`,

  `ubsan_build` (`tools/ubsan_rebuild.sh` -- `asan_rebuild.sh`'s twin for `build-ubsan/`, the
  FIXTURES_SETUP of the gate below; 77 absent, 1 on a present-but-uninstrumented dir; it
  stamps the tree it built like its twin, and `parity-ubsan.sh` refuses an unstamped dir),

  `codegen_parity_ubsan` (`tools/parity-ubsan.sh` over `examples/` and the `numeric_` cases of
  `tests/lang_cases/codegen/`: the emitted C under `-fsanitize=undefined,float-cast-overflow`
  against the instrumented libs AND the instrumented VM on the same program; a `runtime error:`
  on either side fails it, since a signed overflow or an out-of-range float cast prints the
  right answer under parity and ASan (gitea #548, DEC-548-5); skips 77 without `build-ubsan/`),

  `small_stack_asan` (`tools/small_stack_asan.sh` — the nests at the 256-level budget on a 1 MB
  stack with an ASan velo, the compiler's largest frames on the smallest stack pinned; skips 77
  without `build-asan/` or a cgroup scope),

  `asan_runtime_tier_{1,2,3}of3` (`tools/asan_runtime_tier.sh K/N` — the unit/integration binaries from
  `build-asan`, because a RUNTIME leak class is invisible to every uninstrumented gate by
  construction; skips visibly without the instrumented build; its debt ledger is PAID and
  NOTHING is excluded; three cases, each every 3rd name of the sorted test list),

  `velofmt_lexer_parity` (+ five siblings; `velofmt_gates_tooling` pins that a missing
  or broken binary, or an empty dump, FAILS them, gitea #513; the libffi SKIP exits 77, read as a ctest skip, gitea #532),

  `include_flags_tooling` (`tools/include_flags_selftest.sh` — `perf_smoke_run.sh` and
  `rss_pin.sh` hand the program's `--include-flags` to the C compiler, as `compiler_report.sh`
  and `parity.sh` do; a stub velo plants a flag, a stub CC logs it and fails, so no program
  runs, gitea #531),

  `perf_smoke` (`tools/perf_smoke.sh` — times every program's `--emit-c` in CPU time
  (user+sys, so a busy box that only queues the emit cannot fail it; the per-file
  wall clock is a load-scaled hang guard) under per-file/total ceilings (times
  `VELO_PERF_SCALE`) and a 2 GiB
  cap; the RUNAWAY detector — a
  quadratic walker, a hung emitter, the 2026-08-14 OOM class `timeout` cannot bound — not
  a 10% regression bench; it sweeps `examples/`, `apps-velo/` and `tests/compile_cost/`,
  programs kept for their compile cost; a big program has its own SLOW ROW, a ceiling
  measured under load, and `perf_smoke_tooling` pins the rows with a fake emitter),

  `perf_smoke_run` (`tools/perf_smoke_run.sh` — the runtime half: a few representative
  native binaries built and RUN under the same cap family),

  `load_scale_tooling` (`tools/load_scale_selftest.sh`, gitea #1041 — the per-file
  clock of every census-style sweep (`count_native`, `decline_census`, `ast_census`,
  `ast_verify_corpus`, `ast_print_roundtrip_smoke`) is `tools/load_scale.sh`'s
  `ceil(base x (1 + load1/nproc))`, capped at 4x (`VELO_LOAD_SCALE_CAP`;
  `VELO_LOAD1` forces the load), times a MACHINE-SPEED factor `max(1, ms/160)` capped
  at 8 (`VELO_SPEED_CAP`; `ms` is a fixed awk loop timed once per host and awk and
  cached a week, written only after a quiet measurement; `VELO_SPEED_MS` forces it),
  the product of load and speed capped at 8 in all (`VELO_SCALE_TOTAL_CAP`), so a busy lane host or a slow box (a 2-core Core 2
  Duo took 17-18 s for a corpus emit) stops failing them while a real runaway still
  dies at the cap. Only SAFETY bounds scale with load: `perf_smoke`'s ceiling
  is a performance claim and does not scale with load or machine speed; a box
  measured slower sets `VELO_PERF_SCALE` (a decimal
  in 1.0 .. 10.0, at most 3 places, never the memory cap). A stub emitter that outlasts the base clock is
  killed idle, passes loaded, is killed past the cap, and fails `perf_smoke` loaded;
  a grep row holds each gate to its decision. The fixed generous clocks of
  `checker_verdict_census`, `query_gate` and `static_report` are not per-file sweeps and
  stay fixed. A new gate deriving a clock from `VELO_PERF_FILE_MS` decides which kind
  it is),

  `scratch_tooling` (`tools/scratch_selftest.sh` — the scratch-root guards, each
  replantable into a failure; it runs in its own mktemp sandbox and never touches the real
  `VELO_SCRATCH`),

  `ladder_paths_tooling` (`tools/ladder_paths_selftest.sh` — the `verify.sh --land` path-rule table
  `tools/ladder_paths.tsv`: each deferred group wakes on its paths only, docs-only, the `_WIN32`
  content rule, `--base`, and against this build's `ctest -N` that every group regex names a real
  case and no case is in two groups, and that `tools/ctest_exclude.sh` refuses the joined
exclude regex of a clean-tree plan, which overflows CMake's 31 regex groups, and expands it to
exactly the base set; a core diff wakes `nightly-tsan` while `tsan_build` stays in the `landing-skip`
regex `--land` excludes)

  `teeth_run_tooling` (`tools/teeth_run_selftest.sh` — (gitea #531: a RETURNED 137/143 with the cgroup's oom_kill counter at 0 is an answer, not a cage kill) the caged teeth runner's REFUSALS:
  a stale binary, a memory runaway, a clock overrun, and (gitea #318) a NO-OP REVERT —
  every named file already matching the tree-ish being reverted to (HEAD by default, or an
  explicit `--from`), which would otherwise build a perfectly ordinary binary and report a
  meaningless verdict. Each replants into a failure; it runs against `-d` copies in its
  own mktemp sandbox, so it makes no repo copy and never touches the real `VELO_SCRATCH`),

  `extern_ticks_tooling` (`tools/extern_ticks_selftest.sh` — the ticks-measuring tool's
  ARMS, never its numbers; skips 77 without a built velo or a GNU date),

  `cores_sweep_tooling` (`tools/cores_sweep_selftest.sh` — gitea #336 pass 2: the `velo
  --cores N` program sweep script's shape and exit codes on a stub velo, the real binary
  at small scale (with its native `VELO_CORES` column since #447 S1n, or a visible skip
  reason), and a wrong-checksum teeth case; never a timing),

  `flake_hunt_tooling` (`tools/flake_hunt_selftest.sh` — the load-flake proof harness:
  pass/fail counting and exit status on stub `-c` commands, usage errors (2), the ctest
  arm on a hand-written build dir (no match and a skipped case are no verdict, 2), and the
  load asked of the box's governor through a stub `tools/velo_load.sh` (the factor, the
  hunt's pid as the request's owner, the release at the end and on a TERM, the factor's cap,
  a refused request as no verdict), the command's cage stopped with a hunt killed by -9 or
  TERM, and the lease option; skips 77 without a user systemd session),

  `velo_load_tests` (`velo --test --both apps-velo/velo_load_ctl.velo` — the load
  governor's rules, gitea #1713, on a fake clock, a model of the kernel's load average and
  the fixture /proc `tests/fixtures/velo_load/proc`: TTL expiry, owner death by pid, a
  reused pid's start time and a zombie, max-not-sum, the nproc cap, holding a target without
  re-arming, the bias on a trend, the damping, a landing lease pausing),

  `velo_load_tooling` (`tools/velo_load_selftest.sh` — a real governor of its own state
  capped at one burner: owner death, the default owner, a governor killed with -9 leaving
  an empty cgroup, a restart, a landing lease standing the burner down, release, idle exit;
  NIGHTLY, woken by the `nightly-velo-load` row; skips 77 without a user systemd session),

  `stress_nightly_tooling` (`tools/stress_nightly_selftest.sh` — the stress nightly on stub
  build dirs at load 0: the rotation order, exclusions (a `landing-skip` case, a sanitizer
  build) and state, a flaky case against one FOUND UNDER LOAD, a cage-killed slice, a ctest
  killed by a signal as no verdict, filing only under `--file` (a stub curl sees every
  call), usage; skips 77 without a user systemd
  session),

  `parity_tooling` (`tools/parity_selftest.sh` — (gitea #543: a returned 127/126 on both sides is parity ok, a real exec failure on both sides is still exit 5) gitea #465: `parity.sh` tells a real signal death from a returned status above 128; a `return 141` program is parity ok, a stub-velo SIGSEGV against an equal returned 139 is exit 5),

  `memory_report_tooling` (`tools/memory_report_selftest.sh` — (gitea #531: a fake build dir whose velo really dies of SIGSEGV pins the `crashed` branch) gitea #388: the real
  `tools/memory_report.sh` over tiny programs into a throwaway dir under the scratch root;
  exit status and SHAPE only, never a number: numeric VM+native peaks, the stdin skip, a
  REGISTERED stdin fixture being fed (`read_input`) and the socket heuristic keying on
  CALLS (an `import http` program with `connect`/`listen` only in a comment is measured, a
  `listen()` caller is skipped), the preamble, `VELO_MEMSTATS` on/off on both backends, a
  planted retention REPORTED, and the LIVE-AT-EXIT column with teeth — an ASan-built C
  fixture planting a never-freed allocation must read > 0 through
  `velo_memcap_lsan_run`/`_parse` and a clean twin exactly 0, and a fake ASan dir whose
  `velo` is the leaker must put that leak in the real report's VM column; skips 77 without
  the cgroup scope cage / GNU time / compiler / libs, and the checks needing `build-asan/`
  (real-build 0/0, the native-column startup-leak plant) or an ASan-capable compiler (the
  planted-leak teeth) print their own SKIP line without them),

  `latency_report_tooling` (`tools/latency_report_selftest.sh` — (gitea #531: the same SIGSEGV pin on the `crashed<N>` branch) gitea #389: report shape,
  the slice hook OFF by default, a network program skipped with a reason, a planted
  no-yield busy loop reading a longer VM slice than its `coop` twin, and (#390 pass 2) a
  planted baseline slice-max reported in the Delta column; skips 77 without a built velo),

  `classifier_numpy_crosscheck` (`tools/classifier_numpy_check.sh`: trains
  `examples/classifier_train.velo` at hidden 0 and 6, replays the `.safetensors` in NumPy
  through `struct` + `json` (tools/classifier_numpy_check.py: format, tokenizer,
  vocabulary mapping, forward pass) and requires velo's own probabilities
  (`tests/system/scripts/classifier_probe.velo`) within 1e-5; skips 77 without python3,
  NumPy or a memory cage),

  `release_report_tooling` (`tools/release_report_selftest.sh` — gitea #390: the
  per-release driver `tools/release_report.sh`, the shared `tools/report_preamble.sh` and
  the delta engine `tools/report_delta.sh`: a busy box is refused, a trial run writes the
  shared preamble plus a section per reporter, `--only`/`--skip` select, a reporter that
  cannot run fails the driver; pass 2: `report_embed_md` demotes headings only OUTSIDE
  code fences, drops the shared preamble rows and re-emits a reporter's own; the
  `compiler` (`tools/compiler_report.sh`: check/emit time, generated-C size, cc time,
  binary size) and `static` (`tools/static_report.sh`: tag-read sites, velo-written
  passes, rewind verdicts by first-escape reason, the Opaque census) sections run through
  the driver over a miniature corpus with their counters asserted, a census regressed
  against its baseline is recorded and never fails the report, and `--baseline`: a PLANTED
  baseline change must appear as a base -> current value in the compiler, static and
  text-mode (bench) Delta columns, reported and never judged — the latency and bench
  reporters pin the same in their own selftests below; exit status and shape only, never a
  measured number; skips 77 without a built velo, GNU time, a compiler or the cgroup scope
  cage),

  `bench_report_tooling` (`tools/bench_report_selftest.sh` — gitea #189 prep: the bench
  report's preamble fields against FAKE fixtures in its own sandbox (on the scratch root,
  since #390 pass 2), a missing bench dir / velo fails loudly, a neutered copy proves the
  empty-field check can fail, and (#390 pass 2) `--baseline` reports a planted change as a
  Delta value; skips 77 without the bench build),

  `gi_bind_tooling` (`tools/gi_bind_selftest.sh` — the GI binding generator's arms against
  the real GLib typelib; skips 77 without libgirepository),

  `ast_roundtrip_census` (`tools/ast_census.sh` — gitea #323 S2: every TASK_DECL in the
  corpus reflect/reify round-tripped through the curated `ast` stdlib module and compared
  structurally, plus the Opaque-coverage census against
  `docs/reports/ast-opaque-baseline.txt`; see `docs/lang/resolved-ast.md`'s own S2 section
  for the full tolerance/decline contract),

  `ast_print_roundtrip_smoke` (`tools/ast_print_roundtrip_smoke.sh` — the print leg's
  (`task_to_source`) own sub-second standalone smoke test over a small curated set, see
  the same doc section),

  `win_build` (`tools/win_build.sh` — COMPILE-ONLY like its tsan sibling: the MinGW cross
  build rotted at HEAD for 31 commits/2 days — test_lang_codegen's !_WIN32 guard drifted
  above ~200 lines of later test functions, undefined refs at link — because nothing built
  it (an unbuilt target rots in DAYS); skips 77 without a bootstrapped `build-win/`, loud
  1 on a present-but-not-cross dir; running the .exes stays the by-hand wine recipe),

  `tsan_cores` (`tools/tsan_cores.sh` — gitea #447 S1: THE FIRST TSAN RUNG THAT RUNS
  SOMETHING: the `--cores N` system rows — `parallel for` children placed across 4 and 8
  cores, the 3000-child burst, 64 children printing 50 long lines each, 64 children
  hammering the locked session cwd, the cluster beside the extern tier — under the
  SanitizeThread `velo` that `tsan_build` (now a FIXTURES_SETUP) compiles, and (S1n) the
  same programs' emitted C compiled with `-fsanitize=thread` against build-tsan's libs and
  run with `VELO_CORES` at 1/4/8 (+ the tier), the burst at 8, print and cwd at 4, (S2)
  the HTTP server program and the deadline/cancel program at 4, and (S3) the channel
  program `cores_chan.velo` at 4 the contention program `cores_chan_race.velo` and the
  request-channel programs `cores_chan_ask.velo` and (#479) `cores_chan_ask_close.velo`
  and `cores_chan_ask_return.velo` at 8, VM and native, and (gitea #1000) the frame-borrow
  program `cores_borrow_frame.velo` at 8, VM and native (the native row exercises the
  keepalive list), and (gitea #460) the HTTPS program
  `cores_https.velo` at 4, VM and native, TLS-gated on the build's VELO_HAVE_TLS; ANY
  ThreadSanitizer report, a wrong checksum or a nonzero exit fails it (OpenSSL's libcrypto
  is excluded by design: `tools/tsan.supp`, `called_from_lib`, whose header gives the #460
  evidence and what it hides); cgroup-caged where a session scope exists, else uncaged
  with the clock (`ulimit -v` is illegal for an instrumented binary); skips 77 without the
  TSan build),

  `tsan_cores_tooling` (`tools/tsan_cores_selftest.sh` — its arms on a FAKE SanitizeThread
  dir with a stub velo: a planted report MUST fail the gate, a wrong checksum and a
  nonzero run too, the environment codes, and the native rows' visible skip on a lib-less
  dir),

  and `tsan_build` (`tools/tsan_build.sh` — COMPILE-ONLY: the SanitizeThread build once
  failed to compile for days unnoticed because no ladder built it; the TSan test suites
  stay red on pre-existing races until queue Q1b fixes them, so this gates compilation and
  grows into a rung then. **Bootstrap once per clone** — `cmake -B build-tsan
  -DCMAKE_BUILD_TYPE=SanitizeThread` — or it skips (77) forever; a present-but-wrong-type
  dir fails loudly).

  and `noffi_build` (`tools/noffi_build.sh`, gitea #1469 — the NO-libffi build: every other
  configuration has libffi, so a symbol defined only under `VELO_LANG_HAVE_FFI` linked
  everywhere and failed with 298 unresolved references on an MSVC host without it. The case
  configures `build-noffi/` with `-DVELO_EXTERN=OFF` itself (no 77 skip: a gate that skipped
  without a hand-made dir gates nothing), refuses a cache that still has libffi, builds it
  through `tools/capped_build.sh` and runs `test_lang_vm`, `test_lang_codegen_{set_algebra,extern_abi,entry_extern_eval,extern_runs,sums_generators,gen_trace,bytes_async_tls,sync_calls_http}` (every shard of each family) and the cheap extern/loader/parity tests there under a memory cage. A case whose VM oracle needs a working
  `@extern` (libc handles) guards itself with `VELO_LANG_HAVE_FFI` and skips;
  `math` and `regex` are `@native` registry rows (over libm and `regexlang`) and run there (gitea #1474), and so are `secrets`, `sys` and `datetime`
  (gitea #1476).
  A `# pin:` of the
  nightly set, woken by the `nightly-noffi` row; not registered in a `VELO_EXTERN=OFF` tree).

  All hook-enforced except `noffi_build`, which is nightly-set.

## Further details


The gates registered by `tests/system/`:

`tests/system/` also registers the UNIX-only ladder gates, all hook-enforced: native lowering (`examples_lower_natively`, `apps_velo_lower_natively`, `apps_velo_codegen_parity`), how a program ends with its streams (`stream_exits`: exit 141 and a quiet stderr per lowering tier, both backends), how it ends on a signal (`stop_signals`: defers, statuses, second signal, deadline, a subprocess tree, a stop during `main`'s spawns, both backends; `stop_row_tooling`: a planted hang leaves no process however its row, the cage or the harness ends), registration/uniqueness (`cases_registered`, `loopback_ports_unique` — the gate refuses a new fixed TCP port in a test (ALLOWED list in the script), literals tree-wide unique; and no sleep-then-connect: use a `Chan[int]` ready signal the server sends after `listen()` and the client receives before `connect()`, see `docs/loopback-tests.md`; prefer `listen(0)` + `sock_port`; a fixed port collides across clones and across a native + a wine run of the same program (gitea #456)), generated-file freshness and determinism (`passes_generated_fresh` with `--fix`, `emit_deterministic`, `two_stage_build`), the runtime/tool link boundary (`runtime_link_boundary`, docs/dev/architecture-layers.md#runtime-vs-tool), the quoted link-line library list (`link_path_space`, `tools/check_link_path_space.sh`: an archive in a build directory named with spaces links through `cmake/velo_quoted_args.cmake` in the codegen harness's link-line shape, by a compiler reached through a path with a space, and the program runs with an argument holding a space; it pins the helper and that shape, not each variable built with it; gitea #2353), API docs (`api_documented`, `api_doc_build`), sanitizer/portability builds (`asan_build`, `codegen_parity_asan`, `asan_runtime_tier_{1,2,3}of3`, `tsan_build`, `tsan_cores` — the `--cores N` rows under TSan, the one TSan rung that RUNS, `win_build`, `win_unit_tests`, `win_system_tests` (the two wine gates weekly-only)), perf/scratch/teeth tooling (`perf_smoke`, `perf_smoke_run`, `scratch_tooling`, `teeth_run_tooling`, `bench_lang_eval_runs`), and the `*_tooling` self-tests of the gates themselves. The complete list with what each pins: docs/dev/test-gates.md.

- **`c_query_goldens` / `c_query_sweep`** (`tools/c_query_gate.sh`): `tools/c_query.py`
  (`docs/dev/c-query.md`). Goldens per row of `tests/c_query_cases/rows.tsv` from two
  cwds, the cache following an edit, 77 with no gcc or no database; refresh with
  `sh tools/c_query_gate.sh <root> <build> golden --update`. The sweep holds a fresh
  index of the real tree to its source. Both skip 77 where the tool cannot run.
- **`query_goldens` / `query_sweep`** (`tools/query_gate.sh`): the compiler queries
  (`docs/compiler-queries.md`). Goldens pin stdout and exit status per row of
  `tests/query_cases/rows.tsv`, from two cwds; refresh with
  `sh tools/query_gate.sh <velo> <root> golden --update` and read the diff. The sweep
  cages every stdlib module and example. A missing or unrunnable `velo` is refused
  (exit 2) and `--update` keeps a golden whose row did not run to its expected status;
  `query_gate_tooling` (`query_gate.sh <velo> <root> selftest`) replants both.

## `system_groups_registered`

Every group of `tests/system/run_tests.py`'s table is a ctest case
`system_<group>`, registered once. The registration reads the group names from
the table at configure time and writes them to `<build>/system_groups_registered.txt`;
`tools/check_system_groups.sh <root> <build>` compares that file with
`run_tests.py --list-groups` and fails on a group with no case, a case with no
group, or a name registered twice, so a new group cannot go unrun (the
`cases_registered` idea for the black-box runner).

## `nightly_labels`

`nightly_labels` (`tools/check_nightly_labels.sh <root> <build>`): the ctest
label `nightly` is exactly `tools/nightly_set.txt`; every `nightly-*` row of
`tools/ladder_paths.tsv` names only listed cases and every listed case has a
row that wakes it.


## `public_tree_tooling`, `public_tree_export`, `public_push_check_tooling`

`tools/public_tree.sh <rev> <dir>` writes the public source tree: `git archive`,
minus the globs of `tools/public_exclude.txt`, refused (exit 1, `file:line`) if a
private address, a home or Windows user directory, a `user@host` login or a
tracker URL remains, if a markdown link points at a dropped file, or if the
export's own `.gitignore` would hide a file. The marker patterns live in the
script (one copy). `public_tree_tooling` (`tools/public_tree_selftest.sh`) plants
each marker, a link to a dropped file and an ignored file in throwaway repos.
`public_tree_export` (`tools/public_tree_export_check.sh`) exports this tree,
configures the export and runs the documentation, license and size gates in it;
no case that runs a dropped script may be registered there. Neither case
exists in the export. Every CMake read of a dropped file and every case that
runs a dropped script is guarded with `if(EXISTS ...)`. The whole proof is by
hand: export, `cmake -B build`, `tools/capped_build.sh build`, `ctest`.

`tools/public_push_check.sh <public-clone> <export-dir>` runs before a release
export replaces the public master's tree. That master is one commit per release
plus small fixes, each made in the private master first; the check
reverse-applies every change the public master made since its last release tag
to the new export (3 lines of context, then 1 matched only in place; never none,
which would match anywhere) and compares a mode change on its own, and refuses
(exit 1, naming the path and its commits) a fix the export lacks or whose lines
were since rewritten (`--accept <path>` after a comparison by hand).
`public_push_check_tooling` (`tools/public_push_check_selftest.sh`) plants each
kind over a throwaway public repository: a missing line, blank line, brace,
mode, file or deletion, a fix whose context repeats, a removed or replaced line
still there, a non-ASCII path, an export inside another repository, a rewritten
fix; neither file is exported.

## `fp_contract_flags`, `fp_contract_flags_tooling`

`fp_contract_flags` (`tools/check_fp_contract_flags.sh <compile_commands.json>
[<substr>]`, GNU/Clang builds only): every compile command carries
`-ffp-contract=off` as its last `-ffp-contract=` flag, so no velo target, the
VM included, fuses `a * b + c` into a fused multiply-add (one rounding where
the VM rounds twice); gcc in GNU mode fuses on an FMA host and ignores the
source pragma in `include/velo/lang/fp_contract.h`. `velo_cmake_app` case 3b
and `velo_cmake_library` case 2b run the same check on the generated unit
`cmake/VeloApp.cmake` and `cmake/VeloLibrary.cmake` compile.
`cmake/VeloModule.cmake`'s flag has no out-of-tree gate yet: its in-tree
targets also get the top-level flag, so reverting it fails nothing.
`fp_contract_flags_tooling` (`tools/check_fp_contract_flags_selftest.sh`)
plants each shape (a missing flag, a later `=fast`, `=on`, a substring that
matches nothing, a missing file) and checks the exit status.
