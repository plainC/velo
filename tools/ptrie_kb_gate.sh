#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/ptrie_kb_gate.sh -- the ptrie K-bucket study build, built and tested
# (gitea #1102; docs/ptrie/README.md "K-bucket leaves").
#
#   ptrie_kb_gate.sh <plain|asan> [K [build-dir]]   (K defaults to 8)
#
# `-DVELO_PTRIE_KB=K` compiles the bucket layout in; it is off by default, so
# no other rung builds it and it could rot unseen. This configures a build
# dir of its own inside the given build dir (default <root>/build; kept
# between runs, so a nightly rebuild is incremental, and removed with its
# checkout), builds the ptrie and
# qsbr unit tests and runs `ctest -R '^test_(ptrie|qsbr)'` in it.
#   plain  Debug, no sanitizer.
#   asan   Debug with the CLAUDE.md build-asan flags (-fsanitize=address).
# Memory: the ctest run goes through tools/memcap.sh (cgroup MemoryMax 8 GiB,
# clock outside; `asan` needs the cgroup, an instrumented binary may not sit
# under `ulimit -v`). The build is -j4, never alongside the ctest.
# A nightly-set case (ctest ptrie_kb8, ptrie_kb8_asan), never a lane rung.
# Exit: the ctest status; 77 without a cgroup scope for `asan` or without
# cmake; 2 usage.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
mode=${1:-}
k=${2:-8}
base=${3:-$root/build}
case $mode in plain | asan) ;; *) echo "usage: $0 <plain|asan> [K] [build-dir]" >&2; exit 2 ;; esac
case $k in '' | *[!0-9]* | 0 | 1) echo "ptrie_kb_gate: K must be 2..64" >&2; exit 2 ;; esac
[ "$k" -le 64 ] || { echo "ptrie_kb_gate: K must be 2..64" >&2; exit 2; }
command -v cmake >/dev/null 2>&1 || { echo "ptrie_kb_gate: SKIP -- no cmake"; exit 77; }
. "$here/memcap.sh"
. "$here/scratch_root.sh"
# The children link velo_lib but nothing that reserves address space (no
# CBLAS), so the cgroup cage and the `ulimit` fallback are both legal.
velo_memcap_guard_none
if [ "$mode" = asan ] && ! velo_memcap_have_cage; then
    echo "ptrie_kb_gate: SKIP -- no cage for an ASan binary"
    exit 77
fi
bdir=$base/ptrie_kb${k}_${mode}
mkdir -p "$base" || exit 2

set -- -DVELO_PTRIE_KB="$k" -DCMAKE_BUILD_TYPE=Debug
if [ "$mode" = asan ]; then
    set -- "$@" -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
        -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
fi
cmake -S "$root" -B "$bdir" "$@" >"$bdir.configure.log" 2>&1 || {
    echo "ptrie_kb_gate: configure failed (log: $bdir.configure.log)" >&2
    tail -20 "$bdir.configure.log" >&2
    exit 1
}
select='^test_(ptrie|qsbr)'
names=$(ctest --test-dir "$bdir" -N -R "$select" |
    sed -n 's/^ *Test *#[0-9]*: //p' | tr '\n' ' ')
[ -n "$names" ] || { echo "ptrie_kb_gate: no ptrie tests matched" >&2; exit 1; }
# shellcheck disable=SC2086
cmake --build "$bdir" -j4 --target $names >"$bdir.build.log" 2>&1 || {
    echo "ptrie_kb_gate: build failed (log: $bdir.build.log)" >&2
    tail -30 "$bdir.build.log" >&2
    exit 1
}
# test_ptrie_heap is the node heap's chunking, independent of the leaf layout,
# and takes ~170 s under ASan against its 120 s ctest TIMEOUT (it times out
# with K=0 too): excluded from the instrumented run only.
excl='^$'
[ "$mode" = asan ] && excl='^test_ptrie_heap$'
rcdir=$(mktemp -d "$VELO_SCRATCH/ptrie_kb_rc_XXXXXX") || exit 2
trap 'rm -rf "$rcdir"' EXIT
trap 'rm -rf "$rcdir"; exit 130' INT
trap 'rm -rf "$rcdir"; exit 143' TERM
rc=0
velo_memcap_run_capped "$rcdir/rc" $((8 * 1024 * 1024)) 1800 \
    "ctest --test-dir '$bdir' -R '$select' -E '$excl' -j2 --output-on-failure" || rc=$?
if [ "$rc" -ge 128 ] || [ "$rc" -eq 124 ]; then
    echo "ptrie_kb_gate: the ctest run was killed (exit $rc):" \
        "$(velo_memcap_cause "$rc" 1800 $((8 * 1024 * 1024)))" >&2
fi
exit "$rc"
