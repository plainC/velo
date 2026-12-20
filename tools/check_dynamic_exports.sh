#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# What the velo executable's dynamic symbol table may hold (ctest
# `dynamic_exports`; the rule: docs/dev/architecture-layers.md#what-the-executable-exports).
#
# A dlopened library binds its calls to the executable first, so an exported
# name is a name no library can have for itself. Two checks:
#   1. a name with no `velo` or `_` prefix needs a reasoned row in the allowlist;
#   2. a name defined by a TOOL archive needs one too, whatever its prefix: the
#      compiler is not an ABI.
# A checker that cannot fail fails itself: a planted name must trip each check.
#
# Usage: check_dynamic_exports.sh <velo-binary> <lib-dir> <allowlist>
# Needs: nm, awk, grep, sort. Skips 77 without nm.
# On macOS the exports are the executable's external defined symbols
# (`nm -gU`: a Mach-O executable has no ELF-style dynamic table, and its
# hidden symbols are not external), minus the C symbol's leading underscore.

set -eu

velo=${1:?usage: check_dynamic_exports.sh <velo> <lib-dir> <allowlist>}
libdir=${2:?missing lib dir}
allow=${3:?missing allowlist}

command -v nm >/dev/null 2>&1 || {
    echo "dynamic_exports: SKIP (no nm)"
    exit 77
}

# Mach-O prefixes every C symbol with an underscore.
unmangle() {
    if [ "$(uname -s)" = Darwin ]; then
        sed 's/^_//'
    else
        cat
    fi
}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/dynamic_exports.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# The exported names, without a symbol version (a libc copy relocation reads
# `stderr@GLIBC_2.2.5`; its row names `stderr`).
if [ "$(uname -s)" = Darwin ]; then
    nm -gU "$velo" >"$tmp/nm"
else
    nm -D --defined-only "$velo" >"$tmp/nm"
fi || {
    echo "dynamic_exports: FAIL: cannot read $velo" >&2
    exit 1
}
awk 'NF { sub(/@.*/, "", $NF); print $NF }' "$tmp/nm" | unmangle | sort -u \
    >"$tmp/exports"
grep -qx velo_scheduler_create "$tmp/exports" || {
    echo "dynamic_exports: FAIL: $velo exports no runtime; nothing measured" >&2
    exit 1
}

# A row is `<name-or-glob><TAB><reason>`; a row with no reason is refused.
awk -F '\t' '!/^#/ && NF && (NF < 2 || $2 == "") {
    print "dynamic_exports: FAIL: row with no reason: " $0; bad = 1
} END { exit bad }' "$allow" >&2
awk -F '\t' '!/^#/ && NF { print $1 }' "$allow" >"$tmp/rows"

allowed() {
    while IFS= read -r row; do
        # shellcheck disable=SC2254 -- the row is a glob
        case $1 in
        $row) return 0 ;;
        esac
    done <"$tmp/rows"
    return 1
}

[ -f "$libdir/libvelo_lang.a" ] || {
    echo "dynamic_exports: FAIL: no libvelo_lang.a in $libdir" >&2
    exit 1
}
for a in velo_lang velo_apps velo_modules; do
    [ -f "$libdir/lib$a.a" ] || continue
    if [ "$(uname -s)" = Darwin ]; then
        nm -gU "$libdir/lib$a.a" 2>/dev/null
    else
        nm --defined-only -g "$libdir/lib$a.a" 2>/dev/null
    fi | awk 'NF >= 3 { print $NF }' | unmangle
done | sort -u >"$tmp/tool"
[ -s "$tmp/tool" ] || {
    echo "dynamic_exports: FAIL: no tool symbols read from $libdir" >&2
    exit 1
}

# judge <exports-file> <tool-file>: prints every refused name.
judge() {
    while IFS= read -r name; do
        case $name in
        velo* | _*)
            grep -qxF -- "$name" "$2" || continue
            allowed "$name" || echo "$name (defined by a tool target)"
            ;;
        *)
            allowed "$name" || echo "$name (no velo prefix)"
            ;;
        esac
    done <"$1"
}

# The teeth, on planted copies.
cp "$tmp/exports" "$tmp/plant1"
echo zz_planted_name >>"$tmp/plant1"
judge "$tmp/plant1" "$tmp/tool" | grep -q '^zz_planted_name ' || {
    echo "dynamic_exports: FAIL: a planted unprefixed name was not refused" >&2
    exit 1
}
cp "$tmp/exports" "$tmp/plant2"
echo velo_zz_planted >>"$tmp/plant2"
cp "$tmp/tool" "$tmp/tool2"
echo velo_zz_planted >>"$tmp/tool2"
judge "$tmp/plant2" "$tmp/tool2" | grep -q '^velo_zz_planted ' || {
    echo "dynamic_exports: FAIL: a planted tool name was not refused" >&2
    exit 1
}

judge "$tmp/exports" "$tmp/tool" >"$tmp/refused"
if [ -s "$tmp/refused" ]; then
    n=$(wc -l <"$tmp/refused")
    echo "dynamic_exports: FAIL: $n name(s) exported by $velo:" >&2
    head -n 40 "$tmp/refused" >&2
    echo "Hide it, or give it a reasoned row in $allow." >&2
    exit 1
fi
total=$(wc -l <"$tmp/exports")
echo "dynamic_exports: ok: $total exported, none refused"
# A row that matches nothing may belong to another configuration (no libffi),
# so it is a note. Delete a row whose name is gone from the tree.
while IFS= read -r row; do
    found=
    while IFS= read -r name; do
        # shellcheck disable=SC2254 -- the row is a glob
        case $name in
        $row)
            found=1
            break
            ;;
        esac
    done <"$tmp/exports"
    [ -n "$found" ] || echo "dynamic_exports: note: row matches nothing: $row"
done <"$tmp/rows"
