#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE OPENCL GATE (gitea #1698): examples/opencl_hello.velo and the build-log
# row, on BOTH backends and on EVERY OpenCL device this environment shows,
# against ABSOLUTE expected lines (tests/system/scripts/opencl_gate.expected).
#
# Usage: tools/opencl_gate.sh <velo-binary> <have-opencl 0|1>
#
# Both programs run through tools/parity.sh (VM vs emitted C, each caged,
# output bounded) once per device: device 0 first, whose output says how many
# there are ("device 0 of K: ..."), then 1 .. K-1, each through the programs'
# first argument (VELO_PARITY_ARGS). Parity cannot catch a GPU bug both
# backends share, so the VALUES are the teeth, on every device. The devices
# are whatever the ICD loader shows: a Mesa rusticl device appears only when
# the caller sets RUSTICL_ENABLE (`RUSTICL_ENABLE=radeonsi sh
# tools/opencl_gate.sh ...` adds an AMD iGPU); the ctest default sets nothing.
#
# Exit 77 (ctest SKIP_RETURN_CODE): CMake found no OpenCL (have-opencl 0), or
# the programs' own probe found no platform or device (both backends exit 77).
# Device memory is outside every cage: the programs allocate 12 MB and free
# it, and ctest's RESOURCE_LOCK `gpu` keeps this gate from running beside
# another GPU user.
set -eu

velo=$1
have_opencl=$2
root=$(cd "$(dirname "$0")/.." && pwd)

if [ "$have_opencl" != "1" ]; then
    echo "opencl_gate: SKIP (CMake found no OpenCL: libOpenCL + <CL/cl.h>)"
    exit 77
fi
[ -x "$velo" ] || {
    echo "opencl_gate: no velo binary at $velo" >&2
    exit 2
}
# Absolute: parity.sh runs the VM side from another directory.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo"

cd "$root"
progs="examples/opencl_hello.velo
    tests/system/scripts/opencl_compile_error.velo
    tests/system/scripts/opencl_refcounts.velo"

fail=0
need() {
    case $2 in
    *"$1"*) ;;
    *)
        echo "opencl_gate: FAIL (device $3, missing: $1)"
        fail=1
        ;;
    esac
}

# One device: all three programs through parity.sh, then every expected line.
# Leaves the output in $out.
one_device() {
    set +e
    # VELO_SCALE_TOTAL_CAP=3: parity.sh's load-scaled clock stays at most
    # 180 s a side, so a hang ends inside the ctest TIMEOUT and is named.
    # shellcheck disable=SC2086 # $progs is a word list
    out=$(velo_memcap_capture --merge env VELO_BIN="$velo" \
        VELO_SCALE_TOTAL_CAP=3 VELO_PARITY_ARGS="$1" tools/parity.sh $progs)
    rc=$?
    set -e
    printf '%s\n' "$out"
    if [ "$rc" -ne 0 ]; then
        echo "opencl_gate: FAIL (device $1: tools/parity.sh exited $rc)"
        exit 1
    fi
    case $out in
    *"opencl_hello: PARITY ok"*"rc=77)"*)
        if [ "$1" = 0 ]; then
            echo "opencl_gate: SKIP (no OpenCL device: both backends exited 77)"
            exit 77
        fi
        echo "opencl_gate: FAIL (device $1 vanished: rc 77)"
        exit 1
        ;;
    esac
    # PARITY ok is also the native-lowering pin: a DECLINE is parity.sh
    # exit 3, a FAIL above.
    need "opencl_hello: PARITY ok" "$out" "$1"
    need "opencl_compile_error: PARITY ok" "$out" "$1"
    # A missed clRelease* fails here (reference counts), not in the ASan leg
    # below, whose suppressions hide every libOpenCL stack.
    need "opencl_refcounts: PARITY ok" "$out" "$1"
    n=0
    while IFS= read -r line; do
        case $line in
        '#'* | '') ;;
        *)
            n=$((n + 1))
            need "$line" "$out" "$1"
            ;;
        esac
    done <"$root/tests/system/scripts/opencl_gate.expected"
    [ "$n" -gt 0 ] || {
        echo "opencl_gate: FAIL (no expected lines)"
        exit 1
    }
}

