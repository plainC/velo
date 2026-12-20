#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/extract_cases.sh — write each `# @case <name>` block of a lang-case
# group whose name starts with a prefix to its own `<outdir>/<name>.velo`, so a
# FILE-based gate (tools/parity-asan.sh, tools/parity.sh) can run a slice of
# the case corpus as ordinary programs.
#
#   extract_cases.sh <tests/lang_cases/<group>.velo | <group>/> <name-prefix> \
#       <outdir>
#
# A group is one file or a DIRECTORY of `.velo` files (a group split by
# concern, e.g. tests/lang_cases/codegen/); a directory is read member by
# member. The block boundaries are tests/test_velo_case.h's (velo_case): a case
# is the text after its `# @case <name>` line up to the next `# @case ` line or
# the end of ITS file — ONE definition of a case, so a gate that runs the
# extracted file runs exactly what assert_codegen runs. Prints nothing on
# success; exits 1 when no case matched (a renamed prefix must fail loudly, never extract an empty corpus
# that every gate then passes), 2 on a usage problem.
#
# First consumer: ctest `codegen_parity_asan` runs the `scope_rewind_` corpus
# (gitea #228 S3, docs/scoped-pools-design.md §5.3) through parity-asan.sh, so
# the must-not-rewind programs run INSTRUMENTED on the native side with the
# rewind live.
set -eu

[ $# -eq 3 ] || {
    echo "extract_cases: usage: extract_cases.sh <group.velo|group-dir>" \
        "<prefix> <outdir>" >&2
    exit 2
}
group=$1
prefix=$2
outdir=$3
if [ -d "$group" ]; then
    set -- "$group"/*.velo
    [ -f "$1" ] || {
        echo "extract_cases: no .velo file in case directory $group" >&2
        exit 2
    }
elif [ -f "$group" ]; then
    set -- "$group"
else
    echo "extract_cases: no case file or directory $group" >&2
    exit 2
fi
[ -d "$outdir" ] || {
    echo "extract_cases: no output directory $outdir" >&2
    exit 2
}

n=$(awk -v prefix="$prefix" -v outdir="$outdir" '
    FNR == 1 {
        # A new member file: the last case of the one before ended at its EOF.
        if (out != "") { close(out) }
        out = ""
    }
    /^# @case / {
        if (out != "") { close(out) }
        name = substr($0, 9)
        sub(/[ \t\r]+$/, "", name)
        out = (index(name, prefix) == 1) ? outdir "/" name ".velo" : ""
        if (out != "") { count++ }
        next
    }
    out != "" { print > out }
    END { print count + 0 }
' "$@")
if [ "$n" -eq 0 ]; then
    echo "extract_cases: no case in $group starts with '$prefix'" >&2
    exit 1
fi
