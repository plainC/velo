#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The end-to-end gate for velo_add_library() (EMB2). Registered as the ctest
# case `velo_cmake_library`.
#
# WHAT IT PROVES, and why each half needs proving separately:
#
#   1. A STRANGER'S PROJECT CAN CONSUME A .velo FILE. tests/cmake_lib/ is a
#      standalone CMake project — its own project() call, configured on its
#      own — and this script configures, BUILDS and RUNS it, diffing the host
#      binary's stdout exactly. Nothing short of running it is the proof:
#      tests/integration pins that the emitter's output compiles, and
#      `--emit-c` exiting 0 on C that does not compile is the recorded reason
#      an emission check cannot stand in for a build.
#
#   2. THE SOURCE EDGE. The .velo's exported constant is rewritten and the
#      project rebuilt WITHOUT reconfiguring; the host's output must change.
#      A missing DEPENDS here does not fail loudly — the build reports "up to
#      date" and links yesterday's library, which is this project's named
#      stale-generation trap.
#
#   3. THE COMPILER EDGE. The velo binary's mtime is advanced and the project
#      rebuilt; the emit step must run again. This is why the script works
#      against a COPY of the velo binary in its sandbox — touching the real
#      one would relink half the outer build, and rebuilding velo inside a
#      ctest case is out of proportion to what it shows. Touching is enough:
#      the edge under test is a file-modification-time dependency, and the
#      build tool consults nothing else.
#
#   4. FAILURE SURFACING. tests/cmake_lib/broken.velo replaces the source and
#      the build must FAIL, with velo's own diagnostic in the log and no host
#      binary produced — twice over, because the interesting failure is the
#      SECOND build: an emitter whose output survives its own failure gets
#      found "up to date" and linked, and the author reads an undefined
#      reference instead of the type error. Case 6/7 do this in a FRESH tree
#      and case 8 in one that already holds a good generated pair — which is
#      the only shape where "stale" is even possible, and the one the fresh
#      pair cannot see.
#      WHAT CASES 6 AND 7 DO NOT DISTINGUISH, measured rather than assumed:
#      replanting cmake/VeloEmitLib.cmake back into EMB1's `sh -c ... > out.c`
#      leaves all seven cases green, because this project's Makefile generator
#      emits `.DELETE_ON_ERROR:` and removes the truncated file for it. So
#      these two cases pin the OUTCOME (no stale library, velo's message
#      visible) and not the mechanism; the `-P` driver's own justification is
#      that it needs no shell, and that is pinned by the cross build instead.
#
# Everything happens in a mktemp sandbox on the SCRATCH VOLUME. The sample
# project's sources are COPIED there before the .velo is rewritten, so the gate
# can never edit the tree it is testing.
#
# Usage: cmake_lib_gate.sh <velo-binary> <velo-source-root> <include-dir> <runtime-libs>
#        <runtime-libs> is a ;-separated list, as CMake spells one.
# ENV:   VELO_CMAKE_LIB_MEM_KB  memory cap for each nested cmake/build step —
#                               RSS under the cgroup cage, address space under
#                               the `ulimit -v` fallback (tools/memcap.sh)
#                               (default 4194304 — a nested configure forks a
#                               compiler check, and 2 GiB is tight for that)
#        VELO_CMAKE_LIB_SECS    per-step wall clock (default 300)
set -eu

velo=$1
root=$2
incdir=$3
libs=$4

