#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# How a program ENDS when its streams do, on both backends. A case's stdout
# cannot pin this: the status and the silence are the point, and a `prog | head`
# needs a real pipe on the process's stdout. Each tests/system/scripts/
# stream_exit_*.velo names its shape; every lowering tier of a native print has
# its own row, since each reaches the broken pipe by a different path.
#
# Usage: stream_exits.sh <repo-root> <velo> <libdir>
root=$1
velo=$2
libdir=$3
[ $# -eq 3 ] || { echo "usage: stream_exits.sh <repo-root> <velo> <libdir>" >&2; exit 2; }
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo" || exit 2
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_stream_exits_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
scripts=$root/tests/system/scripts
libs=$(sh "$root/tools/runtime_archives.sh" "$libdir")
link_libs=$(sh "$root/tools/runtime_archives.sh" --link "$libdir")
cflags=$(grep -v '^#' "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
fails=0

fail() {
    echo "stream_exits: FAIL: $1" >&2
    fails=$((fails + 1))
}

# Compiles fixture $1 to $tmp/$1, as tools/parity.sh does.
build_native() {
    prog=$scripts/$1.velo
    velo_memcap_run_capped "$tmp/rc" 4194304 120 \
        "'$velo' --quiet --emit-c '$prog' >'$tmp/$1.c'" || true
    [ "$VELO_MEMCAP_RC" -eq 0 ] || { fail "$1: emit exit $VELO_MEMCAP_RC"; return 1; }
    cat "$root/tests/system/codegen_driver.c" >>"$tmp/$1.c"
    # shellcheck disable=SC2086
    if ! ${CC:-cc} $cflags -I "$root/include" "$tmp/$1.c" \
        $link_libs -lm -lpthread -ldl \
        -o "$tmp/$1" 2>"$tmp/cc.err"; then
        fail "$1: generated C did not compile"
        sed -n 1,5p "$tmp/cc.err" >&2
        return 1
    fi
}

# The two ways to run fixture $1, as the words of a shell command.
run_vm() {
    printf "'%s' --quiet '%s/%s.velo'" "$velo" "$scripts" "$1"
}
run_native() {
    printf "'%s/%s'" "$tmp" "$1"
}

# `$2 | head -n 1`: the program's own status, and nothing on stderr.
expect_pipe() {
    velo_memcap_run_capped "$tmp/rc" 2097152 30 \
        "{ $2 2>'$tmp/err'; echo \$? >'$tmp/st'; } | head -n 1 >'$tmp/out'" || true
    st=$(cat "$tmp/st" 2>/dev/null)
    [ "$st" = 141 ] || fail "$1: status '$st', cage ${VELO_MEMCAP_RC}, wanted 141"
    [ -s "$tmp/err" ] && { fail "$1: stderr not quiet"; sed -n 1,3p "$tmp/err" >&2; }
    [ -s "$tmp/out" ] || fail "$1: no first line"
    rm -f "$tmp/st"
}

# $2 alone: status $3, nothing on stderr.
expect_exit() {
    velo_memcap_run_capped "$tmp/rc" 2097152 30 "$2 2>'$tmp/err' >/dev/null" || true
    [ "$VELO_MEMCAP_RC" = "$3" ] || fail "$1: status $VELO_MEMCAP_RC, wanted $3"
    [ -s "$tmp/err" ] && { fail "$1: stderr not quiet"; sed -n 1,3p "$tmp/err" >&2; }
}

# $2 prints a pid and faults: it exits 1, and the pid goes within the grace.
expect_tree_gone() {
    velo_memcap_run_capped "$tmp/rc" 2097152 30 "$2 2>/dev/null >'$tmp/pid'" || true
    [ "$VELO_MEMCAP_RC" = 1 ] || fail "$1: status $VELO_MEMCAP_RC, wanted 1"
    pid=$(sed -n 1p "$tmp/pid")
    [ -n "$pid" ] || { fail "$1: no pid"; return; }
    i=0
    while kill -0 "$pid" 2>/dev/null; do
        if [ "$i" -ge 100 ]; then
            kill -9 "$pid" 2>/dev/null
            fail "$1: pid $pid outlived the program"
            break
        fi
        i=$((i + 1))
        sleep 0.05
    done
}

# A defer's own bytes: 141, and the marker it wrote in the scratch cwd.
expect_defer_ran() {
    rm -f "$tmp/stream_exit_defer.mark"
    expect_pipe "$1" "cd '$tmp' && $2"
    grep -qx cleanup "$tmp/stream_exit_defer.mark" 2>/dev/null ||
        fail "$1: the defer did not run"
}

# The fault's status and line, not the broken pipe its defer met after it.
expect_fault_wins() {
    velo_memcap_run_capped "$tmp/rc" 2097152 30 \
        "{ $2 2>'$tmp/err'; echo \$? >'$tmp/st'; } | head -n 1 >'$tmp/out'" || true
    st=$(cat "$tmp/st" 2>/dev/null)
    [ "$st" = 1 ] || fail "$1: status '$st', wanted 1"
    grep -q 'out of range' "$tmp/err" || fail "$1: the fault's line is gone"
    rm -f "$tmp/st"
}

for fx in stream_exit_plain stream_exit_fallible stream_exit_file \
    stream_exit_latched stream_exit_worker stream_exit_unreached; do
    expect_pipe "$fx vm" "$(run_vm "$fx")"
    if build_native "$fx"; then
        expect_pipe "$fx native" "$(run_native "$fx")"
    fi
done
expect_fault_wins "stream_exit_sibling vm" "$(run_vm stream_exit_sibling)"
if build_native stream_exit_sibling; then
    expect_fault_wins "stream_exit_sibling native" "$(run_native stream_exit_sibling)"
fi
expect_defer_ran "stream_exit_defer vm" "$(run_vm stream_exit_defer)"
expect_fault_wins "stream_exit_masked vm" "$(run_vm stream_exit_masked)"
if build_native stream_exit_defer; then
    expect_defer_ran "stream_exit_defer native" "$(run_native stream_exit_defer)"
fi
if build_native stream_exit_masked; then
    expect_fault_wins "stream_exit_masked native" "$(run_native stream_exit_masked)"
fi
expect_exit "stream_exit_slot vm" "$(run_vm stream_exit_slot)" 141
expect_exit "stream_exit_child vm" "$(run_vm stream_exit_child)" 5
expect_tree_gone "stream_exit_fault vm" "$(run_vm stream_exit_fault)"
if build_native stream_exit_slot; then
    expect_exit "stream_exit_slot native" "$(run_native stream_exit_slot)" 141
fi
if build_native stream_exit_child; then
    expect_exit "stream_exit_child native" "$(run_native stream_exit_child)" 5
fi
if build_native stream_exit_fault; then
    expect_tree_gone "stream_exit_fault native" "$(run_native stream_exit_fault)"
fi
if [ "$fails" -ne 0 ]; then
    echo "stream_exits: $fails failure(s)" >&2
    exit 1
fi
echo "stream_exits: ok"
