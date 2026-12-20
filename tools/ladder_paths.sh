#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Turn a diff into a --land plan from the ONE path-rule table
# (tools/ladder_paths.tsv; format and rationale in its header).
#
#     tools/ladder_paths.sh [--table FILE] [--base REV | --cached]
#
# The diff is `git diff REV` (default HEAD: the working tree) plus untracked,
# not-ignored files, run in the current repo; with --cached it is the STAGED
# diff vs the base (HEAD) alone, no untracked files: what a commit records,
# the pre-commit hook's view. Output, one `key: value` per
# line (the caller parses it; verify.sh does):
#
#     tier: docs-only | code | empty
#     files: <N changed paths>
#     run: <group>          one per group the diff triggers
#     defer: <group>        one per group left for --full / the nightly
#     exclude-regex: <re>   the `ctest -E` argument that defers the deferred
#                           groups (empty when nothing is deferred)
#     nightly-run: <group>  one per `nightly-*` row the diff wakes
#     nightly-defer: <group>  one per `nightly-*` row left for the nightly run
#     exclude-nightly-regex: <re>  the `ctest -E` argument for those; the rows
#                           are a SEPARATE axis (the nightly set, gitea #962):
#                           they may name cases another row names, are never in
#                           `exclude-regex`, and verify.sh applies this regex in
#                           every tier unless VELO_LADDER_CONTEXT=nightly
#     landing-skip: <group>  one per `landing-skip*` row: cases --land never
#                           runs, whatever the diff wakes
#     exclude-landing-regex: <re>  the `ctest -E` argument for those; verify.sh
#                           applies it under --land only
#     docs-run: <group>     one per `docs-*` row the docs tier runs
#                           (`docs-gates` always, the read rows the diff wakes)
#     docs-regex: <re>      the `ctest -R` argument of the docs tier
#     docs-build: yes|no    yes when a `docs-bin-*` row wakes (its test runs
#                           the built binary)
# The docs-* lines describe the docs tier; a caller reads them only when the
# tier is docs-only.
#
# `empty` (no changed path) defers every group the table can defer: the base
# set alone runs.
#
# `--list-regexes` prints `<group> <regex>` per row and exits: the selftest's
# window onto the table.
set -u

table=""
base=HEAD
list=0
cached=0
while [ $# -gt 0 ]; do
    case $1 in
    --table) table=$2; shift 2 ;;
    --base) base=$2; shift 2 ;;
    --cached) cached=1; shift ;;
    --list-regexes) list=1; shift ;;
    *) echo "ladder_paths: unknown argument: $1" >&2; exit 2 ;;
    esac
done
# The repo of the CWD (a fixture repo in the selftest), else the repo this
# script lives in: --list-regexes needs no git, so it works from a build dir
# outside the tree.
root=$(git rev-parse --show-toplevel 2>/dev/null) ||
    root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || exit 2
[ -n "$table" ] || table=$root/tools/ladder_paths.tsv
[ -f "$table" ] || { echo "ladder_paths: no table $table" >&2; exit 2; }

tab=$(printf '\t')
# Rows: skip comments and blank lines; refuse a row that is not 4 columns.
rows=$(grep -vE '^[[:space:]]*(#|$)' "$table")
bad=$(printf '%s\n' "$rows" | awk -F'\t' 'NF != 4 { print NR": "$0 }')
if [ -n "$bad" ]; then
    echo "ladder_paths: malformed row (need 4 TAB-separated columns): $bad" >&2
    exit 2
fi

if [ "$list" = "1" ]; then
    printf '%s\n' "$rows" | awk -F'\t' '$2 != "-" { print $1, $2 }'
    exit 0
fi

cd "$root" || exit 2
git rev-parse --verify -q "$base^{commit}" >/dev/null || {
    echo "ladder_paths: bad base $base" >&2
    exit 2
}
if [ "$cached" = "1" ]; then
    files=$(git diff --cached --no-renames --name-only "$base" -- |
        sort -u | grep -v '^$' || true)
else
    files=$( {
        git diff --no-renames --name-only "$base" --
        git ls-files --others --exclude-standard
    } | sort -u | grep -v '^$' || true)
fi
nfiles=$(printf '%s\n' "$files" | grep -c . || true)

