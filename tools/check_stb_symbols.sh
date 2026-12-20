#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# No symbol of the vendored stb_image leaves libvelo_lib.a (ctest
# `stb_symbols`; docs/image-design.md section 5). imagepng.c, the one TU that
# compiles stb_image.h, defines STB_IMAGE_STATIC, so every stb function is
# static there and the member exports only velo_png_* names: an app that also
# links its own stb_image never has two `stbi_load_from_memory`s. A stb
# upgrade, or an edit that drops the define, fails here.
#
# Reads `nm -g -A` of libvelo_lib.a, keeps the imagepng member and fails on a
# defined name without the prefix. A checker that cannot fail fails itself: a
# planted stb name must trip the judge, and the member must be found.
#
# Usage: check_stb_symbols.sh <libvelo_lib.a>
# Needs: nm, awk. Skips 77 without nm.

set -eu

lib=${1:?usage: check_stb_symbols.sh <libvelo_lib.a>}

command -v nm >/dev/null 2>&1 || {
    echo "stb_symbols: SKIP (no nm)"
    exit 77
}
[ -f "$lib" ] || {
    echo "stb_symbols: FAIL: no archive $lib"
    exit 1
}

# judge: reads `<member> <type> <name>` lines, prints each offending
# `<member>: <name>`, and whether the member was seen on the last line.
judge() {
    awk '
    {
        base = $1
        sub(/\.(c\.o|c\.obj|o|obj)$/, "", base)
        if (base != "imagepng") {
            next
        }
        seen = 1
        if ($2 == "U" || $2 == "w" || $2 == "v") {
            next
        }
        name = $3
        if (darwin) {
            sub(/^_/, "", name)
        }
        if (name !~ /^velo_png_/) {
            print base ": " name
        }
    }
    END {
        print "members " (seen ? 1 : 0)
    }' darwin="$darwin"
}

darwin=0
[ "$(uname -s)" = Darwin ] && darwin=1

# The judge's teeth: an exported stb name in the member is caught.
planted=$(printf 'imagepng.c.o T %sstbi_load_from_memory\n' \
    "$([ $darwin = 1 ] && echo _)" | judge)
case $planted in
"imagepng: stbi_load_from_memory"*) ;;
*)
    echo "stb_symbols: FAIL: the judge missed a planted stb name"
    exit 1
    ;;
esac

# `nm -A` prints `<archive>:<member>: <value> <type> <name>` (an undefined
# symbol has no value).
out=$(nm -g -A "$lib" 2>/dev/null | awk '{
    split($1, p, ":")
    member = p[2]
    if (NF >= 4) {
        print member, $(NF - 1), $NF
    } else if (NF == 3) {
        print member, $2, $3
    }
}' | judge)

found=$(printf '%s\n' "$out" | sed -n 's/^members //p')
bad=$(printf '%s\n' "$out" | grep -v '^members ' || true)
if [ "$found" != 1 ]; then
    echo "stb_symbols: FAIL: no imagepng member in $lib"
    exit 1
fi
if [ -n "$bad" ]; then
    echo "stb_symbols: FAIL: imagepng exports names other than velo_png_*:"
    printf '%s\n' "$bad" | sed 's/^/  /'
    echo "  (stb_image must be compiled with STB_IMAGE_STATIC)"
    exit 1
fi
echo "stb_symbols: OK (imagepng exports only velo_png_*)"