[ -x "$velo" ] || {
    echo "cmake_lib_gate: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
[ -d "$root/tests/cmake_lib" ] || {
    echo "cmake_lib_gate: no sample project under $root/tests/cmake_lib" >&2
    exit 2
}
command -v cmake >/dev/null 2>&1 || {
    echo "cmake_lib_gate: no cmake on PATH" >&2
    exit 2
}

. "$(dirname "$0")/memcap.sh"

mem_kb=${VELO_CMAKE_LIB_MEM_KB:-4194304}
secs=${VELO_CMAKE_LIB_SECS:-300}
velo_memcap_require_kb "$mem_kb" VELO_CMAKE_LIB_MEM_KB
# ...and the cage must be LEGAL for this binary — see tools/memcap.sh. This
# gate runs velo AND the unit it links, both of which carry velo_lang_rt's system
# dependencies, so an accel build under the `ulimit` fallback could start
# neither. It fails loudly there today, but with the wrong diagnosis.
velo_memcap_guard_binary "$velo"

# /var/tmp, not /tmp: this sandbox holds a CMake build tree, and build trees on
# the tmpfs are what killed a session on 2026-08-14.
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_cmake_lib_XXXXXX") || exit 2
trap 'rm -rf "$sandbox"' EXIT
trap 'rm -rf "$sandbox"; exit 130' INT
trap 'rm -rf "$sandbox"; exit 143' TERM

fails=0
cases=0
ok() {
    cases=$((cases + 1))
    printf 'ok   %s\n' "$1"
}
bad() {
    cases=$((cases + 1))
    fails=$((fails + 1))
    printf 'FAIL %s\n' "$1"
}

# A capped nested cmake step. Output goes to $sandbox/step.log, which the
# caller reads; the status comes back as this function's status.
step() {
    _rc=0
    velo_memcap_run_capped "$sandbox/.rc" "$mem_kb" "$secs" "$1" \
        >"$sandbox/step.log" 2>&1 || _rc=$?
    return $_rc
}

# The velo binary is COPIED so case 3 can touch it without disturbing the outer
# build. It carries its standard library embedded, so a copy is self-contained.
cp "$velo" "$sandbox/velo"
src=$sandbox/src
bld=$sandbox/build
mkdir -p "$src"
cp "$root/tests/cmake_lib/CMakeLists.txt" \
    "$root/tests/cmake_lib/greeter.velo" \
    "$root/tests/cmake_lib/host.c" "$src/"

configure() {
    step "cmake -S '$src' -B '$bld' \
              -DCMAKE_BUILD_TYPE=Debug \
              -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
              -DVELO_ROOT='$root' \
              -DVELO_EXECUTABLE='$sandbox/velo' \
              -DVELO_INCLUDE_DIR='$incdir' \
              -DVELO_RUNTIME_LIBRARIES='$libs'"
}

# --- case 1: configure, build, run ------------------------------------------
if configure; then
    ok "1 the sample project configures"
else
    bad "1 the sample project configures"
    cat "$sandbox/step.log"
    echo "cmake_lib_gate: nothing further can run" >&2
    exit 1
fi

if step "cmake --build '$bld'"; then
    ok "2 the sample project builds"
else
    bad "2 the sample project builds"
    cat "$sandbox/step.log"
    echo "cmake_lib_gate: nothing further can run" >&2
    exit 1
fi

# --- case 2b: the library's C compiles without contraction -----------------
# (the -ffp-contract=off the helper adds; a GNU-mode gcc ignores the pragma)
if sh "$root/tools/check_fp_contract_flags.sh" "$bld/compile_commands.json" \
    greeter.velo.dir/ >"$sandbox/fp.log" 2>&1; then
    ok "2b the library's C compiles with -ffp-contract=off"
else
    bad "2b the library's C compiles with -ffp-contract=off"
    cat "$sandbox/fp.log"
fi

# The exact expected output — every line, including the fault report, because
# a host that prints three right answers and a wrong fourth is the divergence
# class this repo pays most for.
#
# greet(5) = (5 + 1) * STEP; scale(9) = 9 / 2; pick(1) = the middle tier;
# numeric(7) = 1; greet_name = the str-in/str-out export through the host's
# result arena (gitea #350 S1); pick(9) is out of range and comes back as the
# type's zero
# with VELO_ERROR_INDEX_OUT_OF_RANGE (1304) positioned at the indexing
# statement. That line number is READ FROM THE SOURCE rather than written out
# here: it is a real observable of the fault contract, and pinning it to a
# literal would make every comment added to greeter.velo a test failure.
fault_line=$(grep -n 'v = tiers\[i\]' "$src/greeter.velo" | cut -d: -f1)
[ -n "$fault_line" ] || {
    echo "cmake_lib_gate: greeter.velo drifted — no 'v = tiers[i]'" >&2
    exit 2
}
expect_host() {
    printf 'greet(5)      = %s\nscale(9)      = 4.5\npick(1)       = 20\nis_numeric(7) = 1\ngreet_name    = hello, ada\npick(9)       = 0 (code 1304 at line %s)\n' \
        "$1" "$fault_line"
}

if step "'$bld/host'" &&
    [ "$(cat "$sandbox/step.log")" = "$(expect_host 42)" ]; then
    ok "3 the host binary runs and prints the expected values"
else
    bad "3 the host binary runs and prints the expected values"
    echo "    expected:"
    expect_host 42 | sed 's/^/      /'
    echo "    got:"
    sed 's/^/      /' "$sandbox/step.log"
fi

# --- case 4: the SOURCE dependency edge -------------------------------------
# No reconfigure — an edge that only survives a fresh configure is not an edge.
# Apple's make 3.81 keeps whole-second mtimes: an edit in the build's own
# second would read as up to date.
[ "$(uname -s)" != Darwin ] || sleep 1
sed -i 's/^const STEP: int = 7$/const STEP: int = 100/' "$src/greeter.velo"
if ! grep -q 'const STEP: int = 100' "$src/greeter.velo"; then
    bad "4 the STEP fixture could be rewritten (greeter.velo drifted)"
elif ! step "cmake --build '$bld'"; then
    bad "4 the project rebuilds after the .velo changed"
    cat "$sandbox/step.log"
elif step "'$bld/host'" &&
    [ "$(cat "$sandbox/step.log")" = "$(expect_host 600)" ]; then
    ok "4 editing the .velo re-emits (the SOURCE dependency edge)"
else
    bad "4 editing the .velo re-emits (the SOURCE dependency edge)"
    echo "    expected greet(5) = 600; the host prints:"
    sed 's/^/      /' "$sandbox/step.log"
fi

# --- case 5: the COMPILER dependency edge -----------------------------------
# A newer velo binary must re-run the emit even though no source moved. The
# COMMENT line ("velo --emit-lib greeter.velo") is the build tool's own report
# that the custom command executed; its absence is the failure.
sleep 1 # coarse mtime granularity: make the touch unambiguously newer
touch "$sandbox/velo"
if ! step "cmake --build '$bld'"; then
    bad "5 the project rebuilds after the compiler changed"
    cat "$sandbox/step.log"
elif grep -q 'velo --emit-lib greeter.velo' "$sandbox/step.log"; then
    ok "5 a newer velo re-emits (the COMPILER dependency edge)"
else
    bad "5 a newer velo re-emits (the COMPILER dependency edge)"
    echo "    the build did not re-run the emit step:"
    cat "$sandbox/step.log"
fi

# --- case 6: a source that does not compile fails the HOST's build ----------
# A FRESH build tree — which is the easy half. The generated .c and .h have
# never existed here, so nothing can be stale; case 8 covers the tree that
# already holds a good pair.
bsrc=$sandbox/bsrc
bbld=$sandbox/bbuild
mkdir -p "$bsrc"
cp "$root/tests/cmake_lib/CMakeLists.txt" "$root/tests/cmake_lib/host.c" "$bsrc/"
cp "$root/tests/cmake_lib/broken.velo" "$bsrc/greeter.velo"

if ! step "cmake -S '$bsrc' -B '$bbld' -DCMAKE_BUILD_TYPE=Debug \
               -DVELO_ROOT='$root' -DVELO_EXECUTABLE='$sandbox/velo' \
               -DVELO_INCLUDE_DIR='$incdir' \
               -DVELO_RUNTIME_LIBRARIES='$libs'"; then
    bad "6 the broken project configures (it must fail at BUILD time)"
    cat "$sandbox/step.log"
elif step "cmake --build '$bbld'"; then
    bad "6 a .velo that does not compile fails the host's build"
    echo "    the build SUCCEEDED; it must not"
    cat "$sandbox/step.log"
elif ! grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    bad "6 velo's diagnostic reaches the build log"
    echo "    the build failed, but not with velo's message:"
    cat "$sandbox/step.log"
elif [ -e "$bbld/host" ]; then
    bad "6 no host binary is produced from a broken source"
else
    ok "6 a broken .velo fails the build with velo's diagnostic, no binary"
fi

# --- case 7: and it keeps failing ------------------------------------------
# The stale-output class: a second build must fail identically rather than
# find an empty-but-newer generated .c "up to date" and link a library whose
# symbols do not exist. The distinguishing evidence is the MESSAGE — an
# undefined reference here would mean the emitter's failure had been laundered
# into a link error.
if step "cmake --build '$bbld'"; then
    bad "7 a second build of the broken project also fails"
elif grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    ok "7 a second build fails the same way (no stale generated unit)"
else
    bad "7 a second build fails with velo's diagnostic, not a link error"
    cat "$sandbox/step.log"
fi

# --- case 8: a source that BREAKS after a good build ------------------------
# THE REALISTIC SHAPE, and the only one where a stale generated pair can even
# exist: the $bld tree from cases 1-5 already holds a good greeter.c/greeter.h,
# and breaking the source must not leave them for the next build to find "up to
# date" and link. Cases 6/7 configure a fresh tree, where those files never
# existed, so they cannot see this at all.
#
# WHAT IT DOES NOT DO, measured rather than assumed: it does not distinguish
# cmake/VeloEmitLib.cmake from the alternatives. Replanting away its removal of
# the stale OUTPUTS keeps all eight green (the edited source is newer than the
# untouched outputs, so the command re-runs anyway), and so does reverting the
# whole emit step to EMB1's `sh -c ... > out.c` (this generator's
# `.DELETE_ON_ERROR:` removes the truncated file). This case pins the OUTCOME
# the user sees — velo's diagnostic, twice, and no refreshed binary — on a
# path nothing else executed, and it would go red on a build tool or emitter
# that left a usable output behind. It is not evidence for the `-P` driver;
# that one's justification is that it needs no shell.
#
# The host binary from case 4 is still sitting in $bld, so "no binary" is not
# the assertion here; "the binary did not change" is.
cp "$bld/host" "$sandbox/host.before" 2>/dev/null || :
[ "$(uname -s)" != Darwin ] || sleep 1 # whole-second mtimes, as in case 4
cp "$root/tests/cmake_lib/broken.velo" "$src/greeter.velo"
if step "cmake --build '$bld'"; then
    bad "8 breaking an already-built source fails the build"
    cat "$sandbox/step.log"
elif ! grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    bad "8 velo's diagnostic reaches the build log"
    echo "    the build failed, but not with velo's message:"
    sed 's/^/      /' "$sandbox/step.log"
elif step "cmake --build '$bld'"; then
    bad "8 the SECOND build after breaking it also fails"
    echo "    it succeeded — a stale generated unit was found up to date:"
    sed 's/^/      /' "$sandbox/step.log"
elif ! grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    bad "8 the second build fails with velo's diagnostic, not a link error"
    sed 's/^/      /' "$sandbox/step.log"
elif [ -f "$sandbox/host.before" ] && ! cmp -s "$bld/host" "$sandbox/host.before"; then
    bad "8 the stale host binary was replaced by a broken build"
else
    ok "8 breaking a built source fails twice over, leaving nothing stale"
fi

# THE COUNT IS ASSERTED, not just printed. Every case above is guarded by an
# if/elif chain, so an edit that drops or short-circuits a block would simply
# report fewer cases and still exit 0 — a suite that quietly shrinks is the
# same defect as one that cannot fail.
echo "cmake_lib_gate: $cases cases, $fails failed"
if [ "$cases" -ne 9 ]; then
    echo "cmake_lib_gate: expected 9 cases, ran $cases" >&2
    exit 1
fi
[ "$fails" -eq 0 ] || exit 1
exit 0
