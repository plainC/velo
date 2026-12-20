#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# What a run leaves behind when it hangs: tools/stop_signal_row.sh and the cage
# must end a row's processes however the harness ends, and a process in a session
# of its own is out of reach of every signal aimed at the harness's group. The
# planted hang ignores TERM, INT and HUP and burns CPU; the verdict is a process
# count after each way of ending. Each case is caged, so a failure here costs
# seconds of CPU.
#
# Usage: stop_row_selftest.sh <repo-root>
[ $# -eq 1 ] || { echo "usage: stop_row_selftest.sh <repo-root>" >&2; exit 2; }
root=$1
. "$root/tools/memcap.sh"
velo_memcap_guard_none
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_stop_row_XXXXXX") || exit 2
fails=0
if ! velo_memcap_have_scope; then
    echo "stop_row_selftest: SKIP: no scope cage here" >&2
    rm -rf "$tmp"
    exit 77
fi

cat >"$tmp/burn" <<'BURN'
trap '' TERM INT HUP
( while :; do :; done ) &
( while :; do :; done ) &
: >stop.ready
while :; do :; done
BURN
# The one process a parent's death can reach.
cat >"$tmp/burn1" <<'BURN'
trap '' TERM INT HUP
: >stop.ready
while :; do :; done
BURN

left() { # how many burners are alive
    pgrep -f "$tmp/burn" | grep -c .
}
cleanup() {
    for p in $(pgrep -f "$tmp/burn"); do
        kill -KILL "$p" 2>/dev/null
    done
    rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 143' TERM INT

expect_none() { # <label>: they go within 3 s, or the case fails
    i=0
    while [ "$(left)" != 0 ] && [ "$i" -lt 150 ]; do
        i=$((i + 1))
        sleep 0.02
    done
    n=$(left)
    if [ "$n" != 0 ]; then
        echo "stop_row_selftest: FAIL: $1: $n process(es) left" >&2
        fails=$((fails + 1))
        for p in $(pgrep -f "$tmp/burn"); do
            kill -KILL "$p" 2>/dev/null
        done
    else
        echo "stop_row_selftest: ok: $1"
    fi
}

row="sh '$root/tools/stop_signal_row.sh' '$tmp/d' plain TERM -"
mkdir "$tmp/d"

# The clock of the scope cage ends the row.
velo_memcap_run_capped "$tmp/rc" 262144 2 "$row sh '$tmp/burn'" || true
[ "$VELO_MEMCAP_RC" = 124 ] || {
    echo "stop_row_selftest: FAIL: cage clock: status $VELO_MEMCAP_RC" >&2
    fails=$((fails + 1))
}
expect_none "the cage's clock ends a row"

# The same under the ulimit cage, where no cgroup can sweep up: only the row can.
VELO_MEMCAP_NO_SCOPE=1 sh -c '
    . "$1/tools/memcap.sh"
    velo_memcap_guard_none
    velo_memcap_run_capped "$2/rc" 2097152 2 "$3 sh $2/burn" || :
' sh "$root" "$tmp" "$row"
expect_none "the ulimit cage's clock ends a row"

# A process that left the group, with no row to take it down: only the cage can.
velo_memcap_run_capped "$tmp/rc" 262144 2 \
    "cd '$tmp/d'; setsid sh '$tmp/burn1' & wait" || true
expect_none "the cage's clock ends a setsid"

# The row signalled, and the row killed. Run inside a cage: the case's own shell
# reports, since the cage's end would sweep up what it is measuring.
in_row() { # <signal> <burner>
    rm -f "$tmp/d/stop.ready"
    cat >"$tmp/case" <<CASE
$row sh '$2' &
r=\$!
i=0
while [ ! -e '$tmp/d/stop.ready' ] && [ "\$i" -lt 3000 ]; do
    i=\$((i + 1))
    sleep 0.01
done
[ -e '$tmp/d/stop.ready' ] || { echo never >'$tmp/n'; exit; }
sleep 0.1
kill -s $1 "\$r"
wait "\$r"
i=0
while pgrep -f '$tmp/burn' >/dev/null && [ "\$i" -lt 150 ]; do
    i=\$((i + 1))
    sleep 0.02
done
pgrep -f '$tmp/burn' | grep -c . >'$tmp/n'
CASE
    rm -f "$tmp/n"
    velo_memcap_run_capped "$tmp/rc" 262144 45 "sh '$tmp/case'" || true
    if [ "$(cat "$tmp/n" 2>/dev/null)" = 0 ]; then
        echo "stop_row_selftest: ok: SIG$1 to a row"
    else
        echo "stop_row_selftest: FAIL: SIG$1 to a row: '$(cat "$tmp/n" 2>/dev/null)' left" >&2
        fails=$((fails + 1))
        for p in $(pgrep -f "$tmp/burn"); do
            kill -KILL "$p" 2>/dev/null
        done
    fi
}
in_row TERM "$tmp/burn"
in_row HUP "$tmp/burn"
in_row KILL "$tmp/burn1"

# The harness and its clock both killed: nothing is left to end the cage from
# outside, so the scope's own limit does, 10 s past the clock. The burner says
# it started (stop.ready) and the wait is well inside the clock, so the clock
# cannot fire first.
rm -f "$tmp/d/stop.ready"
sh -c '
    . "$1/tools/memcap.sh"
    velo_memcap_guard_none
    velo_memcap_run_capped "$2/rc" 262144 20 \
        "cd $2/d; setsid sh $2/burn1 & wait" || :
' sh "$root" "$tmp" &
h=$!
i=0
while [ ! -e "$tmp/d/stop.ready" ] && [ "$i" -lt 600 ]; do
    i=$((i + 1))
    sleep 0.02
done
started=0
[ -e "$tmp/d/stop.ready" ] && started=1
# The harness dies FIRST: killed after its clock, it would run on and its own
# cleanup (memcap's `systemctl kill` of the scope) would end the burner. Its
# children are listed before, since they leave it once it dies.
kids=$(pgrep -P "$h")
kill -KILL "$h" 2>/dev/null
for p in $kids; do
    kill -KILL "$p" 2>/dev/null
done
wait "$h" 2>/dev/null
if [ "$started" = 0 ]; then
    echo "stop_row_selftest: FAIL: the burner never started" >&2
    fails=$((fails + 1))
elif [ "$(left)" = 0 ]; then
    echo "stop_row_selftest: FAIL: the burner ended before the scope's limit" >&2
    fails=$((fails + 1))
fi
i=0
while [ "$(left)" != 0 ] && [ "$i" -lt 2500 ]; do
    i=$((i + 1))
    sleep 0.02
done
expect_none "the scope outlives its harness"

if [ "$fails" -ne 0 ]; then
    echo "stop_row_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "stop_row_selftest: ok"
