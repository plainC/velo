#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/fuzz_smoke.sh -- the ctest case `fuzz_smoke` (gitea #322): pins the
# differential fuzzer (tools/fuzz.sh + tools/fuzz/gen.velo) so it cannot rot
# unnoticed, on the bench_lang_eval_runs / decline_census pattern of "a
# REPORT becomes a GATE over a fixed small input, without turning its own
# NUMBERS into a threshold".
#
# Runs a FIXED small seed range (seeds 35..45 until #372 slice 3, 35..49
# since: the slice-3 families thinned each shape's share, and 11 seeds no
# longer reached the slice-2 floors; ~7s idle in v1, ~20s on a busy box
# since slice 3, under the ~30s budget; chosen in v1 because it held a
# then-known finding, since fixed) through
# tools/fuzz.sh --coverage --conc mix (gitea #372 slice 3: a third of the
# seeds without the concurrency family, a third at one core, a third at two
# cores -- see tools/fuzz.sh's --conc) --gens all --ext all --fnval all
# (gitea #372 slice 4, the convergence families of #568 S7 / #569 S6 /
# #567 S6: every seed also runs the generator shapes under the trace
# invariants, the @extern shapes over the seed's own C library and the
# function-value shapes; ~14s before them, ~20s with them) --flow all (gitea
# #745, the checker-soundness family) -- plus a second, short `--flow all`
# run of its own, where ~1 program in 4 is built to be REFUSED and
# tools/fuzz.sh holds the checker to it (see 4. below) -- and fails on any
# of these:
#
#   1. GENERATOR ROT, two shapes: any generated program the checker rejects
#      (every program tools/fuzz/gen.velo builds is DESIGNED to type-check,
#      see that file's own header -- a rejection means a compiler change
#      made a previously-legal generated shape illegal, or broke the
#      generator's own invariants), OR the GENERATOR ITSELF failing to run
#      for one or more seeds (gen.velo crashing/hanging/erroring -- caught
#      by requiring tools/fuzz.sh's own `generated` count to equal the seed
#      count it was asked to run, and `gen_failed` to be zero; a review
#      found that an earlier revision only checked `checker_rejected` and
#      so passed GREEN at `generated=0` when gen.velo itself was broken).
#      Either way it is this tool's bug to fix, not a "finding" to file. (A
#      --flow program built to be refused is NOT counted here: it is
#      `expected_rejected`; accepted, or refused with another diagnostic, it
#      is a class-7 / class-8 finding below.)
#
#   2. AN UNLISTED FINDING: a class-4/5/6 parity.sh result (or a --flow
#      class-7/8 verdict) whose log does
#      not match any signature in tests/fuzz_known_findings.txt. A NEW kind
#      of finding appearing here is exactly the signal this gate exists to
#      surface -- a listed one is expected noise (already filed/to be
#      filed) and does not fail the run, but still prints so it stays
#      visible rather than silently swallowed.
#
#   3. AST-KIND COVERAGE (gitea #372) below tests/fuzz_coverage_floor.txt,
#      or a coverage walk in gen.velo that misses a variant ast.velo
#      defines (tools/fuzz.sh --coverage's walker_ok=0). The floor is a
#      ratchet on the generator's shape coverage, not on any backend number.
#
# Usage: fuzz_smoke.sh <velo-binary> <repo-root>
set -eu

