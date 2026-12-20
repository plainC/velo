#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE LADDER'S CTEST FLOOR (gitea #883): tools/verify.sh and the scripts around
# it use `ctest --test-dir` (3.20), `--no-tests=error` and `--output-junit`
# (3.21). Below 3.21 a ladder would run no tests or lose its stats, so it
# refuses up front, in one line, and never falls back.
#
# Usage: ctest_floor.sh        (reads `ctest --version` from PATH)
# Exit: 0 ctest is 3.21 or newer; 1 it is older, absent or unreadable (the
# one-line reason on stderr).
set -u

want_major=3
want_minor=21
line=$(ctest --version 2>/dev/null | sed -n '1p')
ver=$(printf '%s\n' "$line" | sed -n 's/^ctest version \([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p')
if [ -z "$ver" ]; then
    echo "ctest_floor: needs ctest $want_major.$want_minor or newer; no usable ctest on PATH (got '$line')" >&2
    exit 1
fi
major=${ver% *}
minor=${ver#* }
if [ "$major" -lt "$want_major" ] ||
    { [ "$major" -eq "$want_major" ] && [ "$minor" -lt "$want_minor" ]; }; then
    echo "ctest_floor: needs ctest $want_major.$want_minor or newer; found $major.$minor" >&2
    exit 1
fi
exit 0
