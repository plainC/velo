#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE WINDOWS-TARGET UNIT-SUITE GATE (gitea #244 follow-on to
# win_system_tests.sh): runs every registered unit binary (plus a NAMED list of
# integration binaries, see below) from the MinGW cross build under wine,
# `ctest`-less — each .exe is its own process with no
# CTestTestfile.cmake of its own (build-win never registers ctest cases
# for anything but the `system_<group>` cases, since `if(UNIX)` gates every OTHER
# add_test call and UNIX is false under the toolchain file). A nonzero exit
# that is not the project's SKIP_RETURN_CODE (77) is a failure; 77 is a
# binary skipping itself (e.g. test_tensoraccel_cblas.exe with no CBLAS in
# this cross build) and is reported, never scored as red.
#
# WHAT RUNS (gitea #884): only the executables the CURRENT configure
# registered, read from $win/tests/registered_exes.txt (written by
# tests/CMakeLists.txt). A stale .exe of a removed target (a split test)
# stays in the build dir; it is WARNED about and skipped, never run. An
# unreadable/missing list, or a list that yields zero runnable binaries, is a
# FAILURE, never a silent empty run (all-77 counts as zero). Pinned end to end
# by tools/win_unit_tests_selftest.sh (a stub wine64 on PATH).
#
# CHEAP ON PURPOSE: measured idle, all 63 binaries in ~11s (wine's own
# startup dominates; the binaries themselves are fast unit suites) — well
# under the 3-minute line CLAUDE.md's own "register only if cheap" rule
# sets for this optional rung.
#
# Skips VISIBLY (77) without a built build-win/ or without wine64, same
# posture as win_build.sh/win_system_tests.sh.
#
# ISOLATION (gitea #247): same fix, same reason, as win_system_tests.sh's own
# ISOLATION comment — the WINEPREFIX and the log are keyed on a hash of the
# build dir's absolute path (plus a timestamp on the log/rc-file, so even two
# runs from the SAME clone never collide), never a fixed shared path. The two
# gates SHARE the hash formula on purpose: they reuse the SAME warm prefix
# for a given clone (wine's first-run prefix creation costs real seconds)
# while never sharing one across clones.
set -eu

if [ "${VELO_WIN_UNIT_TESTS:-1}" = 0 ]; then
    echo "win_unit_tests: VELO_WIN_UNIT_TESTS=0 — skipping"
    exit 77
fi

root=$(cd "$(dirname "$0")/.." && pwd)
win=${VELO_WIN_BUILD:-"$root/build-win"}
unitdir="$win/tests/unit"

if [ ! -d "$unitdir" ] || [ -z "$(find "$unitdir" -maxdepth 1 -name '*.exe' \
        -print -quit 2>/dev/null)" ]; then
    echo "win_unit_tests: no unit .exe files under $unitdir" \
         "(bootstrap+build build-win/) — skipping visibly"
    exit 77
fi

# The registered list. Unreadable = FAIL (a stale build dir from before the
# list existed needs a re-configure), never "run everything" or "run nothing".
list="$win/tests/registered_exes.txt"
if [ ! -r "$list" ]; then
    echo "win_unit_tests: cannot read the registered-executable list $list" \
         "(re-run cmake -B build-win) — FAIL"
    exit 1
fi
registered=$(grep -E '^(unit|integration)/[^/]+\.exe$' "$list" || true)

