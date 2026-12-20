#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the DOCS TIER (gitea #1253) end to end: tools/verify.sh
# (--fast, --land) and .githooks/pre-commit, run in a throwaway git repo with
# `cmake`, `ctest`, `clang-format` and `clang-tidy-diff` replaced by shims that
# log their arguments, so what each tier RAN is read off the log:
#   1. a docs-only --fast runs the doc gates (ctest -R), builds nothing, and
#      writes the docs-only stamp; --land runs the same and never stamps
#   2. a doc a built test reads (a census baseline) builds first
#   3. the hook trusts the docs-only stamp on the same HEAD, and runs the
#      full ladder once HEAD moved (a soft reset past a code commit: the
#      same bits, now a code diff) or the staged diff is code (`git rm
#      --cached`: the same bits, the file now untracked)
#   4. with no stamp the hook runs the docs tier for a staged docs-only diff
#      and the full ladder for a staged code diff
#   5. a code diff under --fast still builds and runs the whole suite
#   6. a deferred test that CMake would still run (it rejected the exclude
#      regex), or an empty `ctest -N` listing, stops the ladder before the
#      suite runs
#   7. --land never runs a `landing-skip*` case its diff wakes and runs no
#      tidy; --full runs both
#   8. a full ladder on a branch already committed wakes the nightly rows its
#      commits touch (the plan's base is tools/upstream_base.sh, not HEAD) and
#      names that base in the green line
# Runs in a mktemp sandbox under the scratch root; never touches the repo.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/.." && pwd)
. "$here/scratch_root.sh"
sandbox=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/docs-tier-selftest.XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fail=0
check() { # name test-command...
    name=$1
    shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fail=1; fi
}
log=$sandbox/shim.log
r=$sandbox/r
logged() { grep -q -- "$1" "$log"; }
said() { printf '%s\n' "$out" | grep -q -- "$1"; } # in the last run's output
unsaid() { ! said "$1"; }
unlogged() { ! grep -q -- "$1" "$log"; }

# the shims: every call is one log line, except a --version / --help probe
# (the green stamp hashes the tools' versions); ctest answers the floor's
mkdir -p "$sandbox/bin"
for t in clang-format clang-tidy-diff; do
    printf '#!/bin/sh\ncase ${1:-} in --version | --help) exit 0 ;; esac\necho "%s $*" >>"%s"\nexit 0\n' \
        "$t" "$log" >"$sandbox/bin/$t"
done
# cmake's line also carries the ctest box clock it was run under
printf '#!/bin/sh\ncase ${1:-} in --version | --help) exit 0 ;; esac\necho "cmake $* scale=${VELO_TEST_TIMEOUT_SCALE:-}" >>"%s"\nexit 0\n' \
    "$log" >"$sandbox/bin/cmake"
# a `-N` listing is not logged either: it prints \$SHIM_NAMES (a file of test
# names; default one base test) less those its -E matches, or, under
# SHIM_REJECT=1, whatever -E says, which is how CMake answers a regex it
# rejects; a `--show-only=json-v1` graph (unlogged) lists the same names with
# no fixtures
cat >"$sandbox/bin/ctest" <<EOF
#!/bin/sh
if [ "\${1:-}" = "--version" ]; then echo "ctest version 3.28.3"; exit 0; fi
case " \$* " in *" --show-only=json-v1 "*)
    if [ -n "\${SHIM_NAMES:-}" ]; then cat "\$SHIM_NAMES"
    else echo "some_base_test"; fi | python3 -I -c 'import json, sys
print(json.dumps({"tests": [{"name": l.strip()} for l in sys.stdin if l.strip()]}))'
    exit 0 ;;
esac
case " \$* " in *" -N "*)
    ex='^\$'
    while [ \$# -gt 0 ]; do
        [ "\$1" = "-E" ] && [ -z "\${SHIM_REJECT:-}" ] && ex=\$2
        shift
    done
    if [ -n "\${SHIM_NAMES:-}" ]; then cat "\$SHIM_NAMES"
    else echo "some_base_test"; fi | grep -vE -- "\$ex" | sed 's/^/  Test  #1: /'
    exit 0 ;;
esac
echo "ctest \$*" >>"$log"
case " \$* " in *"\${SHIM_FAIL:-no shim failure}"*) exit 8 ;; esac
exit 0
EOF
chmod +x "$sandbox/bin/"*
PATH=$sandbox/bin:$PATH
export PATH
VELO_LADDER_STATS=off
export VELO_LADDER_STATS
unset VELO_LAND_BASE VELO_LADDER_CONTEXT VELO_WEEKLY_DEFER VELO_NIGHTLY_EXCLUDE 2>/dev/null || true

