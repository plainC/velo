#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The end-to-end gate for velo_add_executable() (cmake/VeloApp.cmake).
# Registered as the ctest case `velo_cmake_app`.
#
# tests/cmake_app/ is a standalone CMake project. This script configures,
# builds and RUNS it (stdout and exit status exact), checks the executable
# against `velo --emit-exe` and the VM, pins the source, imported-module and
# compiler dependency edges, checks that a program that does not compile fails the
# build with velo's diagnostic, and packages it with CPack: `cpack -G TGZ`
# always, `cpack -G DEB` where dpkg-deb exists.
#
# ONE PROGRAM ENTRY: the helper reads tests/system/codegen_driver.c from the
# source tree, the file src/CMakeLists.txt embeds for `velo --emit-exe`.
# Case 1 fails if either names another file; case 4 compares what the two
# routes build.
#
# Everything happens in a mktemp sandbox on the scratch volume; the sample's
# sources are copied there before any is rewritten.
#
# Usage: cmake_app_gate.sh <velo-binary> <velo-source-root> <include-dir> <runtime-libs>
#        <runtime-libs> is a ;-separated list, as CMake spells one.
# ENV:   VELO_CMAKE_LIB_MEM_KB / VELO_CMAKE_LIB_SECS: the knobs of
#        tools/cmake_lib_gate.sh, shared on purpose (the same nested steps).
set -eu

velo=$1
root=$2
incdir=$3
libs=$4

[ -x "$velo" ] || {
    echo "cmake_app_gate: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
[ -d "$root/tests/cmake_app" ] || {
    echo "cmake_app_gate: no sample project under $root/tests/cmake_app" >&2
    exit 2
}
for tool in cmake cpack tar; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "cmake_app_gate: no $tool on PATH" >&2
        exit 2
    }
done

. "$(dirname "$0")/memcap.sh"

mem_kb=${VELO_CMAKE_LIB_MEM_KB:-4194304}
secs=${VELO_CMAKE_LIB_SECS:-300}
velo_memcap_require_kb "$mem_kb" VELO_CMAKE_LIB_MEM_KB
velo_memcap_guard_binary "$velo"

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_cmake_app_XXXXXX") || exit 2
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

# A capped step; output to $sandbox/step.log, status as the function's.
step() {
    _rc=0
    velo_memcap_run_capped "$sandbox/.rc" "$mem_kb" "$secs" "$1" \
        >"$sandbox/step.log" 2>&1 || _rc=$?
    return $_rc
}

# A copy of velo, so case 7 can touch it without disturbing the outer build.
cp "$velo" "$sandbox/velo"
src=$sandbox/src
bld=$sandbox/build
mkdir -p "$src"
cp "$root/tests/cmake_app/CMakeLists.txt" "$root/tests/cmake_app/hello.velo" \
    "$root/tests/cmake_app/greeting.velo" "$src/"

configure() {
    step "cmake -S '$1' -B '$2' \
              -DCMAKE_BUILD_TYPE=Debug \
              -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
              -DVELO_ROOT='$root' \
              -DVELO_EXECUTABLE='$sandbox/velo' \
              -DVELO_INCLUDE_DIR='$incdir' \
              -DVELO_RUNTIME_LIBRARIES='$libs'"
}

# --- case 1: one program entry ----------------------------------------------
driver=tests/system/codegen_driver.c
if grep -qF 'set(_driver "${_velo_root}/tests/system/codegen_driver.c")' \
    "$root/cmake/VeloApp.cmake" &&
    grep -q "EMBED_IN=\${CMAKE_SOURCE_DIR}/$driver" "$root/src/CMakeLists.txt"; then
    ok "1 the helper and --emit-exe read the one program entry ($driver)"
else
    bad "1 the helper and --emit-exe read the one program entry ($driver)"
fi

# --- cases 2-3: configure and build ----------------------------------------
if configure "$src" "$bld"; then
    ok "2 the sample project configures"
else
    bad "2 the sample project configures"
    cat "$sandbox/step.log"
    echo "cmake_app_gate: nothing further can run" >&2
    exit 1
fi
if step "cmake --build '$bld'"; then
    ok "3 the sample project builds"
else
    bad "3 the sample project builds"
    cat "$sandbox/step.log"
    echo "cmake_app_gate: nothing further can run" >&2
    exit 1
fi

# --- case 3b: the program's C compiles without contraction ------------------
# (the -ffp-contract=off the helper adds; a GNU-mode gcc ignores the pragma)
if sh "$root/tools/check_fp_contract_flags.sh" "$bld/compile_commands.json" \
    hello.velo.dir/ >"$sandbox/fp.log" 2>&1; then
    ok "3b the program's C compiles with -ffp-contract=off"
else
    bad "3b the program's C compiles with -ffp-contract=off"
    cat "$sandbox/fp.log"
fi

