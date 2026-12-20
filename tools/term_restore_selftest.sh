#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/term_restore_retry.sh (gitea #949) and of the READY read of
# tools/term_restore_row.py, ctest case
# `term_restore_tooling`. A fake row fails once then passes, or always fails;
# the loaded-host rule is forced with VELO_TERM_RESTORE_LOAD_X. Rows: a flaky
# row passes on its retry on a loaded host and prints FLAKE; a row that fails
# twice fails and prints none; an idle host never retries; a bad factor is
# refused; a program that exits before the row first reads is still READY and
# left. Teeth: neuter `loaded` or the second try, or the not-ready drain.
set -u
self=$(cd "$(dirname "$0")" && pwd)
retry=${VELO_TERM_RESTORE_RETRY:-$self/term_restore_retry.sh}
state=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_termretry_XXXXXX")
trap 'rm -rf "$state"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1: got '$2' want '$3'" >&2
        fails=$((fails + 1))
    fi
}
nfail=0
fail() { nfail=$((nfail + 1)); }
. "$retry"
calls=0
fake() { # <passes-from-call>: fails until that call number
    calls=$((calls + 1))
    if [ "$calls" -ge "$1" ]; then
        return 0
    fi
    why="fake: took 99 ms, over 10"
    return 1
}
try() { # <load> <passes-from-call>
    calls=0 nfail=0
    VELO_TERM_RESTORE_LOAD_X=$1
    export VELO_TERM_RESTORE_LOAD_X
    out=$(retried row_x fake "$2"; echo "n=$calls f=$nfail")
}

try 2 2
check "flaky, loaded: FLAKE printed" "$(printf '%s\n' "$out" | grep -c '^FLAKE term_restore: row_x$')" 1
case $out in *"n=2"*) check "flaky, loaded: ran twice" ok ok ;; *) check "flaky, loaded: ran twice" "$out" "n=2" ;; esac
# retried runs in the $(...) subshell, so count failures through its output.
try 2 3
check "twice failing, loaded: no FLAKE" "$(printf '%s\n' "$out" | grep -c '^FLAKE')" 0
check "twice failing, loaded: counted a failure" "$(printf '%s\n' "$out" | grep -c 'f=1')" 1
check "twice failing, loaded: ran twice" "$(printf '%s\n' "$out" | grep -c 'n=2')" 1
try 1 2
check "flaky, idle: counted a failure" "$(printf '%s\n' "$out" | grep -c 'f=1')" 1
check "flaky, idle: never retried" "$(printf '%s\n' "$out" | grep -c 'n=1')" 1
check "flaky, idle: no FLAKE" "$(printf '%s\n' "$out" | grep -c '^FLAKE')" 0
try 3 1
check "clean, loaded: ran once" "$(printf '%s\n' "$out" | grep -c 'n=1')" 1
VELO_TERM_RESTORE_LOAD_X=0
export VELO_TERM_RESTORE_LOAD_X
(retried row_y fake 9) >/dev/null 2>&1
check "bad load factor: refused (exit 2)" "$?" 2

# A program that prints READY and the leave sequences and exits before the row
# first reads (a loaded host) is still READY and left: its output is in the pty.
if command -v python3 >/dev/null 2>&1; then
    v=$(VELO_TERM_ROW_DELAY_S=0.5 python3 "$self/term_restore_row.py" "$state" - - \
        sh -c 'printf "READY\n\033[?25h\033[?1049l"; exit 7')
    case $v in
    "status=7 ready=1 sane=1 left=1 "*) check "fast exit before first read: READY seen" ok ok ;;
    *) check "fast exit before first read: READY seen" "$v" "status=7 ready=1 sane=1 left=1" ;;
    esac
else
    echo "term_restore_selftest: skip: fast-exit row (no python3)"
fi

[ "$fails" -eq 0 ] || exit 1
echo "term_restore_selftest: all rows passed"
