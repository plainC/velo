<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.5 — pre-tag checklist

This file is the gate (gitea #189, milestone 0.1.5): before tagging, every
item below is either checked off with its evidence or explicitly deferred
with a reason. The release owner fills in the `_TBD_` placeholders.

Scope: gitea milestone 0.1.5, the PUBLIC PREVIEW (gitea #1166): the source
goes to github.com/plainC/velo, and velolang.org and the videos go live on
2026-12-21. The user-visible changes are in `NEWS.md` (`## Unreleased` until
the tag). This file follows the shape of `docs/release-0.1.4.md`.

Two commits, as in 0.1.4:

- **The measured commit**: the version bump to `0.1.5`
  (`include/velo/config.h`, `VELO_VERSION_PATCH 4 -> 5`, the one copy:
  `VELO_VERSION`, `velo/version.h` and `velo --version` derive from it;
  CMake's `project()` carries no version) on top of all the release's code.
  The full ladder, MSVC, the nightlies and every bench run on it, and it is
  pushed before the benches so the Windows and Mac clones can fetch it. Its
  hash is the `Git hash` row of every report. **3f46a6901** (2026-12-18):
  the bump landed as af65b4c68 and the benches waited for the fixes their
  first run asked for (d7df41838 and cd3e7d132 the arena's sensitive
  spans and rewind, ec0a234ac the keyed hash path, 69464a0b2 `html.render`,
  a3c47ccae the per-pass arena scope of a coop loop, 3f46a6901 the dict and
  set probe's keyed flag) and the macOS QoS bench (48867b0cb), so the
  measured commit is the bump plus those (and docs, tools and
  `apps-velo/site/` commits).
- **The tag commit**: follows the measured commit and holds only docs: the
  bench reports, `summary.md`, the cores sweep, the folded and dated NEWS
  and this file checked off. Everything between the two commits is
  docs-only, except three commits that landed after the benches and touch
  no measured path: 4b90e2f8b (velolang.org's server, `apps-velo/site/`,
  which no report runs), 33aaf6cf3 (a shell test row runs `/bin/sh`,
  which macOS has, instead of `/bin/touch`) and e4cafc26e (on Linux the
  subprocess launcher reads SIGCHLD from a signalfd; the launcher starts
  only for a program that spawns a subprocess, or for the shell. No bench
  row or cores-sweep program does; of the release report's memory and
  latency programs, `examples/subprocess.velo` and the apps
  `landq_growth`, `landq_lease` and `loopboard_box` do, and for them the
  change is in the launcher process (a signalfd in place of the SIGCHLD
  handler and pipe), not the measured one; its other files are tests,
  `tools/tsan_lang.sh`, NEWS and `docs/dev`). The reports and
  this file landed in one docs-only commit on top (d4c7404bd), then three
  more: 7639d4240 and 6bfc75aa9 (docs: three NEWS and report sentences
  matched to the measured table; the Windows report's reproduce line) and
  c1cb2b96b (gitea #2253: `examples/model_roundtrip.velo` exited 2 at the
  measured commit because it built a transposed `w1` that `model.load`
  rightly refuses; the example and a test that runs it changed, no library
  code. The release report's memory and latency programs include this
  example: its rows are marked not comparable below), and 1aa6e2dd2 (a
  NOLINT line on the launcher's signalfd helper, which the Mac nightly's
  whole-tree tidy flagged; no code change). NEWS's dated heading is in the
  tag commit.

A gate run on a commit earlier than the measured one says what changed
since and why it was not re-run.

## What 0.1.5 holds (content review, `## Unreleased` on 2026-12-17)

About 340 bullets over the cycle; the NEWS fold (below) trims them to the
release notes. Grouped:

- **Standard library breadth.** New modules: `csv` (reader and writer,
  dialects and `sniff`, encodings, `@derive[csv]`, a C record scanner on
  both backends), `zlib` and `gzip` (DEFLATE over a vendored zlib, streams
  over a File or a Socket, `http.compress_response`, httpclient's gzip),
  `xml` (parse, paths, the pull reader and the feed reader, the writer and a
  streaming writer), `toml` (TOML 1.1, `@derive[toml]`, editable documents)
  and `settings` (layered typed settings), `svg`, `sodium` (a vendored
  libsodium: secret keys, AEAD, boxes, signatures, Argon2id, secretstream;
  BLAKE2b and SHA-2 in `hashlib`), `image` (rasters, PNG, ops, AI bundles,
  `to_tensor`), `markdown` (a CommonMark subset rendered through `html`),
  `supervise` (restarts, replacing the C supervisor), `periodic`
  (schedules as a `for` loop) and `time` (`time.sleep`).
- **Automatic parallel comprehensions** (docs/auto-parallel-design.md): a
  list comprehension the checker proves touches nothing runs on several
  cores with no keyword; `velo --why-parallel` says why or why not; the new
  `touches` fact.
- **Hardening by default** (docs/hardening.md): dicts and sets hash under a
  random per-process key; every network wait has a default timeout;
  bounded request heads, queues, captured output, regex programs, JSON
  depth and macro memory; `velo --profile=hardened|default|trusted`;
  `velo --hash`, `VELO_HASH`, `VELO_HASH_SEED`.
- **Privacy and soundness.** A `_` field, method, module or package is
  private to its module; the soundness fixes are marked `(soundness)` in
  Breaking changes.
- **Tools.** The terminal IDE `apps-velo/ide.velo` (the shell's editor as
  `velo.syntax` and `velo.editor`); vsh's `cd` per session; conformance
  runners for csv, toml and xml; velolang.org's server as a velo program.

## Breaking changes a user hits first

From NEWS `### Breaking changes`; the fold puts these at its top:

1. The statements `sleep <duration>` and `cancel <domain>` are gone: write
   `import time` and `time.sleep(d)`, and `d.cancel()`.
2. The standard module `velo` is now `velo.core`.
3. A `_` field, method, module or package directory is private to its
   module (another module's `x._f`, `x._m()`, `import pkg._impl` are
   refused).
4. Network calls time out by default: `connect` after 30 s, the http,
   httpclient and websocket waits per their new keywords (`io_timeout`,
   `total_timeout`, `ask_timeout`, `message_timeout`; `timeout_ms` is
   renamed), and `None` means no bound; `with Domain(0ms)` faults.
5. Dicts and sets hash under a random per-process key: iteration order is
   still insertion order, but `hash(x)` differs from run to run
   (`VELO_HASH_SEED=<n>` fixes the key for a test).
6. `velo`'s default log level is warning: the engine's info notices are
   gone from stderr unless `--log-level info`.
7. `regex` calls are fallible (`! RegexError`), and an undefined escape is
   refused.
8. The C supervisor (`velo/supervisor.h`) is gone; use `supervise`.

## Known gaps (not blockers; named for the preview's honest framing)

Open 0.1.5 issues at the tag: the two checklists (gitea #189, #1166) and
gitea #2215 (velolang.org's access log, built and deployed; it closes once
the log's first rotation is seen on 2026-12-20). Every other open issue is
on 0.1.6. Known gaps: markdown's subset leaves setext headings, reference
links, autolinks, raw HTML and GFM to #1610 (0.1.6).

## Gates

- [x] **Version bump** to 0.1.5 in `include/velo/config.h`
  (`VELO_VERSION_PATCH 4 -> 5`), in the measured commit: af65b4c68
  (2026-12-18, with the NEWS fold).
- [x] **Benches for new features** (#189 step 3). Rows added to
  `bench/bench_lang_eval.c`: 44 `zlib` round trip (1 MB, levels 6 and 1,
  a streamed inflate), 45 `xml` parse + walk and the reader's events
  (510 KB), 46 an automatic parallel comprehension (the square wave; ONE
  scheduler, so it is the eligible path's one-core cost, not the speedup),
  47 `markdown.to_html` (60 KB). The speedup is measured by the
  `autopar` program of `tools/cores_sweep.sh` (the cores sweep, below).
  Already covered: `csv` (`bench/csv`, the `bench_csv` launcher in every
  report), `sodium` (`bench/sodium`), `toml` (row 42), `svg` (row 43),
  `html` (rows 36-38), the hash levels (rows 39-41). No row, with the
  reason: `image` (its ops and PNG codec are C cores with no speed claim
  beyond that), `supervise` and `periodic` (no speed claim; a restart or a
  period is a clock, not a throughput), the hardening profile (docs/hardening.md:
  the defences cost almost nothing; the hash level, where the cost is, has
  rows 39-41). Rows 44-47 landed as b23c2ade9; the `autopar` program of
  `tools/cores_sweep.sh` (refused unless `velo --why-parallel` reads it
  `eligible`) landed with its selftest green on Linux and the Mac
  (2026-12-17).
- [x] **Full ladder ALL GREEN** on the measured commit (`tools/verify.sh`).
  The nightly's full ladder at 3f46a6901 (2026-12-18 22:25, with the
  weekly set) failed only `tsan_lang_1of5` and `tsan_lang_5of5` (gitea
  #2247, fixed by e4cafc26e); at e4cafc26e the nightly's full ladder is
  ALL GREEN with the weekly set (2026-12-19 03:01). Of the commits after
  it, c1cb2b96b (an example and its ctest) passed its landing ladder,
  and 1aa6e2dd2 (the tag's code parent) a full ladder ALL GREEN (541,
  2026-12-19).
- [x] **Linux nightly green** (`tools/nightly.sh`) on the measured commit or
  a docs-only descendant. 3f46a6901: red (the two TSan shards above);
  e4cafc26e: green (2026-12-19, weekly set ran: 36), not a docs-only
  descendant (see the tag commit above); the commits after it are
  covered by the full ladder above and the macOS nightly below.
- [x] **macOS nightly green** (the Mac mini's `latest.verdict`) on the
  measured commit or a docs-only descendant. 3f46a6901: red
  (`system_shell_pipes`, `system_shell_pipes_vm_e`: the row ran
  `/bin/touch`, which macOS lacks; fixed by 33aaf6cf3, a test row only).
  At c1cb2b96b (2026-12-19, by hand) every test passed (675, weekly
  set 38) and the whole-tree tidy flagged one line of e4cafc26e's macOS
  branch, which 1aa6e2dd2 marks; at 1aa6e2dd2 (2026-12-19, by hand, with
  the weekly set) the verdict is green: rc=0, 675 and 38 passed.
- [x] **Windows nightly green** (`tools/windows_nightly.sh`, MSVC) on the
  measured commit or a docs-only descendant: green at 3f46a6901
  (2026-12-18 22:26, 479/479) and at e4cafc26e (2026-12-19 05:00).
- [x] **MSVC build + ctest clean** on the measured commit: the Windows
  nightly at 3f46a6901 built and passed 479/479. Pre-check at
  f898a9039 (2026-12-17, lane clone w4, Debug, `win_verify.sh`): build
  clean, ctest 478/479; `test_session`'s
  `test_rooted_chdir_through_a_deep_chain` failed on Windows' MAX_PATH
  (its 130-level tree), guarded off Windows by 79cb4f16e (the
  limit itself is gitea #2226, 0.1.6).
- [x] **Cross-build** (`win_build`, #189 step 5) green on the measured
  commit (every lane and landing ladder runs it); the wine gates
  `win_unit_tests` / `win_system_tests` are weekly since 2026-12-12 (the
  MSVC nightly is the Windows gate): the weekly runs at 3f46a6901
  (2026-12-18 22:25) and at e4cafc26e (2026-12-19 03:00) both passed
  `win_unit_tests` and `win_system_tests`; `win_build` passed in those
  runs and in 3f46a6901's landing ladder.
- [x] **NEWS** folded and trimmed into the 0.1.5 notes (an intro, Breaking
  changes first and complete, one user-visible fact per bullet); the 0.1.4
  section archived unchanged as `docs/news/0.1.4.md` and listed at the end.
  Planned for 2026-12-19/20, after the other lanes stop, so no landing
  conflicts with it; folded in af65b4c68 (2026-12-18), with the version
  bump.

## Bench reports (gitea #1486)

Every report runs on the measured commit, on its box when idle (no lane, no
ladder, no nightly; the Mac outside its 22:00 nightly window), from a
Release build with the benches, WITHOUT `--trial`. The same rules as 0.1.4:
every checkout clean (its `Git hash` row reads `clean`; logs and build dirs
outside the checkout); in the release tree run the Linux platform report
first, move `docs/reports/0.1.5/linux` out of the checkout (to
`$VELO_SCRATCH`), run the release report, move `linux/` back, then copy the
Windows and macOS reports in. The platform reports run unpinned; the
comparison with 0.1.4 comes from the pinned Linux release report.

Trial runs (`--trial`, boxes busy, numbers meaningless, never committed)
prove the scripts run:

- Linux, 47800cd59 plus rows 44-47, load 21: `bench_report.sh` green (every
  bench rc=0, rows 44-47 and the `bench_csv` / `bench_sodium` launchers
  present); `release_report.sh --cpus 2,4` green in six sections, but
  **binsize FAILED**: `examples/ack.velo` Release measures 111242 loadable
  bytes against its 110000 ceiling in `tools/bin_size_allow.txt`. The
  ladder's `bin_size` gate checks Debug rows only (gitea #2227), so the
  Release row went stale. Re-measured commit by commit (111,946 at
  2026-12-17 master) and raised to 112800 by 7e463ed6e, the reason
  naming each step: the hash-flooding defence's load-time key draw
  (#1942, +2,135; a lazy draw is gitea #2228), #2030 +528, #24 -104,
  #1362 +793, #2097 -432, #2171 S2 +504, SIGUSR1 #2215 +704, and four
  sub-300 B gaps (+683) as noise.
- Windows, lane clone w4 at f898a9039 plus test_session's guard, MSVC
  Release with the benches: `bench_report.py --trial` rc=0, every bench
  ran. Its `Git hash` row read DIRTY only because `win_verify.sh` writes
  its logs into a lane clone: the final run uses a fresh clone (below).
- macOS, a worktree of the Mac's clone at the 2026-12-17 master (after
  that night's verdict): `bench_report.sh --trial` rc=0, every bench ran.

**Linux** (the desktop, idle):

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
sh tools/capped_build.sh build-rel 8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.5/linux
mv docs/reports/0.1.5/linux "$VELO_SCRATCH/rel015-linux"
tools/release_report.sh --build-dir build-rel --cpus 2,4
mv "$VELO_SCRATCH/rel015-linux" docs/reports/0.1.5/linux
tools/cores_sweep.sh --velo build-rel/src/velo autopar pfor domain \
    > "$VELO_SCRATCH/rel015-cores.txt"
```

- [x] **Linux** `docs/reports/0.1.5/linux/report.md`. Commit, load:
  3f46a6901, 1.18 1.31 2.14 (2026-12-18 21:57).
- [x] **Linux release report** into `docs/reports/0.1.5/` with the Delta
  against 0.1.4 (its default baseline), all sections ok. Commit, load:
  3f46a6901, 0.62 0.59 0.28 (2026-12-19 07:24, `--cpus 2,4`; all seven
  sections ok, 1 h). Three of its `Git hash` rows read DIRTY
  (`docs/reports/0.1.5/`): the report's own output directory, as 0.1.4's.
- [x] **Cores sweep** `docs/reports/0.1.5/cores-sweep.md` (as 0.1.3's): the
  output above with its commit, load and the build; **this is the report
  that carries the automatic parallel comprehension's speedup** (the
  `autopar` rows, next to `pfor`, the same work as a `parallel for`).
  Commit, load: 3f46a6901, 0.41 3.91 4.99 (2026-12-19 00:04, right after
  the Linux nightly); a first run (2026-12-18 22:07, load 0.37) is in the
  file too, and the two differ by about 20% in the 16-core VM speedups
  of autopar and Domain (4-20 ms programs).

**Windows** (the Windows box; its load row is one busy-share sample: start
after three successive CPU samples under 5%), in a FRESH clone at the
measured commit, never a lane clone (`win_verify.sh` leaves its logs in
those, so the report reads DIRTY), every log outside the clone; then copied
into the release tree. On the box (cmd.exe; `%CM%` is the Visual Studio
CMake, `tools/windows_nightly.sh`'s `cmbin`; the box's `origin` must
already hold the measured commit: compare `git ls-remote origin master`
with gitea). `<windows-box>`, `<user>` and `<mirror>` stand for the real
names, which are in `tools/remote_boxes.tsv` (internal, not exported):

```bat
set CM="C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
cd /d C:\Users\<user>\velo-lanes
git clone -q <mirror> rel015-final
cd rel015-final && git checkout -q --detach <measured commit>
%CM% -S . -B build-bench -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows -DVELO_BUILD_BENCH=ON > ..\rel015-final-configure.log 2>&1
%CM% --build build-bench --config Release -- /m:8 /v:minimal > ..\rel015-final-build.log 2>&1
git status --short
```

`git status --short` must print nothing. Then from Linux (`winpy.sh`
holds the box's Python; the report goes outside the clone):

```sh
tools/winpy.sh C:/Users/<user>/velo-lanes/rel015-final build-bench \
    tools/bench_report.py --build-dir build-bench --config Release \
    --out C:/Users/<user>/velo-lanes/rel015-final-out/windows
scp -r <user>@<windows-box>:C:/Users/<user>/velo-lanes/rel015-final-out/windows \
    docs/reports/0.1.5/windows
```

A build or bench on the box takes one of its two remote-ladder slots, so
no `--remote` landing runs meanwhile. Delete `rel015-final`,
`rel015-final-out` and the two logs afterwards.

- [x] **Windows** `docs/reports/0.1.5/windows/report.md`. Commit, load:
  3f46a6901, busy share 1.44 of 16 threads (2026-12-18 21:54), from the
  `rel015-final` clone (fresh, never a lane clone), `git status` empty.

**macOS** (the Mac mini, never 22:00 until that night's nightly verdict;
start once the 1-minute load is under 2 after the build):

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.5/macos
```

- [x] **macOS** `docs/reports/0.1.5/macos/report.md`. Commit, load:
  3f46a6901, 1.71 1.73 1.74 (2026-12-19 07:22, after the 2026-12-18
  verdict), the QoS bench (foreground role).
- [x] **Summary** `docs/reports/0.1.5/summary.md`:
  `tools/bench_summary.py docs/reports/0.1.5 --strict` exits 0 (one commit,
  one version, no DIRTY or TRIAL report, none missing). Its last section,
  written by hand, lists the rulings on the rows below.
- [x] **Against 0.1.4** `docs/reports/0.1.5/vs-0.1.4.md`: an interleaved
  A/B of `bench_lang_eval` on each box, 0.1.4 (1ce017285 plus the
  steady-state wrapper of 4520359b9, so both time a row the same way)
  against 3f46a6901: Linux 5 pinned pairs (median), Windows 3 pairs
  (median), macOS 5 QoS pairs (minimum). Every row over 10% slower has a
  ruling (user, 2026-12-18/19), and the user accepted the table as
  measured on 2026-12-19.

## Release day

- [x] `## Unreleased` in `NEWS.md` becomes `## 0.1.5 — <YYYY-MM-DD>` (the
  tag's date), in the tag commit.
- [ ] Tag `0.1.5` on the tag commit (annotated, like 0.1.4), push the tag
  (main, with the user's OK).
- [ ] `git ls-remote --tags gitea 0.1.5` and `git ls-remote --tags origin
  0.1.5` (the mirror) both list it.
- [ ] The public export to github.com/plainC/velo is built from the tag
  (main; gitea #1166).
- [ ] Close milestone 0.1.5, close #1166, and move #189 to 0.1.6.

## Known costs

**0.1.4's filed issues against the 0.1.5 numbers:**

- #1734 (the front end parses a second module): **better for the floor.**
  `examples/ack.velo` now parses once (parse n 2 -> 1, 369.3 -> 15.3 us) and its
  front-end total is 821.2 -> 350.5 us, which now includes the new `emit_c` phase
  (94.5 us). Over the 232 common programs, parse is 135.5 -> 88.5 ms (-34.6%) and
  the median per-program total ratio is 0.58. `bench_lang_eval`'s first check has a
  median ratio of 0.63 (straight-line 9948.7 -> 6433.5 us). The stdlib-importing
  programs got slower instead (see **Real** below).
- #1735 (ptrie reclaim and limbo): **same.** `bench_ptrie` insert with GC
  184.2 -> 181.8 ns/op, replace 193.7 -> 190.0, reclaim 10521.3 -> 10532.2 ns/call
  (0.1.3: 163.7 / 174.7 / 8761). `bench_bulk` `single` 176.4 -> 176.7 ns/key.
  `bench_ptrie_writers` is slower (below). `bench_ptrie_attempts` body 1 commits/s
  is better at W=2 1.89M -> 3.30M and W=4 2.25M -> 3.58M, and its limbo-pk is
  W=2 256 -> 284, W=4 242 -> 154, W=8 226 -> 182 (one run each, load1 2.09
  against 1.05).
- #1736 (native Dict floor, closed): **same, mixed, not back to 0.1.3.** `bench_shared_coll`
  "Dict floor" Mops/s: dense mix 99 79.2 -> 82.4 (0.1.3: 93.7), mix 50 41.5 -> 47.2
  (+13.9%); enum mix 99 78.4 -> 66.7 (-14.9%), mix 90 68.7 -> 78.9 (+14.9%), mix 50
  80.3 -> 71.0 (-11.6%); str +7% to +16%; rand -0.2% to -5.1%. This was unpinned
  and not idle (load 2.37 to 7.06).
- #1737 (VM memory floor, `struct_chan_inflight_1m`): **better.** The VM median
  peak over the 211 common examples is 13552 -> 12824 KB (median delta -720 KB,
  -5.3%; 109 fell over 5%), which is still above 0.1.3's 11.7 MB.
  `struct_chan_inflight_1m` VM 520472 -> 112688 KB (-78.3%). Native is
  744412 -> 759688 KB (+2.1%), which is still above 0.1.3's 665.7 MB.
- #1738 (the 0.1.3-against-0.1.4 `bench_lang_eval` A/B): **still open.** 0.1.5
  ran its own A/B against 0.1.4 (`docs/reports/0.1.5/vs-0.1.4.md`). The 0.1.3
  against 0.1.4 comparison is still unmeasured.

Every regression over 5% in time or memory against 0.1.4 (the static section's
counters are out of scope) comes from the pinned release report
(`docs/reports/0.1.5/report.md`, commit 3f46a6901, `--cpus 2,4`, load1 0.62
against 0.1.4's 0.69, Release, Ryzen 9 9950X). `bench_multicore`,
`bench_ptrie_writers`, `bench_ptrie_attempts` and `bench_shared_coll` ran
unpinned. A rise in us, ns, ms, s, KB or MB is worse. A fall in ops/s, Mops/s,
commits/s or req/s is worse. Unless a row says otherwise, a figure is ONE sample,
so a row under about 10% or under a microsecond reads as noise unless its
neighbours agree.

**`bench_lang_eval` run times are not compared here.** Its harness changed
between the releases (a steady-state wrapper), so the report's line-pairing deltas
for it are not like-for-like. The release-over-release figures are in
`docs/reports/0.1.5/vs-0.1.4.md`, an interleaved three-platform A/B in which every
row over 10% carries a ruling. Both runs use bench method 2, so the front-end
"best of 7: check" and "bytecode compile" columns are comparable and appear
below.

**Real (candidates for an issue):**

- **The front end, generated C and binaries of stdlib-importing programs**
  (gitea #2233, accepted; no single commit responsible).
  - The growth is in the programs that import the http, html, json, classifier
    or model stdlib. The median program is level or faster.
  - `compiler` section, 232 common programs: check 2462 -> 3458 ms (+40.5%;
    median ratio 1.00, 33 programs over 10%) and emit 3126 -> 3976 ms (+27.2%;
    median 0.875).
  - Largest check jumps: `html_cached` 99 -> 320 ms (+223%), `classifier_serve`
    107 -> 252 (+136%), `classifier_train` 75 -> 173 (+131%), `ws_echo` 58 -> 135
    (+133%), `http_counter` and `http_stats` 34 -> 90 (+165%), `json_orders`
    57 -> 124 (+118%).
  - Per pass (`VELO_CHECK_STATS=1`, fastest of 3, without the new `emit_c`
    phase): total 1049.6 -> 1813.2 ms (+72.8%). By pass: lex +37.6%, infer
    +92.7%, bodies 169.4 -> 497.8 ms (+194%), place +168%, defer_waits +104%,
    check +85.1%, dunder_readonly 4.0 -> 29.8 ms (+648%).
  - These programs lex more modules and run the check passes more often:
    `http_hello` has 8 -> 28 lex calls and 2 -> 4 infer passes, and
    `model_roundtrip` has 8 -> 91 lex calls.
  - The same signal shows in `bench_lang_eval`'s best-of-7 check. Classifier
    train 5047.4 -> 17494.0 us (+247%), predict +249%, HTTP server 7115.3 ->
    12733.3 (+79%), HTML +16% to +23%, JSON +8% to +10%.
  - `bench_lang_eval` bytecode compile: classifier +232% and +235%, HTTP +81.5%,
    HTML builder +92% to +95%, JSON parse 2236.3 -> 3302.2 (+47.7%), JSON encode
    +38% to +40%.
  - Generated C: 19.26 -> 23.40 MB (+21.5%; median +78 B). `model_roundtrip`
    141144 -> 834072 B (+491%), `classifier_train` +49%, `classifier_serve` +37%,
    `tui_top` +30%, http programs about +20%.
  - Binaries: http, json and html programs grew +41% to +47% (`http_hello`
    526808 -> 772784 B) and `model_roundtrip` +68%. Their cc_ms grew +27% to +34%
    (`model_roundtrip` 829 -> 2213 ms).
  - For scale, the static section counts stdlib lines at 31375 -> 50767 (+61.8%).
- **VM memory of the velo-written apps** (`memory`, 37 common apps, all VM, one
  run each; not attributed per program).
  - Median +4772 KB (+8.6%), total +9.2%. 33 of 37 grew over 5% and 4 over 15%.
  - The landq programs: `landq_resolve` +24.7%, `landq_store` +18.8%,
    `landq_lease` +16.1%, `landq_capacity` +14.5%, `landq_growth` +13.7%.
  - The loopboard programs: `loopboard_plan` 98152 -> 111544 KB (+13.6%),
    `loopboard_plan_test` +18100 KB (+9.8%), `loopboard_issue_test` +17756 KB.
  - Others: `velo_load_ctl_test` +17.2%, `velofmt` +3.3%, `veloscan` +8.6%.
  - gitea #2233 covers front-end time, not memory; this VM memory growth is
    not filed.
- **VM memory of stdlib-heavy examples** (one run each; not attributed):
  - `model_roundtrip` 18692 -> 35352 KB (+89.1%), not comparable: its
    0.1.5 run exits 2 on both backends (`model.load` refuses the
    example's 1x3 `w1` since c83960433; the example is not fixed yet).
  - `http_parse` 24292 -> 30204 (+24.3%) and `http_response` +23.9%.
  - `fs_seek` +18.7%, `html_cached` 50600 -> 58768 (+16.1%), `os_sessions`
    +13.7%, `grad_descent` +9.8%, `sim_world` +9.8%.
  - `extern_borrow_loop` 26728 -> 29548 (+10.6%; it was +34% in 0.1.4).
- **`bench_regex`** (pinned, best of 5, ns/byte; candidate for an issue): every
  row is slower.
  - literal-run 9.89 -> 11.08 (+12.0%), alternation 8.45 -> 9.46 (+12.0%),
    class+digits 10.65 -> 11.89 (+11.6%).
  - `(ab)+` 11.83 -> 13.38 (+13.1%), `(\d+)(,\d+)*` 16.59 -> 19.27 (+16.2%),
    scanner 12.05 -> 13.60 (+12.9%).
  - nested +5.9%, non-quantified +4.2%.

**Plausibly real, smaller or one sample:**

- **`latency` section, native long workloads** (one run each).
  - Over the programs both releases ran: summed slice p99 VM -3.2% (median ratio
    1.06, 148 of 284 over 5%) and native +5.3% (median 1.00, 103 of 284). Summed
    wait p99 VM -36.6%, native -3.9%.
  - The native `tests/rss` dict and loop programs agree: `keyed_loop` 717.5 ->
    935.3 ms (+30.3%), `dict_counting_loop` 287.7 -> 338.4 (+17.7%),
    `dict_cell_loop` 230.4 -> 267.5 (+16.1%), `ll_stack_pop` +17.6%, `ll_set_add`
    +12.9% (VM +11.3%).
  - `header_range_break_loop` +32.1%, `header_range_loop` +23.4%,
    `header_range_return_loop` +19.4%, `header_range_fail_loop` 44.0 -> 52.0 ms
    (+18.0%; overruns 0 -> 1, the one new over-budget slice).
  - The dict rows are consistent with the keyed-by-default dicts (the hash-flooding
    defence, docs/security-hashing.md). The loop rows are not attributed.
  - VM: `cuda_hello` 357 -> 608 ms (+70%, overruns 1 -> 1), `chart_svg`
    +29.1% (`model_roundtrip` 0.11 -> 0.45 ms is not comparable: its 0.1.5
    run exits 2).
- **Native memory floor** (`memory`, one run each).
  - Examples median +44 KB (+2.0%; 88 of 211 over 5%, none over 15%). Workloads:
    29 of 78 over 5%.
  - Each of these is +160 to +360 KB on a peak of about 2 MB. Programs that read
    about 2040 KB in 0.1.4 now read about 2270 KB (`header_range_return_loop`
    1980 -> 2272, +14.7%; `async_math` +13.2%). Not attributed.
- **`bench_collections`** (pinned, one run, ns).
  - `region 1 chunk` 27.1 -> 29.8 (+10.0%) and `region 8 chunks` 129.5 -> 153.6
    (+18.6%), the second release in a row for these rows.
  - hashmap insert n=100000 34.5 -> 36.7 (+6.4%), n=1000000 75.3 -> 79.1 (+5.0%).
  - Everything else is within 5%, apart from a printed-resolution step (iterate
    n=10000 0.8 -> 0.9).
- **`bench_ptrie_writers`** (unpinned, S=4, one run): build 10.54 -> 9.70 Mops/s
  (-8.0%), replace 11.30 -> 10.47 (-7.3%), destroy 1051.8 -> 915.1 (-13.0%), peak
  RSS 15984 -> 16964 KB (+6.1%).
- **`bench_multicore`** (unpinned, one run; 0.1.3 recorded pingpong swinging over
  2x between runs, so noise-grade).
  - Paired pingpong via bus: n=2 0.2351 -> 0.3815 s (+62.3%), n=4 +17.1%, n=8
    0.2588 -> 0.4989 (+92.8%), n=16 +85.1%. That is still faster than 0.1.3's
    n=2 0.706.
  - Paired spawn n=2/4/8 +5.0% to +5.9%. imbalance n=8 0.0652 -> 0.0706 (+8.3%)
    and imbalance/u n=8 +6.7%.
- **`bench_served_dict`** (median of 3 rounds): served S=4 read 95% 1747646 ->
  1585093 ops/s (-9.3%) and read 5% 1746086 -> 1551843 (-11.1%). At S=1, p99.9 is
  192 -> 208 ns (shared) and 512 -> 640 (served), one bucket each.
- **`bench_shared_coll`** (unpinned, load 2.37 to 7.06 against 0.1.4's 1.72 to
  6.14).
  - Speed: 82 of 300 cells are over 5% worse (31 `owner`, 14 served, 21 shared
    Dict, 16 batch) and 37 are over 10% better. The `owner` control again swings
    both ways by 20% to 60%.
  - Shared Dict: VM enum S=8 mix 50 11.45 -> 5.91 (-48.4%), VM enum S=32 mix 90
    24.82 -> 13.88 (-44.1%, 0.1.4's +77% gone), VM enum S=32 mix 50 -22.2%, native
    enum S=8 mix 90 -19.4%, native rand S=8 mix 50 -18.3%, VM rand S=8 mix 90
    -15.5%.
  - SmallBank totals: VM T=16 1100 -> 900 (-18.2%), native T=8 2439 -> 2175
    (-10.8%), VM T=8 -8.4%, native T=1 2857 -> 2707 (-5.3%).
  - Transaction blocks: native fair S=8 all 2.35 -> 1.68 (-28.5%), VM fair S=2
    2.27 -> 1.82 (-19.8%, wide 6.5 -> 7.7 us), native hot S=8 1.05 -> 0.91
    (-13.3%).
  - GC effect: native churn -5.5% to -11.8% in all four rows. VM replace yield 1
    RSS end 32.7 -> 35.9 MiB (+9.8%).
  - Latency: 1052 of 3144 p50/p99 values are over 5% worse. Medians: S=1 floor
    p50 0.0% on both backends (0.1.4: VM +8%); native served S=32 p50 +31.8%; VM
    shared S=8 / S=32 p99 +13.8% / +11.5%; VM owner S=1 p99 +26.9%.
  - Memory: no row over 5% apart from one 0.1 MiB base step.
- **Native compile time and binary size** (`compiler`, one compile per program).
  - cc_ms 107.2 -> 121.3 s (+13.2%; median +7 ms, +2.4%; 0.1.4's ~100 ms harness
    constant does not recur).
  - Binaries 49.16 -> 53.71 MB (+9.3%). The median is +10216 B (+5.4%), with 142
    of 232 over 5% and 17 over 10%. `ack` is 156216 -> 166352 (+6.5%) and
    `arithmetic` 152112 -> 166344 (+9.4%).
  - The load-time hash key draw accounts for about 2.1 KB of that (gitea #2228).
    The rest is not attributed beyond the commits `tools/bin_size_allow.txt` lists.

**Noise, or no regression after the check:**

- `bench_bulk`: only intersect `auto` 0.54 -> 0.57 ms (+5.6%, a 0.03 ms step) is
  over 5%.
- `bench_ptrie`: every row is within ±2.5% (compute-only insert 315.4 -> 322.7,
  +2.3%).
- `bench_task_park`: 88.2 -> 86.8 ns per cycle.
- `bench_ptrie_attempts` body 64 W=8 627050 -> 545161 commits/s (-13.1%) is one
  sample at load1 2.09. `bench_ptrie_census` widths moved, but those are counts.
- `binsize`: ack 107183 -> 112274 (+4.7%) against a 112800 ceiling, raised for the
  load-time hash key draw (gitea #2228, 7e463ed6e).
- `bench_shared_coll` memory: per-key cost and base are level (VM base 18.1 ->
  18.6 MiB).
- New in 0.1.5, with no baseline: `bench_csv`, `bench_sodium`,
  `bench_ptrie_shapes`, six new compiler programs and the new `tests/rss` latency
  and memory rows.

**Improvements over 10% (for the release notes):**

- `struct_chan_inflight_1m` VM 520.5 -> 112.7 MB (-78.3%) and VM slice p99
  191.1 -> 84.9 ms (-55.6%).
- VM long slices: `frame_depth` 645.8 -> 60.5 ms (-90.6%), `carry_64k` 330.9 ->
  72.4 ms (-78.1%), `query_as_demo` 7.15 -> 0.84 ms (-88.2%).
- VM memory floor: examples median -720 KB (-5.3%). `reflection` -15.7%,
  `lambda_in_async` -15.3%, `closures` -13.2%, `const_generics` -12.3%.
  `field_append` native -18.6% and VM -11.6%.
- The front-end floor (#1734 above): `ack` 821.2 -> 350.5 us, first check median
  ratio 0.63.
- `bench_multicore`: imbalance n=16 0.0659 -> 0.0376 s (-42.9%), imbalance/u n=16
  -22.5%, spawn/u n=8 0.1276 -> 0.0926 (-27.4%), pingpong/u n=4 0.1493 -> 0.0543
  (-63.6%).
- `bench_ptrie_attempts` body 1 W=2 +74% and W=4 +59% commits/s.
- `bench_shared_coll`:
  - VM delins churn 3.74 -> 4.51 Mops/s (+20.6%, 0.1.4's -23% recovered).
  - Native long S=32 all blocks 0.74 -> 1.36 (+84%), wide 475.2 -> 364.5 us
    (-23.3%). VM fair S=32 wide 92.5 -> 76.5 us (-17.3%).
  - VM rand S=8 mix 99 served 1.75 -> 4.26 (+143%). Native rand S=8 mix 99 shared
    137.4 -> 185.8 (+35.2%).

## Deferred to 0.1.6 (filed)

Found while preparing the release (more join at the fold):

- gitea #2225: `bench_lang_eval --quick` exits 0 on a VM/native result
  mismatch or a native decline.
- gitea #2226: no long paths on Windows (MAX_PATH; a cwd deeper than
  about 245 characters fails with 1400).
- gitea #2227: the `bin_size` gate checks only the Debug rows, so a
  Release row goes stale unseen.
- gitea #2228: draw the process hash key lazily (first keyed hash, not
  load): about 1.5 KB per native binary and one OS random draw per start,
  under every DEC-HASH guarantee.
