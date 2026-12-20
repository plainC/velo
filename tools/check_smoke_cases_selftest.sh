#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/check_smoke_cases.sh (ctest `smoke_cases_tooling`): a
# fake tree with one binary and its cases, then a list per arm of the gate.
# Given the test_arena binary, also the harness side (tests/test_smoke.c):
# VELO_TEST_SMOKE with a list runs exactly the listed cases, a list without
# the binary runs nothing and says so, an unreadable list fails, `0` runs all.
#
# Given velo and a Python too, run_tests.py's side: a group runs only its
# listed rows, a group with none runs nothing, one that cannot run a subset
# fails.
#
# Usage: check_smoke_cases_selftest.sh [<test_arena binary> [<velo> <python>]]
set -u
self=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tool=$self/check_smoke_cases.sh
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_smoke_cases_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM
fails=0
mkdir -p "$sandbox/tests/unit"
printf 'int\nmain(void)\n{\n    RUN_TEST(test_a);\n    RUN_TEST(test_b, 7);\n    RUN_TEST(\n        test_long);\n}\n' >"$sandbox/tests/unit/test_x.c"
printf 'int\nmain(void)\n{\n    RUN_TEST(test_c);\n}\n' >"$sandbox/tests/unit/test_y.c"
mkdir -p "$sandbox/tests/system/systest"
printf 'ROWS = [\n    ("lang_example_x", "x.velo"),\n]\n' >"$sandbox/tests/system/systest/lang_rows.py"
printf 'DIAG = [\n    ("diag_x", "x.velo"),\n    "lang_example_q",\n]\n' >"$sandbox/tests/system/systest/lang.py"

arm() { # arm <what> <want-rc> <list text>
    printf '%s' "$3" >"$sandbox/list.tsv"
    sh "$tool" "$sandbox" "$sandbox/list.tsv" >"$sandbox/out" 2>&1
    rc=$?
    if [ "$rc" -eq "$2" ]; then
        printf 'ok   %s (%s)\n' "$1" "$rc"
    else
        printf 'FAIL %s: got %s want %s\n' "$1" "$rc" "$2" >&2
        cat "$sandbox/out" >&2
        fails=$((fails + 1))
    fi
}

tab=$(printf '\t')
arm "listed cases pass" 0 "# a comment
test_x${tab}test_a${tab}one catch
test_x test_b the area of b
"
arm "an empty list passes" 0 "# nothing yet
"
arm "a row without a reason fails" 1 "test_x${tab}test_a
"
arm "an unknown source fails" 1 "test_z${tab}test_a${tab}why
"
arm "an unknown case fails" 1 "test_x${tab}test_d${tab}why
"
arm "a RUN_TEST split across lines counts" 0 "test_x${tab}test_long${tab}why
"
arm "another source's case is not this one's" 1 "test_x${tab}test_c${tab}why
"
arm "a run_tests.py group's row passes" 0 "system_lang${tab}lang_example_x${tab}why
"
arm "a diag row passes" 0 "system_diag${tab}diag_x${tab}why
"
arm "a group that cannot run a subset fails" 1 "system_misc${tab}lang_example_x${tab}why
"
arm "an unknown group row fails" 1 "system_lang${tab}lang_example_y${tab}why
"
arm "another group's row fails" 1 "system_diag${tab}lang_example_x${tab}why
"
arm "a quoted word that is no row fails" 1 "system_diag${tab}lang_example_q${tab}why
"
arm "a case prefix is no case" 1 "test_x${tab}test${tab}why
"
arm "a repeated row fails" 1 "test_x${tab}test_a${tab}why
test_x${tab}test_a${tab}again
"
arm "a glob in a row is no file name" 1 "test_x${tab}*${tab}why
"
arm "a last row without a newline is read" 1 "test_x${tab}test_d${tab}why"
expect() { # expect <what> <want-rc> <ERE> <VELO_TEST_SMOKE value>
    VELO_TEST_SMOKE=$4 "$bin" >"$sandbox/out" 2>&1
    rc=$?
    if [ "$rc" -ne "$2" ]; then
        printf 'FAIL %s: exit %s want %s\n' "$1" "$rc" "$2" >&2
        fails=$((fails + 1))
    elif ! grep -qE "$3" "$sandbox/out"; then
        printf 'FAIL %s: no /%s/ in:\n' "$1" "$3" >&2
        cat "$sandbox/out" >&2
        fails=$((fails + 1))
    else
        printf 'ok   %s\n' "$1"
    fi
}

