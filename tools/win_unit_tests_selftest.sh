#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/win_unit_tests.sh (gitea #884), ctest case
# `win_unit_tests_tooling`. Runs the REAL gate against a throwaway fake build
# dir with a stub `wine64` on PATH that records which .exe it was asked to run
# (no wine needed). Rows: a planted orphan is warned about and never run; an
# unregistered named integration binary FAILS; a registered-but-unbuilt unit
# FAILS; an unreadable list FAILS; a list naming no unit FAILS; an all-skipped
# (exit 77) run FAILS; exit 0 with no Unity summary FAILS; a failing binary passes on the retry only
# under a load factor above 1 (VELO_WIN_UNIT_TESTS_LOAD_X), and the retry is
# named in the summary. Teeth: VELO_WIN_UNIT_TESTS_GATE=<neutered copy>.
set -u
# tools/wine_prefix.sh takes an flock(1) (util-linux): a host without one
# (macOS) runs no wine gate, so there is nothing here to test.
if ! command -v flock >/dev/null 2>&1; then
    echo "win_unit_tests_selftest: SKIP: no flock(1); the wine gates run on" \
        "Linux only"
    exit 77
fi
self=$(cd "$(dirname "$0")" && pwd)
gate=${VELO_WIN_UNIT_TESTS_GATE:-$self/win_unit_tests.sh}
case $gate in /*) ;; *) gate=$PWD/$gate ;; esac
# The gate locates tools/ from its own path; a neutered copy must sit in tools/
# of a repo-shaped tree, so run it from where it is.
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_winunit_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: got '$2' want '$3'" >&2
        fails=$((fails + 1))
    fi
}

mkdir -p "$sandbox/bin"
cat >"$sandbox/bin/wine64" <<'STUB'
#!/bin/sh
echo "$1" >>"$STUBLOG"
echo "DISPLAY=${DISPLAY-unset} WAYLAND_DISPLAY=${WAYLAND_DISPLAY-unset}" >>"$STUBLOG.env"
if [ -n "${STUB_FLAKY:-}" ] && [ ! -f "$STUBLOG.seen.$1" ]; then
    : >"$STUBLOG.seen.$1"
    exit 1
fi
[ -z "${STUB_SAY:-}" ] || echo "$STUB_SAY"
exit "${STUB_RC:-0}"
STUB
chmod +x "$sandbox/bin/wine64"

win=$sandbox/build-win
named="test_io_multiplexing test_parked_task_teardown test_timer_timeout
test_module_stage_echo"
reset() {
    STUB_SAY="1 Tests 0 Failures 0 Ignored"
    rm -rf "$win" "$sandbox/scratch"
    mkdir -p "$win/tests/unit" "$win/tests/integration" "$sandbox/scratch"
    : >"$win/tests/unit/test_a.exe"
    : >"$win/tests/unit/test_orphan.exe"
    list=unit/test_a.exe
    for n in $named; do
        : >"$win/tests/integration/$n.exe"
        list="$list integration/$n.exe"
    done
    printf '%s\n' $list >"$win/tests/registered_exes.txt"
    : >"$sandbox/ran"
}
run() {
    rm -f "$sandbox"/ran.seen.* "$sandbox/ran.env"
    STUBLOG=$sandbox/ran STUB_FLAKY=${STUB_FLAKY:-} STUB_RC=${1:-0} STUB_SAY=${STUB_SAY:-} PATH=$sandbox/bin:$PATH \
        VELO_SCRATCH=$sandbox/scratch VELO_WIN_BUILD=$win \
        VELO_WIN_UNIT_TESTS=1 sh "$gate" >"$sandbox/out" 2>&1
    rc=$?
    head -c 65536 "$sandbox/out" >"$sandbox/out.cap"
}
ran() { grep -c "^$1\$" "$sandbox/ran"; }

reset
run
check "orphan: gate passes" "$rc" 0
check "orphan: registered unit ran" "$(ran test_a.exe)" 1
check "orphan: orphan never ran" "$(ran test_orphan.exe)" 0
check "orphan: orphan warned about" \
    "$(grep -c 'WARNING orphan unit/test_orphan.exe' "$sandbox/out.cap")" 1

reset
printf 'unit/test_a.exe\nintegration/test_io_multiplexing.exe\n' \
    'integration/test_parked_task_teardown.exe\n' \
    >"$win/tests/registered_exes.txt"
run
check "unregistered named integration: fails" "$rc" 1
check "unregistered named integration: not run" \
    "$(ran test_timer_timeout.exe)" 0

reset
printf '%s\n' unit/test_a.exe unit/test_gone.exe \
    $(for n in $named; do echo integration/$n.exe; done) \
    >"$win/tests/registered_exes.txt"
run
check "registered but unbuilt: fails" "$rc" 1

reset
rm "$win/tests/registered_exes.txt"
run
check "missing list: fails" "$rc" 1

reset
: >"$win/tests/registered_exes.txt"
run
check "empty list: fails" "$rc" 1

reset
run 77
check "all skipped: fails" "$rc" 1

reset
STUB_SAY="3 Tests 1 Failures 0 Ignored" run 0
check "Unity failures with exit 0: fails" "$rc" 1

reset
STUB_SAY="3 Tests 0 Failures 0 Ignored" run 0
check "Unity clean with exit 0: passes" "$rc" 0

reset
STUB_SAY= run 0
check "exit 0 with no Unity summary: fails" "$rc" 1
check "exit 0 with no Unity summary: named" \
    "$(grep -q 'FAIL test_a.exe (exit 1, no Unity summary' \
        "$sandbox/out.cap" && echo yes)" yes

reset
STUB_SAY= run 77
check "no summary but skipped (77): still all-skipped fail" "$rc" 1
check "no summary but skipped (77): reported as zero tests" \
    "$(grep -q 'ran zero tests' "$sandbox/out.cap" && echo yes)" yes

# gitea #940: a binary that fails once passes on the retry only on a loaded
# host (load factor > 1); an idle host never retries.
reset
STUB_FLAKY=1 VELO_WIN_UNIT_TESTS_LOAD_X=1 run 0
check "flaky binary, idle host: fails (no retry)" "$rc" 1
reset
STUB_FLAKY=1 VELO_WIN_UNIT_TESTS_LOAD_X=2 run 0
check "flaky binary, loaded host: passes on retry" "$rc" 0
check "flaky binary, loaded host: retry ran twice" "$(ran test_a.exe)" 2
check "flaky binary, loaded host: retry reported in the summary" \
    "$(grep -c 'needed a retry on a loaded host: test_a.exe' \
        "$sandbox/out.cap")" 1
reset
STUB_RC=1 STUB_SAY="1 Tests 1 Failures 0 Ignored" VELO_WIN_UNIT_TESTS_LOAD_X=2 run 1
check "broken binary, loaded host: still fails after the retry" "$rc" 1
check "broken binary, loaded host: retried once" "$(ran test_a.exe)" 2

# No wine run sees the user's display (a locked screen hangs the console tests).
reset
DISPLAY=:0 WAYLAND_DISPLAY=wayland-0 run 0
check "display inherited: the gate passes" "$rc" 0
check "display inherited: wine ran" "$([ -s "$sandbox/ran.env" ] && echo yes || echo no)" yes
check "display inherited: no wine run saw DISPLAY or WAYLAND_DISPLAY" \
    "$(grep -vc '^DISPLAY=unset WAYLAND_DISPLAY=unset$' "$sandbox/ran.env")" 0

if [ "$fails" -ne 0 ]; then
    echo "win_unit_tests_tooling: $fails FAILED" >&2
    exit 1
fi
echo "win_unit_tests_tooling: all rows ok"
