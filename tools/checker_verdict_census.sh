#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/checker_verdict_census.sh -- the corpus verdict census (gitea #743 S0).
#
#   checker_verdict_census.sh [-o out.tsv] [-j N] [-r root] <velo-binary>
#   checker_verdict_census.sh --diff a.tsv b.tsv
#
# WHAT. Runs `velo --why-pinned` (the checker-only path: lex, parse, check,
# no backend, no program run) over EVERY program the tree carries and writes
# one sorted, deterministic row per program:
#
#     <path> TAB <rc> TAB <first error line, <= 300 bytes, or empty>
#
# Corpus: every `# @case <name>` of tests/lang_cases/**/*.velo split out
# (path `tests/lang_cases/chain.velo#in_range`), plus every other *.velo under
# examples/, apps-velo/, modules/ and tests/ (repo-relative path). src/,
# tools/ and docs/ programs are not in it. Diagnostics carry only the
# basename of the file (a scratch path never reaches a row).
#
# WHY. A checker refactor must change NO verdict except the designed fixes
# (docs/checker-flow-design.md section 3, item 1). Census before, census
# after, `--diff`: any changed row is a finding, and the commit lists exactly
# the expected ones. A SLICE TOOL, not a ctest gate (DEC-743-5): the baseline
# is a file under the scratch root, never in the tree. The tool's own teeth
# are the ctest row `checker_verdict_census_tooling`.
#
# HARNESS RULES (memory feedback: a tool that runs a possibly-broken binary
# over thousands of programs). Each run goes through tools/memcap.sh: cgroup
# MemoryMax (default 2 GiB, MemorySwapMax=0) with the clock OUTSIDE (default
# 60 s) and `ulimit -f` on the output file (default 4096 KB). The output
# goes to a FILE and only its first error line is read back, under a byte
# bound. A killed run is NOT a verdict, it is a NAMED row: rc 124 + error
# RUNAWAY(time), rc 137 + RUNAWAY(memory), rc 153 + RUNAWAY(output), any other
# signal death rc>=128 + CRASH(signal N), a 124 the clock did not cause +
# OTHER(rc 124, not the clock). RUNAWAY(memory)/(time) need the
# cgroup's own verdict (VELO_MEMCAP_KILL, from memory.events oom_kill): a 137
# the cage did not cause is CRASH(signal 9). A split `# @case` that imports a
# module is a LOADER row (path suffix `@loader`: its sibling files are not
# split out, so its verdict is the loader's, not checker coverage; an import
# line inside a triple-quoted string does not count). Without a
# systemd user scope the census refuses (exit 4). The census then exits 3 (the rows
# are still written). Parallelism is capped at 4.
#
# Knobs: VELO_CENSUS_MEM_KB, VELO_CENSUS_SECS, VELO_CENSUS_OUT_KB.
# Exit: 0 census written, none runaway; 1 --diff found a change; 2 usage /
# environment; 3 a RUNAWAY/CRASH row exists; 4 no systemd user scope (the
# census REFUSES rather than fall back to `ulimit -v`).
set -u

here=$(cd "$(dirname "$0")" && pwd)
mem_kb=${VELO_CENSUS_MEM_KB:-2097152}
secs=${VELO_CENSUS_SECS:-60}
out_kb=${VELO_CENSUS_OUT_KB:-4096}

usage() {
    echo "usage: $0 [-o out.tsv] [-j N<=4] [-r root] <velo-binary>" >&2
    echo "       $0 --diff a.tsv b.tsv" >&2
    exit 2
}