# the repo: the real tier scripts, stubs for the rungs this test does not judge
mkdir -p "$r/tools" "$r/scripts" "$r/.githooks" "$r/docs/reports" "$r/src" \
    "$r/build"
for f in verify.sh ladder_paths.sh ladder_paths.tsv ctest_floor.sh \
    ctest_exclude.sh scratch_root.sh verify_keep_logs.sh ladder_stats.sh \
    capped_build.sh memcap.sh upstream_base.sh check_conflict_markers.sh \
    box_clock.sh box_clocks.tsv; do
    cp "$here/$f" "$r/tools/$f"
done
cp "$top/scripts/green-stamp.sh" "$r/scripts/"
cp "$top/.githooks/pre-commit" "$r/.githooks/"
for f in scripts/check-header-weight.sh scripts/check-mangle-joint.sh \
    tools/count_native.sh; do
    printf '#!/bin/sh\nexit 0\n' >"$r/$f"
done
printf '# doc\n' >"$r/docs/a.md"
printf '{}\n' >"$r/docs/reports/declines-baseline.json"
printf -- '- news\n' >"$r/NEWS.md"
printf 'int main(void) { return 0; }\n' >"$r/src/main.c"
printf 'build/\n' >"$r/.gitignore"
printf 'CMAKE_BUILD_TYPE:STRING=Debug\nCMAKE_C_COMPILER:FILEPATH=/usr/bin/cc\n' \
    >"$r/build/CMakeCache.txt"
cd "$r"
git init -q .
git symbolic-ref HEAD refs/heads/master # upstream_base.sh fetches master
git config user.email t@t
git config user.name t
git add -A
git commit -q -m c0
stampf=$r/build/.velo-green-stamp

# 1. docs-only --fast and --land
printf 'more\n' >>docs/a.md
: >"$log"
out=$(sh tools/verify.sh --fast 2>&1) && rc=0 || rc=$?
check "docs-only --fast: green" [ "$rc" -eq 0 ]
check "docs-only --fast: says the docs tier" said 'docs tier'
check "docs-only --fast: ctest -R the doc gates" logged "ctest .*-R .*comment_hygiene"
check "docs-only --fast: no unrestricted ctest" sh -c "! grep '^ctest ' '$log' | grep -v -- ' -R ' | grep -q ."
check "docs-only --fast: no build" unlogged "cmake --build"
check "docs-only --fast: no tidy" unlogged "clang-tidy-diff"
check "docs-only --fast: docs-only stamp" grep -q " docs-only-head=$(git rev-parse HEAD)\$" "$stampf"
: >"$log"
out=$(sh tools/verify.sh --land 2>&1) && rc=0 || rc=$?
check "docs-only --land: green" [ "$rc" -eq 0 ]
check "docs-only --land: LAND GREEN" said 'LAND GREEN'
check "docs-only --land: no build" unlogged "cmake --build"
check "docs-only --land: never stamps" [ ! -f "$stampf" ]

# 2. a doc a built test reads builds first
git checkout -q -- .
printf '{"x": 1}\n' >docs/reports/declines-baseline.json
: >"$log"
sh tools/verify.sh --fast >/dev/null 2>&1 && rc=0 || rc=$?
check "baseline doc: green" [ "$rc" -eq 0 ]
check "baseline doc: builds" logged "cmake --build"
check "baseline doc: runs its census" logged "ctest .*-R .*decline_census"
git checkout -q -- .

# 3. the hook and the docs-only stamp
printf 'int f(void);\n' >src/f.c
git add src/f.c
git commit -q -m c1
printf 'more\n' >>docs/a.md
sh tools/verify.sh --fast >/dev/null 2>&1
git add docs/a.md
: >"$log"
out=$(sh .githooks/pre-commit 2>&1) && rc=0 || rc=$?
check "hook, docs-only stamp on its HEAD: passes" [ "$rc" -eq 0 ]
check "hook, docs-only stamp on its HEAD: skips" said 'STAMP matches'
check "hook, docs-only stamp on its HEAD: ran nothing" [ ! -s "$log" ]
git reset -q --soft HEAD~1
: >"$log"
out=$(sh .githooks/pre-commit 2>&1) && rc=0 || rc=$?
check "hook, same bits after a soft reset: no skip" unsaid 'STAMP matches'
check "hook, same bits after a soft reset: builds" logged "cmake --build"
check "hook, same bits after a soft reset: whole suite" sh -c "grep '^ctest ' '$log' | grep -v -- ' -R ' | grep -q ."
git reset -q --hard
git clean -qfd
# the same bits again, but `git rm --cached` stages a code deletion: the file
# is untracked now, so the stamp still matches; the staged plan must not
printf 'int f(void);\n' >src/f.c
git add src/f.c
git commit -q -m c1b
printf 'more\n' >>docs/a.md
sh tools/verify.sh --fast >/dev/null 2>&1
git add docs/a.md
git rm -q --cached src/f.c
: >"$log"
out=$(sh .githooks/pre-commit 2>&1) || true
check "hook, docs-only stamp + a staged code deletion: no skip" unsaid 'STAMP matches'
check "hook, docs-only stamp + a staged code deletion: builds" logged "cmake --build"
git reset -q --hard
git clean -qfd
rm -f "$stampf"

