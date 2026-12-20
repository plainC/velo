#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# check_dylibs_uninstrumented.sh <library>...: fails when a test library
# references the AddressSanitizer runtime. On macOS the libraries a test loads
# and unloads build without ASan (velo_test_dylib in tests/CMakeLists.txt:
# an unloaded image's stale global redzones trip ASan's registration of the
# next image). In a build without ASan every library passes.
set -u
[ $# -gt 0 ] || { echo "check_dylibs_uninstrumented: no libraries named" >&2; exit 2; }
bad=0
for lib in "$@"; do
    if [ ! -f "$lib" ]; then
        echo "check_dylibs_uninstrumented: missing $lib" >&2
        bad=1
        continue
    fi
    syms=$(nm -u "$lib" 2>/dev/null) || {
        echo "check_dylibs_uninstrumented: nm cannot read $lib" >&2
        bad=1
        continue
    }
    if printf '%s\n' "$syms" | grep -q '__asan_'; then
        echo "check_dylibs_uninstrumented: $lib is built with AddressSanitizer" >&2
        bad=1
    fi
done
[ "$bad" = 0 ] && echo "check_dylibs_uninstrumented: $# libraries, none instrumented"
exit "$bad"
