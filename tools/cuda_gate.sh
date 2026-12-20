#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CUDA GATE (gitea #426): examples/cuda_hello.velo and the NVRTC
# compile-error row, on BOTH backends, against ABSOLUTE expected text; then
# cuda_hello again with the driver's PTX JIT disabled (the cubin leg).
#
# Usage: tools/cuda_gate.sh <velo-binary> <have-cuda 0|1>
#
# Both programs run through tools/parity.sh (VM vs emitted C, each caged,
# output bounded), and on top of the agreement this gate requires the exact
# lines of tests/system/scripts/cuda_gate.expected: parity cannot catch a GPU bug both backends share -- the
# kernel runs on the same device either way -- so the VALUES are the teeth.
#
# Exit 77 (ctest SKIP_RETURN_CODE): CMake found no CUDA (have-cuda 0, the
# configure-time skip of DEC-CUDA-6), or the program's own run-time probe
# answered "no usable GPU" (both backends exit 77). GPU memory is outside every
# cage: the programs allocate 12 MB and free it, and ctest's RESOURCE_LOCK
# `gpu` keeps this gate from running beside another GPU user.
set -eu

velo=$1
have_cuda=$2
root=$(cd "$(dirname "$0")/.." && pwd)

if [ "$have_cuda" != "1" ]; then
    echo "cuda_gate: SKIP (CMake found no CUDA: libcuda + libnvrtc + headers)"
    exit 77
fi
[ -x "$velo" ] || {
    echo "cuda_gate: no velo binary at $velo" >&2
    exit 2
}
# Absolute: parity.sh runs the VM side from another directory.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo"

cd "$root"
set +e
# VELO_SCALE_TOTAL_CAP=3: parity.sh's load-scaled clock stays at most 180 s a
# side, so two programs' hangs end inside the ctest TIMEOUT and are named.
out=$(velo_memcap_capture --merge env VELO_BIN="$velo" VELO_SCALE_TOTAL_CAP=3 \
    tools/parity.sh \
    examples/cuda_hello.velo tests/system/scripts/cuda_compile_error.velo)
rc=$?
set -e
printf '%s\n' "$out"
if [ "$rc" -ne 0 ]; then
    echo "cuda_gate: FAIL (tools/parity.sh exited $rc)"
    exit 1
fi
case $out in
*"cuda_hello: PARITY ok"*"rc=77)"*)
    echo "cuda_gate: SKIP (no usable GPU: both backends exited 77)"
    exit 77
    ;;
esac

fail=0
need() {
    case $out in
    *"$1"*) ;;
    *)
        echo "cuda_gate: FAIL (missing: $1)"
        fail=1
        ;;
    esac
}
# PARITY ok is also the native-lowering pin of `cuda.launch` / `download`'s
# `None ! CudaError` result (gitea #785): a DECLINE is parity.sh exit 3, a
# FAIL here.
need "cuda_hello: PARITY ok"
need "cuda_compile_error: PARITY ok"
# The value lines: one copy, shared with the Windows gate.
n=0
while IFS= read -r line; do
    case $line in
    '#'* | '') ;;
    *)
        n=$((n + 1))
        need "$line"
        ;;
    esac
done <"$root/tests/system/scripts/cuda_gate.expected"
[ "$n" -gt 0 ] || {
    echo "cuda_gate: FAIL (no expected lines)"
    exit 1
}
[ "$fail" -eq 0 ] || exit 1

# THE CUBIN LEG (gitea #1477): `compile` must load MACHINE CODE for the
# device, never PTX the driver has to JIT -- a toolkit newer than the driver
# writes PTX the driver refuses (222). With the JIT and its cache off, every
# PTX load fails (223, CUDA_ERROR_JIT_COMPILATION_DISABLED) and only a cubin
# for the device's real architecture loads: both backends must still compute
# the exact values.
set +e
jout=$(velo_memcap_capture --merge env VELO_BIN="$velo" CUDA_CACHE_DISABLE=1 \
    CUDA_DISABLE_PTX_JIT=1 tools/parity.sh examples/cuda_hello.velo)
jrc=$?
set -e
printf '%s\n' "$jout"
case $jout in
*"cuda_hello: PARITY ok"*"checked 1048576 elements on the GPU: 0 wrong"*) ;;
*)
    echo "cuda_gate: FAIL (the cubin leg: no PTX JIT; parity.sh exited $jrc)"
    exit 1
    ;;
esac