if [ $# -ge 1 ]; then
    bin=$1
    printf 'test_arena\ttest_alloc_basic_and_aligned\tr\ntest_arena\ttest_counted_arena_budget\tr\nother\ttest_x\tr\n' >"$sandbox/two.tsv"
    printf '# no rows\nother\ttest_x\tr\n' >"$sandbox/none.tsv"
    expect "the listed cases run" 0 "^2 Tests 0 Failures" "$sandbox/two.tsv"
    expect "and the binary says how many" 0 "smoke: test_arena: 2 listed case" "$sandbox/two.tsv"
    expect "no row runs nothing" 0 "^0 Tests 0 Failures" "$sandbox/none.tsv"
    expect "and says so" 0 "smoke: test_arena: no case listed in .*: runs nothing" "$sandbox/none.tsv"
    expect "an unreadable list fails" 1 "smoke: test_arena: cannot read" "$sandbox/missing.tsv"
    VELO_TEST_SMOKE=0 "$bin" >"$sandbox/all" 2>&1
    all=$(sed -n 's/^\([0-9]*\) Tests 0 Failures.*/\1/p' "$sandbox/all")
    if [ -n "$all" ] && [ "$all" -gt 2 ] && ! grep -q '^smoke:' "$sandbox/all"; then
        printf 'ok   0 runs every case (%s)\n' "$all"
    else
        printf 'FAIL 0 runs every case: got %s\n' "${all:-none}" >&2
        fails=$((fails + 1))
    fi
fi
if [ $# -ge 3 ]; then
    velo=$2
    py=$3
    rt=$self/../tests/system/run_tests.py
    sys_run() { # sys_run <what> <want-rc> <ERE> <list text>
        printf '%s' "$4" >"$sandbox/sys.tsv"
        (cd "$sandbox" && "$py" -B "$rt" "$velo" --groups=lang,diag,misc \
            --smoke="$sandbox/sys.tsv") >"$sandbox/out" 2>&1
        rc=$?
        if [ "$rc" -ne "$2" ]; then
            printf 'FAIL %s: exit %s want %s\n' "$1" "$rc" "$2" >&2
            cat "$sandbox/out" >&2
            fails=$((fails + 1))
        elif ! grep -qE "$3" "$sandbox/out"; then
            printf 'FAIL %s: no /%s/ in:\n' "$1" "$3" >&2
            cat "$sandbox/out" >&2
            fails=$((fails + 1))
        else
            printf 'ok   %s\n' "$1"
        fi
    }
    one="system_lang${tab}lang_example_arithmetic${tab}r
system_misc${tab}lang_example_arithmetic${tab}r
"
    sys_run "a group runs its listed row" 1 "PASS: lang_example_arithmetic" "$one"
    sys_run "and no other" 1 "Language Test Summary: 1 passed, 0 failed" "$one"
    sys_run "a group with no row runs nothing" 1 "smoke: system_diag: no case listed" "$one"
    sys_run "a group that cannot run a subset fails" 1 "smoke: system_misc: this group cannot run a subset" "$one"
    sys_run "only a subset-able group listed: green" 0 "group lang" "system_lang${tab}lang_example_arithmetic${tab}r
"
    sys_run "a listed name no row of the group carries fails" 1 "smoke: lang_example_arithmetic: no row of this group's table" "system_diag${tab}lang_example_arithmetic${tab}r
"
    printf 'system_lang\tlang_example_arithmetic\tr\n' >"$sandbox/env.tsv"
    (cd "$sandbox" && VELO_TEST_SMOKE="$sandbox/env.tsv" "$py" -B "$rt" "$velo" \
        --groups=lang) >"$sandbox/out" 2>&1
    if [ $? -eq 0 ] && grep -q "Language Test Summary: 1 passed, 0 failed" "$sandbox/out"; then
        printf 'ok   VELO_TEST_SMOKE=<list> works as --smoke\n'
    else
        printf 'FAIL VELO_TEST_SMOKE=<list> works as --smoke\n' >&2
        cat "$sandbox/out" >&2
        fails=$((fails + 1))
    fi
    (cd "$sandbox" && "$py" -B "$rt" "$velo" --groups=lang --smoke) >"$sandbox/out" 2>&1
    if [ $? -eq 2 ]; then
        printf 'ok   a bare --smoke is refused\n'
    else
        printf 'FAIL a bare --smoke is refused\n' >&2
        fails=$((fails + 1))
    fi
else
    echo "skip run_tests.py arms (no velo and python given)"
fi
if [ "$fails" -eq 0 ]; then
    echo "smoke_cases_tooling: ok"
    exit 0
fi
echo "smoke_cases_tooling: $fails failed" >&2
exit 1
