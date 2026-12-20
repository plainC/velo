#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# One run of a tests/system/scripts/stop_*.velo program for tools/stop_signals.sh
# and tools/tsan_cores.sh: start it in a session of its own, wait for its ready
# file, send the signals, record how it ended. Never sleep-then-kill: the
# program says when it has parked.
#
# A background job of a non-interactive shell has SIGINT ignored, which a program
# must keep (nohup's rule), so the start goes through a trampoline that resets
# what the row does not ask to stay ignored.
#
# Usage: stop_signal_row.sh <dir> <mode> <sig> <sig2|-> <command...>
#   mode  plain: the signal to the process
#         group: to its process group, as a terminal's Ctrl-C does
#         hupign: SIGHUP stays ignored, as under nohup
#         fifo: stdout is a pipe nobody reads
#         fifoin: stdin is a pipe nobody writes
#   sig2  `-`; a signal to send once stop.hanging fills; then:<sig> to send it
#         straight after the first
# Writes in <dir>: st, ms, out, err, and tree_left when the pid on stop.ready's
# first line outlived the program. Runs with <dir> as its cwd.
#
# The program leads its own session, so nothing aimed at this shell's group
# reaches it: however this script ends, it kills the program's process group
# first, and a SIGKILL of this script reaches the program as PR_SET_PDEATHSIG.
# The verdict on a leftover is taken here, since the cage's end kills it.
dir=$1
mode=$2
sig=$3
sig2=$4
shift 4
cd "$dir" || exit 2
rm -f stop.ready stop.hanging st ms out err fifo tree_left

keep=
[ "$mode" = hupign ] && { trap '' HUP; keep=HUP; }
out=out
in=/dev/null
case $mode in
fifo | fifoin)
    mkfifo fifo || exit 2
    exec 3<>fifo
    [ "$mode" = fifo ] && out=fifo || in=fifo
    ;;
esac
tramp='
import ctypes, os, signal, sys
if sys.platform == "linux":
    ctypes.CDLL(None).prctl(1, int(signal.SIGKILL))  # PR_SET_PDEATHSIG
for s in (signal.SIGINT, signal.SIGHUP, signal.SIGTERM):
    if s.name[3:] != sys.argv[1]:
        signal.signal(s, signal.SIG_DFL)
os.setsid()
os.execvp(sys.argv[2], sys.argv[2:])
'
python3 -c "$tramp" "${keep:-none}" "$@" <"$in" >"$out" 2>err &
pid=$!
# Ended early: never on the way out of a finished row, whose leftovers are the
# verdict below.
reap() {
    [ -n "$pid" ] || return 0
    kill -s KILL -- "-$pid" 2>/dev/null
    kill -KILL "$pid" 2>/dev/null
    pid=
}
trap reap EXIT
trap 'exit 143' TERM INT
[ "$mode" = hupign ] || trap 'exit 129' HUP
i=0
while [ ! -e stop.ready ]; do
    if [ "$i" -ge 1500 ] || ! kill -0 "$pid" 2>/dev/null; then
        echo "no ready file" >>err
        pid0=$pid
        reap
        wait "$pid0"
        echo 255 >st
        exit 0
    fi
    i=$((i + 1))
    sleep 0.02
done
start=$(date +%s%N)
if [ "$mode" = group ]; then
    kill -s "$sig" -- "-$pid"
else
    kill -s "$sig" "$pid"
fi
case $sig2 in
-) ;;
then:*) kill -s "${sig2#then:}" "$pid" ;;
*)
    i=0
    while [ ! -s stop.hanging ] && [ "$i" -lt 1500 ]; do
        i=$((i + 1))
        sleep 0.02
    done
    kill -s "$sig2" "$pid"
    ;;
esac
rc=0
wait "$pid" || rc=$?
pid=
end=$(date +%s%N)
# The launcher's SIGKILL may be just out: a pid that has not been reaped yet is
# not a leftover, one still here after 2 s is.
tree=$(sed -n 1p stop.ready)
case $tree in
'' | *[!0-9]*) ;;
*)
    i=0
    while kill -0 "$tree" 2>/dev/null; do
        if [ "$i" -ge 100 ]; then
            echo "$tree" >tree_left
            break
        fi
        i=$((i + 1))
        sleep 0.02
    done
    ;;
esac
echo "$rc" >st
echo $(((end - start) / 1000000)) >ms
