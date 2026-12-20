#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/sodium_pynacl.sh -- PyNaCl as the oracle for velo's `sodium` module
# (gitea #2171 S3, docs/sodium-design.md section 9).
#
#   sodium_pynacl.sh <build-dir>
#
# tools/sodium_pynacl.py writes a velo program holding PyNaCl's AEAD,
# secretbox and Ed25519 answers for seeded messages; velo opens and verifies
# them, and seals, secretboxes and signs the same messages itself, on the
# VM and as a native executable (--emit-exe); PyNaCl then opens and
# verifies both runs' output. Nothing is kept.
#
# Knobs: VELO_BIN (default <build-dir>/src/velo), VELO_SODIUM_PYNACL_MEM_KB
# (2097152).
# Exit: 0 PyNaCl agrees with both runs; 1 a disagreement or a failed run;
# 2 usage; 77 skipped (no python3, or no PyNaCl).
set -u

here=$(cd "$(dirname "$0")" && pwd)

if [ $# -ne 1 ]; then
    echo "usage: sodium_pynacl.sh <build-dir>" >&2
    exit 2
fi
build=$(cd "$1" 2>/dev/null && pwd) || {
    echo "sodium_pynacl: no build directory '$1'" >&2
    exit 2
}
velo=${VELO_BIN:-$build/src/velo}
if [ ! -x "$velo" ]; then
    echo "sodium_pynacl: '$velo' is not an executable file" >&2
    exit 2
fi
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
mem_kb=${VELO_SODIUM_PYNACL_MEM_KB:-2097152}

if ! command -v python3 >/dev/null 2>&1; then
    echo "sodium_pynacl: SKIP: no python3 to ask" >&2
    exit 77
fi
if ! python3 -I -c 'import nacl.bindings, nacl.secret, nacl.signing' \
    >/dev/null 2>&1; then
    echo "sodium_pynacl: SKIP: python3 has no PyNaCl" >&2
    exit 77
fi

. "$here/memcap.sh"
velo_memcap_require_kb "$mem_kb" VELO_SODIUM_PYNACL_MEM_KB
velo_memcap_guard_binary "$velo"
. "$here/scratch_root.sh"

mkdir -p "$VELO_SCRATCH" || exit 1
work=$(mktemp -d "$VELO_SCRATCH/sodium_pynacl_XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM

oracle="$here/sodium_pynacl.py"

# step <what> <seconds> <command>: run it caged from $work, its output in
# $work/<what>.out and .err; fail the run on a nonzero exit.
step() {
    rc=0
    velo_memcap_run_capped "$work/rc" "$mem_kb" "$2" "cd '$work' && $3" \
        16384 >"$work/$1.out" 2>"$work/$1.err" || rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "sodium_pynacl: FAIL: $1 exited $rc" \
            "($(velo_memcap_outcome "$rc"))" >&2
        tail -n 20 "$work/$1.err" >&2
        tail -n 5 "$work/$1.out" >&2
        exit 1
    fi
}

step gen 120 "python3 -I '$oracle' gen '$work/prog.velo'"
cat "$work/gen.out"
step vm 300 "'$velo' --quiet '$work/prog.velo'"
step build 600 "'$velo' --emit-exe -o '$work/prog_native' '$work/prog.velo'"
step native 300 "'$work/prog_native'"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 300 \
    "cd '$work' && python3 -I '$oracle' check '$work/vm.out' '$work/native.out'" \
    4096 >"$work/check.log" 2>&1 || rc=$?
sed "s|$work/||g" "$work/check.log"
if [ "$rc" -ne 0 ]; then
    echo "sodium_pynacl: FAIL: PyNaCl disagrees with velo (exit $rc)" >&2
    exit 1
fi
echo "sodium_pynacl: PyNaCl agrees with velo on the VM and natively"
exit 0
