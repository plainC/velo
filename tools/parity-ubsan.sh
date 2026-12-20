#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/parity-ubsan.sh — the UndefinedBehaviorSanitizer arm of the parity
# pipeline (DEC-548-5, docs/numeric-convergence-design.md §4 "Risks" (4)): emit
# C with the plain velo, compile it with the parity cflags plus
# `-fsanitize=undefined,float-cast-overflow` against the INSTRUMENTED velo libs
# of build-ubsan/, run it, AND run the same program on build-ubsan/'s own velo
# (the VM side) — a `runtime error:` line from either side is the finding.
#
# WHY A THIRD SCRIPT. tools/parity.sh compares the two backends' ANSWERS and
# tools/parity-asan.sh hunts leaks/UAF on the native side; neither can see a
# signed overflow, an out-of-range float-to-int cast or a misaligned load,
# because those print the right answer on every box the suite runs on and are
# the optimiser's to change. The #548 hunt found seven such sites across both
# backends (N1 range count, N4 `int(float)`, N6 `abs(INT64_MIN)`, N7 the four
# strided-walk sites) through exactly the two runs this script makes; every one
# of them had been green under parity and ASan. And it must be BOTH sides: the
# VM's UB lives in the velo binary (built WITHOUT -fwrapv), the native side's in
# generated C and in the shared runtime libs it links (velo_lang_list_copy_into
# is reached from emitted C) — so the libs are instrumented too, as parity-asan
# links instrumented libs for the same reason.
#
# Build the instrumented tree once (the recipe is also in
# docs/dev/teeth-and-parity.md beside build-asan's):
#
#     cmake -B build-ubsan -DCMAKE_BUILD_TYPE=Debug \
#           -DCMAKE_C_FLAGS="-fsanitize=undefined,float-cast-overflow -fno-omit-frame-pointer -g" \
#           -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=undefined
#     cmake --build build-ubsan -j"$(nproc)"
#
# Usage:
#     tools/parity-ubsan.sh <prog.velo> [more.velo ...]
#
# VELO_PARITY_STDIN / VELO_PARITY_ARGS / VELO_CORES / VELO_PARITY_LIB_PATH
# reach both runs exactly as in tools/parity.sh (both runs open the fixture
# INDEPENDENTLY); VELO_PARITY_OUT_MB bounds each side's output file. VELO_BIN names
# the plain emitter; VELO_UBSAN_BUILD the instrumented tree (default
# build-ubsan/). Compile dirs go under the scratch root (tools/scratch_root.sh).
#
# Exit status: 0 if every program is clean on BOTH sides, else the FIRST
# failure code, in parity.sh's vocabulary:
#     3  the C backend declined to emit
#     4  the instrumented native build failed
#     5  a UBSan finding on either side, or a run the clock or the memory cap
#        killed (a killed run printed nothing the grep knows, so it is
#        classified FIRST rather than falling through to "clean"), or an
#        OUTPUT RUNAWAY: a side's output file reached VELO_PARITY_OUT_MB
#     6  the EMITTER crashed (a signal) or exhausted the memory cap
#    77  NO INSTRUMENTED BUILD — ctest maps it to SKIPPED (SKIP_RETURN_CODE),
#        a visible skip, never a silent pass
#     2  usage problem (bad arguments, no velo binary, missing flag file)
set -u

# Both runs hash under one key, so a program that prints hash() agrees; a
# caller's VELO_HASH_SEED wins (docs/hash-flooding-design.md).
VELO_HASH_SEED=${VELO_HASH_SEED:-0}
export VELO_HASH_SEED