# Orphans: .exe files in the two dirs that the list does not name.
orphans=0
for exe in "$unitdir"/*.exe "$win/tests/integration"/*.exe; do
    [ -f "$exe" ] || continue
    rel="$(basename "$(dirname "$exe")")/$(basename "$exe")"
    if ! printf '%s\n' "$registered" | grep -qxF "$rel"; then
        echo "win_unit_tests: WARNING orphan $rel is not a registered" \
             "target (stale build artifact) — skipped"
        orphans=$((orphans + 1))
    fi
done

nunit=$(printf '%s\n' "$registered" | grep -c '^unit/' || true)
if [ "$nunit" -eq 0 ]; then
    echo "win_unit_tests: the registered list names no unit executable" \
         "— FAIL"
    exit 1
fi
if ! command -v wine64 >/dev/null 2>&1; then
    echo "win_unit_tests: no wine64 on PATH — skipping visibly"
    exit 77
fi

# shellcheck source=tools/scratch_root.sh
. "$root/tools/scratch_root.sh"
velo_scratch_require_space
# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"

# Per-build-dir prefix, per-run log (see win_system_tests.sh's ISOLATION
# comment; tools/wine_prefix.sh owns the hash so the two gates share one warm
# prefix per clone). The log/rc names embed THIS SCRIPT's own PID ($$), same
# reason as win_system_tests.sh's.
# shellcheck source=tools/wine_prefix.sh
. "$root/tools/wine_prefix.sh"
velo_wine_prefix "$win"
ts=$(date -u +%Y%m%dT%H%M%SZ)
log="$VELO_SCRATCH/win_unit_tests-$hash-$ts.$$.log"
rcfile="$VELO_SCRATCH/win_unit_tests-$hash-$ts.$$.rc"
echo "win_unit_tests: prefix=$prefix"
echo "win_unit_tests: log=$log"

# PER-RUN cwd, not per-clone (gitea #247 review residue): the prefix itself
# stays per-BUILD-DIR (warm reuse), but the atomic cp+mv fix for a torn
# binary did not close a SECOND concurrency hole in the same class — several
# unit binaries (test_lang_loader.exe, test_lang_meta.exe) write
# relatively-named FIXTURE files into their CWD while running, so two
# same-clone concurrent gate runs sharing one `units/` directory would corrupt
# each other's fixtures (those binaries pass standalone and fail only when
# two runs share the directory). `-$$` makes every run's
# directory unique the same way the log/rc names already are.
rundir="$prefix/drive_c/units-$$"
mkdir -p "$rundir"
# ATOMIC per-file (gitea #247 review): copy to a per-process temp name and
# `mv` (rename, same filesystem) onto the real path — belt-and-suspenders
# with the per-run directory above (a fresh directory has no old binary to
# tear), but the same idiom as win_system_tests.sh's velo.exe copy, so a
# `wine64` that already opened an inode keeps reading it either way.
for rel in $(printf '%s\n' "$registered" | grep '^unit/'); do
    exename=${rel#unit/}
    exe="$unitdir/$exename"
    if [ ! -f "$exe" ]; then
        # A registered target not built (e.g. a partial build) is a failure.
        echo "win_unit_tests: registered $rel has no built .exe — FAIL"
        rm -rf "$rundir"
        exit 1
    fi
    cp "$exe" "$rundir/$exename.$$.tmp"
    mv "$rundir/$exename.$$.tmp" "$rundir/$exename"
done

# NAMED INTEGRATION BINARIES (gitea #129 S1). tests/integration/ is not run
# here wholesale — nobody has measured the other ~40 binaries under wine,
# and a gate that silently grows a red it was never meant to own is worse
# than one that names its scope. Each binary below was converted to run on
# Windows on purpose and is EXPECTED to pass; a missing one is a FAILURE
# (the conversion's own pin vanished), never a skip. Grow the list as a
# conversion lands (#129 S2 added the park tests).
integdir="$win/tests/integration"
for name in test_io_multiplexing test_parked_task_teardown \
        test_timer_timeout test_module_stage_echo; do
    exe="$integdir/$name.exe"
    if ! printf '%s\n' "$registered" | grep -qxF "integration/$name.exe"; then
        echo "win_unit_tests: named integration binary integration/$name.exe" \
             "is not a registered target — FAIL"
        rm -rf "$rundir"
        exit 1
    fi
    if [ ! -f "$exe" ]; then
        echo "win_unit_tests: named integration binary $exe missing" \
             "(build-win stale or the target was dropped) — FAIL"
        rm -rf "$rundir"
        exit 1
    fi
    cp "$exe" "$rundir/$name.exe.$$.tmp"
    mv "$rundir/$name.exe.$$.tmp" "$rundir/$name.exe"
done

mem_kb=${VELO_WIN_UNIT_TESTS_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_WIN_UNIT_TESTS_MEM_KB
velo_memcap_guard_none

timeout_s=${VELO_WIN_UNIT_TESTS_PER_BINARY_TIMEOUT:-60}
: >"$log"

cd "$rundir"
total=0
failed=0
skipped=0
retried=0
retried_names=
for exe in *.exe; do
    total=$((total + 1))
    rc=0
    why=
    # A delimiter per binary, so a failure can be extracted from the log by
    # NAME even after the summary line below is all anyone remembers to
    # read — the #242 slice's "row unknown" incident, applied to this gate.
    echo "=== $exe ===" >>"$log"
    # A loaded host stretches wine's startup and a binary's own timing
    # (gitea #940: test_pipeline timed out and test_thread failed beside
    # other lanes' ladders). Scale the clock by the host's load per binary,
    # and give a failing binary ONE more run on a loaded host; an idle host
    # gets neither, so a real failure there is never retried.
    load_x=${VELO_WIN_UNIT_TESTS_LOAD_X:-$(awk -v n="$(nproc 2>/dev/null || echo 4)" \
        '{ x = int($1 / n) + 1; if (x > 3) x = 3; print x }' /proc/loadavg \
        2>/dev/null || echo 1)}
    velo_memcap_run_capped "$rcfile" "$mem_kb" \
        "$((timeout_s * load_x))" "wine64 '$exe'" >"$exe.out" 2>&1 || rc=$?
    case $load_x in
    [1-9]) ;;
    *)
        echo "win_unit_tests: VELO_WIN_UNIT_TESTS_LOAD_X must be 1-9," \
             "got '$load_x'"
        exit 1
        ;;
    esac
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 77 ] && [ "$load_x" -gt 1 ]; then
        retried=$((retried + 1))
        retried_names="$retried_names $exe"
        echo "win_unit_tests: RETRY $exe (exit $rc, host load factor" \
             "$load_x)" >>"$log"
        cat "$exe.out" >>"$log"
        rc=0
        velo_memcap_run_capped "$rcfile" "$mem_kb" \
            "$((timeout_s * load_x * 2))" "wine64 '$exe'" \
            >"$exe.out" 2>&1 || rc=$?
    fi
    cat "$exe.out" >>"$log"
    # Unity's own count as well as the status: wine has exited 0 for a binary
    # whose summary said a test failed (test_ipc_pipe's big-write pin, with
    # the send cap removed).
    unity_failed=0
    if grep -qE '^[0-9]+ Tests [1-9][0-9]* Failures' "$exe.out"; then
        unity_failed=1
    fi
    if [ "$unity_failed" -eq 1 ] && [ "$rc" -eq 0 ]; then
        rc=1
    fi
    # A binary that exits 0 but never printed a Unity summary ran no tests
    # (census 2026-11-02: all 127 runnable binaries print one; the only
    # summary-less exit is the 77 skip), so a clean exit is not enough.
    if [ "$rc" -eq 0 ] && ! grep -qE '^[0-9]+ Tests [0-9]+ Failures' \
            "$exe.out"; then
        rc=1
        why=", no Unity summary"
    fi
    if [ "$rc" -eq 77 ]; then
        skipped=$((skipped + 1))
        echo "win_unit_tests: SKIP $exe" >>"$log"
    elif [ "$rc" -ne 0 ]; then
        failed=$((failed + 1))
        echo "win_unit_tests: FAIL $exe (exit $rc$why)" >>"$log"
    fi
done

if [ $((total - skipped)) -eq 0 ]; then
    echo "win_unit_tests: ran zero tests ($skipped skipped) — FAIL;" \
         "run directory kept at $rundir"
    exit 1
fi
echo "win_unit_tests: $((total - failed - skipped))/$total passed," \
     "$skipped skipped, $failed failed, $orphans orphans ignored —" \
     "full log at $log"
if [ "$retried" -ne 0 ]; then
    echo "win_unit_tests: $retried binaries needed a retry on a loaded" \
         "host:$retried_names"
fi
if [ "$failed" -ne 0 ]; then
    # The FAIL summary lines AND each named binary's own output (from its
    # "=== $exe ===" delimiter to the next one) into the ctest output — not
    # only the exe name + exit code, since the binary's own assertion output
    # is what says WHY.
    echo "--- failures ---"
    grep '^win_unit_tests: FAIL' "$log"
    echo "--- failing binaries' own output ---"
    for exe in $(grep '^win_unit_tests: FAIL' "$log" \
            | sed 's/^win_unit_tests: FAIL \([^ ]*\).*/\1/'); do
        awk -v marker="=== $exe ===" '
            $0 == marker { printing = 1; print; next }
            printing && /^=== .*\.exe ===$/ { printing = 0 }
            printing { print }
        ' "$log"
    done
    # KEEP the per-run directory on failure — a binary that left a torn or
    # revealing fixture behind is exactly what a rerun-and-hope would erase;
    # print its path so a hand investigation knows where to look.
    echo "win_unit_tests: run directory kept at $rundir (failed)"
    exit 1
fi
# Fresh per-run directory, no reason to keep it once every binary passed.
cd /
rm -rf "$rundir"
exit 0
