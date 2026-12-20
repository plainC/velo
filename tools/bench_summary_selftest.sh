#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/bench_summary.py (gitea #1486), ctest case
# `bench_summary_tooling`: three fixture platform reports in a sandbox give a
# summary whose every platform cell is a verbatim substring of its report; rows
# pair by label and occurrence, a sweep row one platform lacks reads `-` with a
# note, a row of platforms on different commits is flagged MIXED COMMITS (and
# one of platforms on the same commit is not), a markdown table inside a
# bench's output keeps its pipes escaped, a nested `| Field | Value |` table
# and a deeper `Delta vs` subsection are no rows, a bench named not run is a
# note; a missing report is refused unless --allow-missing; --strict fails on a
# DIRTY or TRIAL report and on mixed commits, and passes a clean set.
set -u
command -v python3 >/dev/null || { echo "skip: no python3"; exit 77; }
self=$(cd "$(dirname "$0")" && pwd)
tool=${VELO_BENCH_SUMMARY_PY:-$self/bench_summary.py}
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_benchsum_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}

# report <dir> <commit> <dirty: clean|DIRTY> <title-prefix> <n-max> <ns>
#        <last-threads>
report() {
    mkdir -p "$1"
    {
        echo '<!-- SPDX-License-Identifier: CC-BY-4.0 -->'
        echo '<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->'
        echo "# ${4}Velo 9.9.9 benchmark report"
        echo
        echo '| Field | Value |'
        echo '|---|---|'
        echo '| Velo version | 9.9.9 |'
        echo "| Git hash | ${2%"${2#?????????}"} ($3) |"
        echo "| Git hash (full) | $2 |"
        echo '| Bench CPUs | unpinned |'
        echo
        echo '## bench_alpha'
        echo
        echo '```'
        echo 'alpha: 8 logical CPUs'
        echo '---- sweep ----'
        n=1
        while [ "$n" -le "$5" ]; do
            echo "yield       n=$n  32 tasks   0.$((5 + n))00 s"
            n=$((n * 2))
        done
        echo '2. compute (nested loop L=100 => 10000 iters/run)'
        echo "  bytecode VM : median   $6.5 us/run  min  $6.1 us/run"
        echo '| Field | Value |'
        echo '|---|---|'
        echo '| Git hash | nested-should-vanish |'
        echo
        echo '| mix | S | rate |'
        echo '|---|---|---|'
        echo "| 99 | Dict floor | $6.25 |"
        echo 'threads  ns'
        for t in 1 2 "$7"; do
            echo "  $t  $6$t"
        done
        echo '```'
        echo
        echo '## bench_skip -- not run (takes its sizes as arguments; its own gate runs it)'
        echo
        echo '## Delta vs 9.9.8'
        echo
        echo '### bench_alpha'
        echo
        echo '```'
        echo 'delta-should-vanish 1 -> 2'
        echo '```'
        echo
        echo '### bench_delta_only'
        echo
        echo '```'
        echo 'delta-only-should-vanish 1 -> 2'
        echo '```'
        echo
        echo '## How to reproduce'
        echo
        echo '```sh'
        echo 'repro-should-vanish 3'
        echo '```'
    } >"$1/report.md"
}

rel=$sandbox/rel
c1=1111111111111111111111111111111111111111
c2=2222222222222222222222222222222222222222
report "$rel/linux" "$c1" clean "" 16 11 16
report "$rel/windows" "$c1" clean "" 16 22 16
report "$rel/macos" "$c2" clean "" 8 33 12
st=0
python3 -I "$tool" "$rel" >"$sandbox/out" 2>&1 || st=$?
s=$rel/summary.md
check "written: exit 0" "$st" 0
check "SPDX head" "$(sed -n 1p "$s")" "<!-- SPDX-License-Identifier: CC-BY-4.0 -->"
check "environment row" "$(grep -c '^| Git hash (full) | `1111111111111111111111111111111111111111` | `1111111111111111111111111111111111111111` | `2222222222222222222222222222222222222222` |$' "$s")" 1
check "mixed commits in the head" "$(grep -c '^- \*\*MIXED COMMITS: Linux 111111111, Windows 111111111, macOS 222222222' "$s")" 1
check "a paired row, three cells" "$(grep -c '^| `yield n=4` | `32 tasks 0.900 s` | `32 tasks 0.900 s` | `32 tasks 0.900 s` | \*\*MIXED COMMITS\*\* |$' "$s")" 1
check "a row macOS lacks: dash, note, no flag" "$(grep -c '^| `yield n=16` | `32 tasks 0.2100 s` | `32 tasks 0.2100 s` | - | not on macOS |$' "$s")" 1
check "a heading row" "$(grep -c '^| \*\*`---- sweep ----`\*\*' "$s")" 1
check "an indented row under its heading" "$(grep -c '^| `bytecode VM : median` | `11.5 us/run min 11.1 us/run` | `22.5 us/run min 22.1 us/run` | `33.5 us/run min 33.1 us/run` |' "$s")" 1
check "a markdown table row keeps its pipes escaped" "$(grep -c '^| (starts `99`, #1) | `99 \\| Dict floor \\| 11.25` |' "$s")" 1
check "a markdown column header is a heading row" "$(grep -c '^| \*\*`\\| mix \\| S \\| rate \\|`\*\*' "$s")" 1
check "a nested Field/Value table is no row" "$(grep -c 'nested-should-vanish' "$s")" 0
check "a Delta subsection is no bench" "$(grep -c 'delta-should-vanish' "$s")" 0
check "a Delta-only name is no bench" "$(grep -c '^## bench_delta_only' "$s")" 0
check "an unlabelled sweep pairs by its first token" "$(grep -c '^| (starts `16`, #1) | `16 1116` | `16 2216` | - | not on macOS |$' "$s")" 1
check "a sweep point only one box has is its own row" "$(grep -c '^| (starts `12`, #1) | - | - | `12 3312` | not on Linux, Windows |$' "$s")" 1
check "a heading row is not flagged" "$(grep -c '^| \*\*`---- sweep ----`\*\* |.*MIXED' "$s")" 0
check "the reproduce block is no bench" "$(grep -c 'repro-should-vanish' "$s")" 0
check "a not-run bench is a note" "$(grep -c '^- Linux: not run (takes its sizes as arguments' "$s")" 1
check "a source line points at the report" "$(grep -c '^Source: \[Linux\](linux/report.md) line 12; ' "$s")" 1

# Every platform cell is a verbatim substring of its report (whitespace runs
# collapsed): the summary computes no number.
python3 -I - "$s" "$rel/linux/report.md" "$rel/windows/report.md" "$rel/macos/report.md" >"$sandbox/trace" 2>&1 <<'EOF'
import re
import sys
src = [" ".join(open(p, encoding="utf-8").read().split()) for p in sys.argv[2:5]]
n = bad = 0
for line in open(sys.argv[1], encoding="utf-8").read().splitlines():
    if not line.startswith("| ") or line.startswith(("| Row ", "| Field ")):
        continue
    cells = re.split(r"(?<!\\)\|", line.strip())[1:-1]
    if len(cells) != 5:
        continue
    for i, c in enumerate(cells[1:4]):
        c = c.strip()
        if c in ("", "-"):
            continue
        n += 1
        if c.strip("`").strip().replace("\\|", "|") not in src[i]:
            bad += 1
print(f"{n} {bad}")
EOF
check "every cell traces to its report" "$(cut -d' ' -f2 "$sandbox/trace")" 0
check "cells were traced" "$([ "$(cut -d' ' -f1 "$sandbox/trace")" -ge 20 ] && echo yes || echo "no: $(cat "$sandbox/trace")")" yes

# --strict: mixed commits fail (after writing), a clean same-commit set passes.
st=0
python3 -I "$tool" "$rel" --strict --out "$sandbox/strict.md" >/dev/null 2>&1 || st=$?
check "--strict, mixed commits: exit 1" "$st" 1
check "--strict still writes" "$([ -s "$sandbox/strict.md" ] && echo yes || echo no)" yes
report "$rel/macos" "$c1" clean "" 8 33 12
st=0
python3 -I "$tool" "$rel" --strict >/dev/null 2>&1 || st=$?
check "--strict, one commit, clean: exit 0" "$st" 0
check "one commit: no row flagged" "$(grep -c 'MIXED COMMITS' "$s")" 0
report "$rel/windows" "$c1" "DIRTY (uncommitted changes present)" "TRIAL RUN (box not idle: load 3.00) -- " 16 22 16
st=0
python3 -I "$tool" "$rel" --strict >/dev/null 2>&1 || st=$?
check "--strict, a DIRTY TRIAL report: exit 1" "$st" 1
check "DIRTY named" "$(grep -c '^- \*\*DIRTY TREE: the Windows report' "$s")" 1
check "TRIAL named" "$(grep -c '^- \*\*TRIAL: the Windows report is a trial run' "$s")" 1

# A missing report: refused, nothing written; --allow-missing writes it.
rm -rf "$rel/windows" "$s"
st=0
python3 -I "$tool" "$rel" >/dev/null 2>&1 || st=$?
check "a missing report: exit 1" "$st" 1
check "a missing report: nothing written" "$([ -e "$s" ] && echo written || echo none)" none
st=0
python3 -I "$tool" "$rel" --allow-missing >/dev/null 2>&1 || st=$?
check "--allow-missing: exit 0" "$st" 0
check "--allow-missing: the column says so" "$(grep -c '^| Velo version | `9.9.9` | no report | `9.9.9` |$' "$s")" 1
check "--allow-missing: flagged" "$(grep -c '^- \*\*NO REPORT: Windows' "$s")" 1
st=0
python3 -I "$tool" "$rel" --allow-missing --strict >/dev/null 2>&1 || st=$?
check "--strict, a missing report: exit 1" "$st" 1
st=0
python3 -I "$tool" "$rel" --report bogus=x >/dev/null 2>&1 || st=$?
check "a bad --report: exit 2" "$st" 2

if [ "$fails" -ne 0 ]; then
    echo "bench_summary_selftest: $fails FAILED" >&2
    exit 1
fi
echo "bench_summary_selftest: all rows pass"
