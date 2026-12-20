#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# NATIVE BINARY SIZE CEILING (ctest `bin_size`, gitea #526). Every native
# program links the runtime, so the runtime's growth is every program's
# growth; this gate makes it a visible decision. For each row of
# tools/bin_size_allow.txt naming this build's type it builds the program
# with `velo --emit-exe` (inside the memory cage; nothing it builds is run)
# and measures the loadable bytes `size` reports (text + data: no BSS, no
# symbol table or debug info, so a Debug tree's -g does not count).
#
# The rows are measured on Linux x86-64 with the host `cc` (GCC), so the gate
# skips any other platform, runs the emit with CC/VELO_CC/CFLAGS/LDFLAGS unset,
# and skips an instrumented tree (<c-flags> naming -fsanitize).
#
# A row is `<program> <build-type> <ceiling> <reason>`. FAIL when a program
# measures over its ceiling: trim, or raise the row with the reason the growth
# is worth it. Under the ceiling by more than $VELO_BIN_SIZE_SLACK percent
# (default 15) prints a hint to lower it. A build type with no row skips (77).
# FAIL too when the tree's absolute path is among a program's loadable bytes
# (`strings -d`): the size would then depend on where the clone lives (gitea
# #2097). The program is named from the root for that reason.
#
# Usage: check_bin_size.sh <velo> <repo-root> <build-type> [<c-flags>]
# Exit: 0 clean; 1 over a ceiling, the tree's path in a program, or a row
# naming a missing program; 2 unusable input or a malformed row; 77 skipped
# (no row for this build type, no build type, another platform, an
# instrumented tree, or no GNU `size` and `strings`).
set -eu

velo=${1:?usage: check_bin_size.sh <velo> <repo-root> <build-type>}
root=${2:?missing repo root}
btype=${3:-}
cflags=${4:-}
allow="$root/tools/bin_size_allow.txt"
slack=${VELO_BIN_SIZE_SLACK:-15}
case $slack in '' | *[!0-9]*)
    echo "bin_size: VELO_BIN_SIZE_SLACK must be an integer" >&2
    exit 2
    ;;
esac
[ -x "$velo" ] && [ -f "$allow" ] || {
    echo "bin_size: no velo at $velo or no $allow" >&2
    exit 2
}
# Absolute: the emit runs from the root, naming the program from there.
root=$(cd "$root" && pwd)
root_p=$(cd "$root" && pwd -P)
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")
[ -n "$btype" ] || {
    echo "bin_size: SKIP (no CMAKE_BUILD_TYPE: multi-config or unset)"
    exit 77
}
[ "$(uname -sm)" = "Linux x86_64" ] || {
    echo "bin_size: SKIP (the rows are measured on Linux x86_64, not $(uname -sm))"
    exit 77
}
case $cflags in *-fsanitize*)
    echo "bin_size: SKIP (an instrumented tree: $cflags)"
    exit 77
    ;;
esac
# GNU size prints `text data bss dec hex filename`; Apple's prints segments.
{ size --version 2>/dev/null | grep -q GNU &&
    strings --version 2>/dev/null | grep -q GNU; } || {
    echo "bin_size: SKIP (no GNU size and strings)"
    exit 77
}

. "$root/tools/memcap.sh"
mem_kb=${VELO_BIN_SIZE_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_BIN_SIZE_MEM_KB
velo_memcap_guard_binary "$velo"

. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/bin_size.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

rows=0
fail=0
while read -r prog type ceiling reason; do
    case $prog in '' | '#'*) continue ;; esac
    case $ceiling in '' | *[!0-9]*)
        echo "bin_size: malformed row for $prog: ceiling '$ceiling'" >&2
        exit 2
        ;;
    esac
    [ -n "$reason" ] || {
        echo "bin_size: row for $prog $type has no reason" >&2
        exit 2
    }
    case $type in Debug | Release | RelWithDebInfo | MinSizeRel) ;;
    *)
        echo "bin_size: row for $prog names no CMake build type: '$type'" >&2
        exit 2
        ;;
    esac
    [ "$type" = "$btype" ] || continue
    [ -f "$root/$prog" ] || {
        echo "bin_size: FAIL: row names a missing program $prog" >&2
        exit 1
    }
    rows=$((rows + 1))
    out="$tmp/prog$rows"
    rc=0
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" 300 \
        "cd '$root' && exec env -u CC -u VELO_CC -u CFLAGS -u LDFLAGS '$velo' --quiet --emit-exe -o '$out' '$prog' </dev/null" \
        </dev/null >"$tmp/emit.log" 2>&1 || rc=$?
    [ "$rc" -eq 0 ] && [ -f "$out" ] || {
        echo "bin_size: FAIL: velo --emit-exe $prog exited $rc:" >&2
        head -c 4000 "$tmp/emit.log" >&2
        exit 1
    }
    bytes=$(size "$out" | awk 'NR == 2 { print $1 + $2 }')
    case $bytes in '' | *[!0-9]* | 0)
        echo "bin_size: FAIL: cannot measure $prog (size said '$bytes')" >&2
        exit 1
        ;;
    esac
    # A path into the tree among the loadable bytes would make the size
    # depend on where the clone lives.
    if strings -d "$out" | grep -F -e "$root/" -e "$root_p/" >"$tmp/paths"; then
        echo "bin_size: FAIL: $prog ($btype) keeps the tree's absolute path" \
            "in its loadable bytes, so its size depends on the clone's" \
            "location (__FILE__ is mapped to a repo-relative path in" \
            "CMakeLists.txt and main_emit_exe.c):" >&2
        head -n 5 "$tmp/paths" >&2
        fail=1
    fi
    if [ "$bytes" -gt "$ceiling" ]; then
        echo "bin_size: FAIL: $prog ($btype) is $bytes loadable bytes," \
            "over its ceiling $ceiling in tools/bin_size_allow.txt: trim it," \
            "or raise the row with the reason the growth is worth it" >&2
        fail=1
    elif [ $((bytes * (100 + slack))) -lt $((ceiling * 100)) ]; then
        echo "bin_size: $prog ($btype) is $bytes, more than $slack% under" \
            "its ceiling $ceiling: lower the row" >&2
    else
        echo "bin_size: $prog ($btype) $bytes <= $ceiling"
    fi
done <"$allow"
[ "$rows" -gt 0 ] || {
    echo "bin_size: SKIP (no row for build type $btype)"
    exit 77
}
exit "$fail"
