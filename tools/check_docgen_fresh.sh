#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A CHECKED-IN GENERATED DOC MUST MATCH ITS SOURCE (ctest docgen_fresh). Each
# row of tools/docgen/manifest.txt names a page and the generator that writes
# it on stdout; this runs every generator and diffs the result against the
# checked-in page. Pages are checked in so a reader needs no build; the
# generators need only a C preprocessor and python3, and the API reference
# (a TREE row, `<dir>/ <generator>`) also a built velo (`--velo <path>`).
#
# Usage: check_docgen_fresh.sh [--fix] [--velo <velo>] [<repo-root>]
# A row `<page> <generator>` is a file: the generator, run as
# `sh <generator> <repo-root>`, writes it on stdout. A row whose output ends in
# `/` is a TREE: the generator is run as `sh <generator> <repo-root>
# <out-dir>` with $VELO_BIN set to --velo, and the whole directory is compared
# (a file only one side has is stale). A tree row with no --velo is SKIPPED
# LOUDLY and the exit status is 77 unless something else failed.
# --fix rewrites every stale page and removes a tree's stale files.
# Exit: 0 fresh (or fixed), 1 stale, 2 usage / generator failure, 77 skipped.
set -eu

fix=0
velo=
while [ $# -gt 0 ]; do
    case $1 in
    --fix) fix=1 ;;
    --velo)
        [ $# -ge 2 ] || { echo "check_docgen_fresh: --velo needs a path" >&2; exit 2; }
        velo=$2
        shift
        ;;
    -*) echo "usage: check_docgen_fresh.sh [--fix] [--velo <velo>] [<repo-root>]" >&2; exit 2 ;;
    *) break ;;
    esac
    shift
done
if [ $# -gt 1 ]; then
    echo "usage: check_docgen_fresh.sh [--fix] [--velo <velo>] [<repo-root>]" >&2
    exit 2
fi
root=${1:-$(cd "$(dirname "$0")/.." && pwd)}
manifest=$root/tools/docgen/manifest.txt
[ -f "$manifest" ] || { echo "check_docgen_fresh: no $manifest" >&2; exit 2; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-docgen.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

rc=0
skipped=0
while read -r out gen _; do
    case $out in '' | '#'*) continue ;; esac
    case $out in
    */)
        case $out in
        docs/?*/) ;;
        *) echo "check_docgen_fresh: a tree row must be docs/<dir>/, not $out" >&2; exit 2 ;;
        esac
        if [ -z "$velo" ]; then
            echo "check_docgen_fresh: SKIPPED $out (no velo binary: pass --velo <path>); NOT CHECKED" >&2
            skipped=1
            continue
        fi
        rm -rf "$tmp/tree"
        mkdir "$tmp/tree"
        if ! VELO_BIN=$velo sh "$root/$gen" "$root" "$tmp/tree" </dev/null; then
            echo "check_docgen_fresh: $gen failed" >&2
            exit 2
        fi
        dest=$root/${out%/}
        mkdir -p "$dest"
        if diff -r "$dest" "$tmp/tree" >"$tmp/diff.txt" 2>&1; then
            echo "check_docgen_fresh: fresh ($out)"
        elif [ "$fix" -eq 1 ]; then
            cp -R "$tmp/tree/." "$dest/"
            find "$dest" -type f | while read -r f; do
                [ -e "$tmp/tree/${f#"$dest"/}" ] || rm -f "$f"
            done
            find "$dest" -depth -type d -empty -exec rmdir {} + 2>/dev/null || true
            echo "check_docgen_fresh: rewrote $out"
        else
            echo "check_docgen_fresh: STALE: $out does not match $gen" >&2
            head -40 "$tmp/diff.txt" >&2
            echo "  fix: sh tools/check_docgen_fresh.sh --fix --velo <velo>" >&2
            rc=1
        fi
        continue
        ;;
    esac
    if ! sh "$root/$gen" "$root" </dev/null >"$tmp/fresh.md"; then
        echo "check_docgen_fresh: $gen failed" >&2
        exit 2
    fi
    if cmp -s "$root/$out" "$tmp/fresh.md"; then
        echo "check_docgen_fresh: fresh ($out)"
    elif [ "$fix" -eq 1 ]; then
        cp "$tmp/fresh.md" "$root/$out"
        echo "check_docgen_fresh: rewrote $out"
    else
        echo "check_docgen_fresh: STALE: $out does not match $gen" >&2
        diff -u "$root/$out" "$tmp/fresh.md" | head -40 >&2 || true
        echo "  fix: sh tools/check_docgen_fresh.sh --fix" >&2
        rc=1
    fi
done <"$manifest"
[ "$rc" -eq 0 ] || exit "$rc"
[ "$skipped" -eq 0 ] || exit 77
exit 0
