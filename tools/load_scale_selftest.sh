#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/load_scale.sh (gitea #1041), ctest case `load_scale_tooling`.
# A stub emitter that sleeps longer than the base per-file clock is swept by
# tools/count_native.sh: killed on an idle host, passed under a simulated load
# (VELO_LOAD1), still killed when it outruns the CAP; tools/perf_smoke.sh,
# whose ceiling is CPU time, scales only its hang guard the same way.
# A structural row holds every gate that derives a clock from VELO_PERF_FILE_MS
# to the policy. decline_census.sh and ast_verify_corpus.sh re-run a file the
# clock killed once, at a clock re-scaled by the load then (VELO_LOAD1_RETRY):
# a load that rose passes, one that did not still fails. Teeth: force
# velo_load_scale to print its argument and the loaded rows fail; make
# velo_load_retry_clock print the clock that fired and the rose-load retry
# rows fail.
set -u
unset VELO_LOAD_SCALE_CAP VELO_LOAD1 VELO_SPEED_CAP VELO_SPEED_CACHE
# The reference machine's speed: every row but the speed ones is deterministic.
# A prefix assignment before a shell FUNCTION persists in bash 3.2 (macOS
# /bin/sh), so every such call below runs in a subshell.
VELO_SPEED_MS=160
VELO_SPEED_REF_MS=160
export VELO_SPEED_MS VELO_SPEED_REF_MS
self=$(cd "$(dirname "$0")" && pwd)
. "$self/load_scale.sh"
work=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_load_scale_XXXXXX") || exit 2
trap 'rm -rf "$work"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: got '$2' want '$3'" >&2
        fails=$((fails + 1))
    fi
}
n=$(nproc 2>/dev/null || echo 4)

check "idle: base clock" "$(VELO_LOAD1=0 velo_load_scale 10)" 10
check "load at the cores: doubled" "$(VELO_LOAD1=$n velo_load_scale 10)" 20
check "twice the cores: tripled" "$(VELO_LOAD1=$((2 * n)) velo_load_scale 10)" 30
check "load 0: never shrinks" "$(VELO_LOAD1=0 velo_load_scale 10)" 10
check "rounds up" "$(VELO_LOAD1=0.1 velo_load_scale 10)" 11
check "capped at 4x" "$(VELO_LOAD1=$((50 * n)) velo_load_scale 10)" 40
check "cap knob" "$(VELO_LOAD1=$((50 * n)) VELO_LOAD_SCALE_CAP=2 \
    velo_load_scale 10)" 20
(VELO_LOAD1=1.2.3 velo_load_scale 10 >/dev/null 2>&1)
check "bad load refused" "$?" 2

# The speed factor: max(1, ms / 160), capped, multiplied after the load part.
check "twice as slow: doubled" "$(VELO_LOAD1=0 VELO_SPEED_MS=320 \
    velo_load_scale 10)" 20
check "a fast machine is never shortened" "$(VELO_LOAD1=0 VELO_SPEED_MS=40 \
    velo_load_scale 10)" 10
check "speed and load multiply" "$(VELO_LOAD1=$n VELO_SPEED_MS=320 \
    velo_load_scale 10)" 40
check "speed capped at 8x" "$(VELO_LOAD1=0 VELO_SPEED_MS=100000 \
    velo_load_scale 10)" 80
check "load x speed capped at 8x in all" "$(VELO_LOAD1=$((50 * n)) \
    VELO_SPEED_MS=100000 velo_load_scale 10)" 80
check "total cap knob" "$(VELO_LOAD1=$((50 * n)) VELO_SPEED_MS=100000 \
    VELO_SCALE_TOTAL_CAP=5 velo_load_scale 10)" 50
check "speed cap knob" "$(VELO_LOAD1=0 VELO_SPEED_MS=100000 VELO_SPEED_CAP=3 \
    velo_load_scale 10)" 30
(VELO_LOAD1=0 VELO_SPEED_MS=fast velo_load_scale 10 >/dev/null 2>&1)
check "bad speed refused" "$?" 2
(VELO_LOAD1=0 VELO_SPEED_REF_MS=0 velo_load_scale 10 >/dev/null 2>&1)
check "bad reference refused" "$?" 2

# The reference is the awk's own: BSD awk answers --version with its date.
mkdir "$work/bsdawk" "$work/otherawk"
printf '#!/bin/sh\n[ "$1" = --version ] && { echo "awk version 20200816"; exit 0; }\nexec %s "$@"\n' \
    "$(command -v awk)" >"$work/bsdawk/awk"
printf '#!/bin/sh\n[ "$1" = --version ] && { echo "GNU Awk 5.3.2"; exit 0; }\nexec %s "$@"\n' \
    "$(command -v awk)" >"$work/otherawk/awk"
