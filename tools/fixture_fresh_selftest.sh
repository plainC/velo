#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the two halves of "a fixture-built tree is never stale"
# (gitea #1672: a ladder cut asan_build out with -E, kept asan_checker_units,
# and the case ran a build-asan test binary built from another tree):
#   1. tools/ctest_exclude.sh never excludes a fixture's setup or cleanup test
#      that a running test requires (transitively), and still excludes it
#      when every requirer is excluded too; a real `ctest -N -E` of its output
#      lists the setup
#   2. tools/asan_rebuild.sh and tools/ubsan_rebuild.sh stamp the tree they
#      built (one helper, tools/build_stamp.sh), and `--check`, the readers
#      (parity-asan/-ubsan, small_stack_asan, memory_report: exit status and
#      message) and tools/asan_runtime_tier.sh under VELO_ASAN_NO_REBUILD=1 refuse a dir
#      built from another tree: a later commit (the ticket shape), an
#      unstaged edit, a new untracked source, a missing stamp, a failed
#      rebuild; a docs edit is not a build input; a hand run rebuilds
# Throwaway CMake projects (LANGUAGES NONE: nothing compiles) and a throwaway
# git repo under the scratch root; never touches the repo.
set -eu
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX GIT_OBJECT_DIRECTORY \
    GIT_COMMON_DIR 2>/dev/null || true