if [ $# -lt 2 ]; then
    echo "usage: fuzz_smoke.sh <velo-binary> <repo-root>" >&2
    exit 2
fi
velo=$1
root=$2
here=$(dirname "$0")

if [ ! -x "$velo" ]; then
    echo "fuzz_smoke: '$velo' is not an executable file" >&2
    exit 2
fi
# Absolutize -- see the identical note in tools/fuzz.sh: a relative $velo
# resolves against the wrong directory once tools/parity.sh cd's into its
# own scratch build dir, and the resulting "command not found" (rc=127) on
# the VM side looks exactly like a divergence finding.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
known="$root/tests/fuzz_known_findings.txt"
if [ ! -f "$known" ]; then
    echo "fuzz_smoke: missing known-findings file: $known" >&2
    exit 2
fi
floor="$root/tests/fuzz_coverage_floor.txt"
if [ ! -f "$floor" ]; then
    echo "fuzz_smoke: missing coverage-floor file: $floor" >&2
    exit 2
fi

# shellcheck disable=SC1091
. "$here/scratch_root.sh"
velo_scratch_require_space 512
outdir=$(mktemp -d "$VELO_SCRATCH/fuzz_smoke_XXXXXX")
trap 'rm -rf "$outdir"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

seed_count=15
log="$outdir/run.log"
sh "$here/fuzz.sh" -n "$seed_count" -s 35 -o "$outdir/run" --velo "$velo" \
    --coverage --conc mix --gens all --ext all --fnval all --flow all >"$log" 2>&1 || true
cat "$log"

summary=$(grep "^fuzz: requested=" "$log" || true)
if [ -z "$summary" ]; then
    echo "fuzz_smoke: tools/fuzz.sh produced no summary line -- treating as" \
        "a failure" >&2
    exit 1
fi

generated=$(printf '%s\n' "$summary" | sed -n 's/.*generated=\([0-9]*\).*/\1/p')
gen_failed=$(printf '%s\n' "$summary" | sed -n 's/.*gen_failed=\([0-9]*\).*/\1/p')
rejected=$(printf '%s\n' "$summary" | sed -n 's/.*checker_rejected=\([0-9]*\).*/\1/p')

# The scratch outdir is deleted on exit (EXIT trap above), so a ctest log is
# the only place a failure's detail survives -- print every relevant
# seed's saved files IN FULL before falling through to the final `exit 1`,
# never just their now-ephemeral paths.
if [ "${gen_failed:-0}" -ne 0 ]; then
    echo "fuzz_smoke: $gen_failed seed(s) had tools/fuzz/gen.velo ITSELF" \
        "fail to run -- generator rot. Detail:" >&2
    grep "GENERATOR ITSELF FAILED" "$log" | while IFS= read -r line; do
        gseed=$(printf '%s\n' "$line" | sed -n 's/^seed=\([0-9]*\).*/\1/p')
        echo "fuzz_smoke: --- seed $gseed gen.log ---" >&2
        cat "$outdir/run/seed_${gseed}.gen.log" >&2 2>/dev/null || true
        echo "fuzz_smoke: --- end seed $gseed ---" >&2
    done
    exit 1
fi
if [ "${generated:-0}" -ne "$seed_count" ]; then
    echo "fuzz_smoke: expected $seed_count generated programs, got" \
        "${generated:-0} -- tools/fuzz.sh did not account for every" \
        "requested seed (see $log above)" >&2
    exit 1
fi
if [ "${rejected:-0}" -ne 0 ]; then
    echo "fuzz_smoke: $rejected generated program(s) were REJECTED by the" \
        "checker -- generator rot (tools/fuzz/gen.velo must produce only" \
        "well-typed programs). Detail:" >&2
    grep "CHECKER REJECTED" "$log" | while IFS= read -r line; do
        cseed=$(printf '%s\n' "$line" | sed -n 's/^seed=\([0-9]*\).*/\1/p')
        echo "fuzz_smoke: --- seed $cseed (generated program) ---" >&2
        cat "$outdir/run/seed_${cseed}.velo" >&2 2>/dev/null || true
        echo "fuzz_smoke: --- seed $cseed emit.err ---" >&2
        cat "$outdir/run/seed_${cseed}.emit.err" >&2 2>/dev/null || true
        echo "fuzz_smoke: --- end seed $cseed ---" >&2
    done
    exit 1
fi

# 4. THE CHECKER-SOUNDNESS ORACLE (gitea #745): --flow's programs built to be
# REFUSED are drawn only when no other knob family is on (a refused program
# never reaches parity), so they get their own short run. It must generate
# cleanly, refuse nothing legal, refuse AT LEAST ONE illegal program with its
# expected diagnostic (else the oracle never ran), and its class-7/8
# findings go through the same unlisted-finding check below.
flow_log="$outdir/flow.log"
sh "$here/fuzz.sh" -n 6 -s 5004 -o "$outdir/flow" --velo "$velo" \
    --flow all >"$flow_log" 2>&1 || true
cat "$flow_log"
flow_summary=$(grep "^fuzz: requested=" "$flow_log" || true)
flow_gen=$(printf '%s\n' "$flow_summary" | sed -n 's/.*generated=\([0-9]*\).*/\1/p')
flow_rej=$(printf '%s\n' "$flow_summary" | sed -n 's/.*checker_rejected=\([0-9]*\).*/\1/p')
flow_exp=$(printf '%s\n' "$flow_summary" | sed -n 's/.*expected_rejected=\([0-9]*\).*/\1/p')
if [ "${flow_gen:-0}" -ne 6 ] || [ "${flow_rej:-1}" -ne 0 ] ||
    [ "${flow_exp:-0}" -lt 1 ]; then
    echo "fuzz_smoke: the --flow run failed (generated=${flow_gen:-?}" \
        "checker_rejected=${flow_rej:-?} expected_rejected=${flow_exp:-?};" \
        "need 6 / 0 / >=1) -- generator rot, or the checker refused a legal" \
        "unit, or no illegal unit was drawn" >&2
    exit 1
fi
mkdir -p "$outdir/run/findings"
cp "$outdir"/flow/findings/* "$outdir/run/findings/" 2>/dev/null || true

# 3. AST-KIND COVERAGE (gitea #372): the generator's walk must be complete
# (walker_ok=1: no variant ast.velo defines that gen.velo's cov_* walk has
# no arm for, no key outside ast.velo's set), and no category may fall
# below its floor in tests/fuzz_coverage_floor.txt.
covline=$(grep "^fuzz-coverage:" "$log" || true)
if [ -z "$covline" ]; then
    echo "fuzz_smoke: tools/fuzz.sh --coverage printed no fuzz-coverage line" >&2
    exit 1
fi
case "$covline" in
*walker_ok=1*) ;;
*)
    echo "fuzz_smoke: the coverage walk is incomplete (see the WALKER GAP /" \
        "UNKNOWN key lines above) -- extend gen.velo's cov_* walk" >&2
    exit 1
    ;;
esac
cov_low=0
while read -r cat want; do
    case "$cat" in
    "" | "#"*) continue ;;
    esac
    case "$want" in
    "" | *[!0-9]*)
        echo "fuzz_smoke: malformed floor line '$cat $want' in $floor" >&2
        exit 2
        ;;
    esac
    got=$(printf '%s\n' "$covline" | tr ' ' '\n' |
        sed -n "s|^$cat=\([0-9]*\)/.*|\1|p")
    if [ -z "$got" ]; then
        echo "fuzz_smoke: coverage category '$cat' (in $floor) is not" \
            "reported by tools/fuzz.sh --coverage" >&2
        cov_low=1
    elif [ "$got" -lt "$want" ]; then
        echo "fuzz_smoke: AST-kind coverage REGRESSED: $cat $got < floor" \
            "$want (tests/fuzz_coverage_floor.txt; see the coverage lines" \
            "above for what is missing)" >&2
        cov_low=1
    fi
done <"$floor"
if [ "$cov_low" -ne 0 ]; then
    exit 1
fi

findings_dir="$outdir/run/findings"
new_found=0
if [ -d "$findings_dir" ]; then
    for velofile in "$findings_dir"/*.velo; do
        [ -e "$velofile" ] || continue
        logfile=${velofile%.velo}.log
        base=$(basename "$velofile")
        matched=0
        while IFS= read -r sig; do
            case "$sig" in
            "" | "#"*) continue ;;
            esac
            if [ -f "$logfile" ] && grep -qF "$sig" "$logfile"; then
                matched=1
                break
            fi
        done <"$known"
        # A class-4 log carries EVERY compile error after tools/parity.sh's
        # `parity: every compile error:` marker. One known
        # signature must not hide a second, new error in the same program:
        # the finding is known only when EACH listed error line matches
        # some signature.
        if [ "$matched" -eq 1 ] && grep -q "^parity: every compile error" "$logfile"; then
            errs="$outdir/errs.txt"
            sed -n '/^parity: every compile error/,$p' "$logfile" |
                grep "error:" >"$errs" || true
            while IFS= read -r eline; do
                hit=0
                while IFS= read -r sig; do
                    case "$sig" in
                    "" | "#"*) continue ;;
                    esac
                    case "$eline" in
                    *"$sig"*)
                        hit=1
                        break
                        ;;
                    esac
                done <"$known"
                if [ "$hit" -eq 0 ]; then
                    echo "fuzz_smoke: $base: compile error matches no" \
                        "signature: $eline" >&2
                    matched=0
                fi
            done <"$errs"
        fi
        if [ "$matched" -eq 1 ]; then
            echo "fuzz_smoke: known finding: $base (matches tests/fuzz_known_findings.txt)"
        else
            echo "fuzz_smoke: NEW, UNLISTED FINDING: $base" >&2
            # The scratch outdir is deleted on exit (EXIT trap below), so a
            # ctest log is the only place this survives -- print both files
            # in full rather than just their now-ephemeral paths.
            echo "fuzz_smoke: --- $base (generated program) ---" >&2
            cat "$velofile" >&2
            echo "fuzz_smoke: --- $(basename "$logfile") (tools/parity.sh or fuzz.sh output) ---" >&2
            cat "$logfile" >&2
            echo "fuzz_smoke: --- end $base ---" >&2
            new_found=1
        fi
    done
fi

if [ "$new_found" -ne 0 ]; then
    echo "fuzz_smoke: at least one finding is not in tests/fuzz_known_findings.txt" \
        "-- add a signature line there once triaged/filed, or fix it" >&2
    exit 1
fi

echo "fuzz_smoke: OK ($summary)"