chmod +x "$work/bsdawk/awk" "$work/otherawk/awk"
check "BSD awk: its own reference" "$(unset VELO_SPEED_REF_MS; \
    PATH=$work/bsdawk:$PATH velo_speed_ref_ms)" 330
check "BSD awk at its reference: unscaled" "$(unset VELO_SPEED_REF_MS; \
    PATH=$work/bsdawk:$PATH VELO_LOAD1=0 VELO_SPEED_MS=330 \
    velo_load_scale 10)" 10
check "another awk: mawk's reference" "$(unset VELO_SPEED_REF_MS; \
    PATH=$work/otherawk:$PATH velo_speed_ref_ms)" 160
# A fresh cache entry is read; an unreadable clock means factor 1.
printf '320 %s\n' "$(date +%s)" >"$work/speed"
# The re-measured factor is the host's, which load can stretch past 2x, so a
# trusted cache is made unmistakable instead: 99000 ms is a factor of at least
# 99 under any reference awk, 990 with the caps at 99, which no live
# measurement reaches.
remeasure() { # <cache file>: the scaled clock, the caps out of the way
    (unset VELO_SPEED_MS VELO_SPEED_REF_MS
    VELO_LOAD1=0 VELO_SPEED_CAP=99 VELO_SCALE_TOTAL_CAP=99 \
        VELO_SPEED_CACHE=$1 velo_load_scale 10)
}
printf '1.5 %s\n' "$(date +%s)" >"$work/corrupt1"
got=$(remeasure "$work/corrupt1")
check "a corrupt cache (dot) is ignored and re-measured" \
    "$([ "${got:-x}" -ge 10 ] 2>/dev/null && [ "$got" -lt 990 ] && echo ok)" ok
printf '99000 1.5\n' >"$work/corrupt2"
got=$(remeasure "$work/corrupt2")
check "a corrupt cache stamp is ignored and re-measured" \
    "$([ "${got:-x}" -ge 10 ] 2>/dev/null && [ "$got" -lt 990 ] && echo ok)" ok
printf '99000 99999999999\n' >"$work/future"
got=$(remeasure "$work/future")
check "a future-dated cache is not trusted" \
    "$([ "${got:-x}" -ge 10 ] 2>/dev/null && [ "$got" -lt 990 ] && echo ok)" ok
printf '99000 %s\n' "$(date +%s)" >"$work/fresh"
check "a fresh cache at 99000 ms is trusted: the bound above has teeth" \
    "$(remeasure "$work/fresh")" 990
mkdir "$work/nodate"
printf '#!/bin/sh\necho 12N\n' >"$work/nodate/date"
chmod +x "$work/nodate/date"
check "an unreadable clock means factor 1" "$(unset VELO_SPEED_MS; \
    PATH=$work/nodate:$PATH VELO_LOAD1=0 VELO_SPEED_CACHE=$work/none \
    velo_load_scale 10)" 10
check "cached measurement used" "$(unset VELO_SPEED_MS; VELO_LOAD1=0 \
    VELO_SPEED_CACHE=$work/speed velo_load_scale 10)" 20
printf '320 1\n' >"$work/stale"
(unset VELO_SPEED_MS; VELO_LOAD1=0 VELO_SPEED_CACHE=$work/stale \
    velo_load_scale 10 >/dev/null)
read -r _ms stamp <"$work/stale"
check "a stale cache is re-measured and rewritten" \
    "$([ "${stamp:-1}" -gt 1000000000 ] && echo fresh)" fresh

mkdir "$work/corpus"
printf 'task main() -> int:\n    return 0\n' >"$work/corpus/p.velo"
# decline_census.sh reads the report a native emit writes: the stub writes one.
cat >"$work/velo" <<'STUB'
#!/bin/sh
sleep "${STUB_SLEEP:-3}"
for a in "$@"; do
    case $a in --decline-report=*) : >"${a#*=}" ;; esac
done
exit 0
STUB
chmod +x "$work/velo"
# Base clock 2 s (count_native: 6 x 333 ms, its floor off); the stub takes 3 s.
sweep() { # <gate> <extra args...>: env VELO_LOAD1 etc. come from the caller
    gate=$1
    shift
    (cd "$work" && VELO_EMIT_FLOOR_S=0 \
        VELO_PERF_FILE_MS=$([ "$gate" = count_native.sh ] && echo 333 ||
            echo 1000) sh "$self/$gate" "$@") \
        >"$work/out" 2>&1
}
(VELO_LOAD1=0 sweep count_native.sh "$work/velo" "$work/corpus")
check "idle: a 3 s emit under a 2 s clock is killed" "$?" 1
check "idle: reported as EMITTER KILLED" \
    "$(grep -c 'EMITTER KILLED' "$work/out")" 1
