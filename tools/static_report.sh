#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/static_report.sh -- per-release "HOW STATIC AND HOW NATIVE IS THE
# LANGUAGE" counters (gitea #390 pass 2, section 2): velo's no-boxing
# invariant and its self-hosting, as numbers over time. Counters that mostly
# existed and were never trended:
#
#   opaque.<KIND>    the Opaque census (tools/ast_census.sh): AST nodes that
#                    still fall outside the curated `ast` surface, per kind,
#                    next to docs/reports/ast-opaque-baseline.txt
#   rewind.<RULE>    scoped-pool rewind eligibility over the corpus
#                    (`velo --why-not-rewind`, gitea #228): how many loop /
#                    generator scopes are `eligible`, and how many are not,
#                    by FIRST escape reason (rule id)
#   vm.tag_read_sites   `VELO_LANG_CELL_TAG_READ(` uses in src/ + include/:
#                    the VM's dynamic-discriminant reads -- since gitea #72
#                    S5 only a CELL (`velo_lang_cell_t`) has a tag; the bare
#                    `velo_lang_value_t` has none; the gate
#                    tools/check_value_tag_reads.sh keeps bare reads out
#                    and pins the count)
#   velo.passes / velo.pass_lines   compiler passes written in velo
#                    (src/velo/lang/passes/*.velo, #351/#377)
#   velo.stdlib_lines / velo.apps / velo.modules   velo source carried by the
#                    stdlib, apps-velo/ and modules/
#   gen.units        checked-in generated C units (*.gen.c)
#   c.lang_lines     lines of hand-written C in src/velo/lang/ (the part
#                    self-hosting would shrink)
# The corpus-wide NATIVE DECLINES grouped by `--why-not-native` rule are the
# `declines` section of the release report (tools/decline_census.sh); this
# report does not repeat them.
#
# A REPORT, not a gate: exit 0 whatever the numbers, including a census
# that regressed against its baseline (recorded as the census exit status).
# --baseline <release-dir> adds a Delta section against that directory's
# newest static-*.tsv (tools/report_delta.sh tsv mode).
#
# Usage: tools/static_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                               [--baseline <release-dir>] [--no-census]
#                               [--corpus-root <repo-root>]
#   --build-dir    default build-rel (only src/velo is used)
#   --out          default docs/reports/<version>
#   --no-census    skip the (minutes-long) Opaque census sweep
#   --corpus-root  count/sweep another tree (the self-test's miniature)
# Writes <out>/static-<stamp>.md and .tsv.
# Exit: 0 report written; 2 usage/environment problem.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/report_preamble.sh"
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--baseline <release-dir>] [--no-census] [--corpus-root <dir>]" >&2
    exit 2
}

build_dir=build-rel
out_dir=""
trial=0
baseline=""
census=1
corpus=$root
while [ $# -gt 0 ]; do
    case "$1" in
    --build-dir) [ $# -ge 2 ] || usage; build_dir=$2; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out_dir=$2; shift 2 ;;
    --trial) trial=1; shift ;;
    --baseline) [ $# -ge 2 ] || usage; baseline=$2; shift 2 ;;
    --no-census) census=0; shift ;;
    --corpus-root) [ $# -ge 2 ] || usage; corpus=$2; shift 2 ;;
    *) usage ;;
    esac
