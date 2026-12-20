#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of the box clocks (ctest `box_clocks_tooling`; tools/box_clocks.tsv,
# docs/dev/verify-ladder.md "Box clocks"): tools/box_clock.sh's factor (the env,
# else this platform's row, else 1), the configure-time ctest scaling (every
# registered case, its TIMEOUT multiplied; a factor outside 1-10 refused), and
# run_tests.py's `system` default. On Linux, super's own clocks stay 1.
#
# Usage: box_clocks_selftest.sh [<python>]
set -u
self=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$self/.." && pwd)
py=${1:-python3}
# shellcheck source=tools/scratch_root.sh
. "$self/scratch_root.sh"
sb=$(mktemp -d "$VELO_SCRATCH/velo_box_clocks_XXXXXX")
trap 'rm -rf "$sb"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
unset VELO_TEST_TIMEOUT_SCALE VELO_SYSTEM_TIMEOUT_SCALE VELO_PERF_SCALE VELO_BOX_CLOCKS
fails=0
check() { # check <what> <got> <want>
    if [ "$2" = "$3" ]; then
        printf 'ok   %s\n' "$1"
    else
        printf "FAIL %s: got '%s' want '%s'\n" "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}
clock() { sh "$self/box_clock.sh" "$@" 2>/dev/null; }

# box_clock.sh
case $(uname -s) in
Linux) plat=linux ;;
Darwin) plat=darwin ;;
*) plat=windows ;;
esac
row=$(awk -F'\t' -v p="$plat" '$1 == p { print $2 " " $3 " " $4 }' "$self/box_clocks.tsv")
check "box_clock: this platform's row" "$(clock ctest) $(clock system) $(clock perf)" "$row"
if [ "$plat" = linux ]; then
    check "box_clock: super (linux, no env) keeps every clock at 1" "$row" "1 1 1"
fi
check "box_clock: the env wins" "$(VELO_TEST_TIMEOUT_SCALE=3 clock ctest)" 3
check "box_clock: an empty env is unset" "$(VELO_PERF_SCALE= clock perf)" "$(clock perf)"
printf 'platform\tctest\tsystem\tperf\n%s\t2\t3\t4\n' "$plat" >"$sb/clocks.tsv"
check "box_clock: the table's row" \
    "$(VELO_BOX_CLOCKS=$sb/clocks.tsv clock ctest) $(VELO_BOX_CLOCKS=$sb/clocks.tsv clock system) $(VELO_BOX_CLOCKS=$sb/clocks.tsv clock perf)" "2 3 4"
printf 'platform\tctest\tsystem\tperf\nnone\t2\t3\t4\n' >"$sb/none.tsv"
check "box_clock: no row is 1" "$(VELO_BOX_CLOCKS=$sb/none.tsv clock ctest)" 1
sh "$self/box_clock.sh" bogus >/dev/null 2>&1
check "box_clock: a bad column is refused" "$?" 2

# The configure-time scaling, on fresh configures of this tree.
cfg() { # cfg <dir> [env...]: configure; the box_clock.txt line, or `failed`
    rm -rf "$sb/$1"
    d=$1
    shift
    if env "$@" cmake -S "$root" -B "$sb/$d" >"$sb/$d.log" 2>&1; then
        cat "$sb/$d/tests/box_clock.txt"
    else
        echo failed
    fi
}
timeouts() { # timeouts <dir>: `<case> <TIMEOUT>` per registered case
    ctest --test-dir "$sb/$1" --show-only=json-v1 | "$py" -I -c '
import json, sys
for t in json.load(sys.stdin)["tests"]:
    v = [p["value"] for p in t.get("properties", []) if p["name"] == "TIMEOUT"]
    print(t["name"], int(float(v[0])) if v else "-")'
}
timeout_of() { timeouts "$1" | awk -v c="$2" '$1 == c { print $2 }'; }
base=$(cfg base VELO_BOX_CLOCKS=$sb/none.tsv)
check "cmake: factor 1 scales nothing" "$base" "scale=1 scaled=0"
n=$(ctest --test-dir "$sb/base" -N | sed -n 's/^Total Tests: //p')
check "cmake: factor 2 scales every registered case" \
    "$(cfg two VELO_TEST_TIMEOUT_SCALE=2)" "scale=2 scaled=$n"
timeouts base | awk '{ print $1, ($2 == "-" ? "-" : $2 * 2) }' >"$sb/want"
timeouts two >"$sb/got"
check "cmake: factor 2 doubles every TIMEOUT (an unset one stays unset)" \
    "$(cmp -s "$sb/want" "$sb/got" && echo same || echo differ)" same
check "cmake: the table's row is the default" \
    "$(cfg tab VELO_BOX_CLOCKS=$sb/clocks.tsv)" "scale=2 scaled=$n"
check "cmake: a fractional factor" "$(cfg half VELO_TEST_TIMEOUT_SCALE=1.5)" "scale=1.5 scaled=$n"
check "cmake: 1.5 makes a 120 s clock 180 s" "$(timeout_of half box_clocks_tooling)" 180
cfg milli VELO_TEST_TIMEOUT_SCALE=1.001 >/dev/null
check "cmake: 1.001 rounds a 120 s clock up to 121 s" "$(timeout_of milli box_clocks_tooling)" 121
check "cmake: 10 is accepted" "$(cfg ten VELO_TEST_TIMEOUT_SCALE=10)" "scale=10 scaled=$n"
check "cmake: 10.001 is refused" "$(cfg over VELO_TEST_TIMEOUT_SCALE=10.001)" failed
check "cmake: 4 places are refused" "$(cfg places VELO_TEST_TIMEOUT_SCALE=1.0005)" failed
check "cmake: a case registered after every directory is scaled" \
    "$(cfg late VELO_TEST_TIMEOUT_SCALE=2 VELO_BOX_CLOCKS_LATE_CASE=1)" "scale=2 scaled=$((n + 1))"
check "cmake: ... its TIMEOUT 100 becomes 200" "$(timeout_of late box_clock_late_case)" 200
check "cmake: a factor below 1 is refused" "$(cfg low VELO_TEST_TIMEOUT_SCALE=0.5)" failed
check "cmake: a factor over 10 is refused" "$(cfg high VELO_TEST_TIMEOUT_SCALE=11)" failed
check "cmake: a non-number is refused" "$(cfg nan VELO_TEST_TIMEOUT_SCALE=x2)" failed
if [ "$plat" = linux ]; then
    check "cmake: super (linux, no env) scales nothing" "$(cfg super)" "scale=1 scaled=0"
fi

# run_tests.py's system default.
sysdef() {
    (cd "$root/tests/system" && env "$@" "$py" -I -c '
import sys
sys.path.insert(0, ".")
from systest import common
print(common.box_clock_default())')
}
check "run_tests: the table's system column" "$(sysdef VELO_BOX_CLOCKS=$sb/clocks.tsv)" 3
check "run_tests: this platform's row" "$(sysdef)" "$(clock system)"

if [ "$fails" -ne 0 ]; then
    echo "box_clocks_tooling: $fails failed" >&2
    exit 1
fi
echo "box_clocks_tooling: all ok"
