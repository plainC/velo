<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Release 0.1.1 — pre-tag checklist

The version triplet is already `0.1.1` (`include/velo/config.h`, a923149d), but
the release was **tagged on 2026-10-14**. This file was the gate (gitea #189, milestone
0.1.1, due 2026-10-16): before tagging, every item below is either checked off
with its evidence or explicitly deferred with a reason. Nothing is silently
dropped.

Scope: gitea milestone 0.1.1 (190+ issues closed). The user-visible changes are
in `NEWS.md` under "Unreleased"; the headline areas are the multi-core language
runtime (#447), Windows networking and TLS (#129, #304), the HTTPS client and
benchmark tool (#160), HTTP resources as tasks (#207 S2), and the per-release
report tooling (#390).

---

## Gates

- [x] **Full verification ladder green on master** (`tools/verify.sh`: format,
  build, ctest, examples-native, tree-wide tidy). Last full run: ALL GREEN at
  b7d8ea15 / a923149d (2026-10-14). `tsan_cores` (the `--cores N` programs, VM
  and native, under ThreadSanitizer) is part of every verify: 0 reports.
- [x] **Windows/MSVC build + `ctest` green (the maintainer's run).** MSVC
  x64-Debug with vcpkg libffi + OpenSSL, master b7d8ea15, 2026-10-14:
  **135/135**, `--have-ffi=1 --have-tls=1`. Includes the system ROOT store
  (43 anchors), HTTPS serving on the VM, `cores_https_*`, named time zones via
  `icu.dll`. Plus the #129 S5 probe on real Windows: a public `https://` fetch
  with `ca` omitted (status 200) and `SSL_CERT_FILE` precedence (an empty
  bundle refuses). The MinGW cross-build runs every verify under wine
  (`win_build`, `win_unit_tests`, `win_system_tests`). Code after b7d8ea15 is
  the version bump and report data only.
- [x] **Release report (gitea #189/#390)** on the idle desktop, Release build
  with `-DVELO_BUILD_BENCH=ON`, `tools/release_report.sh --build-dir build-rel
  --out docs/reports/0.1.1`: `docs/reports/0.1.1/report.md`, every section ok
  (bench, memory, latency, declines, compiler, static), each with a delta
  against 0.1.0; the 0.1.0 compiler/static baseline was measured from the tag
  with the new tools (cf4b7d7d). Commits 2f5d1000..4a4f947a. Known reporter
  caveats: #517 (some main() return values read as crashes/kills).
- [x] **Multi-core numbers** (`tools/cores_sweep.sh`, idle, Release):
  `docs/reports/0.1.1/cores-sweep.md` (e5e92e42).
- [x] **HTTPS benchmark** (`httpbench --self-tls`, idle, Release):
  `docs/reports/0.1.1/https-bench.md` (3a09eebb).
- [x] **Full ctest under ThreadSanitizer — release-only step (ruling 1b,
  2026-10-13).** `ctest --test-dir build-tsan` with `tools/tsan.supp`:
  198/208, recorded with its triage in `docs/reports/0.1.1/tsan-full-ctest.md`
  (a858f817). One real race in velo code, pre-existing and teardown-only
  (#519); the other failures are harnesses that do not fit a TSan build and
  GUI-library reports (#520). *Verdict: not a release blocker — the multi-core
  paths are covered by `tsan_cores` with 0 reports; #519/#520 are 0.1.2.*

## Release notes

- [x] **Multi-core wording (gitea #447).** The user approved option (a)
  (2026-10-14); it opens the 0.1.1 section of `NEWS.md`. Numbers from
  `docs/reports/0.1.1/cores-sweep.md`:

  > Multi-core runtime, opt-in: `velo --cores N` (or `VELO_CORES=N`) runs a
  > program on N cores; the default stays 1. `parallel for` children, the HTTP
  > and HTTPS servers' handlers and channel senders spread across cores;
  > channel receivers stay on the main core. Measured on a 16-core desktop
  > (Release, VM): `parallel for` 7.9x at 16 cores, a Domain fan-out 4.1x, the
  > stdlib web server ~2x. Limits: placement at spawn, no migration or load
  > balancing yet; `--debug`/`--dap` run on one core.

  #447 closed with the release.
- [x] **NEWS complete** for every 0.1.1 landing (audits 2026-10-13 and
  2026-10-14; a4c0e0cb). BREAKING entries present: unknown str / f-string /
  char escapes are compile errors (#484, #495); receiver mutability is part of
  a protocol signature (DEC-207-11); `serve_tls` / `serve_ready_tls` take the
  `TlsContext` over (#460); `@macro` bodies that pattern-match the curated
  `ast` see a trailing `pos` field on every `Expr`/`Stmt` (#358).

## Release day (released 2026-10-14, two days before the milestone's due date)

- [x] `## Unreleased` in `NEWS.md` became `## 0.1.1 — 2026-10-14`, with a
  new empty `## Unreleased` above it (prepend mode, see its header).
- [x] `README.md` no longer calls 0.1.0 the milestone target;
  `docs/lang/README.md`: each landing carried its own doc edit; not
  re-audited end to end for this release.
- [x] No `TODO`/`FIXME` that blocks the release (none in `src/` or
  `include/`).
- [x] Tag `0.1.1` on the release commit (annotated, like 0.1.0:
  "Velo 0.1.1 — ...; benchmark report in docs/reports/0.1.1"), push the tag,
  close milestone 0.1.1, close #189.

---

## Deferred to 0.1.2 (filed, with reasons on each issue)

- #519 extern descriptor freed at teardown while a noreturn tier job runs
  (TSan; pre-existing, teardown-only).
- #518 a fallible main's TERMINATING arm jumps over `velo__arena`/`velo__err`
  (UB on a terminated fallible main; pre-existing, seen only at `-O2`).
- #516 the system-trust TLS context is built per request (~100 ms slice
  overrun on Windows; serialized handshake-per-request throughput).
- #517, #520, #521, #522, #523 report / TSan-harness tooling remainders.
- #515 Windows tz abbreviations table (DEC-TZWIN-1 (b)).