# --- case 4: it runs, and as --emit-exe and the VM do ----------------------
expect() {
    printf 'hello, %s\n' "$@"
}
run_rc=0
step "'$bld/hello' ada 'grace hopper'" || run_rc=$?
cp "$sandbox/step.log" "$sandbox/app.out"
exe_rc=0
if step "cd '$sandbox' && '$sandbox/velo' --quiet --emit-exe -o '$sandbox/direct' '$src/hello.velo'"; then
    step "'$sandbox/direct' ada 'grace hopper'" || exe_rc=$?
    cp "$sandbox/step.log" "$sandbox/direct.out"
else
    exe_rc=-1
    : >"$sandbox/direct.out"
fi
vm_rc=0
step "'$sandbox/velo' --quiet '$src/hello.velo' ada 'grace hopper'" || vm_rc=$?
if [ "$run_rc" -eq 42 ] &&
    [ "$(cat "$sandbox/app.out")" = "$(expect ada 'grace hopper')" ] &&
    [ "$exe_rc" -eq 42 ] && cmp -s "$sandbox/app.out" "$sandbox/direct.out" &&
    [ "$vm_rc" -eq 42 ] && cmp -s "$sandbox/app.out" "$sandbox/step.log"; then
    ok "4 the app prints its greetings and exits 42, as --emit-exe and the VM"
else
    bad "4 the app prints its greetings and exits 42, as --emit-exe and the VM"
    echo "    rc: app $run_rc, --emit-exe $exe_rc, vm $vm_rc (want 42)"
    sed 's/^/      app: /' "$sandbox/app.out"
    sed 's/^/      exe: /' "$sandbox/direct.out"
fi

# --- case 4b: both routes link with section gc -----------------------------
# A program keeps only the runtime it reaches (docs/dev/build-options.md):
# the helper's generated build and --emit-exe's compiler line both say so.
if [ "$(uname -s)" = Darwin ]; then
    gc_link=-dead_strip
else
    gc_link=--gc-sections
fi
cat >"$sandbox/cc-log" <<'CCLOG'
#!/bin/sh
printf '%s\n' "$@" >"${0%/*}/cc-args"
exec "${CC:-cc}" "$@"
CCLOG
chmod +x "$sandbox/cc-log"
helper_gc=no
if grep -rqs -e "$gc_link" "$bld/CMakeFiles/hello.dir" "$bld/build.ninja" &&
    grep -rqs -e -ffunction-sections "$bld/CMakeFiles/hello.dir" \
        "$bld/build.ninja"; then
    helper_gc=yes
fi
exe_gc=no
if step "cd '$sandbox' && VELO_CC='$sandbox/cc-log' '$sandbox/velo' --quiet --emit-exe -o '$sandbox/direct-gc' '$src/hello.velo'" &&
    grep -q -e "$gc_link" "$sandbox/cc-args" &&
    grep -qx -e -ffunction-sections "$sandbox/cc-args"; then
    exe_gc=yes
fi
if [ "$helper_gc" = yes ] && [ "$exe_gc" = yes ]; then
    ok "4b velo_add_executable and --emit-exe link with section gc"
else
    bad "4b velo_add_executable and --emit-exe link with section gc"
    echo "    helper: $helper_gc, --emit-exe: $exe_gc (want $gc_link and -ffunction-sections)"
fi

# --- case 5: the SOURCE edge ------------------------------------------------
[ "$(uname -s)" != Darwin ] || sleep 1
sed 's/^const GREETING_BASE: int = 0$/const GREETING_BASE: int = 10/' \
    "$src/hello.velo" >"$sandbox/hello.edit"
cp "$sandbox/hello.edit" "$src/hello.velo"
run_rc=0
if ! grep -q 'GREETING_BASE: int = 10' "$src/hello.velo"; then
    bad "5 the GREETING_BASE fixture could be rewritten (hello.velo drifted)"
elif ! step "cmake --build '$bld'"; then
    bad "5 the project rebuilds after the .velo changed"
    cat "$sandbox/step.log"
else
    step "'$bld/hello'" || run_rc=$?
    if [ "$run_rc" -eq 50 ]; then
        ok "5 editing the .velo re-emits (the SOURCE dependency edge)"
    else
        bad "5 editing the .velo re-emits (the SOURCE dependency edge)"
        echo "    want exit 50, got $run_rc"
    fi
fi

# --- case 6: an IMPORTED module is an edge too ------------------------------
[ "$(uname -s)" != Darwin ] || sleep 1
sed 's/^    return 40$/    return 60/' "$src/greeting.velo" >"$sandbox/greeting.edit"
cp "$sandbox/greeting.edit" "$src/greeting.velo"
run_rc=0
if ! grep -q 'return 60' "$src/greeting.velo"; then
    bad "6 the greeting fixture could be rewritten (greeting.velo drifted)"
elif ! step "cmake --build '$bld'"; then
    bad "6 the project rebuilds after an imported module changed"
    cat "$sandbox/step.log"
else
    step "'$bld/hello'" || run_rc=$?
    if [ "$run_rc" -eq 70 ]; then
        ok "6 editing an imported module re-emits"
    else
        bad "6 editing an imported module re-emits"
        echo "    want exit 70, got $run_rc (a stale executable)"
    fi