# THE HOST-SIDE LIFETIME LEG, where build-asan/ exists: the emitted C under
# ASan + LSan on the GPU path. `protect_shadow_gap=0` is what lets libcuda
# initialise under ASan at all (it maps into the shadow gap; without it
# cuInit fails and both programs skip 77, which proves nothing) -- so this
# leg sets it, and the codegen_parity_asan glob, which does not, sees the
# clean skip instead.
if [ -d "$root/build-asan" ]; then
    # build-asan's own velo is run below: refuse one built from another tree
    # (parity-asan.sh asks the same for the emitted-C leg).
    brc=0
    env VELO_ASAN_BUILD="$root/build-asan" \
        sh "$root/tools/build_stamp.sh" check asan || brc=$?
    if [ "$brc" -ne 0 ] && [ "$brc" -ne 77 ]; then
        echo "cuda_gate: FAIL (the ASan leg: build-asan is not this tree's)"
        exit 1
    fi
    set +e
    aout=$(velo_memcap_capture --merge env VELO_BIN="$velo" \
        VELO_ASAN_BUILD="$root/build-asan" \
        ASAN_OPTIONS=protect_shadow_gap=0 tools/parity-asan.sh \
        examples/cuda_hello.velo tests/system/scripts/cuda_compile_error.velo)
    arc=$?
    set -e
    printf '%s\n' "$aout"
    case $aout in
    *"parity-asan: 2/2 clean"*) ;;
    *)
        echo "cuda_gate: FAIL (the ASan leg: parity-asan exited $arc)"
        exit 1
        ;;
    esac
    case $aout in
    *"c[0] = 0, c[1] = 3"*) ;;
    *)
        echo "cuda_gate: FAIL (the ASan leg did not reach the GPU)"
        exit 1
        ;;
    esac
    # ...and the VM side under ASan + LSan (build-asan/'s own velo): the
    # module's NVRTC program, argument blocks and the helper cells are host
    # memory the VM run owns. A leak report is a FAIL (review: the
    # "nothing leaked" claim had no gate; dropping compile's defer leaks 488
    # bytes here).
    for prog in examples/cuda_hello.velo \
        tests/system/scripts/cuda_compile_error.velo; do
        set +e
        vout=$(velo_memcap_capture --merge env \
            ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=1 \
            timeout 300 systemd-run --user --scope -p MemoryMax=8G \
            -p MemorySwapMax=0 -p OOMPolicy=continue --quiet -- \
            "$root/build-asan/src/velo" --quiet "$prog")
        vrc=$?
        set -e
        case $vout in
        *"Sanitizer"*)
            printf '%s\n' "$vout"
            echo "cuda_gate: FAIL (ASan VM: $prog)"
            exit 1
            ;;
        esac
        if [ "$vrc" -ne 0 ]; then
            printf '%s\n' "$vout"
            echo "cuda_gate: FAIL (ASan VM exited $vrc: $prog)"
            exit 1
        fi
        echo "cuda_gate: ASan VM clean: $prog"
    done
else
    echo "cuda_gate: (no build-asan/: the ASan lifetime leg skipped)"
fi

# THE DEVICE-SIDE LIFETIME LEG, where the toolkit's compute-sanitizer exists:
# device memory and modules are what no host sanitizer sees, so the VM runs
# both programs under `--leak-check full` and must report zero errors (a
# deliberately unfreed `cuda.alloc(1000)` reads "Leaked 4,000 bytes" there).
csan=$(command -v compute-sanitizer 2>/dev/null ||
    { [ -x /usr/local/cuda/bin/compute-sanitizer ] &&
        echo /usr/local/cuda/bin/compute-sanitizer; } || true)
if [ -n "$csan" ]; then
    for prog in examples/cuda_hello.velo \
        tests/system/scripts/cuda_compile_error.velo; do
        set +e
        cout=$(velo_memcap_capture --merge timeout 600 systemd-run --user \
            --scope -p MemoryMax=4G -p MemorySwapMax=0 -p OOMPolicy=continue \
            --quiet -- "$csan" --leak-check full "$velo" --quiet "$prog")
        set -e
        case $cout in
        *"ERROR SUMMARY: 0 errors"*) ;;
        *)
            printf '%s\n' "$cout"
            echo "cuda_gate: FAIL (compute-sanitizer: $prog)"
            exit 1
            ;;
        esac
        case $cout in
        *"Leaked"*)
            printf '%s\n' "$cout"
            echo "cuda_gate: FAIL (device leak: $prog)"
            exit 1
            ;;
        esac
        echo "cuda_gate: compute-sanitizer clean: $prog"
    done
else
    echo "cuda_gate: (no compute-sanitizer: the device lifetime leg skipped)"
fi
echo "cuda_gate: OK (both programs agree on both backends, exact values)"