set -f # the globs below must not expand against the filesystem
matches_any() { # matches_any <globs> <path>
    for g in $1; do
        # shellcheck disable=SC2254
        case $2 in $g) return 0 ;; esac
    done
    return 1
}

# docs-only: every path matches the docs-only row's globs.
tier=code
[ "$nfiles" = "0" ] && tier=empty
docs_globs=$(printf '%s\n' "$rows" | awk -F'\t' '$1 == "docs-only" { print $3 }')
if [ -n "$docs_globs" ] && [ "$nfiles" != "0" ]; then
    alldocs=1
    for f in $files; do
        matches_any "$docs_globs" "$f" || { alldocs=0; break; }
    done
    [ "$alldocs" = "1" ] && tier=docs-only
fi

# Added/removed lines of the C-family files in the diff, for content rules.
cflag=""
[ "$cached" = "1" ] && cflag=--cached
clines=$(git diff $cflag -U0 "$base" -- '*.c' '*.h' '*.inc' 'CMakeLists.txt' '*.cmake' |
    grep -E '^[+-]' | grep -vE '^(\+\+\+|---)' || true)
cfiles=""
for f in $files; do
    case $f in *.c | *.h | *.inc) [ -f "$f" ] && cfiles="$cfiles $f" ;; esac
done

run="" defer="" excl="" nrun="" ndefer="" nexcl="" drun="" dre="" dbuild=no
lskip="" lre=""
while IFS="$tab" read -r name re globs content; do
    [ "$re" = "-" ] && continue
    hit=0
    # globs `-`: no path wakes the row (not even one named `-`)
    [ "$globs" = "-" ] || for f in $files; do
        if matches_any "$globs" "$f"; then
            hit=1
            break
        fi
    done
    if [ "$hit" = "0" ] && [ "$content" != "-" ]; then
        cre=$content
        dlines=0
        case $content in
        +*) # a leading `+`: only the diff's added/removed lines count
            dlines=1
            cre=${content#+}
            ;;
        esac
        if printf '%s\n' "$clines" | grep -qE "$cre"; then
            hit=1
        elif [ "$dlines" = "1" ] && [ "$cached" = "0" ] &&
            git ls-files --others --exclude-standard -- '*.c' '*.h' '*.inc' \
                'CMakeLists.txt' '*.cmake' | grep -q . &&
            # shellcheck disable=SC2046
            grep -qE "$cre" $(git ls-files --others --exclude-standard -- \
                '*.c' '*.h' '*.inc' 'CMakeLists.txt' '*.cmake') 2>/dev/null; then
            hit=1
        elif [ "$dlines" = "0" ] && [ -n "$cfiles" ] &&
            # shellcheck disable=SC2086
            grep -qE "$cre" $cfiles 2>/dev/null; then
            hit=1
        fi
    fi
    case $name in
    landing-skip*)
        lskip="$lskip $name"
        lre="${lre:+$lre|}($re)"
        continue
        ;;
    docs-*)
        # docs-gates (globs `-`) always runs in the docs tier
        if [ "$hit" = "1" ] || [ "$globs" = "-" ]; then
            drun="$drun $name"
            dre="${dre:+$dre|}($re)"
            case $name in docs-bin-*) [ "$hit" = "1" ] && dbuild=yes ;; esac
        fi
        continue
        ;;
    nightly-*)
        if [ "$hit" = "1" ]; then
            nrun="$nrun $name"
        else
            ndefer="$ndefer $name"
            nexcl="${nexcl:+$nexcl|}($re)"
        fi
        continue
        ;;
    esac
    if [ "$hit" = "1" ]; then
        run="$run $name"
    else
        defer="$defer $name"
        excl="${excl:+$excl|}($re)"
    fi
done <<EOT
$rows
EOT

echo "tier: $tier"
echo "files: $nfiles"
for n in $run; do echo "run: $n"; done
for n in $defer; do echo "defer: $n"; done
echo "exclude-regex: $excl"
for n in $nrun; do echo "nightly-run: $n"; done
for n in $ndefer; do echo "nightly-defer: $n"; done
echo "exclude-nightly-regex: $nexcl"
for n in $lskip; do echo "landing-skip: $n"; done
echo "exclude-landing-regex: $lre"
for n in $drun; do echo "docs-run: $n"; done
echo "docs-regex: $dre"
echo "docs-build: $dbuild"
