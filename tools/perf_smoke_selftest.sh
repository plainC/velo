#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/perf_smoke.sh's SLOW ROWS and its VELO_PERF_SCALE
# (ctest `perf_smoke_tooling`):
# a fake velo that burns 0.9 s of CPU per emit, under a 400 ms ordinary
# ceiling. It burns CPU, never sleeps: the gate times CPU, so a sleeping fake
# would pass every ceiling, and a CPU target holds whatever the box's load.
# A program with a slow row passes and the same program under another name
# fails with FILE OVER CEILING, so a row cannot be dropped or widened to all;
# a row's own file over ITS ceiling fails too, so a row is not an exemption.
# Needs GNU-style date/timeout, like perf_smoke.sh itself.
set -u
# The rows pin ceilings at scale 1; neither a box's VELO_PERF_SCALE
# (tools/remote_boxes.tsv) nor this platform's row of tools/box_clocks.tsv
# (1.5 on a Mac) may reach them, so the factor is set to 1 (an arm's own
# VELO_PERF_SCALE= still wins).
VELO_PERF_SCALE=1
export VELO_PERF_SCALE

self=$(cd "$(dirname "$0")" && pwd)
smoke=$self/perf_smoke.sh
fails=0
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_perf_smoke_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM

check() {
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

cat >"$sandbox/velo" <<'FAKE'
#!/bin/sh
# Spins until its own user+sys (`times`' first line) reaches FAKE_CPU_MS.
# FAKE_SLEEP_S first waits that long without CPU, as a queued emit does.
[ -n "${FAKE_SLEEP_S:-}" ] && sleep "$FAKE_SLEEP_S"
want=${FAKE_CPU_MS:-900}
tf=$0.times.$$
while :; do
    i=0
    while [ "$i" -lt 20000 ]; do
        i=$((i + 1))
    done
    times >"$tf"
    got=$(awk 'NR == 1 {
        ms = 0
        for (i = 1; i <= 2; i++) {
            f = $i; sub(/s$/, "", f); split(f, p, "m")
            ms += p[1] * 60000 + p[2] * 1000
        }
        printf "%d\n", ms
    }' "$tf")
    [ "$got" -ge "$want" ] && break
done
rm -f "$tf"
exit 0
FAKE
chmod +x "$sandbox/velo"

mkprog() { # mkprog <dir> <name>
    mkdir -p "$1"
    printf '"""x"""\n\ntask main() -> int:\n    """x"""\n    return 0\n' >"$1/$2"
}

# The hang guard is pinned at 4x (load 3x nproc, a fast host), so neither a
# quiet nor a busy host decides a row.
run() {
    VELO_LOAD1=$((3 * $(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN))) \
        VELO_SPEED_MS=1 VELO_PERF_FILE_MS=400 VELO_PERF_TOTAL_MS=60000 \
        sh "$smoke" "$sandbox/velo" "$@" 2>&1
}

for row in landq_selftest loopboard loopboard_selftest; do
    mkprog "$sandbox/r-$row/apps-velo" "$row.velo"
    out=$(run "$sandbox/r-$row/apps-velo")
    check "$row has its slow row" $? 0
    case $out in
    *"emitted 1 programs"*) printf 'ok   %s was swept\n' "$row" ;;
    *)
        printf 'FAIL %s was not swept: %s\n' "$row" "$out" >&2
        fails=$((fails + 1))
        ;;
    esac
done
# Every case keeps 1.5x between its burn and the ceiling it must pass under,
# and between the burn and the ceiling it must fail over, so a box that inflates
# CPU time (load, SMT, frequency scaling) cannot flip one.
# A row's file over its OWN ceiling (loopboard: 16000 ms) still fails: a 24000
# ms burn is 1.5x over it.
out=$(FAKE_CPU_MS=24000 run "$sandbox/r-loopboard/apps-velo")
check "a row's file over its own ceiling fails" $? 1
case $out in
*"(ceiling 16000 ms)"*) printf 'ok   it names the row ceiling\n' ;;
*)
    printf 'FAIL no row ceiling in: %s\n' "$out" >&2
    fails=$((fails + 1))
    ;;
esac
# ...and a box's VELO_PERF_SCALE lifts a row's own ceiling too (48000 ms at
# 3, twice the burn; the burn still fails at scale 1).
out=$(VELO_PERF_SCALE=3 FAKE_CPU_MS=24000 run "$sandbox/r-loopboard/apps-velo")
check "VELO_PERF_SCALE lifts a slow row's own ceiling" $? 0
mkprog "$sandbox/other" ordinary.velo
out=$(run "$sandbox/other")
check "an ordinary program over the ceiling fails" $? 1
case $out in
*"FILE OVER CEILING"*) printf 'ok   it says FILE OVER CEILING\n' ;;
*)
    printf 'FAIL no FILE OVER CEILING in: %s\n' "$out" >&2
    fails=$((fails + 1))
    ;;
esac
# Waiting is not cost: 1.5 s of wall time with 50 ms of CPU, under the 400 ms
# ceiling, passes (a busy box queues an emit; the gate must not fail for it).
out=$(FAKE_SLEEP_S=1.5 FAKE_CPU_MS=50 run "$sandbox/other")
check "wall time spent waiting is not counted" $? 0
# VELO_PERF_SCALE multiplies the CPU ceilings (a slower box): 900 ms passes
# under 400 ms x4 (1600 ms, 1.78x) and fails, naming the scaled ceiling, under
# 400 ms x1.5 (600 ms, the burn 1.5x over it).
out=$(VELO_PERF_SCALE=4 run "$sandbox/other")
check "VELO_PERF_SCALE=4 lifts the ceiling over the emit" $? 0
out=$(VELO_PERF_SCALE=1.5 run "$sandbox/other")
check "VELO_PERF_SCALE=1.5 still fails a 900 ms emit" $? 1
case $out in
*"(ceiling 600 ms)"*) printf 'ok   it names the scaled ceiling\n' ;;
*)
    printf 'FAIL no scaled ceiling in: %s\n' "$out" >&2
    fails=$((fails + 1))
    ;;
esac
# A scale below 1 or not a decimal is refused, never read as 1.
out=$(VELO_PERF_SCALE=0.5 run "$sandbox/other")
check "VELO_PERF_SCALE below 1 is refused" $? 2
out=$(VELO_PERF_SCALE=10.001 run "$sandbox/other")
check "VELO_PERF_SCALE above 10 is refused" $? 2
out=$(VELO_PERF_SCALE=1.2345 run "$sandbox/other")
check "VELO_PERF_SCALE with 4 places is refused" $? 2
mkprog "$sandbox/other2" landq_selftest.velo
out=$(run "$sandbox/other2")
check "a row is keyed by the apps-velo path, not the name alone" $? 1

if [ "$fails" -ne 0 ]; then
    echo "perf_smoke_tooling: $fails failed" >&2
    exit 1
fi
echo "perf_smoke_tooling: ok"
