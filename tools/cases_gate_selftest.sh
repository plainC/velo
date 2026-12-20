#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_cases_registered.sh. Registered as the ctest case
# `cases_gate_tooling`.
#
# WHY THIS EXISTS: that gate's whole job is to make "a case nothing names is
# not coverage" mechanical, and on 2026-08-23 it was found to have the same
# hole in a second shape — a DUPLICATE `@case` name. velo_case() reads the
# FIRST marker, so the second case never runs; and the gate could not see it,
# because a duplicate is "named by a test" exactly as the original is and the
# name list is `sort -u`, which collapses the two before anything is counted.
# A guard that cannot fail is precisely what this family of gates exists to
# close, so the guard needs a test that makes it fail on demand.
#
# Each case builds a THROWAWAY corpus under a mktemp dir and points the gate at
# it, so the suite never depends on — or disturbs — the real tests/lang_cases.
set -u

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_cases_registered.sh
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_cases_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

# A minimal repo shape the gate accepts: <root>/tests/lang_cases/<group>.velo
# and <root>/tests/unit/test_lang_<group>.c.
mkroot() {
    root=$sandbox/$1
    rm -rf "$root"
    mkdir -p "$root/tests/lang_cases" "$root/tests/unit"
    printf '%s\n' 'void t(void) { assert_x("alpha"); }' \
        >"$root/tests/unit/test_lang_demo.c"
    echo "$root"
}

check() {
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

# 1. A clean corpus passes.
root=$(mkroot clean)
printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/demo.velo"
sh "$gate" "$root" >/dev/null 2>&1
check "clean corpus passes" "$?" 0

# 2. An UNREGISTERED case fails — the gate's original purpose, kept honest
#    here so a refactor of the duplicate logic cannot silently break it.
root=$(mkroot unreg)
printf '# @case alpha\n"""m"""\n# @case ghost\n"""m"""\n' \
    >"$root/tests/lang_cases/demo.velo"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"UNREGISTERED"*"demo.velo: ghost"*) rc=0 ;;
*) rc=1 ;;
esac
check "unregistered case fails, naming it" "$rc" 0

# 3. A DUPLICATE name fails. This is the 2026-08-23 defect: both copies are
#    "registered", so only a uniqueness test can see it.
root=$(mkroot dup)
printf '# @case alpha\n"""m"""\n# @case alpha\n"""m"""\n' \
    >"$root/tests/lang_cases/demo.velo"
sh "$gate" "$root" >/dev/null 2>&1
check "duplicate name fails" "$?" 1

# 4. ...and it says so, naming the group and the case. A gate that fails with
#    the WRONG reason sends the next reader hunting the wrong defect.
root=$(mkroot dupmsg)
printf '# @case alpha\n"""m"""\n# @case alpha\n"""m"""\n' \
    >"$root/tests/lang_cases/demo.velo"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"DUPLICATE @case NAMES"*"demo.velo: alpha"*) rc=0 ;;
*) rc=1 ;;
esac
check "duplicate names the group and case" "$rc" 0

# 5. The SAME name in two different GROUPS is legal and must pass — the corpus
#    reuses names heavily across groups (while_loop, precedence, ~110 more),
#    and a global uniqueness check would reject the corpus wholesale.
root=$(mkroot crossgroup)
printf '%s\n' 'void t(void) { assert_x("alpha"); }' \
    >"$root/tests/unit/test_lang_other.c"
printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/demo.velo"
printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/other.velo"
sh "$gate" "$root" >/dev/null 2>&1
check "same name in two groups passes" "$?" 0

# 6. An EMPTY corpus still fails loudly (rc 2) rather than reporting 0/0 — the
#    gate's own pre-existing "cannot fail" guard, re-pinned because the
#    duplicate check added an early exit path above it.
root=$(mkroot empty)
printf '"""m"""\n' >"$root/tests/lang_cases/demo.velo"
sh "$gate" "$root" >/dev/null 2>&1
check "empty corpus fails loudly" "$?" 2

# 7-8. The two LOUD guards. The gate's header calls these its
#      cannot-fail guarantee — a moved or renamed corpus must exit 2, not
#      report "0 / 0" and pass. Case 6 pins the empty-corpus arm; these pin
#      the missing-directory arms, which nothing else reaches.
# rc 2 ALONE IS NOT ENOUGH HERE: three separate guards exit 2, so a case that
# only checks the code passes even when the guard it names is deleted —
# measured, by neutering the missing-casedir guard and watching this case stay
# green (the empty-corpus guard caught it instead). Each pins its own MESSAGE.
root=$(mkroot nocasedir)
rm -rf "$root/tests/lang_cases"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"no case directory"*) rc=0 ;;
*) rc=1 ;;
esac
check "missing case directory names itself" "$rc" 0