# 4. the hook with no stamp
printf 'more\n' >>NEWS.md
git add NEWS.md
printf 'int g;\n' >>src/main.c # unstaged: not part of the commit
: >"$log"
out=$(sh .githooks/pre-commit 2>&1) && rc=0 || rc=$?
check "hook, staged docs-only: passes" [ "$rc" -eq 0 ]
check "hook, staged docs-only: the docs tier" logged "ctest .*-R .*spdx_headers"
check "hook, staged docs-only: no build" unlogged "cmake --build"
check "hook, staged docs-only: no tidy" unlogged "clang-tidy-diff"
git add src/main.c
: >"$log"
sh .githooks/pre-commit >/dev/null 2>&1 || true
check "hook, staged code: builds" logged "cmake --build"
check "hook, staged code: whole suite" sh -c "grep '^ctest ' '$log' | grep -v -- ' -R ' | grep -q ."
git reset -q --hard

# 5. a code diff under --fast
printf 'int h;\n' >>src/main.c
: >"$log"
sh tools/verify.sh --fast >/dev/null 2>&1 || true
check "code --fast: builds" logged "cmake --build"
check "code --fast: whole suite (no -R)" sh -c "grep '^ctest ' '$log' | grep -v -- ' -R ' | grep -q ."
git checkout -q -- .

# 6. a deferred test CMake would still run stops the ladder before the suite:
# the shim lists fuzz_smoke (a nightly row this diff leaves deferred) for any
# -E, as ctest does when CMake rejects the exclude regex
printf 'int h;\n' >>src/main.c
printf 'fuzz_smoke\nsome_base_test\n' >"$sandbox/names.txt"
: >"$log"
out=$(SHIM_REJECT=1 SHIM_NAMES=$sandbox/names.txt sh tools/verify.sh --fast 2>&1) && rc=0 || rc=$?
check "deferred test still listed: red" [ "$rc" -ne 0 ]
check "deferred test still listed: names it" said 'would still run'
check "deferred test still listed: names the test" said 'fuzz_smoke'
check "deferred test still listed: no suite run" sh -c "! grep -q '^ctest ' '$log'"
: >"$sandbox/empty.txt"
: >"$log"
out=$(SHIM_NAMES=$sandbox/empty.txt sh tools/verify.sh --fast 2>&1) && rc=0 || rc=$?
check "empty ctest -N listing: red" [ "$rc" -ne 0 ]
check "empty ctest -N listing: says so" said 'listed no tests'
check "empty ctest -N listing: no suite run" sh -c "! grep -q '^ctest ' '$log'"
git checkout -q -- .

# 7. THE LANDING AXIS (user ruling 2026-11-19): a core diff wakes tsan, yet
# --land excludes tsan_build (a landing-skip case) and runs no tidy; --full
# runs it and tidies
mkdir -p src/velo/core
printf 'int k;\n' >src/velo/core/k.c
printf 'tsan_build\nsome_base_test\n' >"$sandbox/names.txt"
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt sh tools/verify.sh --land 2>&1) && rc=0 || rc=$?
check "core --land: green" [ "$rc" -eq 0 ]
check "core --land: the suite excludes tsan_build" logged "^ctest .*-E .*tsan_build"
check "core --land: green line names the landing skip" said 'landing-skip: tsan_build'
check "core --land: green line names the tidy owner" said "tidy: the lane's full ladder + nightly"
check "core --land: no tidy" unlogged "clang-tidy-diff"
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "core --full: green" [ "$rc" -eq 0 ]
check "core --full: tsan_build runs" sh -c "grep '^ctest ' '$log' | grep -v -- ' -N' | grep -q . && ! grep '^ctest ' '$log' | grep -q 'tsan_build'"
check "core --full: tidies" logged "clang-tidy-diff"
check "core --full: no landing skip named" unsaid 'landing-skip'
rm -rf src/velo

