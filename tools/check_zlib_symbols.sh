#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every external symbol the vendored zlib defines is velo_z_-prefixed (ctest
# `zlib_symbols`; docs/zlib-design.md section 2). An app that also links a
# system libz (OpenSSL, libpq, a GI library) must never see two `inflate`s,
# one interposing the other. src/velo/lib/zlib/velo_zprefix.h does the
# renaming; a zlib upgrade that adds a symbol its list misses fails here.
#
# Reads `nm -g -A` of libvelo_lib.a, keeps the members compiled from the
# vendored files (VENDOR.txt's list) and fails on a defined name without the
# prefix. A checker that cannot fail fails itself: a planted unprefixed name
# must trip the judge, and every vendored member must be found.
#
# Usage: check_zlib_symbols.sh <libvelo_lib.a>
# Needs: nm, awk. Skips 77 without nm.

set -eu

lib=${1:?usage: check_zlib_symbols.sh <libvelo_lib.a>}

command -v nm >/dev/null 2>&1 || {
    echo "zlib_symbols: SKIP (no nm)"
    exit 77
}
[ -f "$lib" ] || {
    echo "zlib_symbols: FAIL: no archive $lib"
    exit 1
}

members="adler32 crc32 deflate inffast inflate inftrees trees zutil"

# judge: reads `<member> <type> <name>` lines, prints each offending
# `<member>: <name>`, and the member count seen on the last line.
judge() {
    awk -v members="$members" '
    BEGIN {
        n = split(members, m, " ")
        for (i = 1; i <= n; i++) {
            want[m[i]] = 1
        }
    }
    {
        base = $1
        sub(/\.(c\.o|c\.obj|o|obj)$/, "", base)
        if (!(base in want)) {
            next
        }
        seen[base] = 1
        if ($2 == "U" || $2 == "w" || $2 == "v") {
            next
        }
        name = $3
        if (darwin) {
            sub(/^_/, "", name)
        }
        if (name !~ /^velo_z_/) {
            print base ": " name
        }
    }
    END {
        c = 0
        for (k in seen) {
            c++
        }
        print "members " c
    }' darwin="$darwin"
}

darwin=0
[ "$(uname -s)" = Darwin ] && darwin=1

# The judge's teeth: an unprefixed definition in a vendored member is caught.
planted=$(printf 'inflate.c.o T %sinflate\n' "$([ $darwin = 1 ] && echo _)" |
    judge)
case $planted in
"inflate: inflate"*) ;;
*)
    echo "zlib_symbols: FAIL: the judge missed a planted unprefixed name"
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
want=$(echo $members | wc -w | tr -d ' ')
if [ "$found" != "$want" ]; then
    echo "zlib_symbols: FAIL: found $found of the $want vendored zlib members in $lib"
    exit 1
fi
if [ -n "$bad" ]; then
    echo "zlib_symbols: FAIL: vendored zlib defines names without velo_z_:"
    printf '%s\n' "$bad" | sed 's/^/  /'
    echo "  (add each to src/velo/lib/zlib/velo_zprefix.h)"
    exit 1
fi
echo "zlib_symbols: OK ($found members, every definition velo_z_*)"
