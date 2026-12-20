#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/tsan_lang.sh, ctest case `tsan_lang_tooling`: a FAKE
# build-tsan whose test_lang_* tests are shell stubs, so the gate's arms are
# proven without the real sanitizer build:
#   1. a clean test passes; TEETH: a test that prints "WARNING:
#      ThreadSanitizer" and exits 0 FAILS the shard, and so does a nonzero exit
#   2. a test still running near its clock is killed (124), backtraced into the
#      rows file by a fake gdb, and fails the shard
#   3. the shards partition the sorted list exactly (every test once)
#   4. a present-but-not-SanitizeThread dir fails loudly (1); a missing dir
#      skips (77); a bad shard exits 2
# Never a timing, and never the real build-tsan/.
# Usage: tsan_lang_selftest.sh <repo-root>
set -eu

[ $# -ge 1 ] || { echo "usage: tsan_lang_selftest.sh <repo-root>" >&2; exit 2; }
root=$1
gate=$root/tools/tsan_lang.sh
command -v cmake >/dev/null 2>&1 && command -v ctest >/dev/null 2>&1 || {
    echo "tsan_lang_selftest: SKIP -- no cmake/ctest"
    exit 77
}
command -v python3 >/dev/null 2>&1 || {
    echo "tsan_lang_selftest: SKIP -- no python3"
    exit 77
}
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_tsan_lang_selftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
VELO_SCRATCH=$tmp/scratch
export VELO_SCRATCH
mkdir -p "$VELO_SCRATCH"
fail=0
check() { # name test-command...
    name=$1
    shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fail=1; fi
}

src=$tmp/src
mkdir -p "$src" "$tmp/b/src"
cat >"$src/CMakeLists.txt" <<'EOT'
cmake_minimum_required(VERSION 3.20)
project(fl NONE)
enable_testing()
add_test(NAME test_lang_a COMMAND sh -c "true")
add_test(NAME test_lang_report COMMAND sh -c "echo 'WARNING: ThreadSanitizer: data race' >&2")
add_test(NAME test_lang_exit COMMAND sh -c "exit 3")
add_test(NAME test_lang_hang COMMAND sh -c "exec sleep 60")
add_test(NAME test_lang_env COMMAND sh -c "test \"$X_ENV\" = yes && test \"$X_PATH\" = /a:/b && test \"$(pwd)\" = \"${CMAKE_BINARY_DIR}/wd\"")
set_tests_properties(test_lang_env PROPERTIES ENVIRONMENT "X_ENV=yes"
    ENVIRONMENT_MODIFICATION "X_PATH=path_list_prepend:/a;X_PATH=path_list_append:/b"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/wd")
add_test(NAME test_lang_willfail COMMAND sh -c "true")
set_tests_properties(test_lang_willfail PROPERTIES WILL_FAIL TRUE)
add_test(NAME test_lang_p1 COMMAND sh -c "true")
add_test(NAME test_lang_p2 COMMAND sh -c "true")
add_test(NAME test_lang_p3 COMMAND sh -c "true")
add_test(NAME test_lang_p4 COMMAND sh -c "true")
add_test(NAME test_lang_p5 COMMAND sh -c "true")
EOT
cmake -S "$src" -B "$tmp/b" -DCMAKE_BUILD_TYPE:STRING=SanitizeThread >/dev/null
mkdir -p "$tmp/b/wd"
printf '#!/bin/sh\nexit 0\n' >"$tmp/b/src/velo"
chmod +x "$tmp/b/src/velo"
printf '#!/bin/sh\necho "#0  0x0000 in fake_wait () from gdb"\nexit 0\n' >"$tmp/gdb"
chmod +x "$tmp/gdb"

run() { # names shard [env...]: the gate on the fake build, output in $tmp/out
    _n=$1
    _s=$2
    shift 2
    rc=0
    env "$@" VELO_TSAN_LANG_NAMES="$_n" sh "$gate" "$root" "$_s" "$tmp/b" \
        >"$tmp/out" 2>&1 || rc=$?
}
said() { grep -q -- "$1" "$tmp/out"; }

run '^test_lang_a$' 1/1
check "a clean test passes the shard" [ "$rc" -eq 0 ]
check "a clean test is named ok" said 'ok: test_lang_a'

run '^test_lang_report$' 1/1
check "a ThreadSanitizer report fails the shard (teeth)" [ "$rc" -eq 1 ]
check "the report is named" said 'FAIL: test_lang_report: 1 ThreadSanitizer'

run '^test_lang_exit$' 1/1
check "a nonzero exit fails the shard" [ "$rc" -eq 1 ]
check "the exit is named" said 'FAIL: test_lang_exit: exit 3'

run '^test_lang_hang$' 1/1 VELO_TSAN_ROW_SECS=8 VELO_TSAN_BT_SECS=4 \
    VELO_TSAN_GDB="$tmp/gdb"
check "a hung test fails the shard on its clock" [ "$rc" -eq 1 ]
check "the clock is named" said 'exit 124'
rows=$(ls "$VELO_SCRATCH"/tsan_lang.*.rows | head -n 1)
check "the hung test was backtraced into the rows file" \
    grep -q 'backtrace of test_lang_hang' "$rows"
check "the backtrace has its stack lines" grep -q 'bt| #0 ' "$rows"

# the row's environment, its modifications and its directory are ctest's; a
# property the script does not model is refused, never ignored
run '^test_lang_env$' 1/1
check "ENVIRONMENT, ENVIRONMENT_MODIFICATION and WORKING_DIRECTORY reach the test" \
    [ "$rc" -eq 0 ]
run '^test_lang_willfail$' 1/1
check "an unmodelled WILL_FAIL is refused" [ "$rc" -eq 1 ]
check "the property is named" said 'WILL_FAIL'

# the shards partition the five passing tests exactly
: >"$tmp/seen"
for k in 1 2 3; do
    run '^test_lang_p' "$k/3"
    check "shard $k/3 passes" [ "$rc" -eq 0 ]
    sed -n 's/^tsan_lang: ok: \(test_lang_p[0-9]\) .*/\1/p' "$tmp/out" \
        >>"$tmp/seen"
done
check "the shards cover every test exactly once" \
    [ "$(LC_ALL=C sort "$tmp/seen" | paste -sd' ' -)" = "test_lang_p1 test_lang_p2 test_lang_p3 test_lang_p4 test_lang_p5" ]

# environment arms
mkdir -p "$tmp/dbg/src"
printf 'CMAKE_BUILD_TYPE:STRING=Debug\n' >"$tmp/dbg/CMakeCache.txt"
: >"$tmp/dbg/CTestTestfile.cmake"
rc=0
sh "$gate" "$root" 1/1 "$tmp/dbg" >"$tmp/out" 2>&1 || rc=$?
check "a Debug dir fails loudly (1)" [ "$rc" -eq 1 ]
rc=0
sh "$gate" "$root" 1/1 "$tmp/none" >"$tmp/out" 2>&1 || rc=$?
check "a missing dir skips (77)" [ "$rc" -eq 77 ]
rc=0
sh "$gate" "$root" 4/3 "$tmp/b" >"$tmp/out" 2>&1 || rc=$?
check "K > N is a usage error (2)" [ "$rc" -eq 2 ]

if [ "$fail" -ne 0 ]; then
    echo "tsan_lang_selftest: FAILED"
    exit 1
fi
echo "tsan_lang_selftest: ok"
