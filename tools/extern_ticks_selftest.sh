#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Selftest for tools/extern_ticks.sh (scheduler-scale S8): each arm the
# tool promises is exercised against a real velo binary — the suggestion
# arm, the NO-CALL floor arm (exit 4 — the arm that would have caught the
# binding-bias Blocker: a call-less expression must measure ~0, never get
# a suggested number), the long-running redirect (exit 3), the
# broken-expression fatal (exit 1, the program's own error shown), the
# expression-injection guard (a `$` in the expression must reach the
# program verbatim, never be shell-expanded), and the usage fatals (exit
# 2 WITH the usage text — dash's division-by-zero abort also exits 2, so
# the code alone is a guard that cannot fail; review-measured). Runs in
# its own mktemp sandbox; every arm but the suggestion one uses tiny
# iteration/rep counts — this certifies the ARMS, not the numbers (a
# timing ASSERTION would be the flaky-gate class the perf tools
# deliberately avoid). Skips 77 without a built velo, 77 on a non-GNU
# date (the perf_smoke posture), and 77 when the suggestion arm's redirect
# is the box's own late sleep (every other arm passed).
#
# FLAKE HISTORY (2026-09-04): the suggestion arm's own assertion was
# already structural (it checks for the "suggested: ticks=" SHAPE, never
# a number) — the fragility lived one layer down, in extern_ticks.sh's
# own pairwise-median-vs-spread floor decision, fed a signal sized (per
# its own comment) "for ctest -j2 + tidy" and nothing heavier. Under
# real contention a SINGLE badly-scheduled rep balloons the spread
# (max-min across only 3 reps) past the median delta regardless of how
# many reps you take, so raising REPS alone does not fix it — the fix
# has to widen the MARGIN between the injected signal and that noise.
# Loosening the assertion to also accept the floor exit (4) was rejected:
# that is the outcome this arm exists to distinguish from a working
# suggestion path, so accepting it would gut the arm's teeth rather than
# de-flake it. Measured instead of guessed (K=100,R=3 vs K=2000,R=5,
# this box, 64-process mixed CPU-spin + fork/exec-churn load — 32 `yes`
# spinners + 32 tight fork/exec loops on a 32-thread box, i.e. 2x
# oversubscription): the old shape reproduced the floor-exit flake (1/20
# failing runs); the new shape measured a pairwise delta ~52x its own
# worst-case spread under the same load (1.14 s vs a 22 ms spread) and
# 0/20 failing. Runtime cost is real (~6 s for this arm alone) but well
# inside the case's 600 s ctest timeout.

set -eu

self=$(cd "$(dirname "$0")" && pwd)
# Every program run below is command-substituted through the bounded
# capture (gitea #656): a runaway fails its arm by name, never grows this shell.
# shellcheck disable=SC1091
. "$self/memcap.sh"

# The tool under test with VELO_BIN pointed at this velo, through that capture
# (stdout and stderr merged, the `2>&1` every arm reads).
tool_out()
{
    velo_memcap_capture --merge env VELO_BIN="$velo" "$tool" "$@"
}
tool=$self/extern_ticks.sh
velo=${VELO_BIN:-$self/../build/src/velo}
[ -x "$velo" ] || { echo "extern_ticks_selftest: no velo at $velo" >&2
                    exit 77; }
case "$(date +%s%N)" in
*[!0-9]*|'')
    echo "extern_ticks_selftest: non-GNU date (no +%N) — skipping" >&2
    exit 77
    ;;
esac

dir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_extern_ticks_XXXXXX")
trap 'rm -rf "$dir"' EXIT INT TERM
fails=0

fail()
{
    echo "extern_ticks_selftest: FAIL: $1" >&2
    fails=$((fails + 1))
}

cat > "$dir/m.velo" <<'EOF'
"""Selftest module: one constant-time extern."""

@extern[header="<math.h>", name="sin", lib="m"]
task csin(x: float) -> float
EOF

