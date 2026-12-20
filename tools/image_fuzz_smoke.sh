#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/image_fuzz_smoke.sh -- the ctest case `image_fuzz_smoke` (gitea #1653,
# docs/image-design.md section 7, IM4; the AI bundle cases: gitea #67,
# docs/ai-container-design.md section 5, AIC4): hostile PNGs through the
# `image` module on both backends. tests/system/scripts/image_fuzz.velo builds
# them from valid ones with a seeded generator (truncations, bit flips with
# and without the chunk CRC fixed, IHDR extremes, an IDAT bomb, a text-chunk
# flood, a zTXt bomb, trailing bytes), decodes each under the module's bounds
# and runs the ops and an encode round trip on what decodes. For each seed it
# fails on:
#
#   1. a disagreement, a crash, a hang or a memory-cap kill on either side
#      (tools/parity.sh: VM against the emitted C, each caged at 2 GiB);
#   2. the same under AddressSanitizer and UndefinedBehaviorSanitizer
#      (tools/parity-asan.sh, tools/parity-ubsan.sh) when build-asan /
#      build-ubsan is present and fresh; a missing one (exit 77 from those
#      tools) or a stale one (exit 2 with their REFUSED stamp line) is
#      SKIPPED with a note, never failed; any other exit fails;
#   3. a decoded image whose encode round trip differs (a `False` case
#      line) or whose ops fail (` then err `): parity cannot see a wrong
#      answer both backends share;
#   4. GENERATOR ROT: the run not ending in `fuzz done`, or the seeds
#      together missing an outcome the generator exists to reach (the
#      floor below: a truncation's err_truncated, the IDAT bomb's
#      err_memory, the text flood's and the zTXt bomb's err_metadata, an
#      IHDR extreme's error, a CRC-fixed flip decoding, failing in the
#      decoder and failing in the text inflater; for the AI bundles, a
#      valid one decoding, a truncation, a layer flood past max_layers,
#      a nested IDAT bomb, a duplicate name and a nested layer each
#      refused, and a CRC-fixed flip decoding and failing in the text
#      inflater).
#
#   image_fuzz_smoke.sh <build-dir> <repo-root>
#
# VELO_IMAGE_FUZZ_SEEDS (default "1 2 3") picks the seeds; each runs the
# script's CASES. Exit 77 (skip) without a memory cage.
set -eu

[ $# -eq 2 ] || {
    echo "image_fuzz_smoke: usage: image_fuzz_smoke.sh <build-dir>" \
        "<repo-root>" >&2
    exit 2
}
build=$1
root=$2
case $build in /*) ;; *) build=$(pwd)/$build ;; esac
case $root in /*) ;; *) root=$(cd "$root" && pwd) ;; esac
velo=$build/src/velo

. "$root/tools/memcap.sh"
if ! velo_memcap_have_cage; then
    echo "image_fuzz_smoke: SKIP -- no memory cage" >&2
    exit 77
fi
velo_memcap_guard_binary "$velo"

. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_image_fuzz_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

seeds=${VELO_IMAGE_FUZZ_SEEDS:-1 2 3}
bad=0
: >"$tmp/all.out"
for seed in $seeds; do
    prog=$tmp/image_fuzz_$seed.velo
    sed "s/^const SEED: int = .*/const SEED: int = $seed/" \
        "$root/tests/system/scripts/image_fuzz.velo" >"$prog"
    if ! grep -q "^const SEED: int = $seed\$" "$prog"; then
        echo "image_fuzz_smoke: image_fuzz.velo has no 'const SEED' line" \
            "to set" >&2
        exit 2
    fi
    rc=0
    VELO_BUILD_DIR=$build sh "$root/tools/parity.sh" "$prog" \
        >"$tmp/parity_$seed.log" 2>&1 || rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "image_fuzz_smoke: FAIL seed $seed: parity.sh exit $rc" >&2
        tail -20 "$tmp/parity_$seed.log" >&2
        bad=1
    fi
    for t in asan ubsan; do
        rc=0
        VELO_BUILD_DIR=$build sh "$root/tools/parity-$t.sh" "$prog" \
            >"$tmp/${t}_$seed.log" 2>&1 ||
            rc=$?
        case $rc in
        0) ;;
        77)
            echo "image_fuzz_smoke: note: seed $seed: $t skipped" \
                "($(head -1 "$tmp/${t}_$seed.log"))" >&2
            ;;
        *)
            if [ "$rc" -eq 2 ] && grep -q 'REFUSED' "$tmp/${t}_$seed.log"; then
                echo "image_fuzz_smoke: note: seed $seed: $t skipped" \
                    "($(head -1 "$tmp/${t}_$seed.log"))" >&2
            else
                echo "image_fuzz_smoke: FAIL seed $seed: parity-$t.sh" \
                    "exit $rc" >&2
                tail -20 "$tmp/${t}_$seed.log" >&2
                bad=1
            fi
            ;;
        esac
    done
    rc=0
    velo_memcap_run_capped "$tmp/.rc" 2097152 300 "cd '$tmp' && exec \
'$velo' --quiet '$prog'" >"$tmp/vm_$seed.out" 2>"$tmp/vm_$seed.err" ||
        rc=$?
    if [ "$rc" -ne 0 ] || ! grep -q '^fuzz done ' "$tmp/vm_$seed.out"; then
        echo "image_fuzz_smoke: FAIL seed $seed: the run did not finish" \
            "(exit $rc)" >&2
        tail -5 "$tmp/vm_$seed.out" "$tmp/vm_$seed.err" >&2
        bad=1
    fi
    if grep -q -e '^[0-9][0-9]* .* ok .* False$' -e ' then err ' \
        "$tmp/vm_$seed.out"; then
        echo "image_fuzz_smoke: FAIL seed $seed: a decoded image's round" \
            "trip or ops failed:" >&2
        grep -e '^[0-9][0-9]* .* ok .* False$' -e ' then err ' \
            "$tmp/vm_$seed.out" | head -5 >&2
        bad=1
    fi
    cat "$tmp/vm_$seed.out" >>"$tmp/all.out"
done

# The floor: each outcome the generator is built to reach, over all seeds.
for want in 'count truncated err 3 ' 'count idat_bomb err 6 ' \
    'count text_flood err 7 ' 'count ztxt_bomb err 7 ' 'count ihdr err ' \
    'count flip_crc err 2 ' 'count flip_crc err 7 ' 'count flip_crc ok ' \
    'count bundle_valid ok ' 'count bundle_truncated err 3 ' \
    'count bundle_flood err 4 ' 'count bundle_bomb err 6 ' \
    'count bundle_dup err 2 ' 'count bundle_nested err 2 ' \
    'count bundle_flip_crc ok ' 'count bundle_flip_crc err 7 '; do
    if ! grep -q "^$want" "$tmp/all.out"; then
        echo "image_fuzz_smoke: FAIL generator floor: no '$want' line over" \
            "seeds $seeds" >&2
        bad=1
    fi
done
if [ "$bad" -eq 0 ]; then
    echo "image_fuzz_smoke: OK (seeds $seeds, $(grep -c '^[0-9]' \
"$tmp/all.out") cases, both backends agree)"
fi
exit "$bad"