done
case "$build_dir" in /*) ;; *) build_dir="$root/$build_dir" ;; esac
[ -d "$corpus" ] || { echo "static_report: no corpus root $corpus" >&2; exit 2; }

velo="$build_dir/src/velo"
[ -x "$velo" ] || {
    echo "static_report: no velo binary at $velo (build it first)" >&2
    exit 2
}
mem_kb=${VELO_STATIC_REPORT_MEM_KB:-2097152}
run_s=${VELO_STATIC_REPORT_TIMEOUT_S:-60}
velo_memcap_require_kb "$mem_kb" VELO_STATIC_REPORT_MEM_KB
velo_memcap_guard_binary "$velo"

version=$("$velo" --version 2>/dev/null | awk '{print $NF}')
[ -n "$version" ] || { echo "static_report: no version from velo" >&2; exit 2; }
[ -n "$out_dir" ] || out_dir="$root/docs/reports/$version"
case "$out_dir" in /*) ;; *) out_dir="$root/$out_dir" ;; esac
mkdir -p "$out_dir"
stamp=$(date -u +'%Y%m%dT%H%M%SZ')
md="$out_dir/static-$stamp.md"
tsv="$out_dir/static-$stamp.tsv"

tmp=$(mktemp -d "$VELO_SCRATCH/velo_staticreport_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

printf 'metric\tvalue\n' >"$tsv"
metric() { printf '%s\t%s\n' "$1" "$2" >>"$tsv"; }

# --- the plain counters -----------------------------------------------------
count_lines() { # count_lines <file>... : total lines, 0 for none
    if [ $# -eq 0 ]; then echo 0; return; fi
    cat "$@" | wc -l | tr -d ' '
}
# Occurrences on code lines only: a comment that names the macro is not a read site, and the
# #define itself is not one either.
tag_reads=$({ grep -rhE 'VELO_LANG_CELL_TAG_READ\(' "$corpus/src" \
    "$corpus/include" --include='*.c' --include='*.h' 2>/dev/null || true; } |
    grep -vE '^[[:space:]]*(\*|//|/\*)|#[[:space:]]*define' |
    { grep -oE 'VELO_LANG_CELL_TAG_READ\(' || true; } | wc -l | tr -d ' ')
metric vm.tag_read_sites "$tag_reads"

pass_files=$(ls "$corpus"/src/velo/lang/passes/*.velo 2>/dev/null || true)
# shellcheck disable=SC2086
metric velo.passes "$(printf '%s' "$pass_files" | grep -c . || true)"
# shellcheck disable=SC2086
metric velo.pass_lines "$(count_lines $pass_files)"
# shellcheck disable=SC2046
metric velo.stdlib_lines "$(count_lines $(sh "$root/tools/stdlib_files.sh" "$corpus" 2>/dev/null | cut -f1 | sed "s|^|$corpus/|"))"
metric velo.apps "$(ls "$corpus"/apps-velo/*.velo 2>/dev/null | wc -l | tr -d ' ')"
metric velo.modules "$(ls "$corpus"/modules/*/*.velo 2>/dev/null | wc -l | tr -d ' ')"
metric gen.units "$(find "$corpus" \( -path "$corpus/build*" -o -path "$corpus/.git" \) -prune -o -name '*.gen.c' -print 2>/dev/null | wc -l | tr -d ' ')"
c_files=$(find "$corpus/src/velo/lang" -maxdepth 1 -name '*.c' ! -name '*.gen.c' 2>/dev/null)
# shellcheck disable=SC2086
metric c.lang_lines "$(count_lines $c_files)"

# --- rewind eligibility by first-escape reason ------------------------------
: >"$tmp/rewind.txt"
rw_programs=0
rw_failed=0
for d in examples apps-velo; do
    for f in "$corpus/$d"/*.velo; do
        [ -e "$f" ] || continue
        command grep -qE '^task main[[:space:]]*\(' "$f" || continue
        rw_programs=$((rw_programs + 1))
        rc=0
        velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_s" \
            "exec '$velo' --quiet --why-not-rewind '$f' </dev/null" \
            >"$tmp/rw.out" 2>/dev/null || rc=$?
        if [ "$rc" -ne 0 ]; then
            rw_failed=$((rw_failed + 1))
            continue
        fi
        cat "$tmp/rw.out" >>"$tmp/rewind.txt"
    done
done
# `scope: <decl>@<line> <kind> <iteration|instance>: eligible`
# `scope: ...: escape: <rule-id> at <decl>@<line>: <text>`
awk '
    / eligible( \(mints nothing: no scope\))?$/ { n["eligible"]++; next }
    / escape: / {
        s = $0; sub(/.*: escape: /, "", s); sub(/ at .*/, "", s)
        n[s]++
    }
    END { for (k in n) printf "rewind.%s\t%d\n", k, n[k] }' \
    "$tmp/rewind.txt" | sort >>"$tsv"
