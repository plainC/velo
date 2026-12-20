#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A CHECKED-IN GENERATED UNIT MUST MATCH ITS SOURCE. Re-emit each <x>.velo with
# the just-built velo and diff the result against the <x>.gen.c beside it —
# and, for a LIBRARY unit, against the <x>.gen.h beside it too.
#
# WHY A CHECKED-IN UNIT EXISTS AT ALL. `velo --emit-module`/`--emit-lib`
# output is normally produced at build time: cmake/VeloModule.cmake for a
# host's modules, and the two-stage build for the shell and the command
# modules `velo` links (docs/two-stage-build.md). It cannot be for a unit the
# COMPILER itself needs: the compiler passes written in velo
# (src/velo/lang/passes/, docs/lang/passes.md) would need a stage 0. Those are
# checked in, and this gate is what keeps them honest. The script still
# handles a module unit (no `.gen.h` sibling) for any directory handed to it.
#
# THE COST OF THAT IS DRIFT, AND THIS GATE IS THE PAYMENT. Edit the .velo,
# forget to regenerate, and the build keeps compiling yesterday's C — silently,
# under a fully green ladder, because nothing else in the tree ever reads the
# .velo again. Worse, the drift can be in the OTHER direction: a codegen fix
# that every emitted-at-build-time module picks up automatically leaves this one
# carrying the old lowering. Both are the same event to this check.
#
# WHAT MAKES A DIFF MEANINGFUL: emission is byte-DETERMINISTIC. Measured
# 2026-08-29 on modules/echo/echo.velo — identical md5 across repeated runs, and
# across cwds and path spellings (relative, `..`-laden, absolute). The unit
# embeds no timestamp, no absolute path and no build-id, so a difference is a
# real difference. That was measured on a SMALL program; if a feature-heavy
# source ever emits non-deterministically, THIS GATE IS THE DETECTOR — it will
# fail on an untouched tree, which is a loud and correct way to learn it. Do not
# "fix" such a failure by relaxing the comparison; fix the emitter, or move the
# unit back to a build-time emit.
#
# It cannot see a STALE VELO: it re-emits with whatever binary it is handed, so
# ctest hands it $<TARGET_FILE:velo> and the target dependency makes that the
# freshly-built one.
#
# DISCOVERY IS INVERTED — IT SCANS, IT IS NOT HANDED A LIST. The gate takes a
# DIRECTORY and finds every `*.gen.c` under it, because a hand-kept list has the
# exact hole `tools/check_cases_registered.sh` exists to close: a second
# checked-in pass compiled into the binary but never added to the ctest
# COMMAND would be unchecked while LOOKING exactly like coverage. Scanning means
# a new checked-in unit is gated the moment it exists, with no build-system edit
# to remember. The `.clang-format-ignore` globs are written to match
# (`src/velo/lang/passes/*.gen.c`) so the formatter and this gate cannot
# disagree about which files are machine output.
#
# Every `*.gen.c` found MUST have a sibling `<x>.velo`: a generated unit whose
# source has been renamed or deleted is a file nothing can regenerate or check,
# which is exactly the stale artefact this gate is about.
#
# TWO KINDS OF UNIT, TOLD APART BY A SIBLING HEADER (gitea #350 S6). A
# `--emit-module` unit is ONE output, the `.gen.c`. A `--emit-lib` unit (a
# velo-written compiler pass `velo` itself links, #351's shape) is TWO: the
# `.gen.c` AND the generated header its `@export` surface lives in — and the
# header is the half a host compiles against, so a stale header is the worse
# drift (the unit's own `#include` of it makes a disagreement a compile error
# in the host, but only once the host is rebuilt against the stale text). The
# gate reads the unit's kind off the directory, not off a list and not out of
# the generated text: a `<x>.gen.c` with a sibling `<x>.gen.h` is a LIBRARY
# unit and is re-emitted with `--emit-lib --emit-lib-header <tmp>/<x>.gen.h`;
# one without is a MODULE unit, re-emitted with `--emit-module` as before.
# BOTH outputs are diffed and `--fix` writes both. Misreading the kind cannot
# pass silently in either direction: `--emit-lib` refuses a program with a
# `main` and `--emit-module` refuses one without, so a module beside a stray
# header, or a library whose header was deleted, is a FAILED EMIT (exit 1 with
# velo's own diagnostic), never a fresh verdict. A `*.gen.h` with no `.gen.c`
# twin is exit 2 for the same reason a `.gen.c` with no `.velo` is: nothing can
# regenerate it.
#
# WHY THE HEADER IS `<x>.gen.h` AND NOT THE EMITTER'S DEFAULT `<x>.h`. The
# default is right for a host's build directory, where the header is a build
# product nobody formats or commits. A CHECKED-IN header is generated text
# exactly as its unit is, and what keeps a formatter off generated text here
# is `.clang-format-ignore`, whose globs key on the `.gen` infix
# (`src/velo/lang/passes/*.gen.c` and `*.gen.h`);
# `tools/verify.sh`'s format-in-place rung and the pre-commit hook's rung 1
# act THROUGH clang-format on every modified `*.c`/`*.h`, so they skip
# exactly what that file lists and nothing else (and the `.claude/
# settings.json` read-deny is spelled `*.gen.c`/`*.gen.h` for the same
# reason). A plain `<x>.h` matches no glob, so it would be reformatted by
# the first ladder that touched it and then fail THIS gate on the same run,
# with the formatter as the silent writer (the exact trap
# `.clang-format-ignore`'s own header records reproducing twice for the
# `.gen.c` half) — measured: `clang-format --dry-run` on a `<x>.gen.h` under
# modules/ reported violations before the glob existed and none after. A
# unit checked in elsewhere needs its own glob there. The spelling
# costs the emitter nothing: the unit `#include`s the header by the BASENAME
# it was emitted under, whatever that is, so the re-emit into a temp
# DIRECTORY under the same basename gives a byte-identical unit (measured:
# identical md5 for a unit emitted beside two different header directories).
#
# --fix (gitea #318) REGENERATES every stale unit found in place, with the
# EXACT SAME emit command the gate above prints per file
# (`$velo --emit-module $src > $gen`, or the `--emit-lib` pair) — this script
# re-emits either way, so --fix changes only what happens to a diff that turns
# up: overwrite instead of report. It prints one line per file it actually
# changed and a final "regenerated N / checked M" count (units, not files: a
# library pair is one unit). It still exits 1 if the emit itself fails on some
# source — that is a real error --fix cannot paper over, distinct from an
# ordinary stale diff.
#
# Usage: check_gen_fresh.sh [--fix] <velo-binary> <dir>...
set -eu