# 1. The suggestion arm: a call yields `suggested: ticks=`. The call is
#    usleep(500) — 500 us/call, DELIBERATELY heavy: this arm certifies
#    the suggestion PATH, and its signal must dominate any plausible
#    contention by construction (the ladder runs this beside ctest -j2 +
#    tidy; sin at K=200000 was measured NEGATIVE-delta under that load —
#    the tool's honest floor, but a flaky arm). 500 us is 2x under the
#    1 ms complex-redirect threshold, so the suggestion path — not the
#    redirect — is what runs. K=2000, R=5 (raised from K=100, R=3 —
#    FLAKE HISTORY above) makes the total probe delta ~1 s against
#    ms-scale pairwise noise: MEASURED at ~52x the pairwise deltas' own
#    worst-case spread under a 64-process mixed CPU/churn load on a
#    32-thread box, where the old shape flaked (1/20). Raising REPS
#    alone would not have done this — the floor's spread is a max-min
#    over the reps, so one bad rep still dominates it at any rep count;
#    the fix is the wider margin between signal and noise, not a
#    steadier average.
#
#    The arm needs the box to deliver usleep(500) well under the 1 ms
#    redirect. A box whose sleeps overshoot (4 ms per call measured on a
#    Mac whose timer wakeups ran late) makes the redirect (exit 3) the
#    tool's RIGHT answer, so the arm then SKIPS (77, once every other arm
#    passed) when the box's own usleep(500), measured just before and after
#    the probe, costs 0.9 ms or more (within 10% of the redirect). Any other
#    outcome, or a redirect while the box sleeps under 0.9 ms, still fails.
cat > "$dir/mid.velo" <<'MID'
"""Selftest module: a mid-cost extern (0.5 ms — under the redirect)."""

@extern[header="<unistd.h>", name="usleep", lib="c"]
task midnap(us: i32) -> i32
MID
sleep_cost_ns()
{
    perl -MTime::HiRes=usleep,time -e '$t = time; usleep(500) for 1 .. 200;
        printf "%d\n", (time - $t) / 200 * 1e9' 2>/dev/null || :
}
# True when either calibration says usleep(500) took 0.9 ms or more.
sleep_overshoots()
{
    for ns in "$@"; do
        case $ns in
        '' | *[!0-9]*) continue ;;
        esac
        [ "$ns" -ge 900000 ] && return 0
    done
    return 1
}
skipped=
cost_before=$(sleep_cost_ns)
rc=0
out=$(tool_out -k 2000 -r 5 "$dir/mid.velo" 'mid.midnap(500)') || rc=$?
cost_after=$(sleep_cost_ns)
if [ "$rc" -eq 0 ]; then
    case "$out" in
    *"suggested: ticks="*) : ;;
    *) fail "no ticks suggestion in: $out" ;;
    esac
elif [ "$rc" -eq 3 ] && sleep_overshoots "$cost_before" "$cost_after"; then
    skipped="usleep(500) costs ${cost_before:-?}/${cost_after:-?} ns on this"
    skipped="$skipped box (before/after the probe), within 10% of the 1 ms"
    skipped="$skipped redirect"
else
    costs="${cost_before:-?}/${cost_after:-?} ns before/after"
    fail "suggestion arm exited $rc (usleep(500) measured $costs): $out"
fi

# 2. The NO-CALL floor: an expression with no extern call measures ~0
#    against the binding-matched baseline and must exit 4, never print a
#    suggestion. R=9 (the tool's own default REPS, raised from 3 — a
#    SECOND flake found while validating the fix above, 2026-09-04): at
#    R=3 this arm false-suggested on an otherwise IDLE box (3/60 —
#    measured, and reproduced identically with the probe expression
#    changed to the literal `0.0`, ruling out any VM-level asymmetry
#    between the two literals — so this is pure process-launch wall-
#    clock noise around a true delta of ~0, not a signal to amplify:
#    raising K here would only scale up that same noise, not a real
#    cost). With only 3 reps, the median (the tool's own reported
#    `delta`) can exceed the full min..max SPREAD of those same 3 reps
#    whenever one of them is a low/negative outlier — an outlier the
#    floor test itself is supposed to absorb. R=9 measured 0/60 idle and
#    0/30 under the same 64-process load as arm 1's fix, at negligible
#    extra cost (well under 0.2 s for this arm).
rc=0
out=$(tool_out -k 20000 -r 9 "$dir/m.velo" \
          '0.5') || rc=$?
[ "$rc" -eq 4 ] || fail "no-call floor arm exit $rc, want 4"
case "$out" in
*"below the measurement floor"*) : ;;
*) fail "no-call floor arm did not name the floor: $out" ;;
esac
case "$out" in
*"suggested: ticks="*) fail "no-call floor arm still suggested ticks" ;;
*) : ;;
esac

