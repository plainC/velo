<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.1 full ctest under ThreadSanitizer (release step, ruling 1b)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-14 00:39 +0300 |
| Build | `build-tsan` (`CMAKE_BUILD_TYPE=SanitizeThread`) at e5e92e42 (code = a923149d) |
| Command | `TSAN_OPTIONS="halt_on_error=0 report_signal_unsafe=0 suppressions=tools/tsan.supp" ctest --test-dir build-tsan -j8 --timeout 1800` |
| Result | 198 / 208 pass, 10 fail, 4 skipped (no CBLAS-pin rows, scoped_pools_rss); 379 s |
| TSan reports | 87, all inside `system_tests` |

`tsan_cores` (the `--cores N` programs, VM + native, under TSan) is part of
every verify and is green with 0 reports; this is the wider release-only run.

## The 87 reports

- **2 in velo's own code, one bug -- gitea #519.** `lang_extern_noreturn_mainloop`:
  `velo_lang_run_vm` frees the program (`velo_lang_program_free` ->
  `velo_lang_extern_desc_free`) while a dedicated-tier extern job that never
  returns (a GUI main loop) still runs on the tier thread and holds its
  descriptor. Pre-existing; a use-after-free only if the call returns after
  teardown.
- **85 inside uninstrumented GUI libraries** (libglycin, libglib, libgio,
  libgobject, pango) from the GTK example rows; to be suppressed with
  `called_from_lib:` as libcrypto already is (#520).

## The 10 failures

| Test | Why | Velo bug? |
|---|---|---|
| `system_tests` | ~60 `cores_*` rows exit 66: run_tests.py's per-child RLIMIT_AS cage, which TSan refuses (`setrlimit() failed 22`); `cores_native_build_*` cannot link (below); the GTK rows report the races above | only #519 |
| `perf_smoke_run`, `apps_velo_codegen_parity`, `velo_cmake_library`, `emit_units_link_together`, `memory_report_tooling`, `latency_report_tooling`, `release_report_tooling` | they link EMITTED C against the TSan-instrumented `libvelo_*.a` without `-fsanitize=thread`: `undefined reference to __tsan_*` | no (harness) |
| `test_lang_emit_lib` | a deliberate oversize allocation (the overflow path); TSan's allocator aborts instead of returning NULL | no (needs `allocator_may_return_null=1`) |
| `checker_frame_budget` | TSan inflates stack frames past the gate's normal-build budget | no |

Making this step meaningful (0 failures, 0 velo-frame reports) is gitea
#520; the one real race is #519. Neither blocks 0.1.1: the runtime's
multi-core paths are covered by `tsan_cores` with 0 reports.
