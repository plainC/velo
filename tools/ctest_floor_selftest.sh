#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/ctest_floor.sh (ctest `ctest_floor_tooling`, gitea #883):
# a stub ctest on PATH fakes each version; the refusal is one line and names
# the version it found.
set -u

self=$(cd "$(dirname "$0")" && pwd)
floor=$self/ctest_floor.sh
. "$self/scratch_root.sh"
sandbox=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/ctest-floor-selftest.XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM
fails=0

stub() { # <version-line, or "-" for a ctest that prints nothing and fails>
    rm -rf "$sandbox/bin"
    mkdir -p "$sandbox/bin"
    if [ "$1" = "-" ]; then
        printf '#!/bin/sh\nexit 127\n' >"$sandbox/bin/ctest"
    else
        printf '#!/bin/sh\necho "%s"\n' "$1" >"$sandbox/bin/ctest"
    fi
    chmod +x "$sandbox/bin/ctest"
}

row() { # <name> <version-line> <want rc> [<want message fragment>]
    stub "$2"
    err=$(PATH="$sandbox/bin:/usr/bin:/bin" sh "$floor" 2>&1 >/dev/null)
    rc=$?
    ok=1
    [ "$rc" = "$3" ] || ok=0
    if [ -n "${4:-}" ]; then
        case $err in *"$4"*) ;; *) ok=0 ;; esac
        [ "$(printf '%s\n' "$err" | wc -l)" -eq 1 ] || ok=0
    fi
    if [ "$ok" = 1 ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: rc=$rc err='$err'" >&2
        fails=$((fails + 1))
    fi
}

row "3.15.7 is refused" "ctest version 3.15.7" 1 "found 3.15"
row "3.20.6 is refused" "ctest version 3.20.6" 1 "found 3.20"
row "3.21.0 passes" "ctest version 3.21.0" 0
row "3.28.3 passes" "ctest version 3.28.3" 0
row "4.0.1 passes" "ctest version 4.0.1" 0
row "a release candidate passes" "ctest version 3.30.0-rc1" 0
row "a vendor suffix passes" "ctest version 3.21.0-msvc1" 0
row "a two-digit major passes" "ctest version 10.0.0" 0
row "2.8.12 is refused" "ctest version 2.8.12" 1 "found 2.8"
row "an unreadable version is refused" "garbage" 1 "no usable ctest"
row "a ctest that cannot run is refused" "-" 1 "no usable ctest"

if [ "$fails" -ne 0 ]; then
    echo "ctest_floor_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "ctest_floor_selftest: all rows pass"
