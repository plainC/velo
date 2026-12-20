#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The smoke list tools/smoke_cases.tsv stays true to the tree (ctest case
# `smoke_cases`; gitea #1951). A row is `<source> <case> <reason...>`: with
# VELO_TEST_SMOKE set, every Unity binary built from tests/**/<source>.c (its
# main source; variants of one source share its rows) runs only its listed
# cases (tests/test_smoke.c). This
# gate fails when a row
#   - has no reason (the catch count or the area it covers),
#   - names a source or a case that is not a C identifier,
#   - names a source with no tests/**/<source>.c,
#   - names a case no `RUN_TEST(<case>)` of that source runs (a call split
#     across lines included),
#   - repeats an earlier row's source and case.
# A row `system_<group> <case> <reason>` is a run_tests.py group's (its
# table rows, tests/system/run_tests.py --smoke): the group must be one of
# the table-driven lang, diag and codegen_parity, and <case> a row of its
# table (`("<case>",` in systest/lang_rows.py, diag's in systest/lang.py).
#
# Usage: check_smoke_cases.sh <repo-root> [<list>]
set -euf
[ $# -ge 1 ] && [ $# -le 2 ] || { echo "usage: check_smoke_cases.sh <repo-root> [<list>]" >&2; exit 2; }
root=$1
list=${2:-$root/tools/smoke_cases.tsv}
[ -f "$list" ] || { echo "check_smoke_cases: no $list" >&2; exit 1; }
status=0
seen=
lineno=0
while IFS= read -r line || [ -n "$line" ]; do
    lineno=$((lineno + 1))
    # shellcheck disable=SC2086 # a row's fields split on blanks and tabs
    set -- $line
    [ $# -eq 0 ] && continue
    case $1 in '#'*) continue ;; esac
    bin=$1
    case_name=${2:-}
    where="$list:$lineno"
    if [ $# -lt 3 ]; then
        echo "check_smoke_cases: $where: a row is <source> <case> <reason>: '$line'" >&2
        status=1
        continue
    fi
    case $bin$case_name in
    *[!A-Za-z0-9_]*)
        echo "check_smoke_cases: $where: a source and a case are C identifiers: '$line'" >&2
        status=1
        continue
        ;;
    esac
    case $bin in
    system_*)
        # A run_tests.py group (`system_<group>`): one of the table-driven
        # groups, and the case a row of that group's own table.
        group=${bin#system_}
        case $group in
        lang | codegen_parity) table=$root/tests/system/systest/lang_rows.py ;;
        diag) table=$root/tests/system/systest/lang.py ;;
        *) table= ;;
        esac
        if [ -z "$table" ]; then
            echo "check_smoke_cases: $where: group $group cannot run a subset (lang, diag, codegen_parity)" >&2
            status=1
        elif ! grep -qE "^ *\\(\"$case_name\"," "$table"; then
            echo "check_smoke_cases: $where: no row $case_name in $table" >&2
            status=1
        fi
        srcs=-
        ;;
    *) srcs=$(find "$root/tests" -name "$bin.c" -type f 2>/dev/null) ;;
    esac
    if [ "$srcs" = "-" ]; then
        :
    elif [ -z "$srcs" ]; then
        echo "check_smoke_cases: $where: no tests/**/$bin.c for source $bin" >&2
        status=1
    else
        # Only the row's own source, blanks stripped: a RUN_TEST that
        # clang-format split across lines still counts, another binary's
        # case of the same name does not.
        found=0
        for src in $srcs; do
            if tr -d '[:space:]' <"$src" | grep -qE "RUN_TEST\\($case_name[,)]"; then
                found=1
            fi
        done
        if [ "$found" -eq 0 ]; then
            echo "check_smoke_cases: $where: no RUN_TEST($case_name) in tests/**/$bin.c" >&2
            status=1
        fi
    fi
    case " $seen " in
    *" $bin/$case_name "*)
        echo "check_smoke_cases: $where: $bin $case_name is listed twice" >&2
        status=1
        ;;
    esac
    seen="$seen $bin/$case_name"
done <"$list"
[ "$status" -eq 0 ] && echo "check_smoke_cases: ok"
exit "$status"
