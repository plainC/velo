<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.3 memory against pre-#1185 S2 (cgroup `memory.peak`)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-11-15 10:17 +0200 (770 s, load1 0.55 at start) |
| Old | 9d746d699 (2e47fe37^, before the long-lived region per task, #1185 S2) |
| New | 6b64d8a03 (before the perf fixes 0d6c87e22, fc0634b6b, 709c14789 and f4fb4eea9) |
| Builds | Release, `-DVELO_TENSOR_ACCEL=OFF` on both sides, so `run_tests.py` cages its children with RLIMIT_AS inside the measured cgroup instead of in sibling scopes |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads), no other work running |
| Harness | `memory_peak_compare.sh` + `memory_peak_summarize.py` (kept in the scratch notes, `notes/release013/`, not checked in) |

Each unit ran ALONE in its own transient scope (`systemd-run --user --scope
-p MemoryMax=8G -p MemorySwapMax=0 -p OOMPolicy=continue`, the clock outside),
and a shell inside the scope read `memory.peak` after the command ended:

- `ctest:<case>`: every `system_*` group both builds register, plus
  `apps_velo_codegen_parity`: the whole harness (python, velo, cc and the
  programs). Each side runs ITS OWN tree's suite, so a group whose rows
  changed between the commits is not the same workload.
- `vm:<example>`: `velo --quiet examples/<x>.velo` (the release tree's
  examples on both sides), stdin `/dev/null`.
- `native:<example>`: the compiled program only (emit and cc ran outside the
  measured scope).

`memory.peak` is what the cgroup charged: anonymous memory and page cache
first touched inside it. The `velo` binary's own pages, already cached, are
not counted, so a VM example reads about 3 MB here where `memory_report.sh`'s
peak RSS reads about 11 MB.

## Reading it

- **Flat.** Over 216 examples the VM total moves +0.8% and native -0.8%; the
  test groups +2.8%, mostly `system_nesting_limit` (+89 MB, +7%). No example
  grows by more than 1.1 MB.
- **Why the big wins are not here.** The examples are short programs, and the
  loops MM v3 makes flat (the NEWS figures: 1M passes 190 MB -> 11 MB) are in
  the tests and benchmarks, not in `examples/`. The old side also already
  holds #1062 and #1160. The release report's memory section
  (`memory-*.md`, against 0.1.2) covers the whole cycle, workloads included:
  native `list_slots_1m` 130 -> 65 MB.
- **Regressions over 5% and 1 MB:** `native:select` 2.1 -> 3.2 MB;
  `system_nesting_limit` +89 MB; `system_shell` and `system_shell_sessions`
  +2.6-2.7 MB (more shell rows).
- Two groups are not comparable: `system_codegen_parity` and `system_tls`
  failed (exit 8) on the old side in this configuration and pass on the new.

## Totals (comparable rows)

| Kind | Rows | Old MB | New MB | Change |
|---|---|---|---|---|
| ctest | 42 | 4137.8 | 4252.7 | +2.8% |
| vm | 216 | 943.9 | 951.8 | +0.8% |
| native | 216 | 605.2 | 600.6 | -0.8% |

## Largest wins (by MB)

| Unit | Exit | Old MB | New MB | Change |
|---|---|---|---|---|
| `ctest:system_arena_oom` | 0 | 60.2 | 53.9 | -6.3 MB (-10.4%) |
| `vm:pattern_matching` | 30 | 3.7 | 2.8 | -0.9 MB (-24.8%) |
| `vm:sys` | 0 | 3.4 | 2.6 | -0.8 MB (-23.0%) |
| `native:enums` | 2 | 2.9 | 2.2 | -0.7 MB (-24.7%) |
| `ctest:system_debug_shell` | 0 | 34.6 | 33.9 | -0.7 MB (-2.0%) |
| `native:protocol_in_async` | 42 | 3.1 | 2.5 | -0.7 MB (-21.0%) |
| `vm:domain_deadline` | 7 | 3.1 | 2.5 | -0.6 MB (-20.6%) |
| `native:lists` | 118 | 2.7 | 2.1 | -0.6 MB (-22.9%) |
| `native:fallible_tuple` | 117 | 3.0 | 2.4 | -0.6 MB (-19.6%) |
| `native:coop_set` | 100 | 3.2 | 2.6 | -0.6 MB (-18.0%) |
| `native:echo_server` | 32 | 3.2 | 2.6 | -0.6 MB (-17.8%) |
| `vm:list_str_compare` | 42 | 3.8 | 3.2 | -0.6 MB (-15.0%) |
| `vm:sizeof` | 45 | 3.0 | 2.4 | -0.6 MB (-18.6%) |
| `native:sort` | 42 | 2.9 | 2.4 | -0.6 MB (-18.8%) |
| `vm:str_enum` | 3 | 2.9 | 2.4 | -0.5 MB (-18.3%) |
| `ctest:system_script` | 0 | 32.6 | 32.1 | -0.5 MB (-1.6%) |
| `native:str_comprehensions` | 41 | 2.9 | 2.3 | -0.5 MB (-18.6%) |
| `vm:gather_sum` | 29 | 3.2 | 2.6 | -0.5 MB (-16.8%) |
| `native:socket_struct_helper` | 0 | 3.2 | 2.6 | -0.5 MB (-16.5%) |
| `native:async_await_reread` | 63 | 2.9 | 2.4 | -0.5 MB (-17.6%) |
| `native:array` | 18 | 2.6 | 2.1 | -0.5 MB (-19.4%) |
| `vm:async_await_scalar` | 47 | 2.8 | 2.3 | -0.5 MB (-17.0%) |
| `native:derive_iter` | 42 | 3.1 | 2.7 | -0.5 MB (-15.2%) |
| `vm:socket_accept_if` | 10 | 3.3 | 2.8 | -0.5 MB (-14.4%) |
| `vm:tcp_echo` | 24 | 3.1 | 2.7 | -0.5 MB (-14.6%) |

## Regressions (over 5% and over 1 MB)

| Unit | Exit | Old MB | New MB | Change |
|---|---|---|---|---|
| `ctest:system_nesting_limit` | 0 | 1270.1 | 1358.9 | 88.9 MB (+7.0%) |
| `ctest:system_shell` | 0 | 51.7 | 54.4 | 2.7 MB (+5.2%) |
| `ctest:system_shell_sessions` | 0 | 44.4 | 47.1 | 2.6 MB (+5.9%) |
| `native:select` | 200 | 2.1 | 3.2 | 1.1 MB (+49.6%) |

## Not comparable (2 rows)

Exit statuses differ, or a side has no peak (a decline, a timeout). Every row is in the .tsv.

- `ctest:system_codegen_parity`: old 8, new 0
- `ctest:system_tls`: old 8, new 0

Every comparable row, sorted by change: the .tsv beside this file (474 rows).
