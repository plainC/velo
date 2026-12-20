#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE METAL GATE (gitea #1429), tools/cuda_gate.sh's twin:
# examples/metal_hello.velo and the compile-error row, on BOTH backends,
# against ABSOLUTE expected text.
#
# Usage: tools/metal_gate.sh <velo-binary>
#
# Both programs run through tools/parity.sh (VM vs emitted C, each caged,
# output bounded; the native link takes `-framework Metal -framework
# Foundation` from `velo --link-libs`), and on top of the agreement this gate
# requires the exact lines of tests/system/scripts/metal_gate.expected: parity
# cannot catch a GPU bug both backends share -- the kernel runs on the same
# device either way -- so the VALUES are the teeth. Lifetime: parity-asan on
# the emitted C where build-asan/ exists, and `leaks --atExit` on both
# programs built natively (the shim is Objective-C, outside ASan's reach).
#
# Exit 77 (ctest SKIP_RETURN_CODE): not macOS (the shim is the no-device stub
# there; lang_example_metal_hello_no_gpu pins its skip), or the programs' own
# probe found no Metal device (both backends exit 77). GPU memory is outside
# every cage: the programs allocate 12 MB of shared buffers and free them, and
# ctest's RESOURCE_LOCK `gpu` keeps this gate from running beside another GPU
# user.
set -eu

velo=$1
root=$(cd "$(dirname "$0")/.." && pwd)

if [ "$(uname -s)" != "Darwin" ]; then
    echo "metal_gate: SKIP (not macOS: Metal is Apple's)"
    exit 77
fi
[ -x "$velo" ] || {
    echo "metal_gate: no velo binary at $velo" >&2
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
    examples/metal_hello.velo tests/system/scripts/metal_compile_error.velo)
rc=$?
set -e
printf '%s\n' "$out"
if [ "$rc" -ne 0 ]; then
    echo "metal_gate: FAIL (tools/parity.sh exited $rc)"
    exit 1
fi
case $out in
*"metal_hello: PARITY ok"*"rc=77)"*)
    echo "metal_gate: SKIP (no Metal device: both backends exited 77)"
    exit 77
    ;;
esac

fail=0
need() {
    case $out in
    *"$1"*) ;;
    *)
        echo "metal_gate: FAIL (missing: $1)"
        fail=1
        ;;
    esac
}
# PARITY ok is also the native-lowering pin of the module: a DECLINE is
# parity.sh exit 3, a FAIL here.
need "metal_hello: PARITY ok"
need "metal_compile_error: PARITY ok"
n=0
while IFS= read -r line; do
    case $line in
    '#'* | '') ;;
    *)
        n=$((n + 1))
        need "$line"
        ;;
    esac
done <"$root/tests/system/scripts/metal_gate.expected"
[ "$n" -gt 0 ] || {
    echo "metal_gate: FAIL (no expected lines)"
    exit 1
}
[ "$fail" -eq 0 ] || exit 1

# THE HOST-SIDE LIFETIME LEG, where build-asan/ exists: the emitted C under
# ASan on the GPU path (the shim's structs and strings are host memory).
if [ -d "$root/build-asan" ]; then
    brc=0
    env VELO_ASAN_BUILD="$root/build-asan" \
        sh "$root/tools/build_stamp.sh" check asan || brc=$?
    if [ "$brc" -ne 0 ] && [ "$brc" -ne 77 ]; then
        echo "metal_gate: FAIL (the ASan leg: build-asan is not this tree's)"
        exit 1
    fi
    set +e
    aout=$(velo_memcap_capture --merge env VELO_BIN="$velo" \
        VELO_ASAN_BUILD="$root/build-asan" tools/parity-asan.sh \
        examples/metal_hello.velo tests/system/scripts/metal_compile_error.velo)
    arc=$?
    set -e
    printf '%s\n' "$aout"
    case $aout in
    *"parity-asan: 2/2 clean"*) ;;
    *)
        echo "metal_gate: FAIL (the ASan leg: parity-asan exited $arc)"
        exit 1
        ;;
    esac
    case $aout in
    *"c[0] = 0, c[1] = 3"*) ;;
    *)
        echo "metal_gate: FAIL (the ASan leg did not reach the GPU)"
        exit 1
        ;;
    esac
else
    echo "metal_gate: (no build-asan/: the ASan lifetime leg skipped)"
fi

# THE LEAK LEG: Apple's ASan has no LeakSanitizer and the shim (metal.m) is
# Objective-C, which build-asan does not instrument, so the shim's
# retain/release balance and its malloc'd structs are held by the system's
# `leaks --atExit` on each program built natively (--emit-exe): it must report
# "0 leaks". Dropping metal_hello's `close_device` defer reads 18 leaks there.
command -v leaks >/dev/null 2>&1 || {
    echo "metal_gate: FAIL (no /usr/bin/leaks on this Mac)"
    exit 1
}
lk=$(mktemp -d "${TMPDIR:-/var/tmp}/metal_gate_XXXXXX")
trap 'rm -rf "$lk"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
for prog in examples/metal_hello.velo \
    tests/system/scripts/metal_compile_error.velo; do
    bin=$lk/$(basename "$prog" .velo)
    emit="\"$velo\" --emit-exe -o \"$bin\" \"$root/$prog\""
    if ! velo_memcap_run_capped "$lk/.rc" 2097152 120 \
        "cd \"$lk\" && $emit >\"$lk/emit.out\" 2>&1"; then
        cat "$lk/emit.out"
        echo "metal_gate: FAIL (--emit-exe: $prog)"
        exit 1
    fi
    lrc=0
    velo_memcap_run_capped "$lk/.rc" 2097152 60 \
        "cd \"$lk\" && leaks --atExit -- \"$bin\" >\"$lk/leaks.out\" 2>&1" ||
        lrc=$?
    if [ "$lrc" -ne 0 ] || ! grep -q ": 0 leaks for 0 total leaked bytes" \
        "$lk/leaks.out"; then
        head -c 65536 "$lk/leaks.out"
        echo "metal_gate: FAIL (leaks exited $lrc: $prog)"
        exit 1
    fi
    # A program that never reached the GPU leaks nothing either: require its
    # own output (leaks passes the target's stdout through).
    case $prog in
    *metal_hello*) reached="c[0] = 0, c[1] = 3" ;;
    *) reached="code 3 (MetalSource.VELO)" ;;
    esac
    grep -qF "$reached" "$lk/leaks.out" || {
        head -c 65536 "$lk/leaks.out"
        echo "metal_gate: FAIL (the leak leg did not reach the GPU: $prog)"
        exit 1
    }
    echo "metal_gate: leaks clean: $prog"
done
echo "metal_gate: OK (both programs agree on both backends, exact values)"