# 8. THE PLAN'S BASE (gitea #1443): an upstream clone is origin; the checker
# change is COMMITTED, so the tree is clean and a HEAD-based plan wakes nothing
git clone -q "$r" "$sandbox/up"
git remote add origin "$sandbox/up"
mkdir -p src/velo/lang
printf 'int tc;\n' >src/velo/lang/typecheck.c
git add src/velo/lang/typecheck.c
git commit -q -m c2
up_base=$(git rev-parse --short HEAD~1)
printf 'asan_checker_units\nsome_base_test\n' >"$sandbox/names.txt"
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "committed checker --full: green" [ "$rc" -eq 0 ]
check "committed checker --full: asan_checker_units not deferred" sh -c "grep '^ctest ' '$log' | grep -v -- ' -N' | grep -q . && ! grep '^ctest ' '$log' | grep -q 'asan_checker_units'"
check "committed checker --full: green line names the base" said "nightly wakes planned vs $up_base"
git remote remove origin
git update-ref -d refs/remotes/origin/master
git reset -q --hard HEAD~1

# 9. THE WEEKLY SET (DEC-SMOKE-7): --only is a modifier of a set tier (only
# --weekly), refused elsewhere; --weekly --only builds and runs the set's
# ctest pass alone, under context weekly, and never stamps; --full --weekly
# leaves the set out of the suite and runs it in a pass of its own; a run
# under VELO_WEEKLY_DEFER=1 leaves it out and says so.
parsed() { VELO_VERIFY_PARSE_ONLY=1 sh tools/verify.sh "$@" 2>/dev/null; }
check "args: --weekly --only" [ "$(parsed --weekly --only)" = "tier=full weekly=1 only=1 bdir=build" ]
check "args: --only --weekly b2" [ "$(parsed --only --weekly b2)" = "tier=full weekly=1 only=1 bdir=b2" ]
check "args: --full --weekly" [ "$(parsed --full --weekly)" = "tier=full weekly=1 only=0 bdir=build" ]
for a in "--fast --only" "--land --only" "--full --only" "--only" "--weekly --fast" "--land --weekly" "--bogus"; do
    # shellcheck disable=SC2086 # the words are the arguments
    check "args: $a is refused (2)" sh -c "VELO_VERIFY_PARSE_ONLY=1 sh tools/verify.sh $a >/dev/null 2>&1; [ \$? -eq 2 ]"
done
printf '# why\nw_one\nw_two\n' >tools/weekly_set.txt
printf 'w_one\nw_two\nsome_base_test\n' >"$sandbox/names.txt"
printf 'int w;\n' >src/w.c
: >"$log"
rm -f "$stampf"
wstats=$sandbox/weekly-stats.tsv
out=$(SHIM_NAMES=$sandbox/names.txt VELO_LADDER_STATS=$wstats sh tools/verify.sh --weekly --only 2>&1) && rc=0 || rc=$?
check "--weekly --only: green" [ "$rc" -eq 0 ]
check "--weekly --only: WEEKLY-ONLY GREEN, nothing else ran" said 'WEEKLY-ONLY GREEN (.*weekly set ran: 2; nothing else ran'
check "--weekly --only: never ALL GREEN" unsaid 'ALL GREEN'
check "--weekly --only: builds" logged "cmake --build"
check "--weekly --only: the set's pass" grep -qF -- '-R ^(w_one|w_two)$' "$log"
check "--weekly --only: no suite" sh -c "! grep '^ctest ' '$log' | grep -v -- ' -R ' | grep -q ."
check "--weekly --only: no format, no tidy" sh -c "! grep -qE '^(clang-format|clang-tidy-diff) ' '$log'"
check "--weekly --only: no stamp" [ ! -f "$stampf" ]
check "--weekly --only: no nightly plan" unsaid 'nightly set deferred'
check "--weekly --only: stats rows under context weekly, tier weekly" \
    sh -c "[ -s '$wstats' ] && ! awk -F'\t' '\$3 != \"weekly\" || \$4 != \"weekly\"' '$wstats' | grep -q ."
