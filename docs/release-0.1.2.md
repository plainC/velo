<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.2 — pre-tag checklist

The version triplet is already `0.1.2` (`include/velo/config.h`, d02a8c2b), and
the release was **tagged on 2026-10-30**. This file was the gate (gitea #189, milestone
0.1.2): before tagging, every item below is either checked off with its
evidence or explicitly deferred with a reason.

Scope: gitea milestone 0.1.2. The user-visible changes are in `NEWS.md`; the
headline areas are the mutability epic (#802), cleanup on cancel and fault
(#99), checker soundness, wider native lowering (#832, #843, #310) and the
VM's untagged slots (#72).

---

## Gates

- [x] **Full ladder ALL GREEN** at d02a8c2b (2026-10-30).
- [x] **MSVC build clean** at 4fcc0987 (the maintainer's run, 2026-10-30); the
  code after it is the version bump and report data only.
- [x] **Release report** on the idle desktop, Release build with
  `-DVELO_BUILD_BENCH=ON`: `docs/reports/0.1.2/report.md`, every section ok,
  each with a delta against 0.1.1.
- [x] **Multi-core numbers:** `docs/reports/0.1.2/cores-sweep.md`.
- [x] **HTTPS benchmark:** `docs/reports/0.1.2/https-bench.md`.
- [x] **Full ctest under ThreadSanitizer:** 247/261,
  `docs/reports/0.1.2/tsan-full-ctest.md`. 0 data races in velo frames; the
  failures are harnesses that do not fit a TSan build (#520).
  *Verdict: not a release blocker.*
- [x] **`tools/idle_bench.sh`** at d02a8c2b: every step OK, including the fuzz
  sweep. Kept in the scratch root, not checked in.
- [x] **NEWS** folded for every landing.

## Release day

- [x] `## 0.1.2 — unreleased` in `NEWS.md` got its date.
- [x] Tag `0.1.2` on the release commit (annotated, like 0.1.1), push the tag.
- [x] Close milestone 0.1.2 and #189.

## Known costs

- "Compile once" in `bench_lang_eval` rises by about 40-60 us per program
  since 0.1.1. Measured after the release: most of this was cold-sample
  noise in the row (#541). What is real on short programs is about 28 us for
  the front-stack thread each compile now spawns (#882, tracked in #905). Not seen in a whole run: the checker total over the examples is flat (403 ms vs 411 ms).

## Deferred to 0.1.3 (filed)

- #895 a mixed-instantiation tuple is typed uniform (a runtime index crashes
  both backends; pre-existing).
- #896 modest programs take the compiler past 2 GiB; #890 slow emit.
- #897, #898 checker aborts and refusals in generic corners.
- #899, #900, #901 the remaining copy shapes and tidy-up.
- #520 the TSan release step.
