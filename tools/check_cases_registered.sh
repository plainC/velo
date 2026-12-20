#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every `@case` in tests/lang_cases/*.velo (and tests/lang_cases/<group>/*.velo,
# a group split into a directory) must be NAMED by a test that covers its GROUP.
#
# A case block is inert data: the .velo file is a corpus, and a case only runs
# when some test passes its name to a helper (assert_codegen, eval_case,
# tc_case, ...). Nothing connects the two, so a case added to the corpus and
# never registered is prose. It compiles nothing, runs nothing, and asserts
# nothing — while looking exactly like coverage, comment and all.
#
# NOT HYPOTHETICAL. Three cases pinning the Domain error-escape edge sat
# unregistered through a full green ladder and two review passes; the author
# cited a suite count that had grown as evidence they ran, having taken the
# baseline from an old commit message rather than measuring it. A reviewer found
# them by neutering the emitter and watching the suite pass. This check is that
# discovery made mechanical — and its first run found seven more.
#
# PER GROUP, NOT A GLOBAL NAME SET, because the corpus reuses names heavily:
# `while_loop`, `precedence`, `int_arithmetic` and ~110 others appear in two or
# more groups, and those generic names are exactly what a new case is likely to
# be called. A global check passes an unregistered `while_loop` in the
# typecheck group because eval.velo has a registered one — measured, before this was per-group.
#
# A test file COVERS group G if it is tests/unit/test_lang_G.c, or for a
# directory group one of its split binaries tests/unit/test_lang_G_<part>.c
# (the group is implicit in helpers like `assert_codegen(name)`) or it names G
# as a string (helpers like `eval_case("eval", name)` / `tc_case("typecheck", name)` carry
# it explicitly). Both forms are in use.
#
# ...AND THE TWO FORMS HARVEST DIFFERENTLY, which is not a nicety. For the
# IMPLICIT file every quoted token counts, because the group is the file's whole
# subject. For an EXPLICIT coverer only tokens ON A LINE THAT NAMES THE GROUP
# count — the shape every explicit-group helper already has
# (`eval_case("eval", name)`, `assert_codegen_in_group("meta", name)`).
#
# Harvesting a whole explicit coverer would silently widen the group's name
# pool by everything that file registers for its OWN group, which is the very
# per-group discipline the paragraph above exists to enforce. MEASURED
# 2026-08-24, when test_lang_codegen.c gained one `assert_codegen_in_group(
# "meta", ...)` call: meta's pool went 280 -> 1259 tokens, and 906 of the 979
# added were real @case names from other groups (`arithmetic`, `precedence`,
# `while_loop`, ...). Nothing was miscredited that day — but a future
# unregistered meta case taking any of those 906 names would have passed
# silently, and those generic names are exactly what a new case gets called.
#
# It is a NAME check, not a semantic one: it proves a test mentions the case,
# not that the assertion is meaningful. Teeth are still the author's job — a
# registered case can still assert nothing, which is how a `return 0` once
# pinned a loop that never ran.
#
# IT ALSO REJECTS A DUPLICATE `@case` NAME WITHIN A GROUP, which is the same
# failure this gate exists to close, wearing a different hat. velo_case() USED
# TO STOP at the first marker it matched, so a second case of the same name was
# never read: inert data that looked exactly like coverage. (It now REFUSES a
# duplicate outright — that belt landed with this check.) The registration test
# above still cannot see one either: a duplicate is "named by a test" just as
# the original is, and the name list is sorted-unique, so the two collapse to a
# single entry before anything is counted.
#
# NOT HYPOTHETICAL EITHER (2026-08-23): a slice added a second
# `# @case coop_for_set_native` believing the coop path's set kinds were
# unpinned. velo_case() returned the PRE-EXISTING case, so the new test ran the
# old program and failed with the old program's answer — "Expected 120507 Was
# 60". That failure was luck: had the new expectation happened to match the old
# case's result, it would have PASSED while asserting nothing about the program
# the author wrote.
#
# Usage: check_cases_registered.sh <repo-root>
set -eu

root=$1
casedir=$root/tests/lang_cases
testdir=$root/tests/unit

# FAIL LOUDLY WHEN THERE IS NOTHING TO CHECK. The extractions below are
# pipelines, so `set -e` sees sort's status and not sed's: with a moved or
# renamed corpus this printed "cases registered: 0 / 0" and exited 0 — a gate
# that silently passes forever. "A suite that cannot fail" is precisely the
# class this script exists to close, so it must not be an instance of it.
[ -d "$casedir" ] || {
    echo "no case directory: $casedir" >&2
    exit 2
}
[ -d "$testdir" ] || {
    echo "no unit-test directory: $testdir" >&2
    exit 2
}

refs=$(mktemp)
names=$(mktemp)
raw=$(mktemp)
dups=$(mktemp)
missing=$(mktemp)
labeled=$(mktemp)
trap 'rm -f "$refs" "$names" "$raw" "$dups" "$missing" "$labeled"' EXIT INT TERM

total=0
: >"$missing"
: >"$dups"

