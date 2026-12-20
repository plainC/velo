#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/board.sh's stop, start and status, ctest case
# `board_sh_tooling`: a stand-in server (python3's http.server, answering
# /lanes.json) plays the board, started by hand so the pid file names
# another process, as when a board is restarted outside board.sh. status
# finds the server on the port, start refuses a port already served, and
# stop ends the server that listens rather than the recorded pid.
set -u
command -v python3 >/dev/null 2>&1 || { echo "skip: no python3"; exit 77; }
command -v curl >/dev/null 2>&1 || { echo "skip: no curl"; exit 77; }
command -v lsof >/dev/null 2>&1 || command -v ss >/dev/null 2>&1 || { echo "skip: no lsof or ss"; exit 77; }
self=$(cd "$(dirname "$0")" && pwd)
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_boardsh_XXXXXX")
srv=
trap '[ -n "$srv" ] && kill "$srv" 2>/dev/null; rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}
state=$sandbox/state
mkdir -p "$state" "$sandbox/www"
echo '{}' >"$sandbox/www/lanes.json"
port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
# A sandbox for everything start could touch: a regression of its refusal
# stops at "no velo binary" and never spawns a board.
board() {
    BOARD_STATE=$state BOARD_COMM=$comm BOARD_BUILD=$sandbox/nobuild \
        BOARD_SECRETS=$sandbox/secrets VELO_SCRATCH=$sandbox \
        sh "$self/board.sh" "$@" 2>&1
}

# No server: not running.
comm=python3
echo "$port" >"$state/board.port"
out=$(board status)
check "status, nothing serving" "$out" "board: not running"
board status >/dev/null
check "status exit, nothing serving" "$?" "1"

(cd "$sandbox/www" && exec python3 -m http.server "$port" --bind 127.0.0.1 >/dev/null 2>&1) &
srv=$!
tries=0
until curl -s --max-time 1 -o /dev/null "http://127.0.0.1:$port/lanes.json"; do
    tries=$((tries + 1))
    [ "$tries" -lt 50 ] || { echo "FAIL the stand-in server did not come up" >&2; exit 1; }
    sleep 0.1
done
comm=$(basename "$(ps -p "$srv" -o comm=)")
# The recorded pid is a dead one: the server was started another way.
sh -c 'exit 0' &
dead=$!
wait "$dead"
echo "$dead" >"$state/board.pid"

out=$(board status)
check "status finds the listener, not the recorded pid" "$out" "board: running, pid $srv, http://127.0.0.1:$port"

out=$(board start --port "$port")
check "start refuses a port already served" "${out%%(*}" "board: port $port is already served "
board start --port "$port" >/dev/null
check "start exit when the port is served" "$?" "1"

out=$(board stop)
check "stop ends the listener" "$out" "board: stopped pid $srv"
if kill -0 "$srv" 2>/dev/null; then
    check "the server is gone after stop" "alive" "gone"
else
    check "the server is gone after stop" "gone" "gone"
fi
kill -0 "$srv" 2>/dev/null || srv=
check "stop removed the records" "$(ls "$state")" ""
out=$(board stop)
check "stop with nothing recorded" "$out" "board: not running"

# The usual case: the recorded pid is the listener.
(cd "$sandbox/www" && exec python3 -m http.server "$port" --bind 127.0.0.1 >/dev/null 2>&1) &
srv=$!
tries=0
until curl -s --max-time 1 -o /dev/null "http://127.0.0.1:$port/lanes.json"; do
    tries=$((tries + 1))
    [ "$tries" -lt 50 ] || { echo "FAIL the second stand-in server did not come up" >&2; exit 1; }
    sleep 0.1
done
echo "$srv" >"$state/board.pid"
echo "$port" >"$state/board.port"
out=$(board stop)
check "stop of the recorded listener" "$out" "board: stopped pid $srv"
kill -0 "$srv" 2>/dev/null || srv=

if [ "$fails" -ne 0 ]; then
    echo "board_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "board_selftest: all ok"