fi

# --- case 6b: a REMOVED module re-emits and fails ---------------------------
# The module list is an edge too: with greeting.velo gone the build must fail
# with velo's diagnostic, not keep the old executable; once it is back the
# build succeeds again (so case 7 starts from an up-to-date tree).
# macOS's make compares mtimes at one-second resolution: the rewritten
# modules.list must not land in the second case 6's emit finished in.
[ "$(uname -s)" != Darwin ] || sleep 1
mv "$src/greeting.velo" "$sandbox/greeting.away"
removed_rc=0
step "cmake --build '$bld'" || removed_rc=$?
cp "$sandbox/step.log" "$sandbox/removed.log"
mv "$sandbox/greeting.away" "$src/greeting.velo"
if [ "$removed_rc" -eq 0 ]; then
    bad "6b removing an imported module fails the build"
    echo "    the build SUCCEEDED with the module gone (a stale executable)"
elif ! grep -q "velo --emit-c failed" "$sandbox/removed.log"; then
    bad "6b removing an imported module fails with velo's diagnostic"
    sed 's/^/      /' "$sandbox/removed.log"
elif ! step "cmake --build '$bld'"; then
    bad "6b the build recovers once the module is back"
    cat "$sandbox/step.log"
else
    ok "6b removing an imported module fails the build; restoring it recovers"
fi

# --- case 7: the COMPILER edge ----------------------------------------------
sleep 1
touch "$sandbox/velo"
if ! step "cmake --build '$bld'"; then
    bad "7 the project rebuilds after the compiler changed"
    cat "$sandbox/step.log"
elif grep -q 'velo --emit-c hello.velo' "$sandbox/step.log"; then
    ok "7 a newer velo re-emits (the COMPILER dependency edge)"
else
    bad "7 a newer velo re-emits (the COMPILER dependency edge)"
    cat "$sandbox/step.log"
fi

# --- case 8: a program that does not compile fails the build ---------------
bsrc=$sandbox/bsrc
bbld=$sandbox/bbuild
mkdir -p "$bsrc"
cp "$root/tests/cmake_app/CMakeLists.txt" "$bsrc/"
cp "$root/tests/cmake_app/broken.velo" "$bsrc/hello.velo"
if ! configure "$bsrc" "$bbld"; then
    bad "8 the broken project configures (it must fail at BUILD time)"
    cat "$sandbox/step.log"
elif step "cmake --build '$bbld'"; then
    bad "8 a .velo that does not compile fails the build"
    cat "$sandbox/step.log"
elif ! grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    bad "8 velo's diagnostic reaches the build log"
    cat "$sandbox/step.log"
elif step "cmake --build '$bbld'" ||
    ! grep -q "unbound name 'nosuchthing'" "$sandbox/step.log"; then
    bad "8 a second build fails the same way (no stale generated unit)"
    cat "$sandbox/step.log"
elif [ -e "$bbld/hello" ]; then
    bad "8 no executable is produced from a broken source"
else
    ok "8 a broken .velo fails the build twice with velo's diagnostic"
fi

# --- case 9: a TGZ package ---------------------------------------------------
if ! step "cd '$bld' && cpack -G TGZ"; then
    bad "9 cpack -G TGZ packages the app"
    cat "$sandbox/step.log"
else
    tgz=$(ls "$bld"/velo-hello-1.2.3-*.tar.gz 2>/dev/null | head -n 1)
    if [ -n "$tgz" ] && tar tzf "$tgz" | grep -q '/bin/hello$'; then
        ok "9 cpack -G TGZ packages bin/hello"
    else
        bad "9 cpack -G TGZ packages bin/hello"
        [ -z "$tgz" ] || tar tzf "$tgz" | sed 's/^/      /'
    fi
fi

# --- case 10: a DEB package, where dpkg-deb exists ---------------------------
want=12
if command -v dpkg-deb >/dev/null 2>&1; then
    want=13
    if ! step "cd '$bld' && cpack -G DEB"; then
        bad "10 cpack -G DEB packages the app"
        cat "$sandbox/step.log"
    else
        deb=$(ls "$bld"/*.deb 2>/dev/null | head -n 1)
        if [ -n "$deb" ] && dpkg-deb -c "$deb" | grep -q '\./usr/bin/hello$'; then
            ok "10 cpack -G DEB packages /usr/bin/hello"
        else
            bad "10 cpack -G DEB packages /usr/bin/hello"
            [ -z "$deb" ] || dpkg-deb -c "$deb" | sed 's/^/      /'
        fi
    fi
else
    echo "skip 10 cpack -G DEB (no dpkg-deb)"
fi

echo "cmake_app_gate: $cases cases, $fails failed"
if [ "$cases" -ne "$want" ]; then
    echo "cmake_app_gate: expected $want cases, ran $cases" >&2
    exit 1
fi
[ "$fails" -eq 0 ] || exit 1
exit 0
