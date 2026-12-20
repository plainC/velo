#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE DECLINE CENSUS (gitea #326): "track how many programs decline over
# time, and pick the next lowering targets from data instead of from review
# findings." A REPORT rung, on the bench_lang_eval_runs/tools/count_native.sh
# pattern, never the other way round: it FAILS if the tool itself breaks
# (a malformed manifest row, a report fragment the manifest names but that
# does not exist, an emitter runaway) and otherwise always exits 0 -- the
# COUNTS are the whole point, so a rising decline count must never turn a
# green ladder red on its own (CLAUDE.md's "the ladder still has no bench
# rung" bullet is the same argument for the same reason).
#
# Sweeps five corpora over `--emit-c --decline-report=...` (tools/
# decline_census.py's own header lists them and what each needs):
#   examples/*.velo, apps-velo/*.velo, modules/*/*.velo -- ordinary
#     `task main(...)` programs, run exactly as `count_native.sh` runs them.
#   tests/lang_cases/*.velo -- each `# @case` block is potentially its own
#     program; tools/decline_census.py's `extract-cases` pulls every one that
#     HAS a `task main(` and imports only the embedded stdlib into a
#     standalone file, and counts (never blocks on) the rest -- a case
#     testing the CHECKER rather than a runnable program, or one that would
#     need a sibling fixture written beside it (none does today; see
#     test_velo_load.h's own comment).
#   src/velo/lang/stdlib/*.velo -- pure library modules: no `main`, no
#     `@export`, so NEITHER `--emit-c` NOR `--emit-lib` accepts one standing
#     alone (tried both by hand while writing this: "needs a `main` task" /
#     "found no `@export` task"). There is today no CLI verb that gates a
#     bare library module's own declarations without a synthetic caller that
#     exercises every task in it -- naming that gap, per #326's own "say
#     exactly what and fall back" licence, rather than hand-writing 28 fragile
#     per-module drivers. Counted as `skip_no_entrypoint`, not silently
#     dropped.
#
# COST, and why tests/lang_cases/*.velo is OPT-IN (VELO_DECLINE_CENSUS_
# LANG_CASES=1, default OFF): MEASURED on this box, a capped `--emit-c`
# invocation costs ~108 ms (mostly systemd-run's own scope-creation
# overhead — see the cage-migration note in CLAUDE.md's memory bullet for
# why the cage cannot be skipped here). examples+apps-velo+modules+stdlib is
# ~220 programs (~24 s, the same order as bench_lang_eval_runs' 16-26 s);
# tests/lang_cases/*.velo alone is ~4000 MORE @case blocks (~7-8 minutes),
# which would make this rung several times the suite's own ~90-120 s floor.
# Same call CLAUDE.md already made for the bench harnesses and the ASan/TSan
# compile gates: an expensive corpus is opt-in, registered UNCONDITIONALLY so
# absence is a visible zero-count category rather than nothing at all (never
# silently omitted from the manifest). Set the env var for the full sweep —
# tools/decline_census.sh's own header note on the checked-in baseline was
# generated that way.
#
# Usage: decline_census.sh <velo-binary> <repo-root>
#   VELO_DECLINE_CENSUS_LANG_CASES=1          also sweep tests/lang_cases/
#                                              (~7-8 minutes; default off)
#   VELO_DECLINE_CENSUS_WRITE_REPORT=<path>   also write the markdown to a
#                                              file (the dated docs/reports/
#                                              snapshot uses this by hand)
#   VELO_DECLINE_CENSUS_WRITE_BASELINE=1      overwrite the checked-in
#                                              baseline with this run's counts
#                                              (by hand only -- a ctest run
#                                              must never rewrite tracked
#                                              files)
set -eu

velo=$1
root=$2
here=$(dirname "$0")

