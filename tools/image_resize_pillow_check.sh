#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/image_resize_pillow_check.sh -- the ctest case `image_resize_pillow`
# (gitea #1653, docs/image-design.md section 4, IM3): Pillow writes source
# PNGs of each channel model, velo's `Image.resize` resizes them, and
# tools/image_resize_pillow_check.py compares each result with Pillow's own
# `Image.resize` (BILINEAR equal in Pillow's pass order, else within 1; AREA
# against BOX at whole factors, within 1; NEAREST against numpy, equal).
#
#   image_resize_pillow_check.sh <velo> <repo-root>
#
# Exit 77 (skip) without python3, Pillow, NumPy or a memory cage.
set -eu

[ $# -eq 2 ] || {
    echo "image_resize_pillow_check: usage:" \
        "image_resize_pillow_check.sh <velo> <repo-root>" >&2
    exit 2
}
velo=$1
root=$2
case $velo in /*) ;; *) velo=$(pwd)/$velo ;; esac
case $root in /*) ;; *) root=$(cd "$root" && pwd) ;; esac

if ! command -v python3 >/dev/null 2>&1; then
    echo "image_resize_pillow_check: SKIP -- no python3" >&2
    exit 77
fi
if ! python3 -c 'import numpy, PIL' >/dev/null 2>&1; then
    echo "image_resize_pillow_check: SKIP -- python3 has no numpy or" \
        "Pillow (apt: python3-numpy python3-pil)" >&2
    exit 77
fi

. "$root/tools/memcap.sh"
if ! velo_memcap_have_cage; then
    echo "image_resize_pillow_check: SKIP -- no memory cage" >&2
    exit 77
fi
velo_memcap_guard_binary "$velo"

. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_resize_pillow_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

cases=$(python3 -I "$root/tools/image_resize_pillow_check.py" prepare "$tmp")
rc=0
velo_memcap_run_capped "$tmp/.rc" 2097152 600 "cd '$tmp' && exec '$velo' \
--quiet '$root/tests/system/scripts/image_resize_interop.velo' '$tmp' $cases" \
    >"$tmp/velo.out" 2>"$tmp/velo.err" || rc=$?
if [ "$rc" -ne 0 ]; then
    echo "image_resize_pillow_check: velo failed (exit $rc):" >&2
    head -20 "$tmp/velo.out" "$tmp/velo.err" >&2
    exit 1
fi
python3 -I "$root/tools/image_resize_pillow_check.py" verify "$tmp"