one_device 0
count=$(printf '%s\n' "$out" | sed -n 's/^.*device 0 of \([0-9][0-9]*\): .*$/\1/p' |
    head -n 1)
[ -n "$count" ] && [ "$count" -ge 1 ] || {
    echo "opencl_gate: FAIL (opencl_hello did not say how many devices)"
    exit 1
}
d=1
while [ "$d" -lt "$count" ]; do
    one_device "$d"
    d=$((d + 1))
done
[ "$fail" -eq 0 ] || exit 1
echo "opencl_gate: $count device(s) exact on both backends"

# THE HOST-SIDE LIFETIME LEG, where build-asan/ exists: the emitted C and the
# VM under ASan + LSan on device 0 -- the argument blocks, the source list and
# the build log are host memory the run owns. `protect_shadow_gap=0`, as in
# tools/cuda_gate.sh: NVIDIA's ICD maps into ASan's shadow gap.
if [ -d "$root/build-asan" ]; then
    # A driver's own leaks (tests/system/scripts/opencl_lsan.supp) are not
    # velo's; each suppression that fired is named in the output.
    LSAN_OPTIONS=suppressions=$root/tests/system/scripts/opencl_lsan.supp
    export LSAN_OPTIONS
    brc=0
    env VELO_ASAN_BUILD="$root/build-asan" \
        sh "$root/tools/build_stamp.sh" check asan || brc=$?
    if [ "$brc" -ne 0 ] && [ "$brc" -ne 77 ]; then
        echo "opencl_gate: FAIL (the ASan leg: build-asan is not this tree's)"
        exit 1
    fi
    set +e
    # shellcheck disable=SC2086 # $progs is a word list
    aout=$(velo_memcap_capture --merge env VELO_BIN="$velo" \
        VELO_ASAN_BUILD="$root/build-asan" \
        ASAN_OPTIONS=protect_shadow_gap=0 tools/parity-asan.sh $progs)
    arc=$?
    set -e
    printf '%s\n' "$aout"
    case $aout in
    *"parity-asan: 3/3 clean"*) ;;
    *)
        echo "opencl_gate: FAIL (the ASan leg: parity-asan exited $arc)"
        exit 1
        ;;
    esac
    # parity-asan prints a result's first line: opencl_hello's opened device.
    case $aout in
    *"opencl_hello: ASan clean, PARITY ok (result 'device 0 of "*) ;;
    *)
        echo "opencl_gate: FAIL (the ASan leg did not reach the device)"
        exit 1
        ;;
    esac
    # The VM closes every `@extern` library at teardown, and the ocl-icd
    # loader leaks its platform list across its own unload (88 bytes from an
    # "<unknown module>", the same in a five-line C dlopen/clGetPlatformIDs/
    # dlclose probe): the ICD loader is preloaded so it stays mapped and its
    # memory reachable, as it is for the emitted C above.
    for prog in $progs; do
        set +e
        vout=$(velo_memcap_capture --merge env LD_PRELOAD=libOpenCL.so.1 \
            ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=1:verify_asan_link_order=0 \
            timeout 300 systemd-run --user --scope -p MemoryMax=8G \
            -p MemorySwapMax=0 -p OOMPolicy=continue --quiet -- \
            "$root/build-asan/src/velo" --quiet "$prog")
        vrc=$?
        set -e
        case $vout in
        *"Sanitizer"*)
            printf '%s\n' "$vout"
            echo "opencl_gate: FAIL (ASan VM: $prog)"
            exit 1
            ;;
        esac
        if [ "$vrc" -ne 0 ]; then
            printf '%s\n' "$vout"
            echo "opencl_gate: FAIL (ASan VM exited $vrc: $prog)"
            exit 1
        fi
        echo "opencl_gate: ASan VM clean: $prog"
    done
else
    echo "opencl_gate: (no build-asan/: the ASan lifetime leg skipped)"
fi
echo "opencl_gate: OK (all three programs agree on both backends, exact values)"
