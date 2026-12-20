#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""
System test runner for Velo - tests command-line argument passing.
Verifies log level and log file arguments work correctly.

Usage: run_tests.py <velo-binary> [--key=value ...] [--flag ...]

--target=auto|windows|posix (default auto = this host's sys.platform) picks
which platform's POSIX-only-on-Windows rows this run applies to the binary
under test -- see TARGET_WINDOWS's own comment (systest/common.py) for why this
must be settable independently of the host running this script: under wine (a
Linux host running a MinGW-built velo.exe) the two diverge, and gitea #244's
whole point is that a wine run must pass --target=windows to apply the same
skips a real Windows/Visual-Studio ctest run applies. CAUTION: do not point
--target=posix at a Windows binary under wine as a diagnostic — the shell/DAP
rows then drive a binary that refuses them, and wine detaches the emulated
process from the Python-tracked child, so the per-row timeout kills only the
launcher and the run can hang indefinitely (found in the #244 review).

--host-wine marks this as a wine run (requires --target=windows) and enables
the small, explicitly-documented set of skips for failures that are wine
emulation artifacts rather than real Velo behaviour -- see HOST_WINE's own
comment in systest/common.py. It also sets the default --timeout-scale to 4.0
(see below).

--timeout-scale=<f> (default: 4.0 under --host-wine, 1.0 otherwise, either
times $VELO_SYSTEM_TIMEOUT_SCALE, a slower box's factor, or else this
platform's `system` column of tools/box_clocks.tsv) scales
every subprocess timeout= in this runner by <f> -- see t()'s own comment
(systest/common.py) for why a wine run needs more slack than a native one for
the identical row (gitea #247).

tools/win_system_tests.sh is the ctest gate that drives this against
build-win/src/velo.exe under wine with both flags set.
"""

import math
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

# Windows consoles default to a legacy code page (e.g. cp1252) that cannot
# encode the emoji used in the progress output, which raises UnicodeEncodeError
# and kills the runner before any test runs. Force UTF-8 on our own streams
# (replacing anything still unencodable) so output never crashes the run.
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass

from systest import common, lang, msvc, retry
from systest.facts import run_facts_contract_tests
from systest.cli import (run_cli_positional_tests, run_decline_report_tests,
    run_scaffold_tests, run_emit_check_tests, run_emit_lib_tests, run_head_stdin_streaming_test,
    run_misc_tests, run_module_exit_status_tests, run_module_fault_test,
    run_script_tests, run_shell_tests, run_system_tests,
    run_read_chunk_cancel_test, run_subprocess_tests,
    run_wc_stdin_chunks_test)
from systest.nesting import run_nesting_limit_tests
from systest.lang import (run_lang_diag_tests, run_lang_tests)
from systest.shell import (run_shell_pipe_tests, run_shell_pipes_vm_tests,
                           run_shell_rss_tests, run_shell_sessions_tests)
from systest.os_sessions import run_os_sessions_tests
from systest.stop import run_stop_signal_tests
from systest.daemon import run_daemon_tests
from systest.emit_exe import run_emit_exe_tests
from systest.hash_flood import run_hash_flood_tests
from systest.profile import run_profile_tests
from systest.pq_wire import run_pq_wire_tests
from systest.codegen_parity import run_codegen_parity_tests
from systest.native import (run_arena_oom_tests, run_connect_park_tests,
    run_cores_tests, run_link_libs_tests, run_print_flush_tests,
    run_stdin_stall_tests)
from systest.debug import (run_dap_execution_control_tests,
    run_dap_inspection_tests, run_dap_tests, run_debug_repl_tests,
    run_debug_shell_tests)
from systest.net import (run_classifier_serve_test, run_classifier_train_test,
    run_accept_untimed_exhausted_test, run_http_accept_exhausted_test,
    run_http_accept_loops_test,
    run_http_hello_client_test,
    run_tls_round_trip_test, run_ws_flood_test)


if __name__ == "__main__":
    # Every row's velo and compiled program hash under one key (ctest sets it
    # too; a hand run gets it here): a row printing hash() is then stable.
    if not os.environ.get("VELO_HASH_SEED"):
        os.environ["VELO_HASH_SEED"] = "0"
    # No developer's velo.toml reaches a row (DEC-IDE-11); a row that pins
    # the settings sets its own VELO_CONFIG.
    os.environ["VELO_CONFIG"] = "none"
    # A stop runs the rows' `finally`s, which end what they started.
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    if len(sys.argv) < 2:
        print("Usage: python run_tests.py <path_to_velo_binary> [options]")
        print()
        print("Options (all optional `--key=value` / bare `--flag` forms):")
        print("  --target=auto|windows|posix   which platform's POSIX-only")
        print("                                 rows to apply to <binary>")
        print("                                 (default: auto = this")
        print("                                 host's own sys.platform)")
        print("  --host-wine                    <binary> is a Windows build")
        print("                                 running under wine on a")
        print("                                 POSIX host (requires")
        print("                                 --target=windows); enables a")
        print("                                 few narrow wine-only skips")
        print("  --timeout-scale=<f>            multiply every subprocess")
        print("                                 timeout= by <f> (default:")
        print("                                 4.0 under --host-wine, 1.0")
        print("                                 otherwise -- see t()'s own")
        print("                                 comment)")
        print("  --cc=... --include=... --libs=...   a C compiler + velo")
        print("                                 static libs, for the")
        print("                                 codegen-parity suite")
        print("  --have-ffi=0|1 --have-sqlite3=0|1 --have-tls=0|1")
        print("  --have-cuda=0|1 --have-opencl=0|1 (default 0)")
        print("  --have-ptrie-heap=0|1 (default 1)")
        print("  --runtime-libs=... --rss-cage=0|1")
        print("  --msvc-crt=/MD|/MDd --msvc-include= --msvc-libdirs=")
        print("  --msvc-path=                   an MSVC build: its CRT and")
        print("                                 `|`-separated package dirs")
        print("  --groups=a,b,...               run only these groups (an")
        print("                                 unknown name is fatal)")
        print("  --list-groups                  print every group name, in")
        print("                                 run order, and exit")
        print("  --shard=K/N                    run every Nth row (from row K)")
        print("                                 of the table-driven groups")
        print("                                 (lang, diag)")
        print("  --smoke=<list>|1               the smoke tier (also")
        print("                                 VELO_TEST_SMOKE): each group")
        print("                                 runs only its rows of the")
        print("                                 list (key system_<group>;")
        print("                                 1 = tools/smoke_cases.tsv); a")
        print("                                 group with no row runs")
        print("                                 nothing, one that cannot run")
        print("                                 a subset fails")
        sys.exit(1)

    binary = sys.argv[1]
    # Optional `--key=value` args from CMake for the codegen-parity suite.
    opts = dict(
        a[2:].split("=", 1)
        for a in sys.argv[2:]
        if a.startswith("--") and "=" in a
    )
    # Bare `--flag` args (no `=value`) -- `--host-wine` lives here, next to the
    # `--key=value` ones above rather than in `opts`, since it takes no value.
    bare_flags = {
        a[2:] for a in sys.argv[2:] if a.startswith("--") and "=" not in a
    }
    # `--target=windows|posix|auto` (default `auto` = the HOST's own platform,
    # `sys.platform`) picks which platform's POSIX-only rows this run applies
    # -- see TARGET_WINDOWS's own comment in systest/common.py for why this
    # must be settable independently of the host (the wine gate always passes
    # `--target=windows`).
    target = opts.get("target", "auto")
    if target == "windows":
        common.TARGET_WINDOWS = True
    elif target == "posix":
        common.TARGET_WINDOWS = False
    elif target == "auto":
        common.TARGET_WINDOWS = sys.platform.startswith("win")
    else:
        print(f"unknown --target={target!r} (want auto, windows, or posix)")
        sys.exit(1)
    common.HOST_WINE = "host-wine" in bare_flags
    if common.HOST_WINE and not common.TARGET_WINDOWS:
        print("--host-wine only makes sense with --target=windows")
        sys.exit(1)
    # gitea #247: every subprocess timeout= in this runner is scaled by
    # TIMEOUT_SCALE (see t()'s own comment for the measurement). Default 4x
    # under --host-wine, 1x otherwise; --timeout-scale=<f> overrides either
    # default explicitly, e.g. for the teeth check (`--timeout-scale=0.01`
    # must fail the script rows and name them TIMEOUT) or a slower box.
    if "timeout-scale" in opts:
        try:
            common.TIMEOUT_SCALE = float(opts["timeout-scale"])
        except ValueError:
            print(f"--timeout-scale={opts['timeout-scale']!r} is not a number")
            sys.exit(1)
        if not math.isfinite(common.TIMEOUT_SCALE) or common.TIMEOUT_SCALE <= 0:
            print(f"--timeout-scale={common.TIMEOUT_SCALE} must be a finite number > 0")
            sys.exit(1)
    else:
        # A box slower than the one the rows were clocked on multiplies the
        # default: VELO_SYSTEM_TIMEOUT_SCALE (a remote lane ladder's,
        # tools/remote_boxes.tsv), else this platform's row of
        # tools/box_clocks.tsv.
        box = (os.environ.get("VELO_SYSTEM_TIMEOUT_SCALE", "")
               or common.box_clock_default())
        try:
            box_scale = float(box)
        except ValueError:
            print(f"VELO_SYSTEM_TIMEOUT_SCALE={box!r} is not a number")
            sys.exit(1)
        if not math.isfinite(box_scale) or box_scale <= 0:
            print(f"VELO_SYSTEM_TIMEOUT_SCALE={box_scale} must be a finite number > 0")
            sys.exit(1)
        common.TIMEOUT_SCALE = (4.0 if common.HOST_WINE else 1.0) * box_scale
    # Whether the built VM can call C (CMake found libffi). Absent => assume it
    # can, so a hand-run of this script still exercises the FFI cases.
    have_ffi = opts.get("have-ffi", "1") == "1"
    common.HAVE_FFI = have_ffi
    # Whether this system has the optional sqlite3 library. Absent => assume it
    # does, so a hand-run still exercises the cases (the same default as
    # have-ffi, and for the same reason).
    have_sqlite3 = opts.get("have-sqlite3", "1") == "1"
    # Whether this velo was built with a TLS backend (gitea #126). Absent =>
    # assume it was, the same default and the same reason as the two above.
    have_tls = opts.get("have-tls", "1") == "1"
    # Whether CMake found CUDA (libcuda + libnvrtc + the headers, gitea #426).
    # Absent => assume NOT: unlike the three above, a CUDA row needs a GPU as
    # well as the libraries, so guessing "present" on a hand-run would turn a
    # GPU-less box red. A module-level flag (systest.common) because only the
    # cuda rows read it.
    common.HAVE_CUDA = opts.get("have-cuda", "0") == "1"
    # Whether CMake found OpenCL (the ICD loader + <CL/cl.h>, gitea #1698):
    # absent => NOT, CUDA's reasoning.
    common.HAVE_OPENCL = opts.get("have-opencl", "0") == "1"
    # Whether the ptrie pool runs over the region heap (VELO_PTRIE_HEAP).
    # Absent => assume it does, the build default.
    common.HAVE_PTRIE_HEAP = opts.get("have-ptrie-heap", "1") == "1"
    # The RUNTIME's own optional link row (DEC-T6-5(a)): `-l` names velo_lang_rt
    # itself links, which no program's `@extern` mentions. Empty on a default
    # build. Absent => assume empty, which is what a default build has — the
    # opposite default from --have-ffi on purpose: guessing "present" there
    # only loses coverage, while guessing a link row that is not there would
    # fail every --link-libs row of an ordinary hand-run.
    runtime_libs = [f"-l{n}" for n in opts.get("runtime-libs", "").split(";")
                    if n]
    # Whether the children this runner compiles and runs need the CGROUP cage
    # rather than RLIMIT_AS — see _mem_capped. From CMake; a hand-run of a
    # default build wants the address-space cap and gets it.
    common.RSS_CAGE = opts.get("rss-cage", "0") == "1"
    # Where neither cage exists (macOS): the footprint watchdog, from CMake.
    common.FOOTPRINT_CAGE = opts.get("footprint-cage") or None
    # The -L --link-libs prints ahead of -lssl, from CMake; empty = none.
    common.TLS_LIB_DIR = opts.get("tls-libdir", "")
    # An MSVC build (systest/msvc.py): its CRT, and the package directories
    # of the libraries a compiled program links, from CMake.
    msvc.CRT = opts.get("msvc-crt", "")
    msvc.EXTRA_INCLUDE = [d for d in opts.get("msvc-include", "").split("|")
                          if d]
    msvc.EXTRA_LIBDIRS = [d for d in opts.get("msvc-libdirs", "").split("|")
                          if d]
    msvc.RUNTIME_PATH = [d for d in opts.get("msvc-path", "").split("|")
                         if d]
    if "shard" in opts:
        try:
            k, n = (int(x) for x in opts["shard"].split("/", 1))
        except ValueError:
            k, n = 0, 0
        if not (n >= 1 and 1 <= k <= n):
            print(f"--shard={opts['shard']!r}: want K/N with 1 <= K <= N")
            sys.exit(2)
        lang.SHARD_INDEX, lang.SHARD_COUNT = k - 1, n
    cc, include, libs = opts.get("cc"), opts.get("include"), opts.get("libs")
    # Every group, in the order a full run executes them. A NAMED table (not a
    # straight-line call sequence) so `--groups=a,b,...` can run a subset:
    # tools/win_system_tests.sh shards the suite across parallel wine
    # processes this way, because under wine every row pays wine's own
    # process-startup cost and a serial run was the whole ladder's wall-clock
    # floor (~344 s). The groups are independent -- each owns its temp dirs
    # and loopback ports (docs/loopback-tests.md) -- so any partition of them
    # runs the same rows as a full run.
    groups = [
        ("system", lambda: run_system_tests(binary)),
        ("out_bound", lambda: common.run_out_bound_tests(binary)),
        ("cli_positional", lambda: run_cli_positional_tests(binary)),
        ("link_libs", lambda: run_link_libs_tests(binary, runtime_libs,
                                                   have_tls)),
        ("shell", lambda: run_shell_tests(binary)),
        ("shell_pipes", lambda: run_shell_pipe_tests(binary)),
        ("shell_pipes_vm_a", lambda: run_shell_pipes_vm_tests(binary, "a")),
        ("shell_pipes_vm_b", lambda: run_shell_pipes_vm_tests(binary, "b")),
        ("shell_pipes_vm_c", lambda: run_shell_pipes_vm_tests(binary, "c")),
        ("shell_pipes_vm_d", lambda: run_shell_pipes_vm_tests(binary, "d")),
        ("shell_pipes_vm_e", lambda: run_shell_pipes_vm_tests(binary, "e")),
        ("shell_sessions", lambda: run_shell_sessions_tests(binary)),
        ("shell_rss", lambda: run_shell_rss_tests(binary)),
        ("script", lambda: run_script_tests(binary)),
        ("head_stdin", lambda: max(run_head_stdin_streaming_test(binary),
                                   run_wc_stdin_chunks_test(binary),
                                   run_read_chunk_cancel_test(binary))),
        ("subprocess", lambda: run_subprocess_tests(binary, have_ffi)),
        ("stop_signals", lambda: run_stop_signal_tests(binary)),
        ("os_sessions", lambda: run_os_sessions_tests(binary)),
        ("daemon", lambda: run_daemon_tests(binary)),
        ("lang", lambda: run_lang_tests(binary, have_ffi, have_sqlite3)),
        ("diag", lambda: run_lang_diag_tests(binary, have_ffi, have_sqlite3)),
        ("cores", lambda: run_cores_tests(binary, cc, include, libs,
                                          have_tls, have_ffi)),
        ("codegen_parity", lambda: run_codegen_parity_tests(
            binary, cc, include, libs, have_ffi, have_sqlite3)),
        ("arena_oom", lambda: run_arena_oom_tests(binary, cc, include, libs)),
        ("emit_check", lambda: run_emit_check_tests(binary)),
        ("facts_contracts", lambda: run_facts_contract_tests(binary)),
        ("emit_lib", lambda: run_emit_lib_tests(binary)),
        ("emit_exe", lambda: run_emit_exe_tests(binary, cc,
                                                 have_sqlite3)),
        ("hash_flood", lambda: run_hash_flood_tests(binary, cc)),
        ("profile", lambda: run_profile_tests(binary, cc)),
        ("decline_report", lambda: run_decline_report_tests(binary)),
        ("scaffold", lambda: run_scaffold_tests(binary, include, libs)),
        ("misc", lambda: run_misc_tests(binary)),
        ("nesting_limit", lambda: run_nesting_limit_tests(binary)),
        ("module_exit", lambda: run_module_exit_status_tests(binary)),
        ("module_fault", lambda: run_module_fault_test(binary, cc, include)),
        ("debug_repl", lambda: run_debug_repl_tests(binary)),
        ("debug_shell", lambda: run_debug_shell_tests(binary)),
        ("dap", lambda: run_dap_tests(binary)),
        ("dap_exec", lambda: run_dap_execution_control_tests(binary)),
        ("dap_inspect", lambda: run_dap_inspection_tests(binary)),
        ("tls", lambda: run_tls_round_trip_test(binary, have_tls, have_ffi)),
        ("http_hello", lambda: run_http_hello_client_test(binary)),
        ("http_accept_loops", lambda: (
            run_http_accept_loops_test(binary)
            + run_http_accept_exhausted_test(binary, cc)
            + run_accept_untimed_exhausted_test(binary, cc))),
        ("ws_flood", lambda: run_ws_flood_test(binary, cc)),
        ("connect_park", lambda: run_connect_park_tests(binary, cc, include,
                                                        libs)),
        ("print_flush", lambda: (
            run_print_flush_tests(binary, cc, include, libs)
            + run_stdin_stall_tests(binary, cc, include, libs))),
        ("pq_wire", lambda: run_pq_wire_tests(binary, have_ffi)),
        ("classifier_train", lambda: run_classifier_train_test(binary)),
        ("classifier_serve", lambda: run_classifier_serve_test(
            binary, have_tls, cc, include, libs, have_ffi)),
    ]
    names = [n for n, _ in groups]
    if "list-groups" in bare_flags:
        print("\n".join(names))
        sys.exit(0)
    selected = names
    if "groups" in opts:
        selected = [g for g in opts["groups"].split(",") if g]
        unknown = [g for g in selected if g not in names]
        # An unknown name is FATAL, never skipped: a shard list that drifted
        # from this table would otherwise silently run fewer rows and pass.
        if unknown or not selected:
            print(f"--groups: unknown or empty group(s) {unknown!r}; "
                  f"known: {', '.join(names)}")
            sys.exit(2)
    # THE SMOKE TIER (gitea #1951): VELO_TEST_SMOKE or --smoke (unset, empty
    # or 0: off; 1: the tree's tools/smoke_cases.tsv; else a list's path).
    # Only the table-driven groups can run a subset of their rows.
    if "smoke" in bare_flags:
        print("--smoke takes a value: --smoke=<list>, --smoke=1 or --smoke=0")
        sys.exit(2)
    smoke = opts.get("smoke", os.environ.get("VELO_TEST_SMOKE", ""))
    smoke_list = None
    if smoke not in ("", "0"):
        smoke_path = (str(Path(__file__).resolve().parents[2] / "tools"
                          / "smoke_cases.tsv") if smoke == "1" else smoke)
        smoke_list = common.load_smoke_list(smoke_path)
        if smoke_list is None:
            print(f"smoke: cannot read {smoke_path}")
            sys.exit(1)
    smoke_groups = {"lang", "diag", "codegen_parity"}
    rc = 0
    retry_stats = {}
    for name, fn in groups:
        if name not in selected:
            continue
        if smoke_list is not None:
            key = "system_" + name
            listed = smoke_list.get(key, [])
            if not listed:
                print(f"smoke: {key}: no case listed in {smoke_path}: "
                      "runs nothing")
                continue
            if name not in smoke_groups:
                print(f"❌ smoke: {key}: this group cannot run a subset "
                      f"of its rows (only {', '.join(sorted(smoke_groups))})")
                rc |= 1
                continue
            print(f"smoke: {key}: {len(listed)} listed case(s) from "
                  f"{smoke_path}")
            common.SMOKE_CASES = set(listed)
            common.SMOKE_MISSING = False
        t0 = time.monotonic()
        try:
            rc |= retry.run_group_with_retry(name, fn, retry_stats)
        except subprocess.TimeoutExpired as exc:
            # Backstop for what retry.run_group_with_retry does not catch
            # (OutputRunaway is a subclass): a capture site with no timeout
            # arm of its own fails this GROUP, by name, and every group after
            # it still runs -- never a traceback that ends the suite.
            print(retry.abort_line(name, exc))
            rc |= 1
        if common.SMOKE_MISSING:
            rc |= 1
        print(f"⏱  group {name}: {time.monotonic() - t0:.1f}s")
    retry.print_summary(retry_stats)
    sys.exit(rc)