# ---- --diff -----------------------------------------------------------
if [ "${1:-}" = --diff ]; then
    [ $# -eq 3 ] && [ -f "$2" ] && [ -f "$3" ] || usage
    # Join on the path (field 1); the rest of the row is the verdict.
    # shellcheck disable=SC2016 # awk program
    awk -F'\t' '
        FNR == NR { a[$1] = $2 "\t" $3; next }
        { b[$1] = $2 "\t" $3 }
        END {
            n = 0
            for (k in a) {
                if (!(k in b)) { printf "removed\t%s\n", k; n++ }
                else if (a[k] != b[k]) {
                    printf "changed\t%s\n  was\t%s\n  now\t%s\n", k, a[k], b[k]
                    n++
                }
            }
            for (k in b) if (!(k in a)) { printf "added\t%s\n", k; n++ }
            if (n) printf "%d changed verdict(s)\n", n
            exit n ? 1 : 0
        }' "$2" "$3"
    exit $?
fi

# ---- the per-program worker (xargs re-invokes this script) -------------
if [ "${1:-}" = --one ]; then
    bin=$2
    display=$3
    file=$4
    . "$here/memcap.sh"
    velo_memcap_guard_binary "$bin"
    work=$VELO_CENSUS_WORK
    # The CWD trap: never run a program from the inherited directory.
    cd "$work" || exit 9
    key=$$
    out="$work/o.$key"
    rcf="$work/rc.$key"
    rc=0
    velo_memcap_run_capped "$rcf" "$mem_kb" "$secs" \
        "'$bin' --why-pinned '$file' >'$out' 2>&1" "$out_kb" || rc=$?
    diag=
    # velo_memcap_run_capped re-spells a CAGE kill as 137 (memory) / 124
    # (clock) and sets VELO_MEMCAP_KILL from the cgroup's own oom_kill
    # counter; a 137 the cage did NOT cause (the program SIGKILLed itself or
    # an outside OOM killer took it) is a CRASH, not a RUNAWAY(memory).
    case $rc in
    124)
        # A 124 the clock kill did NOT cause (the program exited 124 itself,
        # or an inner timeout fired) is not a clock runaway: tag it, like the
        # 137 arm below, instead of leaving an untagged row.
        if [ "${VELO_MEMCAP_KILL:-}" = clock ]; then
            diag='RUNAWAY(time)'
        else
            diag='OTHER(rc 124, not the clock)'
        fi
        ;;
    137)
        if [ "${VELO_MEMCAP_KILL:-}" = memory ]; then
            diag='RUNAWAY(memory)'
        else
            diag='CRASH(signal 9)'
        fi
        ;;
    153) diag='RUNAWAY(output)' ;;
    0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9) ;;
    *) [ "$rc" -ge 128 ] && diag="CRASH(signal $((rc - 128)))" ;;
    esac
    if [ -z "$diag" ]; then
        # BOUNDED read: the file is under ulimit -f; grep -m1 stops at the
        # first hit; head -c bounds the row.
        diag=$(grep -m1 'error:' "$out" | head -c 300 |
            sed -e 's#^velo: ##' -e 's#^[^ ]*/##' | tr '\t' ' ')
        if [ -z "$diag" ] && [ "$rc" -ne 0 ]; then
            diag=$(grep -v -m1 '^\[' "$out" | head -c 300 |
                sed -e 's#^velo: ##' -e 's#^[^ ]*/##' | tr '\t' ' ')
        fi
    fi
    rm -f "$out" "$rcf" "$rcf.oom" "$rcf.end"
    printf '%s\t%s\t%s\n' "$display" "$rc" "$diag"
    exit 0
fi

# ---- the census --------------------------------------------------------
outfile=
jobs=4
root=$(cd "$here/.." && pwd)
while [ $# -gt 0 ]; do
    case $1 in
    -o) [ $# -ge 2 ] || usage; outfile=$2; shift 2 ;;
    -j) [ $# -ge 2 ] || usage; jobs=$2; shift 2 ;;
    -r) [ $# -ge 2 ] || usage; root=$(cd "$2" && pwd) || usage; shift 2 ;;
    -*) usage ;;
    *) break ;;
    esac
done
[ $# -eq 1 ] || usage
bin=$1
case $jobs in
'' | *[!0-9]* | 0) usage ;;
esac
[ "$jobs" -le 4 ] || {
    echo "census: -j is capped at 4 (a WIP binary may run away)" >&2
    exit 2
}
[ -x "$bin" ] || { echo "census: not executable: $bin" >&2; exit 2; }
bin=$(cd "$(dirname "$bin")" && pwd)/$(basename "$bin")
. "$here/memcap.sh"
# THE CAGE IS MANDATORY: the ulimit -v fallback makes a memory runaway an
# ordinary rc 1 row (malloc fails, the program exits), so the census would
# report "no runaway" over exactly the runs it exists to name.
if ! velo_memcap_have_scope; then
    echo "census: REFUSING TO RUN -- no 'systemd-run --user --scope' here," \
        "so the memory cage would fall back to 'ulimit -v' and a memory" \
        "runaway would read as an ordinary rc 1 verdict instead of" \
        "RUNAWAY(memory). Run where a systemd user session exists." >&2
    exit 4
