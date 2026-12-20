<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.4 — pre-tag checklist

This file is the gate (gitea #189, milestone 0.1.4): before tagging, every
item below is either checked off with its evidence or explicitly deferred
with a reason. The release owner fills the `_TBD_` placeholders.

Scope: gitea milestone 0.1.4. The user-visible changes are in `NEWS.md`
(`## Unreleased` until the tag). New this release: three platform bench
reports and a cross-platform summary (gitea #1486).

Two commits:

- **The measured commit**: the version bump to `0.1.4`
  (`include/velo/config.h`) on top of all the release's code. The full
  ladder, MSVC and every bench run on it (the nightlies on it or on a
  docs-only descendant), and it is pushed before the benches so the Windows
  and Mac clones can fetch it. Its hash is the `Git hash` row of every
  report. **1ce017285** (2026-12-02). The bump itself landed first, as
  bf32a1974; two code fixes found by the nightlies on it landed after it
  (4c63e303b, a macOS-only padding finding in `launcher.c`'s tidy rung;
  1ce017285, MSVC C4125 on an emitted string literal, gitea #1732), so the
  measured commit is the last of the three, version 0.1.4 throughout.
- **The tag commit**: follows the measured commit and holds only docs: the
  bench reports, `summary.md`, the dated NEWS heading and this file checked
  off. Everything between the two commits is docs-only. The commit that
  carries this file checked off; its hash is the `0.1.4` tag's.

A gate run on an earlier commit than the measured one says what changed
since and why it was not re-run.

---

## Gates

- [x] **Version bump** to 0.1.4 in `include/velo/config.h`, in the
  measured commit. bf32a1974 (`VELO_VERSION_PATCH 3 -> 4`; ticket 230), an
  ancestor of the measured commit 1ce017285.
- [x] **Benches for new features** (#189 step 3): every user-visible feature
  of milestone 0.1.4 with a speed claim has a `bench_*` row or a
  `bench_lang_eval` program, or a reason none is needed. Rows added:
  `bench_served_dict` (served Dict, new in 0.1.4). The cycle's other speed
  claims ride existing rows: `shared List` and the shared bulk ops in
  `bench_shared_coll` and `bench_bulk`, the ptrie layout and combining in
  `bench_ptrie*`, regex in `bench_regex`, the task park in
  `bench_task_park`. The GPU modules (`gpu.cuda`, `gpu.metal`,
  `gpu.opencl`) and safetensors make no speed claim (correctness gates
  only); the `fs` offload's speed follow-up is filed (#1722).
- [x] **Full ladder ALL GREEN** on the measured commit (`tools/verify.sh`).
  The Linux nightly at 1ce017285 ran the full ladder: `verify: ALL GREEN (5
  rungs)`, 548/548 (2026-12-02 06:26-07:00 local, with the TSan lang
  shards); the landing of 1ce017285 itself ran the full lane ladder ALL
  GREEN before its queue's land tier.
- [x] **Linux nightly green** (`tools/nightly.sh`) on the measured commit,
  or on a later commit whose diff from it is docs-only (the verdict's
  commit). Green at 1ce017285 (the run above; its Mac-only cases were
  credited to the Mac nightly at 4c63e303b, and the Mac nightly at
  1ce017285 below re-ran them green).
- [x] **macOS nightly green** (the Mac mini's `latest.verdict`) on the
  measured commit or a docs-only descendant. Green at 1ce017285, `rc=0`
  (a manual run, 2026-12-02 06:26-07:12, 2770 s; earlier the same night
  it caught the padding finding above, fixed in 4c63e303b).
- [x] **Windows nightly green** (`tools/windows_nightly.sh`, MSVC on the
  Windows box) on the measured commit or a docs-only descendant. Green at
  1ce017285: 395/395 (a manual run, 2026-12-02 06:30-06:44; a run at
  4c63e303b had caught #1732, which 1ce017285 fixes).
- [x] **MSVC build + ctest clean** on the measured commit (the maintainer's
  Visual Studio build; the tag waits for it). The Windows nightly above is
  that build: Visual Studio 2026 (MSVC 19.52), `/W4 /WX` on the generated
  C, ctest 395/395 at 1ce017285 on the maintainer's Windows box, and the
  bench's own Release build of the same commit in clone w1 built clean.
- [x] **NEWS** folded and trimmed into the 0.1.4 notes (Breaking changes
  complete, one user-visible fact per bullet); the released sections
  archived, unchanged, under `docs/news/<version>.md`. Folded by 054b979ed
  (lane RELEASE014: about 2,390 lines of bullets to the 0.1.4 notes, the
  released sections to `docs/news/`); the late landings (#1724, #1732) added
  their bullets in place.

## Bench reports (gitea #1486)

Every report runs on the measured commit, on its box when idle (no lane, no
ladder, no nightly; the Mac outside its 22:00 nightly window), from a
Release build with the benches, WITHOUT `--trial`:

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
```

On Windows the build is the vcpkg build named by `--build-dir`
(`tools/bench_report.py` defaults to `build-vcpkg`), configured with
`-DVELO_BUILD_BENCH=ON`.

**Every checkout must be clean**: its `Git hash` row must read `clean`. The
clean check leaves out only that report's own `--out` directory, so keep
every log, redirect and build directory outside the checkout (an ignored
`build-*/` is fine); any other untracked file, an earlier platform's report
included, makes the report DIRTY, and `bench_summary.py --strict` refuses
it. So **in the release tree run the Linux platform report first, then move
`docs/reports/0.1.4/linux` out of the checkout (to `$VELO_SCRATCH`), run the
release report, move `linux/` back, and only then copy the Windows and
macOS reports in**: the release report's bench section runs its own clean
check, which leaves out only `docs/reports/0.1.4/bench`. Check out the
measured commit, clean, in the Windows and Mac clones.

The three platform reports run unpinned, for the side by side (macOS cannot
pin; #189's 2026-11-14 notes). The comparison with 0.1.3, which ran pinned
(`--cpus 2,4`), comes from the pinned Linux release report.

- [x] **Linux** `docs/reports/0.1.4/linux/report.md`:
  `tools/bench_report.sh --build-dir build-rel --out docs/reports/0.1.4/linux`
  on the idle desktop (0.1.3's report ran at load1 0.57). Commit, load:
  1ce017285 clean, load1 0.69 (2026-12-02 07:04 local).
- [x] **Linux release report** (the Known costs source):
  `tools/release_report.sh --build-dir build-rel --cpus 2,4` on the idle
  desktop, with `linux/` moved out of the checkout (see above), into
  `docs/reports/0.1.4/` with a Delta against 0.1.3 (its default baseline).
  Commit, load: 1ce017285 clean, load1 0.69 (2026-12-02 07:12 local); all
  seven sections ok (bench, memory, latency, declines, compiler, static,
  binsize).
- [x] **Windows** `docs/reports/0.1.4/windows/report.md`:
  `tools/winpy.sh <clone> <build> tools/bench_report.py --build-dir <build>
  --config Release --out docs/reports/0.1.4/windows` on the Windows box,
  then copied into the release tree. Its load row is one busy-share sample,
  not a load average: check the box is idle before starting. Commit, load:
  1ce017285 clean, busy share 1.60 of 16 threads (2026-12-02 07:36
  local), started after three successive CPU samples under 5%. A first run
  at 06:49 started at a busy share of 2.40, minutes after the box's own
  build and nightly, and was discarded for this re-run.
- [x] **macOS** `docs/reports/0.1.4/macos/report.md`:
  `tools/bench_report.sh --build-dir build-rel --out
  docs/reports/0.1.4/macos` on the Mac mini (through `macos_qos` when the
  build has it: the preamble's `Bench CPUs` row says), then copied into the
  release tree. Commit, load: 1ce017285 clean, load1 1.99 (2026-12-02 07:40 local),
  started once the 1-minute load fell under 2 after its build. A first run
  at 07:27 started at load1 4.89, a minute after its build, and was
  discarded for this re-run. The second preamble inside the report
  (`bench_shared_coll`'s own, load1 11.12) is taken mid-run, with that
  bench's threads as the load.
- [x] **Summary** `docs/reports/0.1.4/summary.md`:
  `tools/bench_summary.py docs/reports/0.1.4 --strict` exits 0 (one commit,
  one version, no DIRTY or TRIAL report, none missing). Exit 0: all three
  at 1ce017285, clean, version 0.1.4.

0.1.3's extras (the full ctest under TSan, the HTTPS bench, the cores
sweep, `tools/idle_bench.sh`, the memory comparison) are optional this
release: each is run, or deferred here with a reason.

- **TSan:** not a separate full-ctest run. The measured-commit Linux
  nightly ran the TSan sets (`tsan_cores`, `tsan_build` and the five
  `tsan_lang` shards new this cycle), all green.
- **Memory:** the release report's memory section carries the per-program
  delta against 0.1.3 (Known costs above), so no separate comparison.
- **HTTPS bench, cores sweep, `idle_bench.sh`:** deferred to 0.1.5. The
  three platform reports are this release's addition, and they took the
  idle window; the HTTPS and multi-core numbers have no 0.1.4-specific
  claim to check.

## Release day

- [x] `## Unreleased` in `NEWS.md` becomes `## 0.1.4 — <YYYY-MM-DD>` (the
  tag's date), in the tag commit: `## 0.1.4 — 2026-12-02`.
- [ ] Tag `0.1.4` on the tag commit (annotated, like 0.1.3), push the tag.
- [ ] After the tag, the repository rename of #163 / #1548 (finished
  2026-11-28) holds for it: `git ls-remote --tags gitea 0.1.4` and
  `git ls-remote --tags origin 0.1.4` (the mirror, `Git/velo`) both list
  it, and the tracker's page for the project shows the release.
- [ ] Close milestone 0.1.4, close #1486, and move #189 to 0.1.5.

## Known costs

**Filed for 0.1.5** (each regression below named "real" has its issue):
#1734 the front end parses a second module (+42% check time), #1735 ptrie
reclaim and limbo, #1736 the native Dict floor, #1737 the VM memory floor
(+2.25 MB per program) and `struct_chan_inflight_1m`, #1738 the
`bench_lang_eval` A/B the method change left undone. None blocks the tag:
0.1.3 shipped with its own list filed the same way.

Every regression over 5% in time or memory against 0.1.3 (the static
section's counters are out of scope), from the pinned release report
(`docs/reports/0.1.4/report.md`, commit 1ce017285, `--cpus 2,4`, load1 0.69
against 0.1.3's 0.57; the sweeps that choose their own thread count
(`bench_multicore`, `bench_ptrie_writers`, `bench_ptrie_attempts`,
`bench_shared_coll`) ran unpinned). A rise in us, ns, ms, s, KB or MB is
worse; a fall in ops/s, Mops/s, commits/s or req/s is worse. Almost every
figure below is ONE sample (the sections print no spread and no repeat count
unless this text says so), so a row under about 10% or under a microsecond is
read as noise unless a neighbouring row says the same thing.

**`bench_lang_eval` is not compared.** 0.1.4 runs bench method 2 and 0.1.3
method 1 (docs/bench-method.md: the two are never compared), so the report
prints no delta for it and this section has no run-time figure for the
language rows (VM and native us per run, per-op dict and set rows, JSON,
classifier, HTTP). Release-over-release for those rows needs an interleaved A/B
of the 0.1.3 build against 0.1.4, as 0.1.3 did against 0.1.2. The one part of
that bench that keeps its method is the front end (first check, best-of-7
check, bytecode compile): see **Front end** below.

**Real, worth an issue:**

- **Front end: every program now parses and loads a second module.**
  `compiler` section, `VELO_CHECK_STATS=1`, fastest of 3 runs per program, the
  216 programs both releases ran: total 555797 -> 787590 us (+41.7%, past the
  report's 25% budget flag; 0.1.3's own was +31.4%). By pass: parse 30.6 -> 112.6
  ms (+268%), load 7.8 -> 22.4 ms (+187%), decls +115%, synth +133%, sigs
  +92%, mono +213%, defer_waits 2.7 -> 24.5 ms (+801%), check +46%; lex,
  infer, bodies, place +6-14%. `examples/ack.velo`, a 77-line program: parse
  runs twice (n 1 -> 2, 11.5 -> 369.3 us), total 189.5 -> 821.2 us, so about
  0.6 ms of every check is a fixed cost, as if each program now loads an
  extra module (the prelude or a stdlib module the loader now pulls in by
  default). Same signal in `bench_lang_eval`'s own "best of 7: check" column
  (the same measurement under both methods), every one of the 33 common rows
  up: row 1 straight-line 719.6 -> 1173.6 us (+63%), JSON parse 1590.7 ->
  2834.9 (+78%; its bytecode compile 1270.9 -> 2236.3, +76%), HTTPS 168.6 ->
  271.3 (+61%), spawn/join +48%, channels +47%, the small rows +13% to +42%
  (compute 93.4 -> 128.6 us, hot int loop 30.0 -> 34.9). Compiler section
  totals over the 216 common programs: check 1762 -> 2076 ms (+17.8%), emit
  2413 -> 2550 ms (+5.7%, median of 3), generated C 12.74 -> 14.07 MB
  (+10.4%; 40 programs grew over 5%, `extern_bool` +103%, `sqlite3` +38%,
  `term_progress` +38%, `closures` +35%, `http_response` +33%). Largest
  absolute check jumps: `tui_top` 29 -> 57 ms (+97%), `classifier_serve` 86 ->
  107 ms (+24%).
- **ptrie write path (compute plus reclaim), five benches agree.**
  `bench_ptrie` (one run): insert with GC 163.7 -> 184.2 ns/op (+12.5%),
  replace 174.7 -> 193.7 (+10.9%), reclaim 8761 -> 10521 ns/call (+20.1%; its
  share of replace 34.2 -> 41.1 ns/op, +20%), find hit 32.8 -> 35.4 ns
  (+7.9%). `bench_bulk` `single` strategy, all three N: 156.3 -> 176.4,
  163.0 -> 184.0, 131.7 -> 148.2 ns/key (+12.5% to +12.9%). `bench_ptrie_writers`
  (unpinned, S=4, one run): own build 11.9 -> 10.5 Mops/s (-11.5%), own replace
  12.6 -> 11.3 (-10.1%). `bench_ptrie_attempts` (unpinned, one run) commits/s,
  body 1: W=1 9.29M -> 7.27M (-21.7%), W=2 2.13M -> 1.89M (-11.3%), W=4 3.62M ->
  2.25M (-37.9%, hold-mean 203 -> 332 ns); body 64: W=1 -8.0%, W=2 -13.6%, W=4
  -10.4%; and the peak limbo (`limbo-pk`, a memory figure) roughly doubles in
  every row (W=1 32 -> 64, W=2 129 -> 256, W=4 159 -> 242, W=8 89 -> 226). The
  compute-only insert is faster (340.3 -> 315.4 ns/op, -7.3%), so the cost sits
  in reclamation and limbo, not in the path copy. Single samples each, but five
  benches with the same sign and the doubled limbo count are not noise.
- **VM memory floor grew again.** `memory` section, one run per program, the
  198 examples both releases ran: VM median peak RSS 11.7 -> 13.5 MB (+1.8
  MB; median per-program delta +2.25 MB, +16.8%; 195 of 198 over 5%, 125 over
  15%), total +16.2%; the three apps +23% (`velofmt` 16.6 -> 21.7 MB, +30%;
  `velodump` +20%; `veloscan` +18%). Native median 1.93 -> 2.19 MB (+272 KB,
  +11% median, total +8.2%; 178 of 198 over 5%). The same +3.5 MB shows as
  the VM `base` in `bench_shared_coll`'s memory table (14.6 -> 18.1 MB) and
  +0.3 MB native (2.8 -> 3.2). Compared with 0.1.3's note, a VM peak moves by
  up to about 1 MB from run to run, but a 2.25 MB median over 198 programs is
  not spread. Not attributed to a commit.
- **Workloads that grew more than the floor** (one run each): VM
  `struct_chan_inflight_1m` 441.1 -> 520.5 MB (+18.0%, +79 MB) and native 665.7
  -> 744.4 MB (+11.8%, +79 MB), the same row 0.1.3 listed at +8% against 0.1.2;
  VM `extern_borrow_loop` 19.95 -> 26.7 MB (+34%, +6.8 MB), `nested_index_callee`
  11.8 -> 15.3 MB (+29.6%, +3.5 MB), `macro_procedural` +29% (+4.9 MB),
  `macro_item` +27% (+4.6 MB), `query_as_demo` +16.5% (+4.1 MB),
  `term_progress` +28% (+3.8 MB), `macro_template` +34% (+3.7 MB),
  `sql_parse_demo` +28% (+3.6 MB), `closures` +33% (+3.6 MB), `const_generics`
  +28% (+3.4 MB), `cuda_hello` +6% (+10.4 MB). Native, over the floor:
  `shared_counter` +29% (+0.7 MB), `shared_dict_str_keys` +24% (+0.8 MB),
  `ll_dict_str_keys` +38% (+0.7 MB), `dict_cell_loop` +38% (+0.6 MB). The
  larger macro and query programs are consistent with the front-end finding
  (more compile-time work and memory).
- **Native Dict floor, single thread** (`bench_shared_coll` "Dict floor" and
  "shared Dict floor", one scheduler, Mops/s, best of the trials; unpinned and
  not idle: load 1.72 to 6.14 against 0.1.3's 1.06 to 9.15). The 0.1.4 run
  saw the lighter load and is still slower, in every key kind: dense mix 99
  93.7 -> 79.2 (-15.5%), mix 90 84.7 -> 70.4 (-17.0%), mix 50 50.9 -> 41.5
  (-18.6%); enum mix 99 95.1 -> 78.4 (-17.5%), mix 90 94.9 -> 68.7 (-27.6%),
  mix 50 94.9 -> 80.3 (-15.4%); str mix 99 32.5 -> 28.6 (-12.0%), mix 50 25.6 ->
  21.4 (-16.4%); rand mix 99 56.8 -> 54.3 (-4.4%), mix 90 -7.0%, mix 50 -7.0%.
  The "shared Dict" floor and S=1 rows follow (dense mix 50 20.3 -> 18.0,
  -11.4%; enum mix 50 27.5 -> 23.3, -15.3%; rand mix 50 15.0 -> 13.5, -10.0%).
  Where the 0.1.3 text filed #1261 (native Dict at small sizes), this is the
  same row family on the plain-Dict floor. The VM floor reads +8% to +11%
  (median) on single-scheduler p50 latency in the same bench.

**Plausibly real, smaller or one sample:**

- **`bench_collections`** (one run, ns/op): `region 1 chunk of 512 B
  create+fill+destroy` 15.7 -> 27.1 (+72.6%), `region 8 chunks` 107.3 -> 129.5
  (+20.7%); hashmap n=1000000 `iterate` 12.0 -> 14.7 (+22.5%), `hit` 18.0 ->
  19.3 (+7.2%), n=10000 `iterate` 0.7 -> 0.8 (+14%, printed-resolution step).
  The region rows are tens of nanoseconds and single, so re-run before
  blaming a commit; no other collections row moved (hashmap insert, spsc,
  mailbox level).
- **`bench_bulk`** (one run, `bench_bulk` prints no spread): sets M=20000,
  50% overlap, ms: union `single` 1.97 -> 2.18 (+10.7%), union `merge_walk`
  0.78 -> 0.86 (+10.3%, a 0.01 ms step), union `rebuild` 0.77 -> 0.95
  (+23.4%), intersect `single` 1.55 -> 2.19 (+41.3%), intersect `auto` 0.46 ->
  0.54 (+17.4%), difference `single` 1.43 -> 1.66 (+16.1%). `auto`, `attempt`
  and `rebuild` into-rows are level (+0.2% to +4.7%). The `single` rows are of
  a piece with the ptrie finding above.
- **`bench_multicore`** (unpinned, one run; 0.1.3's own text records its
  pingpong rows swinging more than 2x between two runs of one build, so
  these rows are noise-grade): unpaired sweep, seconds, `pingpong/u` n=4
  0.0810 -> 0.1493 (+84%; 2.47 -> 1.34 Mops/s), n=8 0.0893 -> 0.1218 (+36%),
  n=16 0.1878 -> 0.2172 (+16%); `spawn/u` n=8 0.0902 -> 0.1276 (+41.5%; 11.6
  -> 8.2 Mops/s), `imbalance/u` n=4 0.1088 -> 0.1197 (+10.0%) and n=16 0.0633
  -> 0.0697 (+10.1%) (n=16 is above the 16 cores the pin leaves it). Every
  paired row is faster (see Improvements); `pingpong/u` n=1 +2.4%, n=2 -4.8%
  and `spawn/u` n=4 +4.7% are inside 5%.
- **`bench_shared_coll` throughput, other rows** (Mops/s, one run, load not
  idle; the `owner` control swings both ways by 20-90%, so those rows are
  left out): native shared Dict S=32 mix 90 rand 34.1 -> 31.3 (-8.3%), mix 50
  rand 9.1 -> 8.2 (-9.5%); native enum S=8 mix 99 224.3 -> 196.0 (-12.7%);
  native str S=32 mix 99 143.3 -> 126.5 (-11.7%); VM S=32 mix 90 rand 23.4 ->
  17.9 (-23.6%), VM S=32 mix 50 rand 8.5 -> 6.7 (-21.5%), VM S=8 mix 50 str
  9.7 -> 6.3 (-35.4%), VM S=8 mix 50 dense 9.5 -> 7.8 (-18.0%), VM S=32 mix 99
  str 34.6 -> 28.0 (-19.1%); `batch (B=64)` -5% to -31% in 26 cells (native
  enum S=32 mix 90 28.7 -> 19.7, -31.4%). In all, 90 of the speed cells are
  over 5% worse (the other direction: 32 are over 10% better, 20 of them `owner`). GC-effect table: VM `delins` churn 4.87 -> 3.74 Mops/s (-23%), VM
  readers during churn 11.35 -> 8.94 (-21%) and 11.35 -> 9.28 (-18%), VM
  readers alone -5% to -9%. Transaction blocks: VM `fair` S=32 wide 62.6 ->
  92.5 us/block (+47.8%), native `long` S=32 359.4 -> 475.2 (+32.2%), native
  `fair` S=8 7.1 -> 9.1 (+28.2%) and S=32 37.9 -> 44.8 (+18.2%); VM hot-block
  throughput -6% to -14% (S=2 0.72 -> 0.62 Mblocks/s). SmallBank VM T=1 -5%.
  Latency (ns, p50 / p99, lowest of the trials; 1167 p50 or p99 values over
  5% worse): S=1 p50 median +8.0% VM floor, +8.9% VM shared, +5.6%
  native shared, +6.9% native batch; p99 cells swing by whole buckets.
- **`bench_shared_coll` memory** (MiB, RSS): the rows over 5% are the base
  (native 2.8 -> 3.2, VM 14.6 -> 18.1, +24%), so VM `shared Dict` seq 1M peak
  26.0 -> 29.3 (+12.7%) and `shared Set` +13%; at n=20000 `shared Dict` seq
  bytes/key 89 -> 98 (+10%). Per-key cost beyond the base is level.
- **`latency` section** (one run per program, log2 buckets that overstate by
  under 2x, so a single bucket step is a +100%): over the programs both
  releases ran, summed slice p99 +0.5% VM and +1.4% native (0.1.3 note: +3% /
  +6%), summed wait p99 +9.8% VM and +10.6% native (median per-program ratio
  1.07 and 1.13; 46 of 77 VM and 47 of 78 native wait p99 rows over 5%).
  Rows over 5% slower in slice p99 run to 115 of 251 (VM) and 111 of 250
  (native), most of them one bucket on a sub-10 us slice. The ones over 100
  us worth reading: VM `query_as_demo` 0.73 -> 7.15 ms (+880%, one slice),
  VM `sqlite3` 312 -> 386 us (+23.6%); the long `tests/rss` programs, VM
  `list_cell_replace_loop` 48.5 -> 58.2 ms (+19.9%, a new over-budget slice,
  overruns 0 -> 1), `struct_slots_1m` +16.5%, `struct_chan_inflight_1m`
  +12.9%, `cycle_widen_trees` 331 -> 366 ms (+10.6%); native `cycle_widen_trees`
  48.1 -> 68.5 ms (+42.5%, overruns 0 -> 1: a slice past the 50 ms budget),
  `struct_slots_1m` +14.9%, `struct_cells_1m` +14.7%, `calc_flat` 86.6 ->
  98.3 ms (+13.4%), `struct_chan_inflight_1m` +12.1%. One over-budget slice
  went away (VM `gen_instance_break`, 1 -> 0).
- **Native compile time** (`compiler` section, `cc_ms`, one caged
  compile+link per program): over the 216 common programs 69.7 -> 89.1 s
  (+27.9%). It is mostly a constant: the median per-program delta is +97 ms
  (`ack` 93 -> 196, `arithmetic` 98 -> 195), which is the size of the cage's
  scope start the report's text says the figure includes, so read it as a
  harness difference between the two runs until a re-run on 0.1.3's
  numbers settles it; without that constant the median is about +5%, and the
  big programs read +5 to +15% (`classifier_serve` 3486 -> 3785 ms,
  `ws_echo` 3325 -> 3844, `tui_top` 1888 -> 2126). The cflags gained `-Wshadow`
  this cycle.

**Noise, or no regression after the check:**

- `bench_regex` (one run): nothing over 5% worse; `quantified group (ab)+`
  12.57 -> 11.83 ns/byte is -5.9%.
- `bench_task_park`: 88.3 -> 88.2 ns per cycle.
- `bench_ptrie_census`: the node bytes per key are unchanged; the width
  histograms moved (counts, not time or memory).
- `bench_ptrie_attempts` `hold-max-ns` (3560 -> 22621 ns at body 1, W=4) is a
  max over 80000 holds, one sample; `reruns/c` and `hold-mean-ns` at W=8 are
  level.
- `binsize`: ack 107183 against a 110000 ceiling; the compiler section
  reads the same binary 235544 -> 156216 bytes (a fall, below).
- `bench_served_dict` is new in 0.1.4 (no baseline); the served column of
  `bench_shared_coll` is new too.
- Windows and macOS have no earlier release to compare with.

**Improvements over 10% (for the release notes):**

- Native binary size: the 216 common examples 58.9 -> 44.0 MB (-25.3%); `ack`
  235544 -> 156216 bytes (-33.7%), `arithmetic` 244376 -> 152112 (-37.8%), no
  common program grew over 1%.
- `bench_multicore` paired sweep (seconds, unpinned single run): spawn n=2
  0.3085 -> 0.2290 (-25.8%), n=16 0.1619 -> 0.0749 (-53.7%), n=1 -13.5%, n=4
  -13.9%; yield n=16 0.0620 -> 0.0492 (-20.6%), n=4 -11.2%; pingpong via bus
  n=2 0.706 -> 0.235 (-66.7%), n=4 -27.8%, n=16 0.571 -> 0.347 (-39.2%), local
  mailbox 0.0160 -> 0.0092 (-42.5%); imbalance n=8/n=16 -8%. Unpaired:
  `spawn/u` n=2 -12.2% (3.99 -> 4.54 Mops/s).
- `bench_ptrie_writers` own destroy 837.5 -> 1051.8 Mops/s (+25.6%).
- `bench_bulk` difference `attempt` 1.65 -> 1.10 ms (-33.3%, one sample).
- `bench_shared_coll`: the `owner` control rows are 10-90% faster in 20 speed cells
  (noise-grade, see above); transaction blocks, VM `fair` S=8 wide 20.8 -> 13.9
  us/block (-33%), native `owner` S=2 2.47 -> 3.35 Mblocks/s (+36%), VM `batch`
  +13% to +17%; native enum S=32 mix 50 `batch` 17.3 -> 26.6 (+53%), VM enum
  S=32 mix 90 shared 14.1 -> 24.8 (+77%).
- `bench_ptrie` compute-only insert 340.3 -> 315.4 ns/op (-7.3%, below 10%).

## Deferred to 0.1.5 (filed)

None. At the tag the milestone held only the release's own issues
(#189, #1486); #1173 (the ptrie TSan stall) was closed as fixed on
2026-12-02 (no repro since e1190418e; its row is back in `tsan_cores`, green
in the measured-commit nightly). Everything found while releasing is filed
under 0.1.5: #1726 (recursion depth, a language-level divergence), #1727,
#1728-#1733 and #1734-#1738.