here=$(cd "$(dirname "$0")" && pwd)
. "$here/scratch_root.sh"
command -v cmake >/dev/null 2>&1 && command -v ctest >/dev/null 2>&1 || {
    echo "fixture_fresh_selftest: SKIP -- no cmake/ctest"
    exit 77
}
sandbox=$(mktemp -d "$VELO_SCRATCH/fixture-fresh-selftest.XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fail=0
check() { # name test-command...
    name=$1
    shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fail=1; fi
}

# 1. the fixture graph: s0 sets up f0; s1 needs f0 and sets up f1; user needs
# f1 and has a cleanup c1; other is unrelated
p=$sandbox/fx
mkdir -p "$p"
cat >"$p/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.20)
project(fx NONE)
enable_testing()
add_test(NAME s0 COMMAND true)
set_tests_properties(s0 PROPERTIES FIXTURES_SETUP f0)
add_test(NAME s1 COMMAND true)
set_tests_properties(s1 PROPERTIES FIXTURES_SETUP f1 FIXTURES_REQUIRED f0)
add_test(NAME c1 COMMAND true)
set_tests_properties(c1 PROPERTIES FIXTURES_CLEANUP f1)
add_test(NAME user COMMAND true)
set_tests_properties(user PROPERTIES FIXTURES_REQUIRED f1)
add_test(NAME other COMMAND true)
EOF
cmake -S "$p" -B "$p/b" >/dev/null
excl() { sh "$here/ctest_exclude.sh" "$p/b" "$1" 2>"$sandbox/err"; }
runs() { # runs <-E argument>: the names `ctest -N -E` keeps
    if [ -n "$1" ]; then
        ctest --test-dir "$p/b" -N -E "$1"
    else
        ctest --test-dir "$p/b" -N
    fi | sed -n 's/^ *Test *#[0-9]*: //p' | sort | tr '\n' ' '
}
E=$(excl '^(s0|s1|c1|other)$')
check "a running requirer keeps its setups and cleanup (transitively)" \
    [ "$(runs "$E")" = "c1 s0 s1 user " ]
check "the kept setup is named on stderr" \
    grep -q 'keeps s1, fixture f1 of user' "$sandbox/err"
E=$(excl '^(s0|s1|c1|user)$')
check "no running requirer: the setups stay excluded" \
    [ "$(runs "$E")" = "other " ]
E=$(excl '^s1$')
check "an ERE of only a required setup excludes nothing" [ -z "$E" ]

# 2. the build stamp: a repo with the real scripts and a fake ASan dir (an
# empty NONE project whose cache carries the flag, whose one test marks a file)
r=$sandbox/r
mkdir -p "$r/tools" "$r/src" "$r/tests/unit" "$r/docs" "$sandbox/asrc"
printf '# guide\n' >"$r/docs/velo-for-agents.md"
for f in asan_rebuild.sh ubsan_rebuild.sh build_stamp.sh \
    asan_runtime_tier.sh capped_build.sh memcap.sh parity-asan.sh \
    parity-ubsan.sh small_stack_asan.sh memory_report.sh cuda_gate.sh \
    runtime_archives.sh scratch_root.sh parity_lib_path.sh \
    report_preamble.sh; do
    cp "$here/$f" "$r/tools/$f"
done
printf 'int a;\n' >"$r/src/a.c"
printf 'int t;\n' >"$r/tests/unit/t.c"
printf '# d\n' >"$r/docs/d.md"
printf 'build-asan/\nbuild-ubsan/\nbuild/\n' >"$r/.gitignore"
mark=$sandbox/ran
cat >"$sandbox/asrc/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.20)
project(fa NONE)
enable_testing()
add_test(NAME test_lang_codegen_pysmall COMMAND sh -c "touch '$mark'")
EOF
cmake -S "$sandbox/asrc" -B "$r/build-asan" --no-warn-unused-cli \
    -DCMAKE_C_FLAGS=-fsanitize=address >/dev/null
cmake -S "$sandbox/asrc" -B "$r/build-ubsan" --no-warn-unused-cli \
    -DCMAKE_C_FLAGS=-fsanitize=undefined >/dev/null
# the readers' own prerequisites: runtime archives and an instrumented velo
# that does nothing, so a reader that gets past its stamp check ends on
# something else, never on the check
for d in "$r/build-asan" "$r/build-ubsan"; do
    mkdir -p "$d/src"
    for a in libvelo_lang_rt.a libvelo_lib.a libvelo_core.a; do
        : >"$d/src/$a"
    done
    printf '#!/bin/sh\nexit 7\n' >"$d/src/velo"
    chmod +x "$d/src/velo"
done
mkdir -p "$r/build/src"
cp "$r/build-asan/src/velo" "$r/build/src/velo"
printf 'int main(void) { return 0; }\n' >"$r/prog.velo"
cd "$r"
git init -q .
git config user.email t@t
git config user.name t
git add -A
git commit -q -m a
unset VELO_ASAN_BUILD VELO_ASAN_NO_REBUILD VELO_ASAN_BUILD_J \
    VELO_UBSAN_BUILD VELO_UBSAN_BUILD_J 2>/dev/null || true

# a reader stopped at the stamp check says REFUSED on stderr; one that got
# past it ends on something else (the fake velo exits 7)
refused() { # exit-code command...: that exit status AND REFUSED on stderr
    want=$1
    shift
    rc=0
    "$@" >/dev/null 2>"$sandbox/err" || rc=$?
    [ "$rc" -eq "$want" ] && grep -q REFUSED "$sandbox/err"
}
not_refused() { # exit-code command...
    shift
    rc=0
    "$@" >/dev/null 2>"$sandbox/err" || rc=$?
    ! grep -q REFUSED "$sandbox/err"
}
readers() { # expectation (refused|not_refused) label
    check "$2: parity-asan.sh $1" "$1" 2 sh tools/parity-asan.sh prog.velo
    check "$2: parity-ubsan.sh $1" "$1" 2 sh tools/parity-ubsan.sh prog.velo
    check "$2: small_stack_asan.sh $1" "$1" 1 sh tools/small_stack_asan.sh
    check "$2: small_stack_asan.sh without a cage $1" "$1" 1 env \
        VELO_MEMCAP_NO_SCOPE=1 sh tools/small_stack_asan.sh
    if [ "$mr_ok" != 1 ]; then
        echo "skip - $2: memory_report.sh (no LSan, cage or GNU time)"
    else
        check "$2: memory_report.sh $1" "$1" 1 sh tools/memory_report.sh \
            --build-dir build --out "$sandbox/mr" prog.velo
    fi
}
# cuda_gate.sh needs a GPU to run: a presence pin on its stamp call only
check "cuda_gate.sh asks the stamp (presence pin)" grep -q \
    'build_stamp.sh" check asan' "$here/cuda_gate.sh"
mr_ok=0
if (. "$here/memcap.sh" &&
    velo_memcap_have_lsan && velo_memcap_have_cage &&
    velo_memcap_have_gnu_time) >/dev/null 2>&1; then
    mr_ok=1
fi
fresh() { sh tools/asan_rebuild.sh --check 2>"$sandbox/err"; }
stale() { ! sh tools/asan_rebuild.sh --check 2>"$sandbox/err"; }
said() { grep -q -- "$1" "$sandbox/err"; }

check "no stamp yet: --check refuses" stale
check "no stamp yet: says so" said 'no build stamp'
check "no stamp yet: --check names the rebuild" said 'tools/asan_rebuild.sh'
ustale() { ! sh tools/ubsan_rebuild.sh --check 2>"$sandbox/err"; }
ufresh() { sh tools/ubsan_rebuild.sh --check 2>"$sandbox/err"; }
check "no ubsan stamp yet: --check refuses" ustale
check "no ubsan stamp yet: names the rebuild" said 'tools/ubsan_rebuild.sh'
readers refused "no stamp yet"
check "a rebuild succeeds" sh -c 'sh tools/asan_rebuild.sh >/dev/null 2>&1'
check "an ubsan rebuild succeeds" sh -c \
    'sh tools/ubsan_rebuild.sh >/dev/null 2>&1'
check "the rebuilt tree: --check passes" fresh
check "the rebuilt tree: ubsan --check passes" ufresh
readers not_refused "the rebuilt tree"
rm -f "$mark"
check "the rebuilt tree: the no-rebuild tier runs" sh -c \
    'VELO_ASAN_NO_REBUILD=1 sh tools/asan_runtime_tier.sh hoist >/dev/null 2>&1'
check "the rebuilt tree: its test ran" [ -f "$mark" ]

# the ticket's shape: a commit changes a test source after the build
printf 'int t2;\n' >>tests/unit/t.c
git commit -q -am b
check "a later commit: --check refuses" stale
check "a later commit: says STALE" said 'is STALE'
check "a later commit: ubsan --check refuses" ustale
readers refused "a later commit"
rm -f "$mark"
rc=0
VELO_ASAN_NO_REBUILD=1 sh tools/asan_runtime_tier.sh hoist \
    >/dev/null 2>"$sandbox/err" || rc=$?
check "a later commit: the no-rebuild tier exits 1" [ "$rc" -eq 1 ]
check "a later commit: the tier says REFUSED" said 'REFUSED'
check "a later commit: the tier ran no test" [ ! -f "$mark" ]
check "a hand tier run rebuilds and runs" sh -c \
    'sh tools/asan_runtime_tier.sh hoist >/dev/null 2>&1'
check "a hand tier run: its test ran" [ -f "$mark" ]
check "after the hand run: --check passes" fresh
check "an ubsan hand rebuild succeeds" sh -c \
    'sh tools/ubsan_rebuild.sh >/dev/null 2>&1'
readers not_refused "after the hand rebuilds"

printf 'int a2;\n' >>src/a.c
check "an unstaged edit: --check refuses" stale
git checkout -q -- src/a.c
check "the edit reverted: --check passes" fresh
printf 'int b;\n' >src/b.c
check "a new untracked source: --check refuses" stale
rm -f src/b.c
printf 'more\n' >>docs/d.md
check "a docs edit is not a build input: --check passes" fresh
git checkout -q -- docs/d.md
printf 'more\n' >>docs/velo-for-agents.md
check "an embedded doc is a build input: --check refuses" stale
git checkout -q -- docs/velo-for-agents.md
check "the embedded doc reverted: --check passes" fresh

rc=0
VELO_ASAN_BUILD_J=x sh tools/asan_rebuild.sh >/dev/null 2>&1 || rc=$?
check "a failed rebuild fails" [ "$rc" -ne 0 ]
check "a failed rebuild leaves no stamp: --check refuses" stale
rc=0
VELO_UBSAN_BUILD_J=x sh tools/ubsan_rebuild.sh >/dev/null 2>&1 || rc=$?
check "a failed ubsan rebuild fails" [ "$rc" -ne 0 ]
check "a failed ubsan rebuild leaves no stamp: --check refuses" ustale

if [ "$fail" -ne 0 ]; then
    echo "fixture_fresh_selftest: FAILED"
    exit 1
fi
echo "fixture_fresh_selftest: all ok"