# The repo THIS script lives in (a build dir outside the tree has no git).
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." 2>/dev/null && pwd) || {
    echo "parity-ubsan.sh: cannot locate the repo root" >&2
    exit 2
}
# The build tree whose velo and runtime archives are used; CMake passes the
# real one (VELO_BUILD_DIR=${CMAKE_BINARY_DIR}), by hand it is <repo>/build.
build=${VELO_BUILD_DIR:-$root/build}
velo=${VELO_BIN:-$build/src/velo}
# The VM side runs after a cd into the scratch dir: a relative path (VELO_BIN,
# or a relative VELO_BUILD_DIR) must be made absolute here.
case $velo in
/*) ;;
*) velo=$(CDPATH= cd -- "$(dirname -- "$velo")" 2>/dev/null && pwd)/$(basename -- "$velo") ;;
esac
ubsan_dir=${VELO_UBSAN_BUILD:-$root/build-ubsan}
ubsan_velo=$ubsan_dir/src/velo
driver=$root/tests/system/codegen_driver.c
cflags_file=$root/tools/codegen_parity.cflags
cc=${CC:-cc}

# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
# VELO_PARITY_LIB_PATH and the absent-@extern-header SKIP, shared with
# tools/parity.sh and tools/parity-asan.sh.
# shellcheck disable=SC1091
. "$root/tools/parity_lib_path.sh"
tmp=
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

[ $# -ge 1 ] || {
    echo "usage: tools/parity-ubsan.sh <prog.velo> [more.velo ...]" >&2
    exit 2
}
[ -x "$velo" ] || {
    echo "parity-ubsan.sh: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$ubsan_dir/src")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$ubsan_dir/src")
if [ -z "$libs" ] || [ ! -x "$ubsan_velo" ]; then
    echo "parity-ubsan.sh: no instrumented build under $ubsan_dir." >&2
    echo "  cmake -B build-ubsan -DCMAKE_BUILD_TYPE=Debug \\" >&2
    echo "        -DCMAKE_C_FLAGS=\"-fsanitize=undefined,float-cast-overflow -fno-omit-frame-pointer -g\" \\" >&2
    echo "        -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=undefined" >&2
    echo "  cmake --build build-ubsan -j\"\$(nproc)\"" >&2
    exit 77 # a visible SKIP under ctest, never a pass
fi
# A tree that EXISTS but was configured without the flag would certify
# uninstrumented runs as "UBSan clean" — present-but-wrong is a loud 2, not
# a skip (tools/ubsan_rebuild.sh makes the same distinction for the fixture).
grep -q 'fsanitize=undefined' "$ubsan_dir/CMakeCache.txt" 2>/dev/null || {
    echo "parity-ubsan.sh: $ubsan_dir is not a UBSan configure (no" >&2
    echo "  -fsanitize=undefined in its CMakeCache) — re-bootstrap per the recipe above" >&2
    exit 2
}
# A tree built from another source tree certifies old code: refuse it, as
# tools/parity-asan.sh does (tools/build_stamp.sh; the writer is
# tools/ubsan_rebuild.sh).
rc=0
sh "$root/tools/build_stamp.sh" check ubsan || rc=$?
[ "$rc" -eq 0 ] || [ "$rc" -eq 77 ] || exit 2

[ -f "$cflags_file" ] || {
    echo "parity-ubsan.sh: missing $cflags_file" >&2
    exit 2
}
# The SAME flags the suite and tools/parity.sh use, plus the sanitizer. The
# cflags file carries NO -fwrapv since gitea #789 (runtime int arithmetic in
# emitted C goes through the defined wrap helpers, #772), so the
# signed-integer-overflow check stays ON for the generated TU as well: a raw
# signed operator that comes back is a finding on the native side too, in the
# static-inline runtime headers (cgrt.h, cgkeyed.h, cgobj.h) included. The
# native side reports every class anywhere (signed overflow, float-cast-
# overflow, a shift out of range, a misaligned load, a null deref). The VM
# side stays: its UB lives in the velo binary and libs, which this script
# also instruments.
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
san_flags="-g -fsanitize=undefined,float-cast-overflow -fno-omit-frame-pointer"

# THE CAGE is tools/memcap.sh's one copy (the cgroup where a session bus
# exists, `ulimit -v` where not); the clock is per run. UBSan reserves no
# shadow memory, so unlike an ASan binary an instrumented velo lives happily
# under the `ulimit` fallback — but the CBLAS refusal still applies to it,
# hence the guard on BOTH binaries, with the instrumented tree's cache so the
# sniff reads the build that actually links the delegate.
# shellcheck disable=SC1091
. "$root/tools/memcap.sh"
mem_mb=${VELO_PARITY_MEM_MB:-2048}
case $mem_mb in
'' | *[!0-9]*)
    echo "parity-ubsan.sh: VELO_PARITY_MEM_MB must be a non-negative integer: $mem_mb" >&2
    exit 2
    ;;
esac
mem_kb=$((mem_mb * 1024))
velo_memcap_guard_binary "$velo"
velo_memcap_guard_binary "$ubsan_velo" "$ubsan_dir/CMakeCache.txt"
run_secs=${VELO_PARITY_TIMEOUT:-120}
# The FILE bound on each side's output (gitea #656), parity.sh's knob and
# default: a runaway that PRINTS must not fill the scratch volume for the
# whole clock. memcap turns it into `ulimit -f`, so the side stops AT the
# bound, and a file that reached it is a runaway -- never read as clean.
# 0 = unbounded, the knob's contract in parity.sh and parity-asan.sh.
out_mb=${VELO_PARITY_OUT_MB:-64}
case $out_mb in
'' | *[!0-9]*)
    echo "parity-ubsan.sh: VELO_PARITY_OUT_MB must be a non-negative integer: $out_mb" >&2
    exit 2
    ;;
esac
out_kb=$((out_mb * 1024))

pstdin=${VELO_PARITY_STDIN:-/dev/null}
case $pstdin in
/*) ;;
*) pstdin=$PWD/$pstdin ;;
esac
if [ ! -r "$pstdin" ] || [ -d "$pstdin" ]; then
    echo "parity-ubsan: stdin fixture not usable: $pstdin" >&2
    exit 2
fi
# UNQUOTED where it is used, on purpose: the words are the program's
# ARGUMENTS (tools/parity.sh's note).
pargs=${VELO_PARITY_ARGS:-}

# Both sides print every finding and keep running (UBSan's default), so a
# program with two sites reports two; print_stacktrace names the site.
UBSAN_OPTIONS=${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}print_stacktrace=1
export UBSAN_OPTIONS

velo_scratch_require_space 256
first_rc=0
clean=0
total=0
skipped=0
note_rc() {
    [ "$first_rc" -eq 0 ] && first_rc=$1
}
for f in "$@"; do
    total=$((total + 1))
    base=$(basename "$f" .velo)
    if [ ! -f "$f" ]; then
        echo "$base: NO SUCH FILE — $f" >&2
        note_rc 2
        continue
    fi
    case $f in
    /*) prog=$f ;;
    *) prog=$PWD/$f ;;
    esac
    tmp=$(mktemp -d "$VELO_SCRATCH/velo_parity_ubsan_XXXXXX")
    # A main-less .velo is a MODULE (the rule parity.sh and parity-asan.sh
    # apply), so a directory glob can be handed in.
    if ! grep -qE "^task main[[:space:]]*\(" "$prog"; then
        echo "$base: SKIPPED (a module, not a program)"
        skipped=$((skipped + 1))
        rm -rf "$tmp"
        continue
    fi

    # 1. Emit with the PLAIN velo, caged and clocked.
    emit_rc=0
    velo_memcap_run_capped "$tmp/rc" "$mem_kb" "$run_secs" \
        "'$velo' --emit-c '$prog'" >"$tmp/prog.c" 2>"$tmp/emit.err" ||
        emit_rc=$?
    if [ "$emit_rc" -ne 0 ]; then
        if [ "$emit_rc" -gt 128 ] || [ "$emit_rc" -eq 124 ]; then
            echo "$base: EMIT CRASHED OR KILLED (exit $emit_rc) — $(head -1 "$tmp/emit.err")"
            first_rc=6
        elif grep -qE 'error: out of memory' "$tmp/emit.err"; then
            echo "$base: EMIT EXHAUSTED MEMORY — runaway emitter, not a decline"
            first_rc=6
        else
            echo "$base: EMIT DECLINED — $(head -1 "$tmp/emit.err")"
            note_rc 3
        fi
        rm -rf "$tmp"
        continue
    fi
    printf '\n' >>"$tmp/prog.c"
    cat "$driver" >>"$tmp/prog.c"

    # 2. The program's own `@extern` libraries and include paths (the same
    # seam every harness reads); a library this box lacks is a SKIP.
    extra_libs=$("$velo" --link-libs "$prog" 2>/dev/null | tr '\n' ' ')
    extra_inc=$("$velo" --include-flags "$prog" 2>/dev/null | tr '\n' ' ')
    # shellcheck disable=SC2086
    missing=$(parity_missing_libs "$cc" $extra_libs)
    if [ -n "$missing" ]; then
        echo "$base: SKIP (no$missing on this system)"
        skipped=$((skipped + 1))
        rm -rf "$tmp"
        continue
    fi
    # shellcheck disable=SC2086
    if ! $cc $cflags $san_flags -I "$root/include" $extra_inc "$tmp/prog.c" \
        $link_libs -lm -lpthread \
        $extra_libs $parity_lib_path_flags -o "$tmp/prog" 2>"$tmp/cc.err"; then
        # An absent `@extern` header is a SKIP, as in tools/parity.sh
        # (gitea #665).
        # shellcheck disable=SC2086
        absent=$(parity_absent_extern_header "$cc" "$prog" "$tmp/prog.c" \
            "$extra_inc" -I "$root/include" $parity_lib_path_flags)
        if [ -n "$absent" ]; then
            echo "$base: SKIP (no $absent header on this system — an @extern binding's own)"
            skipped=$((skipped + 1))
            rm -rf "$tmp"
            continue
        fi
        echo "$base: INSTRUMENTED BUILD FAILED"
        head -15 "$tmp/cc.err"
        note_rc 4
        rm -rf "$tmp"
        continue
    fi

    # 3. The native run, then 4. the instrumented VM run. Each is caged and
    # clocked; a kill is classified before the grep, so it can never read as
    # clean. A UBSan report is `<c-source>:<line>:<col>: runtime error: ...`
    # (gcc and clang) -- and the LANGUAGE's own fault line borrows the
    # wording: `velo: <prog>.velo:<line>:<col>: runtime error: division by
    # zero`, or without a position (`velo: runtime error: ...`, the driver's
    # row-0 arm). MEASURED: a bare `runtime error:` grep reported 38 faulting
    # probes (division by zero, a shift count out of range, chr() range) as
    # sanitizer findings. So the match is POSITIVE, on a sanitizer report's
    # shape: a line that STARTS with a C source position. ONE pattern, read
    # by the verdict and by the excerpt below.
    verdict=clean
    ubsan_re='^[^ ]+\.(c|h|inc):[0-9]+:[0-9]+: runtime error:'
    for side in native vm; do
        if [ "$side" = native ]; then
            cmd="cd '$tmp' && ./prog $pargs <'$pstdin' 2>&1"
        else
            cmd="cd '$tmp' && '$ubsan_velo' --quiet --print-result '$prog' $pargs <'$pstdin' 2>&1"
        fi
        rc=0
        velo_memcap_run_capped "$tmp/rc" "$mem_kb" "$run_secs" "$cmd" \
            "$out_kb" >"$tmp/$side.out" 2>&1 || rc=$?
        out_bytes=$(wc -c <"$tmp/$side.out" | tr -d ' ')
        # A KILL is memcap's verdict (VELO_MEMCAP_KILL, set by the cgroup
        # reader under the scope cage) or the clock's 124 -- NOT `rc >= 128`:
        # a program's `main() -> int` IS its exit status, and the examples
        # return 146, 205, 255 (measured: 20 of them read as "killed" under
        # that test). Under the `ulimit` fallback a memory kill is a signal
        # status this cannot tell from such a return; the fallback is
        # best-effort there, as parity-asan.sh's header says of its own.
        # The runaway arm runs FIRST: a side stopped at the file bound took
        # SIGXFSZ, which is neither memcap's kill nor the clock, and its
        # truncated output may hold no finding -- it must not read as clean.
        if [ "$out_kb" -gt 0 ] && [ "$out_bytes" -ge $((out_kb * 1024)) ]; then
            echo "$base: $side OUTPUT RUNAWAY (output reached VELO_PARITY_OUT_MB=$out_mb MB, rc=$rc) — not a clean run"
            verdict=killed
        elif [ -n "${VELO_MEMCAP_KILL:-}" ]; then
            echo "$base: $side RUN KILLED ($VELO_MEMCAP_KILL) — $(velo_memcap_cause "$rc" "$run_secs" "$mem_kb"); not a clean run"
            verdict=killed
        elif [ "$rc" -eq 124 ]; then
            echo "$base: $side RUN TIMED OUT (${run_secs} s) — not a clean run"
            verdict=killed
        elif grep -qE "$ubsan_re" "$tmp/$side.out"; then
            echo "$base: UBSAN FINDING ($side side)"
            grep -E "$ubsan_re|#[0-9]+ 0x" "$tmp/$side.out" | head -12
            verdict=finding
        fi
    done
    if [ "$verdict" = clean ]; then
        echo "$base: UBSan clean on both sides (native '$(head -1 "$tmp/native.out")')"
        clean=$((clean + 1))
    else
        note_rc 5
    fi
    rm -rf "$tmp"
done

judged=$((total - skipped))
if [ "$total" -gt 1 ]; then
    if [ "$skipped" -gt 0 ]; then
        echo "parity-ubsan: $clean/$judged clean ($skipped skipped)"
    else
        echo "parity-ubsan: $clean/$total clean"
    fi
fi
exit "$first_rc"