# The default clock has real headroom: x6 the ceiling, 30 s at least:
# a 333 ms ceiling is a 2 s base, so only the floor lets a 3 s emit pass.
(cd "$work" && VELO_LOAD1=0 VELO_PERF_FILE_MS=333 sh "$self/count_native.sh" \
    "$work/velo" "$work/corpus" >"$work/out" 2>&1)
check "idle: a 3 s emit passes the default clock" "$?" 0
(VELO_LOAD1=$((3 * n)) sweep count_native.sh "$work/velo" "$work/corpus")
check "loaded: the same emit passes" "$?" 0
(STUB_SLEEP=6 VELO_LOAD1=$((50 * n)) VELO_LOAD_SCALE_CAP=2 \
    sweep count_native.sh "$work/velo" "$work/corpus")
check "loaded: a runaway past the cap is still killed" "$?" 1
# perf_smoke's ceiling is CPU time and never scales (pinned by
# tools/perf_smoke_selftest.sh, ctest perf_smoke_tooling); its wall clock is
# a hang guard and scales like the census clocks.
(VELO_LOAD1=$((2 * n)) sweep perf_smoke.sh "$work/velo" "$work/corpus")
check "loaded: perf_smoke's hang guard scales, a 3 s wait passes" "$?" 0
(STUB_SLEEP=6 VELO_LOAD1=$((50 * n)) VELO_LOAD_SCALE_CAP=2 \
    sweep perf_smoke.sh "$work/velo" "$work/corpus")
check "loaded: perf_smoke still kills a hang past the cap" "$?" 1
check "loaded: reported as EMITTER KILLED" \
    "$(grep -c 'EMITTER KILLED' "$work/out")" 1

# One retry after a clock kill, re-scaled by the load at that moment: the
# census gates start as a ctest ramps up, while load1 still reads low.
check "retry: scaled by the load now" \
    "$(VELO_LOAD1=0 VELO_LOAD1_RETRY=$((3 * n)) velo_load_retry_clock 2 2)" 8
check "retry: never shorter than the clock that fired" \
    "$(VELO_LOAD1=0 VELO_LOAD1_RETRY=0 velo_load_retry_clock 2 6)" 6
mkdir -p "$work/root/tests/lang_cases" "$work/root/examples"
cp "$work/corpus/p.velo" "$work/root/examples/p.velo"
for g in decline_census.sh ast_verify_corpus.sh; do
    (VELO_LOAD1=0 VELO_LOAD1_RETRY=$((3 * n)) \
        sweep "$g" "$work/velo" "$work/root")
    check "$g: a clock kill under a load that rose passes on its retry" "$?" 0
    check "$g: the retry says so" \
        "$(grep -c '^RETRY examples/p.velo: clock, load ' "$work/out")" 1
    (VELO_LOAD1=0 VELO_LOAD1_RETRY=0 sweep "$g" "$work/velo" "$work/root")
    check "$g: a second clock kill still fails" "$?" 1
    check "$g: reported as EMITTER KILLED after one retry" \
        "$(grep -c 'EMITTER KILLED' "$work/out"):$(grep -c '^RETRY ' "$work/out")" 1:1
done

# Every gate reading the perf knob scales its clock (either spelling).
for g in "$self"/*.sh; do
    b=${g##*/}
    case $b in *_selftest.sh) continue ;; esac
    grep -q 'VELO_PERF_FILE_MS' "$g" || continue
    check "$b: velo_load_scale use" \
        "$(grep -c -e '^file_timeout_s=\$(velo_load_scale' \
            -e '^clock_scale=\$(velo_load_scale' "$g")" 1
done

# gawk reserves `load` (a fatal "gawk builtin" as a variable name), so no awk
# program in tools/ may bind it; and where gawk is installed the quiet check
# runs under it (a shim named awk), so a gawk-only failure shows here.
check "no awk -v load= in tools/" \
    "$(grep -l -e '-v load=' "$self"/*.sh 2>/dev/null | grep -v '_selftest.sh' \
        | wc -l | tr -d ' ')" 0
if command -v gawk >/dev/null 2>&1; then
    mkdir "$work/gawk"
    printf '#!/bin/sh\nexec %s "$@"\n' "$(command -v gawk)" >"$work/gawk/awk"
    chmod +x "$work/gawk/awk"
    (PATH=$work/gawk:$PATH VELO_LOAD1=0 velo_speed_quiet)
    check "gawk: an idle host is quiet" "$?" 0
    (PATH=$work/gawk:$PATH VELO_LOAD1=999 velo_speed_quiet)
    check "gawk: a loaded host is not quiet" "$?" 1
else
    echo "load_scale_selftest: gawk not installed, gawk rows skipped"
fi

[ "$fails" -eq 0 ] || exit 1
echo "load_scale_selftest: all rows passed"
