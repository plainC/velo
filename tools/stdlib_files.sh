#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE LISTER of the standard library's modules (docs/packages-design.md
# section 8). A subdirectory of src/velo/lang/stdlib/ is a PACKAGE, so a flat
# `stdlib/*.velo` glob misses its modules and a `basename` names them wrong:
# every script that walks the stdlib reads this instead (gate
# stdlib_lister_only refuses a new flat glob).
#
# Usage: stdlib_files.sh [<repo-root>]   (default: this script's repo)
# Prints one line per module, sorted by path:
#     <path relative to the root><TAB><module path>
#     src/velo/lang/stdlib/math.velo      math
#     src/velo/lang/stdlib/gpu/cuda.velo  gpu.cuda
# Exit: 0 listed; 2 no stdlib directory under the root.
set -eu

root=${1:-$(cd "$(dirname "$0")/.." && pwd)}
dir=src/velo/lang/stdlib
[ -d "$root/$dir" ] || {
    echo "stdlib_files: no $dir under $root" >&2
    exit 2
}
(cd "$root" && find "$dir" -name '*.velo' -type f) | LC_ALL=C sort |
    while IFS= read -r f; do
        rel=${f#"$dir"/}
        printf '%s\t%s\n' "$f" "$(printf '%s' "${rel%.velo}" | tr '/' '.')"
    done
