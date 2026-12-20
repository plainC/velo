#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE REFLECT/REIFY ROUND-TRIP SWEEP + THE OPAQUE-COVERAGE CENSUS (gitea
# #323 S2): one pass over the corpus, through `velo --ast-roundtrip
# --ast-census=<path>` (main_lang.c, ast_roundtrip.{h,c}), does both jobs at
# once because they are the same walk read two ways:
#
#   1. ROUND-TRIP: for every TASK_DECL in every program (top-level, and
#      every struct/enum method), reflect it into the curated `ast` stdlib
#      module's values and reify it back, comparing the reified tree
#      against the original STRUCTURALLY (ignoring position, `aux` on a
#      CALL/ATTR, and `flag` on a CALL -- all three CHECKER-written stamps
#      a fresh reify cannot reproduce from the curated value alone; see
#      ast_roundtrip.h's own header for the exact contract). A MISMATCH or
#      an unrecognised reify ERROR is a reflect/reify BUG and fails this
#      gate. One KNOWN, documented gap never fails it, and is never
#      silently invisible either: a `has_default`/`is_vararg` parameter
#      (astvalue.h's own v1 boundary) makes reify refuse OUTRIGHT, tallied
#      as DECLINED (no tree to compare at all); a DECORATED task gets a real
#      comparison like any other task. A provenance marker that only words a
#      diagnostic (an f-string root's on STRING/BINARY-`+`, an assert's on its
#      `not` UNARY; the predicates in ast_roundtrip.c list every tolerated
#      `flag`, the rest are compared STRICTLY) or the
#      pre-existing bare-`Array[F32, N]`-extent gap (gitea #50 TM-S4) are
#      each tolerated AT THE NODE by the comparator itself, which keeps
#      walking the rest of the tree -- the task still counts as OK, with
#      the tolerance
#      tallied separately as TOLERATED (never folded into DECLINED, which
#      would have hidden a real mismatch anywhere else in the same task
#      behind the first such node, exactly the bug an earlier cut of this
#      gate had).
#   2. CENSUS: every node that still falls back to `Opaque` -- outside the
#      curated `Expr`/`Stmt` surface entirely -- is tallied by its ORIGINAL
#      `velo_ast_kind_t` -- by default through the compiler pass written in
#      velo (src/velo/lang/passes/opaque_census.velo, gitea #351), the C
#      original (astvalue.h's `opaque_census` hook) being
#      `--ast-census-impl=c`; test_lang_opaque_census_pass holds the two
#      identical, which matters because THIS gate reads an under-count as
#      coverage IMPROVING and does not fail on it. This is the
#      curation WORK LIST: the kinds with the highest counts are the next
#      curation targets. S3 (gitea #184/#323) closed `Call.kwargs`
#      (keyword arguments, chief among them per the issue's own text) plus
#      ten more small shapes and a decorated `TaskDecl`'s own `metas` --
#      see docs/lang/naming.md's R66 entry. `MATCH`/`WITH` remain the two
#      largest rows, left for a future slice.
#   3. PRINT LEG (--ast-print-roundtrip): every task the first leg round-
#      tripped is ALSO printed via the `ast` module's own printer
#      (task_to_source) and re-parsed, comparing the result against the
#      reified tree. A task the printer cannot faithfully reproduce at all
#      -- an Opaque node, a body-less `@extern`/`@native` task (prints
#      `pass` for its empty body, which is not the same as no body), or a
#      CHECKED task carrying a mangled, monomorphized callee name (the
#      lexer itself refuses to re-read `max___G___int`) -- is counted as
#      skipped, never as a finding; any other mismatch or re-parse failure
#      fails this gate. Proven clean over the whole corpus swept here
#      (gitea #323 S2): 1455 ok, 0 mismatch, 0 error, 575 skipped.
#
# Sweeps FIVE corpora, unconditionally except bench (mirrors tools/
# ast_verify_corpus.sh's own corpus choice and reasoning for the first
# three; this script WIDENS it by two, both because --ast-roundtrip is a
# front-end-only check that needs no `task main` at all):
#   examples/*.velo, apps-velo/*.velo, modules/*/*.velo -- filtered to
#     `^task main[[:space:]]*\(`, the SAME regex count_native.sh/
#     decline_census.sh/ast_verify_corpus.sh use (see any of their own
#     comments for the corpus program a tighter spelling once dropped).
#   bench/*.velo -- only when a bench build's own fixtures exist
#     (VELO_BUILD_BENCH=ON), the bench_lang_eval_runs/ast_verify_corpus.sh
#     "skip 77 on an unbuilt prerequisite" posture.
#   src/velo/lang/stdlib/*.velo -- UNFILTERED (no `task main` needed: --ast-
#     roundtrip only needs a program that LOADS and TYPE-CHECKS, which a
#     library module does standalone same as any other). This reaches every
#     TASK_DECL in the stdlib DIRECTLY rather than only the subset some
#     example happens to import transitively -- `tools/http.velo` alone
#     accounts for over a quarter of the corpus's declarations. A stdlib
#     module that cannot stand alone (a GENERIC task never instantiated
#     outside its own callers, e.g. `sort.velo`'s `_merge`) fails the FRONT
#     END, not the round-trip -- counted as SKIPPED, never as a round-trip
#     finding, since this gate has nothing to say about a program it never
#     got to see.
#
# tests/lang_cases/*.velo is DELIBERATELY NOT swept here, for the identical
# reason tools/ast_verify_corpus.sh gives: this is a `velo` SUBPROCESS per
# program, and that corpus alone is ~4000 `@case` blocks
# (tools/decline_census.sh's own ~7-8-minute measurement of the same
# corpus) -- several times this ladder's own floor for a sweep whose
# declarations are, structurally, drawn from the same grammar the other
# four corpora already exercise.
#
# THE BASELINE is `docs/reports/ast-opaque-baseline.txt`, plain
# `KIND count` lines (sorted by kind) rather than JSON: the comparison
# needs no library this way (awk/sort/comm), and the file is exactly as
# diffable in review either way. Regenerate it with
# VELO_AST_CENSUS_WRITE_BASELINE=1 (by hand only -- a ctest run must never
# rewrite a tracked file, the same rule every other baseline in this tree
# follows).
#
# Usage: ast_census.sh <velo-binary> <repo-root>
#   VELO_AST_CENSUS_WRITE_BASELINE=1   overwrite the checked-in baseline
#                                      with this run's aggregate counts
#   VELO_AST_CENSUS_OUT=<file>         also copy the aggregate `KIND count`
#                                      lines there (tools/static_report.sh)
set -eu