# 3. The long-running redirect: a >1 ms call exits 3 and names
#    runtime="complex" instead of printing a ticks value.
cat > "$dir/slow.velo" <<'EOF'
"""Selftest module: a blocking extern."""

@extern[header="<unistd.h>", name="usleep", lib="c"]
task nap(us: i32) -> i32
EOF
rc=0
out=$(tool_out -k 1 -r 1 "$dir/slow.velo" \
          'slow.nap(1500000)') || rc=$?
[ "$rc" -eq 3 ] || fail "long-running arm exit $rc, want 3"
case "$out" in
*'runtime="complex"'*) : ;;
*) fail "long-running arm did not name runtime=\"complex\": $out" ;;
esac
case "$out" in
*"suggested: ticks="*) fail "long-running arm still suggested ticks" ;;
*) : ;;
esac

# 4. A broken call expression is FATAL (1) and shows the program's error —
#    never reported as a timing.
rc=0
out=$(tool_out -k 10 -r 1 "$dir/m.velo" \
          'm.nosuch(1)') || rc=$?
[ "$rc" -eq 1 ] || fail "broken-expr arm exit $rc, want 1"
case "$out" in
*"probe run failed"*) : ;;
*) fail "broken-expr arm did not say why: $out" ;;
esac

# 5. Injection guard: a `$` inside the expression reaches the PROGRAM
#    verbatim (review: the unquoted heredoc expanded it, so the report
#    named one expression while the program measured another — and a
#    backtick RAN a command). A literal "$HOME" is not a velo name, so
#    the probe must fail naming it — proof the shell never expanded it.
rc=0
out=$(velo_memcap_capture --merge env HOME=/zzz VELO_BIN="$velo" \
          "$tool" -k 10 -r 1 "$dir/m.velo" 'm.csin($HOME)') || rc=$?
[ "$rc" -eq 1 ] || fail "injection arm exit $rc, want 1 (probe error)"
case "$out" in
*zzz*) fail "injection arm: the shell expanded \$HOME" ;;
*) : ;;
esac

# 6. Usage errors exit 2 AND say usage (the code alone is not a guard:
#    dash's division-by-zero abort is also 2).
rc=0
out=$(tool_out "$dir/m.velo") || rc=$?
[ "$rc" -eq 2 ] || fail "usage arm exit $rc, want 2"
case "$out" in
*"usage:"*) : ;;
*) fail "usage arm printed no usage text: $out" ;;
esac
rc=0
out=$(tool_out -k 0 "$dir/m.velo" 'm.csin(0.5)') || rc=$?
[ "$rc" -eq 2 ] || fail "k=0 arm exit $rc, want 2"
case "$out" in
*"usage:"*) : ;;
*) fail "k=0 arm printed no usage text: $out" ;;
esac

# The bounded capture every arm above reads through (gitea #656): a velo
# program printing ~2.4 MB against VELO_HARNESS_OUT_MB=1 comes back as exit
# 125 and a NAMED runaway, its output never read into this shell.
cat >"$dir/loud.velo" <<'LOUD'
"""Prints about 2.4 MB, then returns."""

task main() -> int:
    """Print 40000 lines of 60 characters."""
    for i in range(40000):
        print("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx")
    return 0
LOUD
rc=0
out=$(VELO_HARNESS_OUT_MB=1 &&
    export VELO_HARNESS_OUT_MB &&
    velo_memcap_capture --merge "$velo" --quiet "$dir/loud.velo") || rc=$?
[ "$rc" -eq 125 ] || fail "runaway arm exit $rc, want 125"
case "$out" in
*"OUTPUT RUNAWAY"*) : ;;
*) fail "runaway arm did not name OUTPUT RUNAWAY: $(printf '%.200s' "$out")" ;;
esac

if [ "$fails" -ne 0 ]; then
    echo "extern_ticks_selftest: $fails failure(s)" >&2
    exit 1
fi
if [ -n "$skipped" ]; then
    echo "extern_ticks_selftest: SKIP the suggestion arm: $skipped;" \
        "every other arm ok" >&2
    exit 77
fi
echo "extern_ticks_selftest: all arms ok"
