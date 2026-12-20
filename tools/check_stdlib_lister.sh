#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Gate stdlib_lister_only: the standard library has ONE lister,
# tools/stdlib_files.sh. A subdirectory of src/velo/lang/stdlib/ is a package
# (docs/packages-design.md section 8), so a flat listing misses its modules.
# Refuses, on code lines (a `#` comment line is prose):
#   - a `stdlib/*.velo` glob, or one through a variable named for the stdlib
#     (`"$stdlib"/*.velo`), in a script or test;
#   - in a file that names the stdlib directory: a Python `.glob("*.velo")`
#     and a `find ... -maxdepth 1`;
#   - a CMake `file(GLOB` of the stdlib, its pattern on the same line or the
#     next (GLOB_RECURSE is fine).
# A walk through an arbitrary variable (`"$d"/*.velo`) is out of its reach;
# review covers that.
#
# Usage: check_stdlib_lister.sh <repo-root>
# Exit: 0 clean; 1 a flat listing found (each printed as file:line); 2 usage
# or no file to scan.
set -eu

root=${1:?usage: check_stdlib_lister.sh <repo-root>}
cd "$root" || exit 2
tmp=$(mktemp) || exit 2
files=$(mktemp) || exit 2
trap 'rm -f "$tmp" "$files"' EXIT

git ls-files -- 'tools/*.sh' 'tools/*.py' 'tests/*.py' 'tests/*.sh' \
    'cmake/*.cmake' '*CMakeLists.txt' 2>/dev/null |
    grep -v -e '^tools/stdlib_files\.sh$' -e '^tools/check_stdlib_lister' \
        >"$files" || true
[ -s "$files" ] || {
    echo "stdlib_lister_only: no file to scan under $root (not a checkout?)" >&2
    exit 2
}

# Matches on lines that are not `#` comments, as file:line:text.
code_hits() {
    grep -nE "$2" "$1" | grep -vE '^[0-9]+:[[:space:]]*#' |
        sed "s|^|$1:|" >>"$tmp" || true
}

while IFS= read -r f; do
    grep -nE 'stdlib"?/\*\.velo|\$\{?[A-Za-z_]*(stdlib|STDLIB)[A-Za-z_]*\}?"?/\*\.velo' \
        "$f" | grep -vE '^[0-9]+:[[:space:]]*#|GLOB_RECURSE' |
        sed "s|^|$f:|" >>"$tmp" || true
    code_hits "$f" 'find[^|;]*stdlib[^|;]*-maxdepth[[:space:]]+1'
    # A Python `.glob("*.velo")` whose line or the three before it name the
    # stdlib directory (`d = root / ... / "stdlib"` then `d.glob(...)`).
    awk -v f="$f" '
        /\.glob\(["\047]\*\.velo/ && !/^[[:space:]]*#/ &&
            (w1 w2 w3 $0) ~ /stdlib/ { print f ":" NR ": " $0 }
        { w1 = w2; w2 = w3; w3 = $0 }' "$f" >>"$tmp"
    case $f in
    *.cmake | *CMakeLists.txt)
        code_hits "$f" 'file\(GLOB[[:space:]].*STDLIB'
        # The pattern on the NEXT line: the line after a bare `file(GLOB`.
        awk -v f="$f" '
            pend && /STDLIB/ { print f ":" pl ": file(GLOB ... " $0 }
            { pend = 0 }
            /file\(GLOB[[:space:]]*$/ || /file\(GLOB[[:space:]]+[A-Za-z_]+[[:space:]]*$/ {
                pend = 1; pl = NR
            }' "$f" >>"$tmp"
        ;;
    esac
done <"$files"

if [ -s "$tmp" ]; then
    echo "stdlib_lister_only: list the standard library through" \
        "tools/stdlib_files.sh (a package's modules sit in subdirectories):" >&2
    cat "$tmp" >&2
    exit 1
fi
echo "stdlib_lister_only: clean"
