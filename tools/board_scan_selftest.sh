#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/board_scan.sh's `lqdiff` rows (gitea #1696), ctest case
# `board_scan_tooling`: in a sandbox repo, a landed landq ticket of two
# commits (a binary file and a.txt, then a.txt renamed and edited and a new
# file) is one net diff; a lone commit is its own diff; a ticket with a
# commit not in the repo and a queued ticket have no row.
set -u
command -v git >/dev/null || { echo "skip: no git"; exit 77; }
# No user git config (diff.renames, say) may change the expected rows.
GIT_CONFIG_GLOBAL=/dev/null
export GIT_CONFIG_GLOBAL
self=$(cd "$(dirname "$0")" && pwd)
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_boardscan_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}
r=$sandbox/repo
git init -q "$r" || exit 1
g() { git -C "$r" -c user.name=t -c user.email=t@t -c commit.gpgsign=false "$@"; }
printf 'base\n' >"$r/base.txt"
g add base.txt && g commit -qm base
seq 1 10 >"$r/a.txt"
printf '\000\001\002' >"$r/bin.dat"
g add a.txt bin.dat && g commit -qm one
c1=$(g rev-parse HEAD)
g mv a.txt c.txt
seq 1 11 >"$r/c.txt"
seq 1 3 >"$r/a2.txt"
g add -A && g commit -qm two
c2=$(g rev-parse HEAD)
printf 'x\ny\n' >"$r/base.txt"
g commit -qam three
c3=$(g rev-parse HEAD)
g update-ref refs/remotes/origin/master HEAD
lq=$sandbox/landq
ticket() { # ticket <n> <state> <shas>
    mkdir -p "$lq/tickets/$1"
    printf 'number %s\ntag t%s\n' "$1" "$1" >"$lq/tickets/$1/ticket"
    printf 'state %s\nat_s 1\nshas %s\n' "$2" "$3" >"$lq/tickets/$1/state"
}
ticket 1 landed "$c1,$c2"
ticket 2 landed "$c3"
ticket 3 landed "$c3,0123456789012345678901234567890123456789"
ticket 4 queued "$c1"
mkdir -p "$sandbox/notes"
(cd "$sandbox" && BOARD_SCAN_LANDED_REPO=$r sh "$self/board_scan.sh" --main "$r" --notes "$sandbox/notes" --landq "$lq") >"$sandbox/out" 2>"$sandbox/err"
check "exit 0" "$?" 0
# Ticket 1, net from before its first commit: c.txt (+11: a.txt never
# existed there), a2.txt (+3), bin.dat (binary, no lines), so 3 files where
# the commits one by one touch 4; ticket 2: base.txt (+2 -1).
check "the lqdiff rows" "$(grep '^lqdiff' "$sandbox/out" | tr '\t' ' ' | sort | tr '\n' '|')" "lqdiff 1 3 14 0|lqdiff 2 1 2 1|"
[ "$fails" -eq 0 ] || exit 1
echo "board_scan_selftest: all rows pass"