root=$(mkroot notestdir)
printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/demo.velo"
rm -rf "$root/tests/unit"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"no unit-test directory"*) rc=0 ;;
*) rc=1 ;;
esac
check "missing unit-test directory names itself" "$rc" 0

# 9. AN EXPLICIT COVERER CREDITS ONLY ITS GROUP-NAMING LINES — the gate's
#    third hole, found in review 2026-08-24 and closed the same day.
#    A file covers a group either IMPLICITLY (it is test_lang_<group>.c, and
#    every quoted token in it counts) or EXPLICITLY (it names the group as a
#    string). Harvesting a whole EXPLICIT coverer pours all of that file's own
#    registrations into the other group's name pool: when test_lang_codegen.c
#    gained one `assert_codegen_in_group("meta", ...)` call, meta's pool went
#    280 -> 1259 tokens, 906 of them real @case names from other groups. No
#    case was miscredited that day, but any FUTURE meta case taking one of
#    those names would have passed unregistered — silently, which is the whole
#    failure family this gate exists to close.
#
#    The corpus below is that exact shape in miniature: `beta` is a demo case
#    that NOTHING names, and the foreign file mentions it only on a line that
#    has nothing to do with the demo group; it must fail, not report
#    "1 / 1".
root=$(mkroot foreign)
printf '# @case alpha\n"""m"""\n# @case beta\n"""m"""\n' \
    >"$root/tests/lang_cases/demo.velo"
printf '%s\n' 'void t(void) { assert_x("alpha"); }' \
    >"$root/tests/unit/test_lang_demo.c"
# A foreign file that COVERS demo (it names the group) but registers "beta"
# only on an unrelated line of its own.
printf '%s\n%s\n' \
    'void u(void) { in_group("demo", "alpha"); }' \
    'void v(void) { own_helper("beta"); }' \
    >"$root/tests/unit/test_lang_other.c"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"UNREGISTERED"*"demo.velo: beta"*) rc=0 ;;
*) rc=1 ;;
esac
check "an explicit coverer credits only its group-naming lines" "$rc" 0

# 10-12. A DIRECTORY GROUP (tests/lang_cases/<group>/*.velo, the shape
#        `codegen` was split into 2026-10-13) is ONE group: its split
#        coverers test_lang_<group>_<part>.c register its names, and a name in
#        two of its files is a duplicate exactly like a name twice in one file
#        (velo_case refuses both). The message names BOTH files.
root=$(mkroot dirgroup)
rm -f "$root/tests/unit/test_lang_demo.c"
mkdir -p "$root/tests/lang_cases/demo"
printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/demo/a.velo"
printf '# @case beta\n"""m"""\n' >"$root/tests/lang_cases/demo/b.velo"
printf '%s\n' 'void t(void) { assert_x("alpha"); }' \
    >"$root/tests/unit/test_lang_demo_one.c"
printf '%s\n' 'void t(void) { assert_x("beta"); }' \
    >"$root/tests/unit/test_lang_demo_two.c"
sh "$gate" "$root" >/dev/null 2>&1
check "directory group with split coverers passes" "$?" 0

printf '# @case alpha\n"""m"""\n' >"$root/tests/lang_cases/demo/c.velo"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"DUPLICATE @case NAMES"*"demo/: alpha (in demo/a.velo demo/c.velo)"*) rc=0 ;;
*) rc=1 ;;
esac
check "a name in two files of a directory group is a duplicate" "$rc" 0

rm -f "$root/tests/lang_cases/demo/c.velo"
printf '# @case ghost\n"""m"""\n' >"$root/tests/lang_cases/demo/c.velo"
out=$(sh "$gate" "$root" 2>&1 || true)
case $out in
*"UNREGISTERED"*"demo/c.velo: ghost"*) rc=0 ;;
*) rc=1 ;;
esac
check "an unregistered case in a directory group names its file" "$rc" 0

printf '\ncases_gate_selftest: %d/%d passed\n' "$((cases - fails))" "$cases"
[ "$fails" -eq 0 ] || exit 1
exit 0
