#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# extern_ticks.sh — measure an @extern's per-call cost through the VM and
# suggest a `ticks=` value (scheduler-scale S8).
#
#     tools/extern_ticks.sh [-k iters] [-r reps] <module.velo> '<call expr>'
#
# <module.velo> is a MAIN-LESS module declaring the extern (plus whatever
# the call expression needs); '<call expr>' is the call as a probe would
# write it, module prefix included: `tools/extern_ticks.sh m.velo
# 'm.sin(0.5)'`. Only the NAMED file is copied, so a module with local
# imports of its own will not resolve — and a file that shadows an
# EMBEDDED stdlib module (math, datetime, …) measures the embedded one:
# the loader does not let a local file shadow the stdlib (verified).
#
# The tool generates a K-iteration probe binding the expression and a
# baseline running the SAME loop with the SAME binding shape (`v = 0.0`)
# — the binding is loop overhead and must cancel: without it the delta
# is call + one store, which over-reported sin by ~2.5x on a Debug VM
# (review-measured; on Release the bias is ~5 ns, but the fix is owed
# either way). Times R runs of each from the shell and reports
#
#     per-call = median(probe_i - baseline_i) / K
#
# PAIRWISE, then median: probe and baseline runs alternate, so each
# pair shares the box's load conditions of that moment and the
# difference cancels drift — difference-of-medians was measured
# UNPAIRED to produce a NEGATIVE delta under a concurrent ctest (the
# ladder runs the selftest beside -j2 + tidy; run spread 107 ms swamped
# a 17 ms signal). Median, not mean — the recorded contended-box rule.
# The spread (min..max of the pairwise deltas, clamped at 0) is printed
# with the suggestion so a noisy measurement is visible instead of
# laundered into one number.
#
# MEASURE AGAINST A RELEASE VM. The same call measures ~3x higher on the
# default Debug build (review: sin 221 ns Debug vs 81 ns Release before
# the binding fix; 91 vs 74 after) — a ticks= value is a claim about
# what a USER experiences, and users run Release. The report prints the
# binary it measured so a Debug-derived number cannot pass as anonymous.
#
# A tool, NOT a gate: `ticks=` is the author's declared cost bound for a
# ~CONSTANT-TIME extern (docs/lang/README.md); this makes the claim
# measured instead of guessed. Convention: one tick ~= one nanosecond of
# median per-call cost on the measuring box. The probes run `--quiet`
# through the VM (the ticks contract describes the VM/inline call, not
# the codegen'd one) and need no dedicated schedulers.
#
# GNU coreutils required (date +%s%N) — probed at start; on a non-GNU
# UNIX this exits 2 rather than aborting mid-arithmetic (the perf_smoke
# posture).
#
# Exit codes (a caller reacts differently to each, the parity.sh rule):
#   0  suggestion printed
#   1  a probe RUN failed (the program's own stderr is shown)
#   2  usage / environment (bad flags, missing file, no binary, no git
#      worktree, non-GNU date)
#   3  the call is LONG-RUNNING (>= 1 ms): declare runtime="complex",
#      not ticks=
#   4  below the measurement floor (the pairwise-median delta <= 0,
#      under 1 ns/call, or smaller than the pairwise deltas' own
#      spread): raise -k, or the call is genuinely too cheap to
#      distinguish from the loop

set -eu

ITERS=200000
REPS=9

usage()
{
    echo "usage: tools/extern_ticks.sh [-k iters] [-r reps]" \
         "<module.velo> '<call expr>'" >&2
    exit 2
}

while getopts k:r: opt; do
    case "$opt" in
    k) ITERS="$OPTARG" ;;
    r) REPS="$OPTARG" ;;
    *) usage ;;
    esac
done
shift $((OPTIND - 1))
[ $# -eq 2 ] || usage
MODULE=$1
EXPR=$2
[ -f "$MODULE" ] || { echo "extern_ticks: no such file: $MODULE" >&2; exit 2; }
case "$ITERS" in *[!0-9]*|'') usage ;; esac
case "$REPS" in *[!0-9]*|'') usage ;; esac
[ "$ITERS" -gt 0 ] && [ "$REPS" -gt 0 ] || usage

if ! root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel 2>/dev/null)
then
    echo "extern_ticks: not inside a git worktree" >&2
    exit 2
fi
velo=${VELO_BIN:-$root/build/src/velo}
[ -x "$velo" ] || { echo "extern_ticks: no velo binary at $velo" >&2; exit 2; }

case "$(date +%s%N)" in
*[!0-9]*|'')
    echo "extern_ticks: this 'date' lacks +%N (GNU coreutils required)" >&2
    exit 2
    ;;
esac

stem=$(basename "$MODULE" .velo)