velo=$1
root=$2
here=$(dirname "$0")

if [ ! -x "$velo" ]; then
    echo "ast_census: '$velo' is not an executable file" >&2
    exit 2
fi
if [ ! -d "$root/tests/lang_cases" ]; then
    echo "ast_census: '$root' does not look like the repo root (no" \
        "tests/lang_cases/)" >&2
    exit 2
fi

# The cage every emitter sweep in this tree uses -- see tools/count_native.
# sh's own header for the full argument.
. "$here/memcap.sh"
mem_kb=${VELO_PERF_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
velo_memcap_guard_binary "$velo"

file_ms=${VELO_PERF_FILE_MS:-5000}
file_timeout_s=$(( (file_ms * 2 + 999) / 1000 ))
# A SAFETY bound (stops a runaway), so it scales with host load; see
# tools/load_scale.sh. The cap bounds the scale, a real runaway still dies.
. "$here/load_scale.sh"
file_timeout_s=$(velo_load_scale "$file_timeout_s")

tmpdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_ast_census_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmpdir"' EXIT
trap 'rm -rf "$tmpdir"; exit 130' INT
trap 'rm -rf "$tmpdir"; exit 143' TERM
rcdir="$tmpdir/rc"
mkdir -p "$rcdir"
census_total="$tmpdir/census_total.txt"
: >"$census_total"

total=0
swept=0
skipped=0
issues=""

# run_one <label> <program-path>
#
# EVERY LOCAL IS `_ro_`-PREFIXED (POSIX sh has no `local`) -- see
# ast_verify_corpus.sh's own comment for the bug this avoids.
run_one() {
    _ro_label=$1
    _ro_prog=$2
    _ro_tag=$(printf '%s' "$_ro_label" | tr '/' '_')
    _ro_census="$tmpdir/census_$_ro_tag.txt"
    _ro_log="$tmpdir/log_$_ro_tag.txt"
    _ro_rc=0
    total=$((total + 1))
    velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$file_timeout_s" \
        "'$velo' --ast-roundtrip --ast-print-roundtrip --ast-census='$_ro_census' '$_ro_prog'" \
        >"$_ro_log" 2>&1 || _ro_rc=$?
    if [ "$_ro_rc" -eq 124 ] || [ "$_ro_rc" -eq 137 ]; then
        echo "ast_census: EMITTER KILLED on $_ro_label (exit $_ro_rc) —" \
            "$(velo_memcap_cause "$_ro_rc" "$file_timeout_s" "$mem_kb")." \
            "A runaway, never a verdict on this program." >&2
        exit 1
    fi
    # A SIGNAL (segfault, abort, ...) is NOT a skip -- review-caught (gitea
    # #323 S2): a crash mid-sweep also prints no summary line, so without
    # this check it fell into the exact same "front end never reached it"
    # bucket a generics-only stdlib module does, and the crashed program's
    # Opaque counts simply vanished from the aggregate -- which can even
    # read as coverage IMPROVING. `$_ro_rc -ge 128` is the one shape neither
    # the cage-kill check above nor a clean exit (0/1) can produce.
    if [ "$_ro_rc" -ge 128 ]; then
        echo "ast_census: CRASHED on $_ro_label (exit $_ro_rc) -- see" \
            "$_ro_log" >&2
        issues="$issues $_ro_label"
        return
    fi
    if ! grep -q '^ast-roundtrip: ' "$_ro_log"; then
        # The FRONT END never got far enough to run the sweep at all. ONLY
        # a named, documented reason is a silent skip (review finding,
        # gitea #323 S2: an ungated skip here hid five macro-using examples
        # that stopped type-checking under a planted bug -- this gate
        # printed "Opaque coverage IMPROVED" instead of failing, since a
        # program that never reaches the sweep also never adds to the
        # Opaque census). `stdlib/sort.velo`, `stdlib/random.velo` and
        # `stdlib/prelude.velo` are the standing exceptions: each declares a
        # GENERIC task (`_merge`, `choices`, `enumerate`) nothing instantiates
        # inside the module, so it fails the
        # front end standalone (as a main module) by design, not by
        # regression -- every other front-end failure here is a real finding
        # and fails the gate like a mismatch would.
        case "$_ro_label" in
        "stdlib/sort.velo" | "stdlib/random.velo" | "stdlib/prelude.velo")
            skipped=$((skipped + 1))
            ;;
        *)
            echo "ast_census: FRONT-END FAILURE on $_ro_label (not on the" \
                "allow-list) -- see $_ro_log" >&2
            issues="$issues $_ro_label"
            ;;
        esac
        return
    fi
    swept=$((swept + 1))
    _ro_summary=$(grep '^ast-roundtrip: ' "$_ro_log" | tail -1)
    _ro_mism=$(printf '%s\n' "$_ro_summary" |
        sed -n 's/.*, \([0-9][0-9]*\) mismatch.*/\1/p')
    _ro_err=$(printf '%s\n' "$_ro_summary" |
        sed -n 's/.*, \([0-9][0-9]*\) error$/\1/p')
    if [ "${_ro_mism:-0}" -gt 0 ] || [ "${_ro_err:-0}" -gt 0 ]; then
        issues="$issues $_ro_label"
        echo "ast_census: ROUND-TRIP ISSUE on $_ro_label: $_ro_summary" >&2
        grep '^ast-roundtrip: MISMATCH\|^ast-roundtrip: ERROR' "$_ro_log" >&2
    fi
    # The PRINT leg (parse -> reflect -> print -> re-parse -> compare,
    # --ast-print-roundtrip): same two counters, same "any mismatch/error
    # fails the gate" rule. A task the printer cannot faithfully round-trip
    # at all (Opaque, body-less, a mangled monomorphized name) is counted as
    # `skipped`, never as one of these two (ast_roundtrip.h's own doc on
    # `print_skipped`).
    if grep -q '^ast-roundtrip-print: ' "$_ro_log"; then
        _ro_psummary=$(grep '^ast-roundtrip-print: ' "$_ro_log" | tail -1)
        _ro_pmism=$(printf '%s\n' "$_ro_psummary" |
            sed -n 's/.*, \([0-9][0-9]*\) mismatch.*/\1/p')
        _ro_perr=$(printf '%s\n' "$_ro_psummary" |
            sed -n 's/.*, \([0-9][0-9]*\) error$/\1/p')
        if [ "${_ro_pmism:-0}" -gt 0 ] || [ "${_ro_perr:-0}" -gt 0 ]; then
            issues="$issues $_ro_label(print)"
            echo "ast_census: PRINT-LEG ISSUE on $_ro_label: $_ro_psummary" \
                >&2
            grep '^ast-roundtrip: PRINT-MISMATCH\|^ast-roundtrip: PRINT-ERROR' \
                "$_ro_log" >&2
        fi
    fi
    if [ -f "$_ro_census" ]; then
        cat "$_ro_census" >>"$census_total"
    fi
}