: >"$log"
rm -f "$wstats"
out=$(SHIM_NAMES=$sandbox/names.txt VELO_LADDER_STATS=$wstats sh tools/verify.sh --full --weekly 2>&1) && rc=0 || rc=$?
check "--full --weekly: green" [ "$rc" -eq 0 ]
check "--full --weekly: the suite leaves the set out" logged "^ctest .*-E .*w_one"
check "--full --weekly: the set's own pass" grep -qF -- '-R ^(w_one|w_two)$' "$log"
check "--full --weekly: green line says it ran" said 'ALL GREEN (.*weekly set ran: 2[;)]'
check "--full --weekly: the set's rung row is context and tier weekly" \
    sh -c "awk -F'\t' '\$5 == \"rung:weekly\" && \$3 == \"weekly\" && \$4 == \"weekly\"' '$wstats' | grep -q ."
check "--full --weekly: the other rows are not weekly" \
    sh -c "awk -F'\t' '\$5 == \"rung:build\" && \$4 != \"weekly\"' '$wstats' | grep -q ."
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt SHIM_FAIL='^(w_one|w_two)$' sh tools/verify.sh --full --weekly 2>&1) && rc=0 || rc=$?
check "--full --weekly, a red set: red" [ "$rc" -ne 0 ]
check "--full --weekly, a red set: the nightly's ctest-rung line" said 'FAILED at rung [0-9]* (ctest, the weekly set'
check "--full --weekly, a red set: the output is kept" said 'output is kept in' 
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt VELO_WEEKLY_DEFER=1 sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
# The nightly's weekly pass leaves the Mac's cases to the Mac (and only there).
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt VELO_LADDER_CONTEXT=nightly VELO_NIGHTLY_EXCLUDE='^(w_two)$' sh tools/verify.sh --full --weekly 2>&1) && rc=0 || rc=$?
check "nightly --full --weekly: the Mac's cases are excluded from the set's pass" \
    grep -qF -- '-R ^(w_one|w_two)$ -E ^(w_two)$' "$log"
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt VELO_LADDER_CONTEXT=lane VELO_NIGHTLY_EXCLUDE='^(w_two)$' sh tools/verify.sh --full --weekly 2>&1) && rc=0 || rc=$?
check "lane --full --weekly: no exclusion" sh -c "! grep -qF -- '-E ^(w_two)\$' '$log'"
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt VELO_WEEKLY_DEFER=1 sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "deferred: green" [ "$rc" -eq 0 ]
check "deferred: the suite leaves the set out" logged "^ctest .*-E .*w_two"
check "deferred: no pass of its own" sh -c "! grep -qF -- '-R ^(w_one' '$log'"
check "deferred: green line says so" said 'ALL GREEN (.*weekly set deferred: 2[;)]'
: >"$log"
out=$(SHIM_NAMES=$sandbox/names.txt sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "plain --full: the set is not singled out" sh -c "! grep -q 'w_one' '$log'"
rm -f tools/weekly_set.txt src/w.c

# 10. THE BOX CLOCK (tools/box_clocks.tsv): a factor other than the build
# dir's configures it again before the build and is named in the green line;
# this platform's own factor (1 on Linux) names nothing.
printf 'int k;\n' >src/k.c
mkdir -p build/tests
printf 'scale=1 scaled=0\n' >build/tests/box_clock.txt
: >"$log"
out=$(VELO_TEST_TIMEOUT_SCALE=3 VELO_SYSTEM_TIMEOUT_SCALE=3 VELO_PERF_SCALE=2 sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "box clock 3x: green" [ "$rc" -eq 0 ]
check "box clock 3x: a 1x build dir is configured again at 3x" logged "^cmake -B build.* scale=3\$"
check "box clock 3x: the green line names it" said 'ALL GREEN (.*box clock: ctest 3x, system 3x, perf 2x)'
mkdir -p build/tests
printf 'scale=1 scaled=0\n' >build/tests/box_clock.txt
: >"$log"
out=$(VELO_TEST_TIMEOUT_SCALE=1 VELO_SYSTEM_TIMEOUT_SCALE=1 VELO_PERF_SCALE=1 sh tools/verify.sh --full 2>&1) && rc=0 || rc=$?
check "box clock 1x: green" [ "$rc" -eq 0 ]
check "box clock 1x: no second configure" unlogged "^cmake -B build"
check "box clock 1x: the green line names none" unsaid 'box clock'
rm -rf src/k.c build/tests
printf 'more\n' >>docs/a.md
out=$(VELO_TEST_TIMEOUT_SCALE=3 sh tools/verify.sh --fast 2>&1) && rc=0 || rc=$?
check "box clock 3x, docs tier: the green line names it" said 'ALL GREEN (.*docs tier.*box clock: ctest 3x'
git checkout -q -- docs/a.md

if [ "$fail" -ne 0 ]; then
    echo "docs_tier_selftest: FAILED"
    exit 1
fi
echo "docs_tier_selftest: all ok"
