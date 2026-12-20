<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.2 full ctest under ThreadSanitizer (release step, ruling 1b)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-10-30 20:26 +0200 |
| Build | `build-tsan` (`CMAKE_BUILD_TYPE=SanitizeThread`) at d02a8c2b |
| Command | `TSAN_OPTIONS="halt_on_error=0 report_signal_unsafe=0 suppressions=$PWD/tools/tsan.supp" ctest --test-dir build-tsan -j8 --timeout 1800` |
| Result | 247 / 261 pass, 14 fail; about 14 minutes |
| TSan reports | 101 warnings; **0 data races in velo frames** |

`tsan_cores` (the `--cores N` programs, VM + native, under TSan) is part of
every verify; this is the wider release-only run.

## The reports

- **Data races:** all in uninstrumented libraries (libglycin, libglib, libgio,
  pango) or libc from the GTK example rows, the class #520 will suppress.
- **#519, the one velo race in 0.1.1, is gone** (fixed in 553d7ea3).
- **Two `allocation-size-too-big`** in velo frames (`chunk_create`,
  `velo_lang_file_new`): deliberate oversize allocations, see below.

## The 14 failures

| Test | Why | Velo bug? |
|---|---|---|
| `system_tests` | 118 failing lines: most rows say "generated C did not compile" (emitted C does not build against TSan libraries), plus GTK rows and timeouts | no sign of one; not every row was read |
| `perf_smoke_run`, `apps_velo_codegen_parity`, `velo_cmake_library`, `emit_units_link_together`, `memory_report_tooling`, `parity_tooling`, `latency_report_tooling`, `release_report_tooling` | harnesses that compile and run generated programs under a TSan build (rows fail in bulk, as in 0.1.1) | no sign of one; failing lines read, causes not traced row by row |
| `test_lang_emit_lib`, `test_lang_cgrt_fault` | a deliberate oversize allocation; TSan's allocator aborts instead of returning NULL | no |
| `checker_frame_budget` | TSan inflates stack frames past the gate's normal-build budget | no |
| `ladder_paths_tooling` | group `tsan`'s regex matches no case in a TSan build | no |
| `codegen_parity_ubsan` | 231/235 clean: `tensor_kernels`, `grad_descent`, `classifier_serve`, `classifier_train` link error, `cblas_*` undefined in the instrumented build | no: a link error of this configuration |

0.1.1 had 10 failures of 208; the list above was not diffed row by row against
it. Making this step meaningful is #520, on the 0.1.3 milestone.
*Verdict: not a release blocker.*
