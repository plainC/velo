#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velo.exe with MSVC's export table, under wine.
#
# WHY. MinGW links --export-all-symbols, which hides a host @extern missing from
# the .def that MSVC links: the VM then fails at run time with "symbol not found
# in the host process", on MSVC alone. (2026-11: every VM row of vsh.)
#
# HOW. Relinks build-win's velo.exe with the generated .def in place of
# --export-all-symbols, the link -DVELO_WIN_EXPORTS_DEF=ON makes, at a link's
# cost and not a second build. The link proves each listed symbol exists; a run
# on the VM proves a stdlib and a module @extern resolve from the table.
# tools/check_host_exports.sh proves the list whole.
#
# Skips visibly (77) without build-win/ or wine64, like its neighbours.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
win=${VELO_WIN_BUILD:-"$root/build-win"}
link="$win/src/CMakeFiles/velo.dir/link.txt"

if [ ! -f "$win/src/velo.exe" ] || [ ! -f "$link" ]; then
    echo "win_exports_def: no build-win velo.exe — skipping visibly"
    exit 77
fi
if ! command -v wine64 >/dev/null 2>&1; then
    echo "win_exports_def: no wine64 on PATH — skipping visibly"
    exit 77
fi

. "$root/tools/scratch_root.sh"
# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"

cmake --build "$win" --target velo_host_exports >/dev/null
def="$win/velo_host_exports_all.def"
command=$(tail -n 1 "$link")
case $command in
*--export-all-symbols*) ;;
*)
    # A -DVELO_WIN_EXPORTS_DEF=ON build-win already links the .def, and its
    # wine gates prove it; there is nothing here to relink.
    echo "win_exports_def: build-win links the .def itself — skipping visibly"
    exit 77
    ;;
esac

# shellcheck source=tools/wine_prefix.sh
. "$root/tools/wine_prefix.sh"
velo_wine_prefix "$win"
run=$(mktemp -d "$prefix.def.XXXXXX")
rcfile="$run/rc"
trap 'rm -rf "$run"' EXIT INT TERM
exe="$run/velo_def.exe"

(
    cd "$win/src"
    # shellcheck disable=SC2086 # the link line is words
    eval "$(printf '%s' "$command" |
        sed -e 's/ -Wl,--export-all-symbols//' \
            -e 's/ -Wl,--out-implib,[^ ]*//' \
            -e "s# -o velo\\.exe # -o $exe #") $def"
)

mem_kb=2097152
velo_memcap_require_kb "$mem_kb" VELO_WIN_EXPORTS_DEF_MEM_KB
velo_memcap_guard_none

cat >"$run/stdlib.velo" <<'VELO'
"""A stdlib host @extern, resolved from the export table."""
import sys

task main() -> int:
    """Reads a variable no one set."""
    print(len(sys.getenv("VELO_NO_SUCH_VARIABLE")))
    return 0
VELO
# vsh.velo and the modules beside it that it imports.
cp "$root"/modules/shell/vsh*.velo "$run/"
cd "$run"

check() { # <name> <want stdout> <argument words as one string>
    rc=0
    velo_memcap_run_capped "$rcfile" "$mem_kb" 120 \
        "wine64 '$exe' --quiet $3" >"$run/out" 2>&1 || rc=$?
    out=$(head -c 65536 "$run/out" | tr -d '\r')
    if [ "$rc" -ne 0 ] || [ "$out" != "$2" ]; then
        echo "win_exports_def: $1: status $rc, output: $out — FAIL"
        exit 1
    fi
    echo "win_exports_def: $1 ok"
}

check stdlib_extern 0 "stdlib.velo"
check module_extern '1' "vsh.velo -c 'echo a | wc -l'"