# Small text files — a probe dir is fine on any tmp (the scratch-root rule
# is about REPO COPIES and build dirs).
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT INT TERM
cp "$MODULE" "$dir/$stem.velo"

# QUOTED heredocs + printf-injected variable lines: an unquoted delimiter
# shell-expanded `$`/backticks INSIDE the call expression, so the report
# header named one expression while the program measured another (and a
# backtick RAN a command) — review-reproduced. The probe binds the
# expression; the baseline binds a literal in the same shape so the
# store cancels in the subtraction. The generated names are _ticks_-
# prefixed so a user module named probe.velo is not clobbered.
{
    cat <<'EOF'
"""extern_ticks probe (generated — timing loop around the call)."""

EOF
    printf 'import %s\n\n' "$stem"
    cat <<'EOF'
task main() -> int:
    """Bind the measured call ITERS times."""
    i: int = 0
EOF
    printf '    while i < %s:\n' "$ITERS"
    printf '        v = %s\n' "$EXPR"
    cat <<'EOF'
        i = i + 1
    return 0
EOF
} > "$dir/_ticks_probe.velo"

{
    cat <<'EOF'
"""extern_ticks baseline (generated — the same loop and binding, no
call)."""

EOF
    printf 'import %s\n\n' "$stem"
    cat <<'EOF'
task main() -> int:
    """Spin the same loop with the same binding shape."""
    i: int = 0
EOF
    printf '    while i < %s:\n' "$ITERS"
    cat <<'EOF'
        v = 0.0
        i = i + 1
    return 0
EOF
} > "$dir/_ticks_baseline.velo"

now_ns()
{
    date +%s%N
}

# One timed run; prints wall ns. A probe failure is FATAL with the
# program's own stderr shown — a broken call expression must not be
# reported as a timing.
run_ns()
{
    _f=$1
    _t0=$(now_ns)
    if ! "$velo" --quiet "$dir/$_f" > /dev/null 2> "$dir/err"; then
        echo "extern_ticks: probe run failed:" >&2
        sed 's/^/    /' "$dir/err" >&2
        exit 1
    fi
    _t1=$(now_ns)
    echo $((_t1 - _t0))
}

median_of()
{
    # stdin: one integer per line. Median = middle of the sorted list
    # (upper middle for an even count — conservative for a cost bound).
    sort -n | awk '{ a[NR] = $1 } END { print a[int(NR / 2) + 1] }'
}

deltas=$dir/deltas
i=0
while [ "$i" -lt "$REPS" ]; do
    _p=$(run_ns _ticks_probe.velo)
    _b=$(run_ns _ticks_baseline.velo)
    echo $((_p - _b)) >> "$deltas"
    i=$((i + 1))
done

delta=$(median_of < "$deltas")
d_min=$(sort -n "$deltas" | head -1)
d_max=$(sort -n "$deltas" | tail -1)
d_spread=$((d_max - d_min))

per_call=0
if [ "$delta" -gt 0 ]; then
    per_call=$((delta / ITERS))
fi
spread_lo=$((d_min / ITERS))
if [ "$spread_lo" -lt 0 ]; then
    spread_lo=0
fi
spread_hi=$((d_max / ITERS))
if [ "$spread_hi" -lt 0 ]; then
    spread_hi=0
fi

echo "extern_ticks: $EXPR over $ITERS iterations x $REPS runs"
echo "  binary          $velo"
echo "  pairwise delta  ${delta} ns (pairs ${d_min}..${d_max})"
echo "  per-call        ${per_call} ns (spread ${spread_lo}..${spread_hi})"

if [ "$per_call" -ge 1000000 ]; then
    echo "  this call measures over 1 ms — that is a LONG-RUNNING extern:" \
         "declare runtime=\"complex\" instead of ticks= (the checker" \
         "refuses the combination for the same reason)"
    exit 3
fi
if [ "$per_call" -lt 1 ] || [ "$delta" -le "$d_spread" ]; then
    # The loop noise swallowed the call: the pairwise delta is zero,
    # sub-ns, or smaller than the pairwise deltas' own spread —
    # reporting a number would be a suggestion indistinguishable from
    # noise (review: `suggested: ticks=1` printed beside `per-call 0`,
    # and a per_call of 1 leaked through a plain <1 floor on a later
    # run). A genuinely ~1 ns call on a noisy box lands here too, which
    # is the honest answer: the tool cannot distinguish it from the
    # loop.
    echo "  below the measurement floor at K=${ITERS} (delta ${delta} ns" \
         "vs pairwise spread ${d_spread} ns) — raise -k, or the call is" \
         "too cheap to distinguish from the loop"
    exit 4
fi
echo "  suggested: ticks=${per_call} (measure against a RELEASE VM before" \
     "declaring)"
