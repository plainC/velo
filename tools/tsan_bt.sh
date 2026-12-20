#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE ONE COPY of the TSan rungs' hang diagnosis, sourced by tools/tsan_cores.sh
# and tools/tsan_lang.sh: a row still running `bt_lead` seconds before its
# `row_secs` clock has every thread of its process tree backtraced by gdb into
# the rows file (`bt|` lines); a missing gdb or a refused ptrace leaves a
# `note:` line there instead and fails nothing.
#
# The sourcing script defines BEFORE sourcing: tmp (its scratch dir), gate_pid
# (its own pid), gdb, bt_lead, row_secs, rows (the rows file path) and row_note
# (appends a line to it). After sourcing: start `bt_watch <label> <prefix> &` beside a row
# and run the row through `sh "$pidexec" <prefix>.pid <gate_pid> <cmd...>`;
# touch <prefix>.done when the row ends.
# pids_under <pid>: <pid> and every live descendant, one per line (breadth
# first from one `ps` snapshot, so it is the same on Linux and macOS).
pids_under() {
    ps -A -o pid= -o ppid= 2>/dev/null | awk -v root="$1" '
        { kid[$2] = kid[$2] " " $1 }
        END {
            n = 1; q[1] = root
            for (i = 1; i <= n; i++) {
                print q[i]
                m = split(kid[q[i]], k, " ")
                for (j = 1; j <= m; j++) q[++n] = k[j]
            }
        }'
}
# row_backtrace <label> <pidfile>: every thread's stack of the row's process
# tree, into the rows file. A missing gdb, a refused ptrace
# (kernel.yama.ptrace_scope 1 admits only an ancestor) or a vanished pid is a
# note, never a failure.
row_backtrace() {
    _bl=$1
    _bp=$(cat "$2" 2>/dev/null || true)
    case $_bp in
    '' | *[!0-9]*)
        row_note "note: no backtrace of $_bl: its pid was not recorded"
        return 0
        ;;
    esac
    if ! command -v "$gdb" >/dev/null 2>&1; then
        row_note "note: no backtrace of $_bl: no $gdb on PATH"
        return 0
    fi
    for _bq in $(pids_under "$_bp" | head -8); do
        _bc=$(ps -o comm= -p "$_bq" 2>/dev/null | sed 's|.*/||')
        [ -n "$_bc" ] || _bc='?'
        # A script run through its interpreter: name the script, not the shell.
        case $_bc in
        sh | bash | dash | zsh)
            _bx=$(ps -o args= -p "$_bq" 2>/dev/null | awk '{ for (i = 2; i <= NF; i++) if ($i !~ /^-/) { print $i; exit } }' |
                sed 's|.*/||')
            [ -z "$_bx" ] || _bc=$_bx
            ;;
        esac
        timeout 20 "$gdb" -batch -p "$_bq" -ex 'thread apply all bt' \
            >"$2.bt" 2>&1 || :
        # Written once gdb is done, so a line naming the row means its stacks
        # were taken (the self-test's hung row waits for exactly that).
        if grep -q '^#[0-9]' "$2.bt"; then
            row_note "backtrace of $_bl: pid $_bq ($_bc), ${bt_lead}s" \
                "before its ${row_secs}s clock"
            { sed 's/^/  bt| /' "$2.bt"; } 2>/dev/null >>"$rows" || :
        else
            _bs=$(cat /proc/sys/kernel/yama/ptrace_scope 2>/dev/null ||
                echo '?')
            row_note "note: no backtrace of $_bl pid $_bq (ptrace_scope" \
                "$_bs): $(grep -m1 -i -e ptrace -e denied -e 'not permitted' \
                    "$2.bt" || tail -n 1 "$2.bt")"
        fi
    done
}
# bt_watch <label> <row-file-prefix>: in the background beside a row. At the
# row's clock minus bt_lead, if it has not ended (no <prefix>.done), wait for
# its pid and backtrace it. Never waited for per row: it ends by itself within
# a second of the row (or of $tmp or the gate going away), or one gdb timeout
# if a backtrace is in flight.
bt_watch() {
    _wt=$(($(date +%s) + row_secs - bt_lead))
    while [ "$(date +%s)" -lt "$_wt" ]; do
        [ -d "$tmp" ] && [ ! -e "$2.done" ] || return 0
        kill -0 "$gate_pid" 2>/dev/null || return 0
        sleep 1
    done
    while [ ! -s "$2.pid" ]; do
        [ -d "$tmp" ] && [ ! -e "$2.done" ] || return 0
        kill -0 "$gate_pid" 2>/dev/null || return 0
        sleep 1
    done
    [ -e "$2.done" ] || row_backtrace "$1" "$2.pid"
}
# pidexec <pidfile> <tracer-pid> <command...>: records its pid, names
# <tracer-pid> (this gate) and its descendants as the process's ptracer
# (PR_SET_PTRACER, which survives the exec; Linux, through python3 where there
# is one) so the watcher's gdb may attach under ptrace_scope 1, then execs the
# command. A script file, not an inline `sh -c`: the cage's string goes
# through systemd-run, which expands a `$$` in it to `$`.
pidexec=$tmp/pidexec.sh
cat >"$pidexec" <<'EOF_PIDEXEC'
echo $$ >"$1"
tracer=$2
shift 2
if command -v python3 >/dev/null 2>&1; then
    exec python3 -I -c '
import ctypes, os, signal, sys
try:
    libc = ctypes.CDLL(None)
    libc.prctl.argtypes = [ctypes.c_int] + [ctypes.c_ulong] * 4
    libc.prctl(0x59616D61, int(sys.argv[1]), 0, 0, 0)
except (AttributeError, OSError, ValueError):
    pass
for _s in ("SIGPIPE", "SIGXFSZ"):
    if hasattr(signal, _s):
        signal.signal(getattr(signal, _s), signal.SIG_DFL)
os.execvp(sys.argv[2], sys.argv[2:])
' "$tracer" "$@"
fi
exec "$@"
EOF_PIDEXEC
