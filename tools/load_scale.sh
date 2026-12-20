# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# Shared LOAD-AWARE CLOCK policy -- SOURCE this, do not execute it.
#
#     . "$here/load_scale.sh"
#     file_timeout_s=$(velo_load_scale "$file_timeout_s")
#
# A census-style gate runs every corpus program under one per-file clock. On a
# host running other lanes (load 25-44 on 32 threads) a big emit overruns the
# fixed clock and the gate fails for the box, not for the code. This turns a
# SAFETY bound into a load-aware one:
#
#     scaled = ceil(base x (1 + load1 / nproc)), at most base x CAP
#
# the continuous form of the `int(load1 / nproc) + 1` factor of tests/system/
# systest/retry.py, so load at the core count already doubles the clock. A host
# with load 0 gets the base clock unchanged.
#
# ONLY SAFETY BOUNDS SCALE (a clock that exists to stop a runaway). A
# PERFORMANCE CLAIM must not, or a real regression would hide behind a busy
# box: it is measured in CPU time instead (tools/perf_smoke.sh's ceilings).
#
# AND A SPEED-AWARE ONE: a slow machine (a 2-core Core 2 Duo spent 17-18 s on
# a corpus emit the 10 s base clock was sized for) needs the same safety bound
# stretched by how much slower it is, load aside. velo_speed_ms times a fixed
# CPU-bound awk loop (best of three), the result is cached per host for a week
# (VELO_SPEED_CACHE, default /var/tmp/velo-speed-ms-<uid>-<host>-<awk>; written
# only after a measurement on a quiet host, atomically), and the factor is
# max(1, ms / ref) -- ref is the awk's own time on a reference machine
# (velo_speed_ref_ms: mawk 160 ms; the BSD awk of macOS 330 ms, measured on an
# M6 Mac mini) -- capped at VELO_SPEED_CAP (1-99, default 8). VELO_SPEED_MS
# forces the measurement and VELO_SPEED_REF_MS the reference (the selftest; a
# bad value is an error). A fast machine is never shortened.
#
# CAP = 4 (VELO_LOAD_SCALE_CAP, 1-9) on the load part and 8 on the product of
# load and speed (VELO_SCALE_TOTAL_CAP, 1-99): the scale is bounded so a genuine
# runaway still hits a clock (10 s -> 80 s at most, below every gate's ctest
# TIMEOUT), and "a cage KILL is never a decline" keeps its meaning. VELO_LOAD1 forces the load average (a number),
# for the selftest; unset reads velo_load1 (/proc/loadavg, else sysctl
# vm.loadavg), and a host with neither gets 1x.

# The online CPU count: nproc, else getconf (macOS has no nproc), else 4.
velo_ncpu() {
    nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4
}

# The 1-minute load average, or nothing where neither /proc/loadavg nor
# sysctl's vm.loadavg (`{ 1.82 2.76 3.21 }`) names it.
velo_load1() {
    if [ -r /proc/loadavg ]; then
        awk '{ print $1; exit }' /proc/loadavg 2>/dev/null
    else
        sysctl -n vm.loadavg 2>/dev/null | awk '{ print ($1 == "{") ? $2 : $1; exit }'
    fi
}

# The awk loop's time, in ms, on a machine of the reference speed: one value
# per awk implementation, since they differ by about 2x on the same CPU.
velo_speed_ref_ms() {
    if [ -n "${VELO_SPEED_REF_MS:-}" ]; then
        printf '%s\n' "$VELO_SPEED_REF_MS"
        return 0
    fi
    case $(awk --version 2>/dev/null | head -n 1) in
    "awk version "[0-9]*) echo 330 ;; # BSD awk (the one-true-awk lineage)
    *) echo 160 ;;
    esac
}

# The machine-speed measurement, in ms: best of three runs of a fixed awk loop.
# Prints nothing and returns 1 when the clock cannot be read (the caller then
# uses factor 1). velo_speed_ref_ms is the time it is compared against; the
# cache key names the awk so another implementation is measured on its own.
velo_speed_measure() {
    best=
    for _i in 1 2 3; do
        t0=$(date +%s%N 2>/dev/null)
        awk 'BEGIN { for (i = 0; i < 10000000; i++) s += i * 3 % 7; print s }' \
            >/dev/null 2>&1
        t1=$(date +%s%N 2>/dev/null)
        case $t0 in "" | *[!0-9]*) return 1 ;; esac
        case $t1 in "" | *[!0-9]*) return 1 ;; esac
        ms=$(((t1 - t0) / 1000000))
        if [ -z "$best" ] || [ "$ms" -lt "$best" ]; then best=$ms; fi
    done
    printf '%s\n' "$best"
}

# Is the host quiet enough that a measurement is the machine's speed and not
# the load's (which velo_load_scale already accounts for)? load1 < nproc / 2.
velo_speed_quiet() {
    awk -v n="$(velo_ncpu)" \
        -v load1="${VELO_LOAD1:-$(velo_load1)}" '
        BEGIN {
            if (load1 == "") exit 1
            exit !(load1 + 0 < n / 2)
        }'
}