for pair in "examples examples" "apps-velo apps-velo"; do
    subdir=${pair%% *}
    label=${pair#* }
    for f in "$root/$subdir"/*.velo; do
        [ -e "$f" ] || continue
        command grep -qE '^task main[[:space:]]*\(' "$f" || continue
        run_one "$label/$(basename "$f")" "$f"
    done
done
for f in "$root"/modules/*/*.velo; do
    [ -e "$f" ] || continue
    command grep -qE '^task main[[:space:]]*\(' "$f" || continue
    modname=$(basename "$(dirname "$f")")
    run_one "modules/$modname/$(basename "$f")" "$f"
done
bench_found=0
for f in "$root"/bench/*.velo "$root"/bench/programs/*.velo; do
    [ -e "$f" ] || continue
    bench_found=1
    command grep -qE '^task main[[:space:]]*\(' "$f" || continue
    run_one "${f#"$root"/}" "$f"
done
# A standard module is loaded by name (`stdlib:<module>.velo`), not by file.
stdlib_list=$(sh "$here/stdlib_files.sh" "$root" 2>/dev/null) || true
while IFS='	' read -r rel mod; do
    [ -n "$rel" ] || continue
    run_one "stdlib/${rel#src/velo/lang/stdlib/}" "stdlib:$mod.velo"
done <<EOF
$stdlib_list
EOF

if [ "$total" -eq 0 ]; then
    if [ "$bench_found" -eq 0 ]; then
        echo "ast_census: no bench/*.velo and no ordinary program found" \
            "under examples/, apps-velo/, modules/, src/velo/lang/stdlib/" \
            "-- nothing to sweep" >&2
    fi
    echo "ast_census: SKIP (no corpus program found)" >&2
    exit 77
fi
if [ "$swept" -eq 0 ]; then
    echo "ast_census: every one of $total program(s) skipped the front" \
        "end -- nothing round-tripped" >&2
    exit 1
fi

if [ -n "$issues" ]; then
    echo "ast_census: reflect/reify round-trip FAILED on:" >&2
    for f in $issues; do
        echo "  $f" >&2
    done
    exit 1
fi

# Aggregate: sum each KIND's count across every program's own census file.
aggregate="$tmpdir/aggregate.txt"
awk '{ sum[$1] += $2 } END { for (k in sum) printf "%s %d\n", k, sum[k] }' \
    "$census_total" | sort >"$aggregate"

# Hand the aggregate to a caller that wants the numbers themselves (the
# release report's static section, tools/static_report.sh), before any
# baseline verdict can exit.
if [ -n "${VELO_AST_CENSUS_OUT:-}" ]; then
    cp "$aggregate" "$VELO_AST_CENSUS_OUT"
fi

echo "ast_census: $swept/$total program(s) round-tripped clean" \
    "($skipped skipped: front end never reached)"

baseline="$root/docs/reports/ast-opaque-baseline.txt"
if [ "${VELO_AST_CENSUS_WRITE_BASELINE:-0}" = 1 ]; then
    cp "$aggregate" "$baseline"
    echo "ast_census: baseline written to $baseline"
    exit 0
fi
if [ ! -f "$baseline" ]; then
    echo "ast_census: no baseline at $baseline -- run with" \
        "VELO_AST_CENSUS_WRITE_BASELINE=1 to create one" >&2
    exit 1
fi

# A regression is any kind whose CURRENT count exceeds its BASELINE one
# (more nodes fell back to Opaque than before -- coverage DROPPED); a kind
# with no baseline row at all is compared against 0, so a brand-new Opaque
# occurrence is a regression too, not a silent pass. A LOWER current count
# is coverage GROWING, which is never a failure, only a note to re-baseline
# (this script's own write-baseline knob does that, by hand, never from a
# ctest run).
compare="$tmpdir/compare.txt"
awk '
    NR == FNR { base[$1] = $2; next }
    { cur[$1] = $2; seen[$1] = 1 }
    END {
        for (k in base) { seen[k] = 1 }
        for (k in seen) {
            b = (k in base) ? base[k] : 0
            c = (k in cur) ? cur[k] : 0
            if (c > b) {
                printf "REGRESSION %s baseline=%d current=%d\n", k, b, c
            } else if (c < b) {
                printf "IMPROVED %s baseline=%d current=%d\n", k, b, c
            }
        }
    }
' "$baseline" "$aggregate" | sort >"$compare"

regressions=$(grep -c '^REGRESSION' "$compare" || true)
improvements=$(grep -c '^IMPROVED' "$compare" || true)
if [ "$regressions" -gt 0 ]; then
    echo "ast_census: Opaque coverage REGRESSED on:" >&2
    grep '^REGRESSION' "$compare" >&2
    echo "ast_census: more nodes fell back to Opaque than the baseline" \
        "allows -- a curated kind lost its reflect/reify arm, or a new" \
        "uncurated shape reached the corpus; fix it, or if the baseline" \
        "itself is stale re-run with VELO_AST_CENSUS_WRITE_BASELINE=1" >&2
    exit 1
fi
if [ "$improvements" -gt 0 ]; then
    echo "ast_census: Opaque coverage IMPROVED (consider" \
        "VELO_AST_CENSUS_WRITE_BASELINE=1 to re-baseline):"
    grep '^IMPROVED' "$compare"
fi
echo "ast_census: Opaque coverage holds (no regression)"
exit 0
