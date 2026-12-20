#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE TWO-STAGE BUILD WORKS FROM NOTHING (docs/two-stage-build.md). `velo`
# links the shell and its command modules, whose C the stage-1 compiler emits
# at build time. An incremental build cannot see a missing ordering edge (the
# emit running before `velo_stage1` exists, a unit compiled before its emit):
# the files are already there. So this configures a FRESH build directory on
# the scratch volume, builds `velo` alone, and runs one shell line through it.
#
# Then the INCREMENTAL contract of the emit (a stamp OUTPUT, the .gen.c a
# BYPRODUCT replaced only when its bytes change), on a copy of the worktree so
# the edits never touch the caller's tree:
#   (a) a compiler edit that changes no emitted C relinks stage 1 and re-runs
#       the emit, but leaves vsh.gen.c and its object untouched;
#   (b) a compiler edit that changes the emitted C replaces vsh.gen.c and
#       recompiles it;
#   (c) a vsh.gen.c deleted on its own beside a current stamp is emitted
#       again (Make has no rule for a byproduct; src/CMakeLists.txt's guard).
# Under Unix Makefiles, and under Ninja when it is installed.
#
# It also refuses a checked-in module unit (`modules/*/*.gen.c`): the build
# never reads one, so a stale file there would only mislead a reader.
#
# Usage: check_two_stage_build.sh <repo-root>
# Env: VELO_TWO_STAGE_J (build jobs, default 4; the CLAUDE.md ceiling is 8).
set -eu

if [ $# -ne 1 ]; then
    echo "usage: check_two_stage_build.sh <repo-root>" >&2
    exit 2
fi
root=$(cd "$1" && pwd)
if ! git -C "$root" rev-parse --git-dir >/dev/null 2>&1; then
    echo "two_stage_build: $root is not a git worktree" >&2
    exit 2
fi

tracked=$(cd "$root" && git ls-files 'modules/*/*.gen.c' 2>/dev/null || true)
if [ -n "$tracked" ]; then
    echo "two_stage_build: checked-in module units (the build emits these;" \
        "delete them):" >&2
    printf '  %s\n' $tracked >&2
    exit 1
fi

. "$root/tools/scratch_root.sh"
velo_scratch_require_space 2048 || exit 1
dir=$(mktemp -d "$VELO_SCRATCH/velo-twostage.XXXXXX")
trap 'rm -rf "$dir"' EXIT
trap 'exit 130' INT TERM

# The worktree as it stands (tracked and untracked-but-not-ignored files), so
# the pins below may edit a compiler source without touching the caller's tree.
src=$dir/src
mkdir "$src"
(cd "$root" && git ls-files -z --cached --others --exclude-standard |
    xargs -0 sh -c 'for f; do [ -e "$f" ] && printf "%s\n" "$f"; done' _ |
    tar -cf - -T -) | (cd "$src" && tar -xf -)

. "$root/tools/memcap.sh"
jobs=${VELO_TWO_STAGE_J:-4}
pin=src/velo/lang/codegen_program.c
cp "$src/$pin" "$dir/pin.orig"

fail() {
    echo "two_stage_build ($gen): $*" >&2
    exit 1
}
build() {
    if ! cmake --build "$b" -j"$jobs" --target velo >"$dir/build.log" 2>&1
    then
        tail -n 60 "$dir/build.log" >&2
        fail "$1"
    fi
}
# Was <file> written after the marker? (find -newer: no stat(1) flavours.)
# Assumes sub-second mtimes, as the scratch volume has: on a 1 s filesystem a
# write in the marker's second would read as not newer.
newer() {
    [ -n "$(find "$1" -newer "$dir/marker" 2>/dev/null)" ]
}

check_generator() {
    gen=$1
    b=$dir/build-$2
    cp "$dir/pin.orig" "$src/$pin"
    if ! cmake -S "$src" -B "$b" -G "$gen" -DCMAKE_BUILD_TYPE=Debug \
        >"$dir/configure.log" 2>&1; then
        cat "$dir/configure.log" >&2
        fail "configure failed"
    fi
    build "building velo from a clean directory failed"

    # The run is caged like every run of a velo binary (tools/memcap.sh); its
    # output goes to a file under the cage's file bound, never a bare $(...).
    velo=$b/src/velo
    velo_memcap_guard_binary "$velo"
    rc=0
    (
        cd "$dir" || exit 2
        src=0
        velo_memcap_run_capped "$dir/rc" 2097152 60 \
            "'$velo' --shell-cmd 'echo two-stage'" 65536 || src=$?
        velo_memcap_cause "$src" 60 2097152 >"$dir/why"
        exit "$src"
    ) >"$dir/run.out" 2>"$dir/run.err" || rc=$?
    if [ "$rc" -ne 0 ]; then
        cat "$dir/run.err" >&2
        fail "the clean build's shell exited $rc" \
            "($(cat "$dir/why" 2>/dev/null))"
    fi
    if [ "$(cat "$dir/run.out")" != "two-stage" ]; then
        fail "the clean build's shell printed" \
            "'$(head -c 200 "$dir/run.out")', want 'two-stage'"
    fi

    unit=$b/src/modules/vsh/vsh.gen.c
    obj=$b/src/CMakeFiles/velo_apps.dir/modules/vsh/vsh.gen.c.o
    for f in "$unit" "$obj"; do
        [ -e "$f" ] || fail "the clean build left no $f"
    done

    # (a) An edit to a compiler source that changes no emitted C.
    touch "$dir/marker"
    printf '/* two_stage_build: an edit that changes no emitted C */\n' \
        >>"$src/$pin"
    build "the rebuild after a C-neutral compiler edit failed"
    newer "$b/src/velo_stage1" ||
        fail "(a) the compiler edit did not relink velo_stage1"
    grep -q -- '--emit-module vsh\.velo' "$dir/build.log" ||
        fail "(a) the compiler edit did not re-run the vsh emit"
    if newer "$unit"; then
        fail "(a) a compiler edit that changes no emitted C rewrote vsh.gen.c"
    fi
    if newer "$obj"; then
        fail "(a) a compiler edit that changes no emitted C recompiled" \
            "vsh.gen.c.o"
    fi

    # (b) An edit to a compiler source that changes every module's banner.
    touch "$dir/marker"
    sed 's|(codegen\.c)\. \*/|(codegen.c; two_stage_build). */|' \
        "$dir/pin.orig" >"$src/$pin"
    grep -q 'two_stage_build)' "$src/$pin" ||
        fail "(b) the banner edit found no banner in $pin"
    build "the rebuild after a compiler edit that changes the C failed"
    grep -q 'two_stage_build)' "$unit" ||
        fail "(b) vsh.gen.c does not carry the edited banner"
    newer "$obj" ||
        fail "(b) a compiler edit that changes the emitted C did not" \
            "recompile vsh.gen.c.o"

    # (c) The .gen.c alone deleted: the next build emits it again.
    rm "$unit"
    build "the rebuild after deleting vsh.gen.c failed"
    [ -e "$unit" ] || fail "(c) the rebuild did not emit vsh.gen.c again"
}

check_generator "Unix Makefiles" make
gens="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then
    check_generator Ninja ninja
    gens="$gens and Ninja"
else
    echo "two_stage_build: ninja is not installed; Unix Makefiles only"
fi
echo "two_stage_build: a clean build emits, links and runs the shell, and a" \
    "compiler edit recompiles vsh.gen.c only when its C changed ($gens)"