fix=0
if [ "${1:-}" = "--fix" ]; then
    fix=1
    shift
fi

if [ $# -lt 2 ]; then
    echo "usage: check_gen_fresh.sh [--fix] <velo-binary> <dir>..." >&2
    exit 2
fi

velo=$1
shift
# Kept for the one-line fix command the failure path below prints — "$@" is
# about to become the per-unit search directories, and re-deriving this from
# find's output would not round-trip a caller's own path spelling.
orig_dirs=$*

[ -x "$velo" ] || {
    echo "check_gen_fresh: not an executable velo: $velo" >&2
    exit 2
}

# The library arm below runs the emitter from the UNIT'S OWN directory, so
# the binary and the temp root must survive a `cd`: make both absolute here
# (a caller's relative velo path, or a relative TMPDIR, would otherwise
# resolve against the wrong directory inside the subshell).
case $velo in
/*) ;;
*) velo=$PWD/$velo ;;
esac

tmp=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo-genfresh.XXXXXX")
case $tmp in
/*) ;;
*) tmp=$PWD/$tmp ;;
esac
trap 'rm -rf "$tmp"' EXIT INT TERM

# FAIL LOUDLY WHEN THERE IS NOTHING TO CHECK, the lesson
# tools/check_cases_registered.sh records: a gate that silently passes forever
# is the very class these gates exist to close. A renamed or moved source is
# exit 2 here, not a green "0 / 0".
units=$tmp/units
headers=$tmp/headers
: >"$units"
: >"$headers"
for dir in "$@"; do
    [ -d "$dir" ] || {
        echo "check_gen_fresh: no such directory: $dir" >&2
        exit 2
    }
    find "$dir" -name '*.gen.c' -type f >>"$units"
    find "$dir" -name '*.gen.h' -type f >>"$headers"
done
LC_ALL=C sort -o "$units" "$units"

# A header nothing can regenerate: its `.gen.c` twin is gone (the unit was
# deleted or renamed and the header left behind), so no emit command produces
# it and no diff can judge it — the orphan shape of the "no source" rule above.
while IFS= read -r hdr; do
    [ -n "$hdr" ] || continue
    [ -f "${hdr%.gen.h}.gen.c" ] || {
        echo "check_gen_fresh: $hdr has no unit at ${hdr%.gen.h}.gen.c — a" \
            "generated header nothing can regenerate is stale by construction" >&2
        exit 2
    }
done <"$headers"

checked=0
stale=0

# judge <checked-in file> <fresh emit>: diff the two; on a difference, either
# overwrite (--fix) or report the hunk. Reads $src/$n/$fix from the loop
# below and raises $unit_stale (the loop prints the per-unit fix command).
judge() {
    if diff -u "$1" "$2" >"$tmp/diff.$n"; then
        return 0
    fi
    unit_stale=1
    if [ "$fix" -eq 1 ]; then
        cp "$2" "$1"
        echo "REGENERATED: $1 (from $src)"
    else
        echo "STALE: $1 no longer matches $src" >&2
        sed 's|^|  |' "$tmp/diff.$n" >&2
    fi
}

# A COUNTER, not the stem, names the temporaries: two directories may hold
# sources with the same stem, and a stem-keyed temporary would silently compare
# the second against the first's emit.
n=0
while IFS= read -r gen; do
    [ -n "$gen" ] || continue
    n=$((n + 1))
    src=${gen%.gen.c}.velo
    [ -f "$src" ] || {
        echo "check_gen_fresh: $gen has no source at $src — a generated unit" \
            "nothing can regenerate is stale by construction" >&2
        exit 2
    }
    fresh=$tmp/fresh.$n.c
    hdr=${gen%.gen.c}.gen.h
    if [ -f "$hdr" ]; then
        # A LIBRARY unit: the header is re-emitted into its own temp DIRECTORY
        # under the checked-in BASENAME, because the unit's `#include` line
        # spells that basename — a differently named temp header would make
        # every library unit read as stale on that one line.
        hdir=$tmp/h.$n
        mkdir "$hdir"
        hfresh=$hdir/$(basename "$hdr")
        # A LIBRARY UNIT EMBEDS ITS SOURCE PATH AS PASSED (review finding,
        # S6): its `velo__sites[]` fault-position table spells the source
        # argument verbatim in every row, and a module unit has no such
        # table (0 rows in all 15 checked-in units — which is why the module
        # arm never showed this). ctest hands this gate an ABSOLUTE
        # directory while an author emits with whatever spelling is at hand,
        # and an absolute spelling would bake one clone's path into a file
        # every other clone then reads as stale. So the library emit runs
        # FROM THE UNIT'S OWN DIRECTORY with bare basenames — the one
        # spelling that is the same in every clone and every cwd — and the
        # fix line prints that exact `cd … &&` command so it can be pasted.
        # The module arm is deliberately untouched (byte-for-byte the old
        # behaviour; nothing in its output depends on the spelling).
        sdir=$(dirname "$src")
        sbase=$(basename "$src")
        emit="cd $sdir && $velo --emit-lib --emit-lib-header $(basename "$hdr") $sbase"
        # The fix line's redirect runs AFTER that `cd`, so it names the unit
        # by its BASENAME too (gitea #351: with a relative <dir> the full
        # path re-resolved under the new cwd and pointed nowhere).
        fixout=$(basename "$gen")
        # The emitter's stderr is NOT captured: a diagnostic about the source
        # is what the author has to read, and a failed emit must not be
        # reported as a diff against an empty file.
        if ! (cd "$sdir" && "$velo" --emit-lib --emit-lib-header "$hfresh" \
            "$sbase") >"$fresh"; then
            echo "check_gen_fresh: velo --emit-lib failed on $src" \
                "— see the diagnostic above (a library unit is one whose" \
                "$hdr exists; a MODULE unit must have no such sibling)" >&2
            exit 1
        fi
        [ -f "$hfresh" ] || {
            echo "check_gen_fresh: velo --emit-lib wrote no header for $src" >&2
            exit 1
        }
    else
        hfresh=
        emit="$velo --emit-module $src"
        fixout=$gen
        if ! "$velo" --emit-module "$src" >"$fresh"; then
            echo "check_gen_fresh: velo --emit-module failed on $src" \
                "— see the diagnostic above (a MODULE unit is one with no" \
                "$hdr beside it; a library unit must have one)" >&2
            exit 1
        fi
    fi
    checked=$((checked + 1))
    unit_stale=0
    # The unit, then (for a library) the header — each diffed and reported on
    # its own, so a stale HEADER ALONE is a named failure, and `--fix` writes
    # exactly the files that differ.
    judge "$gen" "$fresh"
    if [ -n "$hfresh" ]; then
        judge "$hdr" "$hfresh"
    fi
    # One fix line per UNIT (a library pair regenerates both halves with one
    # command, so printing it after each half would print it twice).
    if [ "$unit_stale" -eq 1 ] && [ "$fix" -eq 0 ]; then
        echo "  fix: $emit > $fixout" >&2
    fi
    stale=$((stale + unit_stale))
done <"$units"

# FAIL LOUDLY WHEN THERE IS NOTHING TO CHECK. With the scan above, a moved or
# renamed modules/ tree would otherwise print "0 / 0" and exit 0 forever — a
# gate that silently passes, the very class this file belongs to.
if [ "$checked" -eq 0 ]; then
    echo "check_gen_fresh: no *.gen.c found under: $* — have they moved?" >&2
    exit 2
fi

if [ "$fix" -eq 1 ]; then
    echo "generated units regenerated: $stale / $checked"
    exit 0
fi

echo "generated units fresh: $((checked - stale)) / $checked"
if [ "$stale" -ne 0 ]; then
    # ONE line that fixes everything found stale, not just the file it names
    # — the per-file "fix:" lines above are still printed for whichever hunk
    # a reader wants to inspect first, but a CI failure message should not
    # make someone reconstruct this invocation from $<TARGET_FILE:velo>.
    echo "  fix all: sh $0 --fix $velo $orig_dirs" >&2
    exit 1
fi
exit 0
