<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 full ctest under ThreadSanitizer (release step, ruling 1b)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-11-15 09:08 +0200 |
| Build | `build-tsan` (`CMAKE_BUILD_TYPE=SanitizeThread`) at 6b64d8a03 |
| Command | `TSAN_OPTIONS="halt_on_error=0 report_signal_unsafe=0 suppressions=$PWD/tools/tsan.supp" ctest --test-dir build-tsan -j8 --timeout 1800` |
| Result | 417 / 446 pass (391 pass, 26 skip), 29 fail; 2016 s (about 34 minutes) |
| TSan reports | 87 data-race warnings; **0 data races in velo code** |

`tsan_cores` (the `--cores N` programs, VM + native, under TSan) is part of
every verify; this is the wider release-only run. The case count grew from
261 because the system suite is now one case per group.

## The reports

- **Data races:** all 87 race on memory inside uninstrumented libraries the
  GTK example rows reach through `@extern`: libglycin (56), libglib, libgio,
  libgobject, pango and fontconfig, plus one `closedir` in libc. A velo frame
  appears in 80 of them only as the caller of the FFI call
  (`velo_lang_extern_call`) that allocated through `g_malloc`; the racing
  accesses are in the libraries' own threads. The same class as 0.1.2, which
  #520 is to suppress.
- **Two `allocation-size-too-big`** in velo frames (`chunk_create`,
  `velo_lang_file_new`): deliberate oversize allocations, as in 0.1.2; TSan's
  allocator aborts where the normal one returns NULL.

## The 29 failures

| Test | Why | Velo bug? |
|---|---|---|
| `system_codegen_parity` (84 rows), `system_cores` (21), `system_tls`, `system_connect_park`, `system_classifier_serve`, `stream_exits`, `term_restore`, `fuzz_smoke` (20), `apps_velo_codegen_parity`, `cuda_gate` | "generated C did not compile": emitted C built with the plain compiler against the TSan-instrumented runtime archives (or a `-Werror` warning class that build adds); the VM halves of these rows pass | no |
| `velo_cmake_library`, `emit_units_link_together`, `runtime_link_boundary` | link a program against the TSan archives without `-fsanitize=thread`: undefined `__tsan_*` | no: a configuration that cannot link |
| `perf_smoke`, `perf_smoke_run`, `decline_census`, `ast_verify_resolved_corpus` | fixed per-file clocks (5-18 s) on a TSan compiler several times slower: `classifier_serve.velo` 5.6 s against 5 s, `vsh.velo` past 17-18 s | no |
| `stop_signals` (a ctest Timeout; its native rows also hit the compile class, and its VM row `stop_accept TERM` ended at the cage's clock, 124, where it wants 143: a TERM did not stop an accept park in time under TSan), `system_stop_signals` (`sigint_stop_accept`, `sigint_stop_int_take`), `system_shell_rss`, `system_diag` (`lang_gtk_hello`), `system_nesting_limit` | timing and size budgets under TSan: a stop that has 4 s, slice-watchdog warnings in rows that read stderr, a deep-nesting row killed (-9) on the inflated stack | no sign of one; the VM rows of the stop group pass in every normal and ASan ladder |
| `test_lang_emit_lib`, `test_lang_cgrt_fault` | the deliberate oversize allocations above | no |
| `memory_report_tooling`, `latency_report_tooling`, `parity_tooling`, `release_report_tooling` | self-tests that compile and run generated programs under the TSan build (the same compile class) | no |
| `ladder_paths_tooling` | group `tsan`'s regex matches no case in a TSan build | no |

0.1.2 had 14 failures of 261; the list above was not diffed row by row
against it, and causes were read from the failing lines, not traced row by
row. #520 (making this step meaningful) is still open.
*Verdict: not a release blocker.*
