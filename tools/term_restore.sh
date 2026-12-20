#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A program that leaves the terminal raw, on the alternate screen, with the
# cursor hidden, finds it sane again however it ends, on both backends: main
# returning, a fault, a signal's graceful stop, a second signal's _exit and the
# deadline's hard exit (docs/tui-design.md, *Restore*), and so does
# examples/tui_top.velo driven by keys. Each fixture in
# tests/system/scripts/term_*.velo runs on a pseudo-terminal
# (tools/term_restore_row.py), which compares the terminal's modes before and
# after and looks for the leave sequences.
#
# Usage: term_restore.sh <repo-root> <velo> <libdir>   (absolute paths)
root=$1
velo=$2
libdir=$3
[ $# -eq 3 ] || { echo "usage: term_restore.sh <repo-root> <velo> <libdir>" >&2; exit 2; }
command -v python3 >/dev/null 2>&1 || { echo "term_restore: no python3, skipping"; exit 77; }
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo" || exit 2
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_term_restore_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
scripts=$root/tests/system/scripts
libs=$(sh "$root/tools/runtime_archives.sh" "$libdir")
link_libs=$(sh "$root/tools/runtime_archives.sh" --link "$libdir")
cflags=$(grep -v '^#' "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
fails=0

fail() {
    echo "term_restore: FAIL: $1" >&2
    fails=$((fails + 1))
}

# build_native <fixture> [<path>]: a fixture of tests/system/scripts, or the
# program at <path>, emitted and compiled to $tmp/<fixture>.
build_native() {
    prog=${2:-$scripts/$1.velo}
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

# `retried` and `loaded`: a failed row gets one more run on a loaded host
# (tools/term_restore_retry.sh, which has its own selftest).
# shellcheck source=tools/term_restore_retry.sh
. "$root/tools/term_restore_retry.sh"

# row <label> <sig|-> <sig2|-> <want-status> <max-ms> <cmd words...>
row_once() {
    label=$1 sig=$2 sig2=$3 want=$4 max=$5
    shift 5
    words=
    for w in "$@"; do
        words="$words '$w'"
    done
    velo_memcap_run_capped "$tmp/rc" 2097152 90 \
        "python3 '$root/tools/term_restore_row.py' '$tmp' $sig $sig2 $words \
         >'$tmp/verdict'" || true
    v=$(cat "$tmp/verdict" 2>/dev/null)
    echo "term_restore: $label: $v"
    case $v in
    *"status=$want ready=1 sane=1 left=1 "*) ;;
    *)
        why="$label: wanted status=$want ready=1 sane=1 left=1 (cage $VELO_MEMCAP_RC)"
        return 1
        ;;
    esac
    ms=${v##*ms=}
    ms=${ms%% *}
    if [ -z "$ms" ] || [ "$ms" -gt "$max" ]; then
        why="$label: took '$ms' ms, over $max"
        return 1
    fi
}
row() {
    retried "$1" row_once "$@"
}

# keys <label> <keys|-> <want-events> <cmd words...>: type the row script's
# keys, or nothing, and compare the lines printed after READY.
keys_once() {
    label=$1 mode=$2 want=$3
    shift 3
    words=
    for w in "$@"; do
        words="$words '$w'"
    done
    velo_memcap_run_capped "$tmp/rc" 2097152 90 \
        "python3 '$root/tools/term_restore_row.py' '$tmp' $mode - $words \
         >'$tmp/verdict'" || true
    v=$(cat "$tmp/verdict" 2>/dev/null)
    echo "term_restore: $label: $v"
    case $v in
    # A native driver prints main's result as a last line.
    *"status=0 ready=1 sane=1 "*"events=$want" | \
    *"status=0 ready=1 sane=1 "*"events=$want;0") ;;
    *)
        why="$label: wanted status=0 ready=1 sane=1 events=$want (cage $VELO_MEMCAP_RC)"
        return 1
        ;;
    esac
}
keys() {
    retried "$1" keys_once "$@"
}