# A GROUP is `<group>.velo`, a `<group>/` directory of `.velo` files (a group
# too big for one file -- `codegen`, split by concern 2026-10-13), or both:
# velo_case() (tests/test_velo_case.h) reads every member, and so does this
# gate. Uniqueness and registration are per GROUP, never per member file -- a
# name in two files of one directory is a duplicate exactly like a name twice
# in one file (velo_case refuses both).
groups=$(
    for f in "$casedir"/*.velo "$casedir"/*/; do
        [ -e "$f" ] || continue
        if [ -d "$f" ]; then
            basename "$f"
        else
            basename "$f" .velo
        fi
    done | LC_ALL=C sort -u
)

for group in $groups; do
    # The member files, each with the LABEL a message names it by.
    members=""
    [ -f "$casedir/$group.velo" ] && members="$group.velo"
    if [ -d "$casedir/$group" ]; then
        for f in "$casedir/$group"/*.velo; do
            [ -f "$f" ] && members="$members $group/$(basename "$f")"
        done
    fi

    # The IMPLICIT coverers (group in the filename) and the EXPLICIT ones
    # (group passed as a string), harvested differently — see the header. A
    # SPLIT group's differential is split too: a directory group's implicit
    # coverers are test_lang_<group>.c and every test_lang_<group>_<part>.c.
    implicit=""
    [ -f "$testdir/test_lang_$group.c" ] &&
        implicit="$testdir/test_lang_$group.c"
    if [ -d "$casedir/$group" ]; then
        for f in "$testdir/test_lang_${group}"_*.c; do
            [ -f "$f" ] && implicit="$implicit $f"
        done
    fi
    explicit=""
    for f in $(LC_ALL=C grep -l "\"$group\"" "$testdir"/*.c 2>/dev/null ||
        true); do
        case " $implicit " in
        *" $f "*) ;;
        *) explicit="$explicit $f" ;;
        esac
    done

    # Every double-quoted identifier-shaped token, but from the WHOLE implicit
    # file and only from the GROUP-NAMING LINES of an explicit one.
    #
    # grep -o, NOT sed: a `sed s/.*"\(...\)".*/` captures only the LAST quoted
    # token on a line, because `.*` is greedy. Written that way first, this
    # reported three registered meta cases as dead — and a gate with false
    # positives is worse than no gate, since the first thing anyone learns is
    # to ignore it.
    : >"$refs"
    {
        if [ -n "$implicit" ]; then
            # shellcheck disable=SC2086
            LC_ALL=C grep -oh '"[A-Za-z0-9_]*"' $implicit 2>/dev/null || true
        fi
        if [ -n "$explicit" ]; then
            # shellcheck disable=SC2086
            LC_ALL=C grep -h "\"$group\"" $explicit 2>/dev/null |
                LC_ALL=C grep -oh '"[A-Za-z0-9_]*"' || true
        fi
    } | tr -d '"' | LC_ALL=C sort -u >"$refs"

    # RAW first: sorting-unique below collapses a duplicate, so uniqueness has
    # to be tested before it, not after.
    #
    # NOTE the extractor accepts `# @case  *` (one or more spaces) while
    # velo_case()'s marker is exactly `"# @case "`. They therefore disagree
    # about a double-spaced header: this counts it, velo_case() cannot load it.
    # Pre-existing looseness, and it errs SAFE — a double-spaced case is
    # unloadable dead data either way, and being counted means the registration
    # check still demands a test name it, rather than letting it hide.
    #
    # `<label> <name>` pairs, so every message names the FILE the case is in.
    : >"$labeled"
    for m in $members; do
        LC_ALL=C sed -n 's/^# @case  *\([A-Za-z0-9_]*\).*$/\1/p' \
            "$casedir/$m" | sed "s|^|$m |" >>"$labeled"
    done
    cut -d' ' -f2 "$labeled" | LC_ALL=C sort >"$raw"
    for d in $(LC_ALL=C uniq -d <"$raw"); do
        where=$(awk -v n="$d" '$2 == n { print $1 }' "$labeled" | tr '\n' ' ')
        if [ -d "$casedir/$group" ]; then
            echo "$group/: $d (in ${where% })" >>"$dups"
        else
            echo "$group.velo: $d" >>"$dups"
        fi
    done
    LC_ALL=C uniq <"$raw" >"$names"

    count=$(wc -l <"$names" | tr -d ' ')
    total=$((total + count))
    for n in $(LC_ALL=C comm -23 "$names" "$refs"); do
        awk -v n="$n" '$2 == n { print $1 ": " $2; exit }' "$labeled" \
            >>"$missing"
    done
done

if [ "$total" -eq 0 ]; then
    echo "no @case blocks found under $casedir — has the corpus moved?" >&2
    exit 2
fi

n_dups=$(wc -l <"$dups" | tr -d ' ')
if [ "$n_dups" -gt 0 ]; then
    echo "DUPLICATE @case NAMES (velo_case REFUSES a duplicate — neither" \
        "copy loads):" >&2
    sed 's|^|  |' "$dups" >&2
    exit 1
fi

n_missing=$(wc -l <"$missing" | tr -d ' ')
echo "cases registered: $((total - n_missing)) / $total"
if [ "$n_missing" -gt 0 ]; then
    echo "UNREGISTERED (a case no test names is not coverage):" >&2
    sed 's|^|  |' "$missing" >&2
    exit 1
fi
exit 0
