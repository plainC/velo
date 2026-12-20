<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.3 — pre-tag checklist

The version triplet is `0.1.3` (`include/velo/config.h`, in the release
commit). This file is the gate (gitea #189, milestone 0.1.3): before tagging,
every item below is either checked off with its evidence or explicitly
deferred with a reason.

Scope: gitea milestone 0.1.3. The user-visible changes are in `NEWS.md`; the
headline areas are memory management v3 (rewinding loops, per-call regions,
#1185, #1160, #1062), recursion rewrites (#1206, #1210, #1211), shared
collections (#68), the velo-written POSIX shell (#10) and the compiler
queries (#926).

---

## Gates

- [ ] **Full ladder ALL GREEN** on the release commit. The nightly was green
  (448/448) at 1fd7a6ea4.
- [ ] **MSVC build clean** on the final pushed commit (the maintainer's
  Visual Studio build and ctest; the tag waits for it). The build at
  1fd7a6ea4 was clean (2026-11-15; a first attempt hit a Windows file lock
  at link, the retry built); the perf fixes after it change C code.
- [x] **Release report** on the idle desktop at f4fb4eea9, the last code
  commit (2026-11-15, load1 0.57), Release build with
  `-DVELO_BUILD_BENCH=ON`, bench binaries pinned (`tools/release_report.sh
  --build-dir build-rel --cpus 2,4`): `docs/reports/0.1.3/report.md`, all
  six sections ok, each with a delta against 0.1.2. 0.1.2's report was
  unpinned, so its bench Delta prints an UNLIKE RUNS note. **The bench
  baseline used for the Known costs below is the pinned re-run of the 0.1.2
  tag** (`docs/reports/0.1.2/pinned/`: the tag's own build, run with this
  tree's `tools/bench_report.sh --cpus 2,4`), and every `bench_lang_eval`
  row (us per run, ns per op and us per kernel) is re-checked by an
  interleaved A/B of the 0.1.2 build against f4fb4eea9 (5 runs each, min of
  5).
- [x] **Pinned history:** 0.1.0, 0.1.1 and 0.1.2 re-run pinned the same way
  (`docs/reports/<version>/pinned/`, the originals untouched);
  `docs/reports/0.1.3/pinned-history.md` tabulates the headline rows.
- [x] **Multi-core numbers:** `docs/reports/0.1.3/cores-sweep.md` (unpinned),
  re-run at f4fb4eea9 because the perf fixes speed up the VM loops it times.
- [x] **HTTPS benchmark:** `docs/reports/0.1.3/https-bench.md`.
- [x] **Full ctest under ThreadSanitizer:** 417/446,
  `docs/reports/0.1.3/tsan-full-ctest.md` (391 pass, 26 skip, 29 fail). 0
  data races in velo code; the 87 reports are inside uninstrumented
  GTK-stack libraries reached through `@extern` (one in libc), and the 29
  failures are harnesses that do not fit a TSan build, plus timing budgets
  (#520). *Verdict: not a release blocker.*
- [x] **`tools/idle_bench.sh --cpus 2,4`** at 6b64d8a03 (`--build-dir
  build-rel`): every step OK (bench_report, bench_lang_eval, shared_coll,
  http_stats, perf_smoke, fuzz, checker_census, cuda_gate; 1879 s). Kept in
  the scratch root, not checked in.
- [x] **Memory against pre-#1185 S2:** cgroup `memory.peak` of every common
  `system_*` group, `apps_velo_codegen_parity` and every `examples/*.velo`
  (VM and native), 2e47fe37^ against 6b64d8a03, both Release with
  `VELO_TENSOR_ACCEL=OFF`: `docs/reports/0.1.3/memory-vs-pre-s2.md`. Flat:
  VM +0.8%, native -0.8% over 216 examples, test groups +2.8%. The
  baseline already holds #1062 and #1160, and the examples are short, so
  MM v3's wins show in the release report's memory section instead. The
  harness is kept in the scratch notes (`notes/release013/`), not checked
  in.
- [x] **NEWS** folded and trimmed into the 0.1.3 notes.

The HTTPS benchmark, the TSan ctest, `idle_bench.sh` and the memory
comparison against pre-S2 were measured at 6b64d8a03, before the perf fixes
(0d6c87e22, fc0634b6b, 709c14789, f4fb4eea9). Those change the lowering of
calls and loops that mint nothing, the arena rewind and which apps link the
launcher, and no scheduler, TLS or memory-ownership path, so these four
were not re-run. The HTTPS bench's plain-HTTP reference row does run the VM
paths the fixes changed: its -14% below is a 6b64d8a03 figure.

## Release day

- [x] `## Unreleased` in `NEWS.md` becomes `## 0.1.3 — 2026-11-15`.
- [ ] Tag `0.1.3` on the release commit (annotated, like 0.1.2), push the tag.
- [ ] Close milestone 0.1.3 and #189.

## Known costs

Every regression over 5% in time or memory against 0.1.2 (the static
section's counters are out of scope). `bench_lang_eval` rows are us per run,
quoted from the interleaved A/B of the 0.1.2 build against f4fb4eea9 (5 runs
each, min of 5); a rise is slower, and for req/s a fall is. The
`bench_lang_eval` rows over 15% at 6b64d8a03 were bisected (gitea #189);
four fixes landed before the tag and the rest are filed for 0.1.4.

**Won back before the tag** (PERF013's interleaved A/B of each fix against
the build before it, 3 runs each, min of 3):

- 0d6c87e22, a scope that only reads struct fields or dispatches by `match`
  mints nothing: native pattern matching 16.95 -> 8.46 us, native binary
  trees 41.15 -> 21.57, VM binary trees 1150 -> 926, VM pattern matching
  474 -> 422.
- fc0634b6b, an arena rewind with nothing allocated since its mark is an
  inline no-op: native list ops 8.78 -> 6.69 us, native compute 13.98 ->
  9.72.
- 709c14789, a loop whose pass mints nothing gets no scope: VM ackermann
  1175 -> 921 us, hot int loop -28%, hot float loop -25%, `parallel for`
  -23%, Domain fan-out -27%, n-queens -19%, mandelbrot -15%.
- f4fb4eea9, an app that never requests a launcher links none: from
  6b64d8a03 to f4fb4eea9 (all four fixes) the examples' native binaries go
  61.4 -> 55.7 MB and `ack` 264448 -> 235544 bytes (binary size below).

Against 0.1.2 these rows are now level or faster: native pattern matching
8.12 -> 8.47 us (+4%), VM binary trees +4%, VM ackermann +1%, native list
ops +3%; native compute 16.11 -> 9.50 us (-41%), VM hot int loop -24%, hot
float loop -20%, `parallel for` -17%, Domain fan-out -17%, mandelbrot -8%,
n-queens -7%. Also faster than 0.1.2: VM bubblesort -9%, native keyed
`Set[K]` with dunders -14%.

**Still over 5% against 0.1.2:**

- **VM spawn/join** (8 children) 6.49 -> 12.28 us (+89%): #1258, a malloc
  heap-top artefact of the harness's per-run engine create and destroy, not
  a regression of the spawn path (the spawn program's bytecode is identical
  across the commit that moved it, and with glibc's trim and mmap
  thresholds raised the gap is gone).
- **VM dict and set rows**, filed as #1257: keyed `Set[K]` with dunders
  3580 -> 4434 us (+24%, spread 26%), keyed `Dict[K, int]` with dunders
  +21%, keyed `Dict[int, int]` +16%, dict ops +15%, keyed control +12%,
  keyed `Set[int]` +5% (spread 13%); per op, `Dict[str, int]` 70.8 -> 85.1
  ns (+19-20% at n=1000 to 100000), `Dict[int, int]` 35.1 -> 40.1 ns
  (+13-14%), `Set[int]` +6%. The bisect traced keyed `Set[K]` to #1185 W1's
  per-call region and part of dict ops to #1185 S2; the other rows are filed
  with it, not bisected.
- **VM JSON parse** 11499 -> 14019 us (+22%): #1255 covers the
  per-character `str`-return carry the bisect traced to #1160; #1062's
  layout adds about 4.5% (#1256); the rest is not attributed.
- **VM pattern matching** 370 -> 420 us (+14%): #1256 holds the +6% the
  bisect traced to #1062's interpreter layout; the rest is not attributed
  (709c14789's own A/B read it +11%, 433 -> 480, spread 2%).
- **Native small-size dicts and list kernel**, #1261: per op at n=1000
  `Dict[int, int]` 5.0 -> 7.2 ns (+44%), `Dict[str, int]` 18.5 -> 23.7 ns
  (+28%; +5% at n=10000, +9% at n=100000), list build+sum kernel (A4)
  0.063 -> 0.080 us (+27%, spread 11%).
- **Not bisected, no issue:** VM classifier train +6% (spread 5%); native
  set ops +9%, binary trees +6%, classifier predict +6%, strings +5%
  (spread 7%), `Set[int]` per op +12% at n=1000 (larger sizes level);
  native `List[int]` at n=1000, 1.0 -> 1.1 ns, is one step of the printed
  resolution. The native keyed `Dict[K, int]` with dunders row, which read
  169 -> 203 us in the 6b64d8a03 -> 709c14789 A/B (spread 20%), is 227 ->
  200 us here (-12%, spread 14%) over 5 runs: noise, not a cost.
- **Regex** (one run): `quantified group (ab)+` 11.69 -> 12.57 ns/byte
  (+7.5%); the same row read 11.69 at 6b64d8a03 and the fixes change no
  regex code, so it is read as run-to-run spread.
- **ptrie** (#29, 64-way default): compute-only insert 278 -> 340 ns/op
  (+22%), insert with GC 154 -> 164 ns/op (+6%); hit -42%, miss -31% and
  replace -19% are faster.
- **Commit combining on by default** (#1143): 1-2% fewer commits/s at 6-8
  writers; 10 hot writers are bimodal, median 4% under combining off.
- **bench_multicore** (unpinned, single run at f4fb4eea9, against the
  pinned 0.1.2 re-run, seconds): spawn n=2 0.2833 -> 0.3085 s (+9%),
  spawn/u n=2 +6% and n=4 +5%; spawn n=4-16 is 8-25% faster. Its
  pingpong-via-bus rows swing more than 2x between two runs of the same
  0.1.2 build (0.335 vs 0.902 s), so their deltas are left out as noise.
- **Native binary size** +36% (`compiler` section: the 208 common examples'
  binaries 41.0 -> 55.7 MB; +50%, 61.4 MB, at 6b64d8a03). `ack` is
  169144 -> 235544 bytes. Every app still links per-task stdio, the signal
  stop watcher, CPU topology and file-root code; the per-task stdio share is
  #1259.
- **Compiler:** front-end time +31.4% over the examples (382.8 -> 502.8 ms,
  past the report's 25% budget flag); summed over the 208 common programs,
  emit +15%, check +13%, generated C +12%, C compile time +7% (58.5 ->
  62.8 s). Not attributed: `bench_lang_eval`'s own check row (best of 7)
  drifted from about 840 to about 920 us over the cycle in the bisect and
  A/B harness (the release report's own run reads 720 us) with no single
  step of 5% or more, and 0.1.2's bench timed check and compile as one
  sample, so it has no comparable figure.
- **Scheduling latency** (log2 buckets, one run each, soft): summed slice
  p99 +3% on the VM and +6% natively; native wait p99 +18% (median ratio
  per program 1.30), VM wait p99 +5%.
- **VM memory floor** about +0.5 MB per program. The release report's
  memory section reads the VM total +9.4% over the 194 examples both
  releases ran (median peak RSS 10.4 -> 11.7 MB), but the section re-run
  back to back on 6b64d8a03 and on f4fb4eea9 reads +4.6% and +5.2% (median
  10.9 MB both): a VM peak moves by up to about 1 MB from run to run, and no
  fix moved it. The rows over 15% in the report (`velodump` +3.6 MB,
  `velofmt`, `http_response`, `http_parse`, `macro_item`, most short
  examples by 1.6-2.3 MB, and the workloads `recv_loop` +2.1 MB and
  `gen_instance_break` +1.6 MB) are that floor plus run-to-run spread and
  compile-time work. Native total is -0.3%. Workloads: `frame_depth` +13%
  (+15 MB), `fan_out` +11% (+9 MB), `struct_chan_inflight_1m` +8% (+33 MB)
  on the VM and +5% (+32 MB) natively.
- **One to two cores, unpinned single runs** (cores sweep at f4fb4eea9): the
  web server VM -8% at 1 core (25977 -> 23922 req/s) and -11% at 2, with
  p99 890 -> 1083 us at 1 (+22%) and 825 -> 945 us at 2 (+15%); native -7%
  at 1 (45309 -> 42122); native `parallel for` +6% (0.0175 -> 0.0186 s) and
  native fan-out +6.5% (0.0062 -> 0.0066 s) at 1 core. The plain-HTTP
  reference row of the HTTPS bench (at 6b64d8a03): -14% req/s (24716 ->
  21328), p50 587 -> 719 us, p99 813 -> 1103 us. The VM `parallel for` and
  Domain fan-out are now 12-19% faster than 0.1.2 at 1-4 cores, and the web
  server is much faster from 8 cores up (VM 61.6k -> 102.9k req/s at 8
  cores, native 72.0k -> 154.9k; native from 2 cores).

## Deferred to 0.1.4 (filed)

- From the bench bisect (Known costs above): #1255 VM JSON `str`-return
  carry, #1256 #1062's VM interpreter layout, #1257 VM `Dict`/`Set`
  regions, #1258 the spawn/join bench row, #1259 per-task stdio in every
  app's binary, #1261 native small-size dicts and the list build+sum
  kernel.
- #1242 a failed spawn of a missing program can close a concurrent spawn's
  reply socket (`subprocess`, new this release); open, under investigation.
- #1241 `mut b = a` inside a `parallel for` body launders a write to the
  outer list: the gap beside #1224's refusals; no backend runs the shape yet.
- #1218 a false negative of #1172's "can never match" check (no wrong code).

- #1185 memory management v3: the remaining rules and slices (381 loops of
  the tree still refuse to rewind; the census ratchets them down).
- #1221 a long-lived Dict store: the first item landed (one hash per store);
  the rest is a further speed-up, not a fix.
- #1189 an owner-task map against the shared ptrie map: a measurement study,
  not a user-visible change.
- #1175 the ptrie count in a per-snapshot root record: measured, the ruling
  on whether to adopt it is pending.
- #1173 a small TSan row for ptrie commit combining (the 30-writer row was
  too heavy for `tsan_cores`); coverage, not a known bug.
- #1039 the native pattern gaps left after its two landed items: a match
  that also puts a struct pattern at a sum-valued field still declines to the
  VM (correct, just not native).
- #1003 wine: `sigint_stop_accept` intermittently ends with status 0; wine
  only, the wine gates are nightly-only.
- #965 wine: the `kill` row can wedge under wine; nightly-only gate.
- #949 wine ladder flakes; the loaded-host retry and the display fix landed,
  the remaining flakes are wine-only.
- #795 a `match` on an async call inside a Domain body: needs an
  implicit-nursery design slice; the boundary is pinned.
- #68 shared collections: the residue after `shared List` (moving
  operations, wider transaction shapes).
- #1114 the macOS port: on its own branch, not in this release; the
  Linux-vs-Mac benchmark comparison waits for it to merge (no hurry, per the
  user).