# The cached or fresh speed measurement in ms (VELO_SPEED_MS forces it, as is,
# for velo_load_scale to validate). A corrupt, stale or future-dated cache is
# ignored and re-measured; the cache is rewritten only after a QUIET
# measurement, atomically.
velo_speed_ms() {
    if [ -n "${VELO_SPEED_MS:-}" ]; then
        printf '%s\n' "$VELO_SPEED_MS"
        return 0
    fi
    awk_id=$(basename "$(command -v awk 2>/dev/null)" 2>/dev/null)
    cache=${VELO_SPEED_CACHE:-/var/tmp/velo-speed-ms-$(id -u 2>/dev/null)-$(uname -n 2>/dev/null)-$awk_id}
    now=$(date +%s 2>/dev/null || echo 0)
    c_ms= c_at=
    if [ -r "$cache" ]; then
        read -r c_ms c_at <"$cache" 2>/dev/null || :
        case $c_ms in "" | *[!0-9]*) c_ms= ;; esac
        case $c_at in "" | *[!0-9]* | ????????????????????*) c_at= ;; esac
        if [ -n "$c_ms" ] && [ -n "$c_at" ] && [ "$now" -ge "$c_at" ] &&
            [ "$((now - c_at))" -lt 604800 ]; then
            printf '%s\n' "$c_ms"
            return 0
        fi
    fi
    m=$(velo_speed_measure) || return 1
    if velo_speed_quiet 2>/dev/null; then
        printf '%s %s\n' "$m" "$now" >"$cache.$$" 2>/dev/null &&
            mv -f "$cache.$$" "$cache" 2>/dev/null || rm -f "$cache.$$" 2>/dev/null
    fi
    printf '%s\n' "$m"
}

velo_load_scale() {
    sp=$(velo_speed_ms 2>/dev/null) || sp=
    # a bad MEASUREMENT degrades to factor 1; a bad KNOB (VELO_SPEED_MS) is
    # refused by the awk below
    if [ -z "${VELO_SPEED_MS:-}" ]; then
        case $sp in *[!0-9]*) sp= ;; esac
    fi
    awk -v base="$1" \
        -v speed_ms="$sp" \
        -v speed_cap="${VELO_SPEED_CAP:-8}" \
        -v total_cap="${VELO_SCALE_TOTAL_CAP:-8}" \
        -v cap="${VELO_LOAD_SCALE_CAP:-4}" \
        -v forced="${VELO_LOAD1:-}" \
        -v ref_ms="$(velo_speed_ref_ms)" \
        -v host_load="$(velo_load1)" \
        -v n="$(velo_ncpu)" '
        BEGIN {
            if (cap !~ /^[1-9]$/ || speed_cap !~ /^[1-9][0-9]?$/ || total_cap !~ /^[1-9][0-9]?$/ ||
                (speed_ms != "" && speed_ms !~ /^[0-9]+$/) || ref_ms !~ /^[1-9][0-9]*$/ ||
                (forced != "" && forced !~ /^[0-9]+(\.[0-9]+)?$/)) {
                print "velo_load_scale: bad VELO_LOAD_SCALE_CAP/VELO_LOAD1/VELO_SPEED_*" \
                    > "/dev/stderr"
                exit 2
            }
            load1 = forced
            if (load1 == "") load1 = host_load + 0
            x = 1 + load1 / n
            if (x > cap) x = cap
            sf = 1
            if (speed_ms != "" && speed_ms + 0 > ref_ms + 0) sf = speed_ms / ref_ms
            if (sf > speed_cap) sf = speed_cap
            t = x * sf
            if (t > total_cap) t = total_cap
            s = base * t
            r = int(s)
            if (r < s) r++
            print r
        }'
}

# velo_load_retry_clock <base_s> <fired_s>: the clock for the ONE re-run of a
# file whose emit the clock killed (decline_census.sh, ast_verify_corpus.sh).
# load1 is a 1-minute average, so a gate that starts while the host's ctest
# ramps up is scaled by a load still low; the retry is scaled by the load at
# that moment, and never shorter than the clock that fired. A second kill
# fails the gate, so a runaway still dies (at most CAP x base).
# VELO_LOAD1_RETRY forces the retry's load (the selftest).
velo_load_retry_clock() {
    _lr_s=$(
        if [ -n "${VELO_LOAD1_RETRY:-}" ]; then
            VELO_LOAD1=$VELO_LOAD1_RETRY
            export VELO_LOAD1
        fi
        velo_load_scale "$1"
    ) || _lr_s=$2
    [ "$_lr_s" -ge "$2" ] 2>/dev/null || _lr_s=$2
    printf '%s\n' "$_lr_s"
}

# The load a retry is scaled by, for its `RETRY <file>: clock, load <x>` line.
velo_load_retry_load() {
    printf '%s\n' "${VELO_LOAD1_RETRY:-${VELO_LOAD1:-$(velo_load1)}}"
}