fi
velo_memcap_require_kb "$mem_kb" VELO_CENSUS_MEM_KB
velo_memcap_require_kb "$out_kb" VELO_CENSUS_OUT_KB
velo_memcap_require_kb "$secs" VELO_CENSUS_SECS
velo_memcap_guard_binary "$bin"
. "$here/scratch_root.sh" # VELO_SCRATCH (never /tmp: tmpfs is RAM)
# The worker splices these into a `sh -c` string between single quotes.
for p in "$bin" "$VELO_SCRATCH"; do
    case $p in
    *\'* | *\\*)
        echo "census: a quote or backslash in '$p' is unsupported" >&2
        exit 2
        ;;
    esac
done
work=$(mktemp -d "$VELO_SCRATCH/census_XXXXXX") || exit 2
trap 'rm -rf "$work"' EXIT
trap 'exit 130' INT TERM
mkdir -p "$work/cases"

# Enumerate: a job list of `display TAB file`.
list="$work/jobs"
: >"$list"
(
    cd "$root" || exit 2
    n=0
    # shellcheck disable=SC2016 # awk program
    find tests/lang_cases -name '*.velo' | LC_ALL=C sort | while read -r f; do
        base=$(basename "$f" .velo)
        n=$((n + 1))
        d="$work/cases/$n"
        mkdir -p "$d"
        awk -v dir="$d" -v base="$base" -v disp="$f" '
            function flush() {
                if (out) {
                    close(out)
                    printf "%s#%s%s\t%s\n", disp, name, (ldr ? "@loader" : ""), out
                }
            }
            /^# @case / {
                flush()
                name = $3
                out = dir "/" base "__" name ".velo"
                ldr = 0
                inq = 0
                next
            }
            # An import counts only in STATEMENT position: a line that starts
            # inside a triple-quoted string (a docstring quoting an import) is
            # text. A line with an odd number of triple quotes flips the state
            # (a one-line """doc""" has two and leaves it alone).
            !inq && /^(import [A-Za-z_]|from [A-Za-z_][A-Za-z0-9_.]* import)/ { ldr = 1 }
            {
                if (out) print > out
                q = $0
                if (gsub(/"""/, "", q) % 2) inq = !inq
            }
            END { flush() }' "$f"
    done
    find examples apps-velo modules tests -name '*.velo' \
        -not -path 'tests/lang_cases/*' 2>/dev/null | LC_ALL=C sort |
        while read -r f; do
            printf '%s\t%s\n' "$f" "$root/$f"
        done
) >"$list" || exit 2
# Case rows were printed by awk to the SAME stdout: split files exist already.
if grep -q "[ '\"\\]" "$list"; then
    echo "census: a corpus path holds a space, quote or backslash" \
        "(unsupported):" >&2
    grep -m3 "[ '\"\\]" "$list" >&2
    exit 2
fi
total=$(wc -l <"$list" | tr -d ' ')
[ "$total" -gt 0 ] || { echo "census: empty corpus under $root" >&2; exit 2; }

rows="$work/rows"
VELO_CENSUS_WORK=$work
export VELO_CENSUS_WORK
export VELO_CENSUS_MEM_KB="$mem_kb" VELO_CENSUS_SECS="$secs"
export VELO_CENSUS_OUT_KB="$out_kb"
# Each worker prints ONE short line (< PIPE_BUF), so the interleave is whole.
tr '\t' '\n' <"$list" | xargs -P "$jobs" -n 2 sh "$here/checker_verdict_census.sh" --one "$bin" >"$rows"
LC_ALL=C sort "$rows" >"$work/sorted"
if [ "$(wc -l <"$work/sorted" | tr -d ' ')" -ne "$total" ]; then
    echo "census: $total programs but $(wc -l <"$work/sorted") rows (a worker died)" >&2
    exit 2
fi
if [ -n "$outfile" ]; then
    cp "$work/sorted" "$outfile" || exit 2
else
    cat "$work/sorted"
fi
awk -F'\t' '
    $3 ~ /^RUNAWAY|^CRASH/ { bad++ ; next }
    $2 == 0 { acc++; next }
    { rej++ }
    END { printf "census: %d programs: %d accepted, %d rejected, %d runaway/crash\n", NR, acc, rej, bad }' \
    "$work/sorted" >&2
if grep -q "	RUNAWAY\|	CRASH" "$work/sorted"; then
    exit 3
fi
exit 0