metric rewind.programs_swept "$rw_programs"
metric rewind.programs_not_checking "$rw_failed"

# --- the Opaque census ------------------------------------------------------
census_note="skipped (--no-census)"
census_rc="-"
if [ "$census" -eq 1 ]; then
    crc=0
    VELO_AST_CENSUS_WRITE_BASELINE= VELO_AST_CENSUS_OUT="$tmp/opaque.txt" sh "$root/tools/ast_census.sh" \
        "$velo" "$corpus" >"$tmp/census.out" 2>"$tmp/census.err" || crc=$?
    census_rc=$crc
    if [ -s "$tmp/opaque.txt" ]; then
        awk '{printf "opaque.%s\t%s\n", $1, $2}' "$tmp/opaque.txt" >>"$tsv"
        census_note="ran (exit $crc; 0 = holds, 1 = baseline regressed or a round-trip issue, 77 = no corpus)"
    else
        census_note="produced no aggregate (exit $crc)"
    fi
fi

report_preamble_gather "$build_dir" "$velo" "$out_dir"
title=$(report_title "static / native coverage report" "$trial")
{
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo "| Opaque census | $census_note |"
    echo "| Corpus root | $(basename "$corpus") |"
    echo
    echo "How static and how native the language is, as numbers over time." \
        "Native declines by \`--why-not-native\` rule are the \`declines\`" \
        "section (tools/decline_census.sh). A report, not a gate. Raw:" \
        "\`$(basename "$tsv")\`."
    echo
    echo "## Counters"
    echo
    echo "| Metric | Value |"
    echo "|---|---|"
    awk -F'\t' 'NR > 1 && $1 !~ /^(opaque|rewind)\./ {printf "| %s | %s |\n", $1, $2}' "$tsv"
    echo
    echo "## Rewind eligibility (\`--why-not-rewind\`, first escape reason per scope)"
    echo
    echo "(programs_swept / programs_not_checking: programs run; a program that" \
        "does not check, or a velo without the verb, counts as not checking.)"
    echo
    echo "| Verdict | Scopes |"
    echo "|---|---|"
    awk -F'\t' '$1 ~ /^rewind\./ {sub(/^rewind\./, "", $1); printf "| %s | %s |\n", $1, $2}' "$tsv"
    echo
    echo "## Opaque census (AST nodes outside the curated \`ast\` surface)"
    echo
    if grep -q '^opaque\.' "$tsv"; then
        echo "| Kind | Now | Checked-in baseline | Change |"
        echo "|---|---|---|---|"
        base="$corpus/docs/reports/ast-opaque-baseline.txt"
        awk -F'\t' -v basefile="${base}" '
            BEGIN {
                while ((getline line < basefile) > 0) {
                    split(line, a, " "); b[a[1]] = a[2]
                }
            }
            $1 ~ /^opaque\./ {
                k = $1; sub(/^opaque\./, "", k)
                seen[k] = 1; now[k] = $2
            }
            END {
                for (k in b) seen[k] = 1
                for (k in seen) {
                    c = (k in now) ? now[k] : 0
                    bb = (k in b) ? b[k] : 0
                    printf "| %s | %d | %d | %+d |\n", k, c, bb, c - bb
                }
            }' "$tsv" | sort
    else
        echo "(no census numbers: $census_note)"
    fi
    if [ -n "$baseline" ]; then
        case "$baseline" in /*) ;; *) baseline="$root/$baseline" ;; esac
        base_tsv=$(ls "$baseline"/static-*.tsv 2>/dev/null | grep -v -x -F "$tsv" | sort | tail -1 || true)
        echo
        echo "## Delta vs $(basename "$baseline")"
        echo
        if [ -n "$base_tsv" ]; then
            echo "Baseline: \`$(basename "$base_tsv")\`. A report, not a gate."
            echo
            sh "$root/tools/report_delta.sh" tsv "$base_tsv" "$tsv" metric value ||
                echo "(the baseline's schema differs; no delta table)"
        else
            echo "(no static-*.tsv in $(basename "$baseline"))"
        fi
    fi
} >"$md"

echo "static_report: wrote $md and $tsv" >&2
exit 0