# An unusable binary or root must be LOUD, never absorbed into "every
# program declined" — the same class of false signal FATAL exits below exist
# to keep out of the OTHER bucket. A missing/non-executable `velo` fails
# every capped invocation with an environment error (e.g. exit 127), which
# carries no report file and would otherwise fall into this script's own
# compile_error bucket looking exactly like 221 real checker rejections.
if [ ! -x "$velo" ]; then
    echo "decline_census: '$velo' is not an executable file" >&2
    exit 2
fi
if [ ! -d "$root/tests/lang_cases" ]; then
    echo "decline_census: '$root' does not look like the repo root (no" \
        "tests/lang_cases/)" >&2
    exit 2
fi

# Same cage every emitter sweep in this tree uses (tools/count_native.sh's
# own header has the full argument): a runaway emitter must never be scored
# as a decline, and this binary may RESERVE > 4 GiB of address space before
# `main` under -DVELO_TENSOR_ACCEL=ON, which makes the `ulimit` fallback
# illegal for it -- velo_memcap_guard_binary is what refuses that combination
# rather than silently mis-scoring every program as declined.
. "$here/memcap.sh"
mem_kb=${VELO_PERF_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
velo_memcap_guard_binary "$velo"

# Derived from the same knob tools/perf_smoke.sh uses, not spelled
# independently -- see tools/count_native.sh's identical comment.
file_ms=${VELO_PERF_FILE_MS:-5000}
file_timeout_s=$(( (file_ms * 2 + 999) / 1000 ))
# A SAFETY bound (stops a runaway), so it scales with host load; see
# tools/load_scale.sh. The cap bounds the scale, a real runaway still dies.
. "$here/load_scale.sh"
file_base_s=$file_timeout_s
file_timeout_s=$(velo_load_scale "$file_timeout_s")

tmpdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_decline_census_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmpdir"' EXIT
trap 'rm -rf "$tmpdir"; exit 130' INT
trap 'rm -rf "$tmpdir"; exit 143' TERM

reports="$tmpdir/reports"
mkdir -p "$reports"
manifest="$tmpdir/manifest.tsv"
: >"$manifest"
rcdir="$tmpdir/rc"
mkdir -p "$rcdir"

tab=$(printf '\t')

# run_one <category> <label> <program-path>
#
# One capped `--emit-c --decline-report=...` invocation, classified into the
# manifest by exit status. A cage KILL is loud and FATAL to the whole gate --
# the same "never let a runaway read as a decline" rule count_native.sh
# enforces, for the same reason: this sweep's own arm below reads a nonzero
# exit as "declined", which is exactly the wrong answer for a killed emitter.
run_one() {
    category=$1
    label=$2
    prog=$3
    tag=$(printf '%s' "$label" | tr '/' '_')
    report="$reports/$tag.jsonl"
    rc=0
    clock_s=$file_timeout_s
    velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$clock_s" \
        "'$velo' --quiet --emit-c --decline-report='$report' '$prog'" \
        >/dev/null 2>&1 || rc=$?
    if [ "$rc" -eq 124 ]; then
        # The clock alone, never the memory cap: once, re-scaled by the load
        # now (tools/load_scale.sh).
        clock_s=$(velo_load_retry_clock "$file_base_s" "$file_timeout_s")
        echo "RETRY $label: clock, load $(velo_load_retry_load)" >&2
        rm -f "$report"
        rc=0
        velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$clock_s" \
            "'$velo' --quiet --emit-c --decline-report='$report' '$prog'" \
            >/dev/null 2>&1 || rc=$?
    fi
    if [ "$rc" -ge 128 ] || [ "$rc" -eq 124 ]; then
        echo "decline_census: EMITTER KILLED on $label (exit $rc) —" \
            "$(velo_memcap_cause "$rc" "$clock_s" "$mem_kb"). A runaway," \
            "never a" \
            "decline." >&2
        exit 1
    fi
    # `--decline-report` is opened only PAST the front end (lex/parse/
    # typecheck) — codegen.h's own doc calls this out — so a program that
    # never gets that far (a case deliberately testing the CHECKER, not the
    # C backend's gates: tests/lang_cases/*.velo has plenty) exits 1 with NO
    # report file at all. That is a DIFFERENT class from a genuine codegen
    # decline (report file present, exit 1) and must not be counted as one —
    # rc alone cannot tell them apart; the file's existence is the tell.
    if [ "$rc" -eq 0 ]; then
        outcome=native
    elif [ -f "$report" ]; then
        outcome=declined
    else
        outcome=compile_error
        report=-
    fi
    printf '%s\t%s\t%s\t%s\n' "$category" "$label" "$outcome" "$report" \
        >>"$manifest"
}

# 1. Ordinary programs: examples/, apps-velo/, modules/*/*.velo. The
# `^task main[[:space:]]*\(` filter matches tools/count_native.sh's own
# (a plain `main[[:space:]]*(` regex missed `task main ()` with a space —
# see that script's comment for the corpus program it silently dropped).
for pair in "examples examples" "apps-velo apps_velo"; do
    subdir=${pair%% *}
    cat=${pair#* }
    for f in "$root/$subdir"/*.velo; do
        [ -e "$f" ] || continue
        command grep -qE '^task main[[:space:]]*\(' "$f" || continue
        run_one "$cat" "$subdir/$(basename "$f")" "$f"
    done
done
for f in "$root"/modules/*/*.velo; do
    [ -e "$f" ] || continue
    command grep -qE '^task main[[:space:]]*\(' "$f" || continue
    modname=$(basename "$(dirname "$f")")
    run_one modules "modules/$modname/$(basename "$f")" "$f"
done

# 2. Stdlib library modules: no entry point to gate today (see this script's
# own header) -- counted, never run.
sh "$here/stdlib_files.sh" "$root" 2>/dev/null | cut -f1 |
    while IFS= read -r rel; do
        printf 'stdlib\t%s\tskip_no_entrypoint\t-\n' "$rel" >>"$manifest"
    done

# 3. tests/lang_cases/*.velo: extract every runnable @case, run each as its
# own program; count the rest by why they were skipped. OPT-IN — see this
# script's own COST comment above — so the manifest gets a SINGLE visible
# marker row when skipped, rather than the category being absent (which
# would look identical to "found zero cases", not "did not look").
if [ "${VELO_DECLINE_CENSUS_LANG_CASES:-0}" = 1 ]; then
    extract_log="$tmpdir/extract.log"
    python3 "$here/decline_census.py" extract-cases \
        "$root/tests/lang_cases" "$tmpdir/cases" "$root" >"$extract_log"
    while IFS="$tab" read -r verb a b c; do
        case $verb in
        WROTE)
            # Categorised as "lang_cases:<group>" rather than a flat
            # "lang_cases", so the By-category table breaks the corpus down
            # by group for free — the decline concentration by group (mostly
            # `codegen`, deliberately, since that is the group EXERCISING
            # the C backend) is exactly the kind of thing #326 wants visible.
            run_one "lang_cases:$b" "lang_cases/$b/$c" "$a"
            ;;
        SKIP)
            printf 'lang_cases:%s\tlang_cases/%s/%s\tskip_%s\t-\n' "$b" "$b" "$c" "$a" \
                >>"$manifest"
            ;;
        esac
    done <"$extract_log"
else
    printf 'lang_cases\t(all)\tskip_not_swept_this_run\t-\n' >>"$manifest"
fi

# Aggregate. Never launches `velo` itself (see decline_census.py's own
# header), so nothing past this point needs the memory cage.
write_args=""
if [ -n "${VELO_DECLINE_CENSUS_WRITE_REPORT:-}" ]; then
    write_args="--write-report $VELO_DECLINE_CENSUS_WRITE_REPORT"
fi
if [ "${VELO_DECLINE_CENSUS_WRITE_BASELINE:-0}" = 1 ]; then
    write_args="$write_args --write-baseline"
fi
# shellcheck disable=SC2086 # $write_args is a deliberately-split flag list
python3 "$here/decline_census.py" aggregate \
    --manifest "$manifest" \
    --baseline "$root/docs/reports/declines-baseline.json" \
    $write_args