# both <fixture> <sig> <sig2> <status> <max-ms> [deadline]
both() {
    if [ "${6:-}" = deadline ]; then
        row "$1 $2 deadline vm" "$2" "$3" "$4" "$5" \
            "$velo" --quiet --shutdown-deadline-ms 100 "$scripts/$1.velo"
    else
        row "$1 $2 $3 vm" "$2" "$3" "$4" "$5" "$velo" --quiet "$scripts/$1.velo"
    fi
    [ -x "$tmp/$1" ] || build_native "$1" || return
    if [ "${6:-}" = deadline ]; then
        row "$1 $2 deadline native" "$2" "$3" "$4" "$5" \
            env VELO_SHUTDOWN_DEADLINE_MS=100 "$tmp/$1"
    else
        row "$1 $2 $3 native" "$2" "$3" "$4" "$5" "$tmp/$1"
    fi
}

# main returns while raw: atexit.
both term_return - - 7 15000
# A fault ends the run: atexit.
both term_fault - - 1 15000
# A signal's graceful stop: atexit after the drain.
both term_park TERM - 143 15000
both term_park INT - 130 15000
# Nothing a TERMINATE reaches: the second signal's _exit runs the restore hook,
# and so does the deadline's hard exit.
both term_spin TERM TERM 143 4500
both term_spin TERM - 143 4500 deadline

# The events a program reads, on both backends.
typed="key a 0;key SpecialKey.UP 4;key c 4;key SpecialKey.ESC 0;paste 4"
typed="$typed;mouse 1 MouseButton.LEFT 2 3 0;key q 0;closed 0;BYE"
keys "term_keys vm" keys "$typed" "$velo" --quiet "$scripts/term_keys.velo"
if build_native term_keys; then
    keys "term_keys native" keys "$typed" "$tmp/term_keys"
fi
# A stop before the reader has started still ends it.
keys "term_stop_early vm" - "closed 0;BYE" "$velo" --quiet \
    "$scripts/term_stop_early.velo"
if build_native term_stop_early; then
    keys "term_stop_early native" - "closed 0;BYE" "$tmp/term_stop_early"
fi

# A full-screen program on an 80x24 terminal, both backends: it draws, takes
# arrows and Tab, quits on q with status 0, and leaves the terminal sane.
row "tui_top vm" tui - 0 20000 "$velo" --quiet "$root/examples/tui_top.velo"
if build_native tui_top "$root/examples/tui_top.velo"; then
    row "tui_top native" tui - 0 20000 "$tmp/tui_top"
fi

# held <label> <want-status> <cmd words...>: the runtime's warnings while the
# alternate screen is up are written only once the program has left it.
held_once() {
    label=$1 want=$2
    shift 2
    words=
    for w in "$@"; do
        words="$words '$w'"
    done
    velo_memcap_run_capped "$tmp/rc" 2097152 90 \
        "python3 '$root/tools/term_restore_row.py' '$tmp' - - $words \
         >'$tmp/verdict'" || true
    v=$(cat "$tmp/verdict" 2>/dev/null)
    echo "term_restore: $label: $v"
    case $v in
    *"status=$want ready=1 sane=1 left=1 warn=0/"[1-9]*) ;;
    *)
        why="$label: wanted status=$want, left=1, warnings only after the leave (cage $VELO_MEMCAP_RC)"
        return 1
        ;;
    esac
}
held() {
    retried "$1" held_once "$@"
}

# A watchdog warning on the open screen, closed by close_terminal and by a
# fault's exit, both backends.
held "term_log vm" 0 "$velo" --quiet --cores 1 "$scripts/term_log.velo"
held "term_log fault vm" 1 "$velo" --quiet --cores 1 \
    "$scripts/term_log.velo" fault
if build_native term_log; then
    held "term_log native" 0 env VELO_CORES=1 "$tmp/term_log"
    held "term_log fault native" 1 env VELO_CORES=1 "$tmp/term_log" fault
fi

if [ "$fails" -ne 0 ]; then
    echo "term_restore: $fails failure(s)" >&2
    exit 1
fi
echo "term_restore: ok"
