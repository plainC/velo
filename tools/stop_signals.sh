#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A signal is a graceful stop, on both backends: a parked task's defer prints,
# the status is 128 plus the signal, a second signal or the deadline ends what
# will not stop. Each program in tests/system/scripts/stop_*.velo says when it is
# ready (tools/stop_signal_row.sh); a status and a defer's line are the verdict,
# and neither fits a lang case.
#
# Usage: stop_signals.sh <repo-root> <velo> <libdir>   (absolute paths)
root=$1
velo=$2
libdir=$3
[ $# -eq 3 ] || { echo "usage: stop_signals.sh <repo-root> <velo> <libdir>" >&2; exit 2; }
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo" || exit 2
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_stop_signals_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
scripts=$root/tests/system/scripts
libs=$(sh "$root/tools/runtime_archives.sh" "$libdir")
link_libs=$(sh "$root/tools/runtime_archives.sh" --link "$libdir")
cflags=$(grep -v '^#' "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
fails=0
overrun_ok=no

fail() {
    echo "stop_signals: FAIL: $1" >&2
    fails=$((fails + 1))
}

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

# row <label> <mode> <sig> <sig2> <want-status> <max-ms> <min-ms> <want-out|-> <cmd>
# <cmd> is one string of already-quoted words. The stdout comparison sorts, since
# cores print in no fixed order. A stderr with anything in it fails, apart from a
# slice watchdog's line under overrun_ok=yes, for a fixture that must not park.
row() {
    label=$1 mode=$2 sig=$3 sig2=$4 want=$5 max=$6 min=$7 wantout=$8 cmd=$9
    velo_memcap_run_capped "$tmp/rc" 2097152 60 \
        "sh '$root/tools/stop_signal_row.sh' '$tmp' $mode $sig $sig2 $cmd" || true
    st=$(cat "$tmp/st" 2>/dev/null)
    ms=$(cat "$tmp/ms" 2>/dev/null)
    [ "$st" = "$want" ] || fail "$label: status '$st', cage $VELO_MEMCAP_RC, wanted $want"
    [ -n "$ms" ] && [ "$ms" -le "$max" ] || fail "$label: took '$ms' ms, over $max"
    [ -n "$ms" ] && [ "$ms" -ge "$min" ] || fail "$label: took '$ms' ms, under $min"
    if [ "$wantout" != - ]; then
        got=$(sort "$tmp/out" 2>/dev/null | tr '\n' ' ')
        [ "$got" = "$wantout${wantout:+ }" ] || fail "$label: stdout '$got', wanted '$wantout'"
    fi
    drop='^$'
    [ "$overrun_ok" = yes ] && drop='watchdog: '
    [ "$overrun_ok" = abandon ] && drop='cleanup deadline expired\|^$'
    if grep -qv "$drop" "$tmp/err" 2>/dev/null; then
        fail "$label: stderr not quiet"
        sed -n 1,3p "$tmp/err" >&2
    fi
    echo "stop_signals: $label: status $st in $ms ms"
}

# The two ways to run fixture $1, the second with the cleanup-wait budget $2.
vm() {
    printf "'%s' --quiet '%s/%s.velo'" "$velo" "$scripts" "$1"
}
vm_bounded() {
    printf "'%s' --quiet --shutdown-deadline-ms 100 '%s/%s.velo'" "$velo" "$scripts" "$1"
}
native() {
    printf "'%s/%s'" "$tmp" "$1"
}
native_bounded() {
    printf "env VELO_SHUTDOWN_DEADLINE_MS=100 '%s/%s'" "$tmp" "$1"
}
both() { # <fixture> <mode> <sig> <sig2> <status> <max> <min> <out>
    row "$1 $3 vm" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$(vm "$1")"
    [ -x "$tmp/$1" ] || build_native "$1"
    [ -x "$tmp/$1" ] && row "$1 $3 native" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$(native "$1")"
}
bounded() { # <fixture> <mode> <status> <min-ms> <out>: SIGTERM, then the deadline
    row "$1 deadline vm" "$2" TERM - "$3" 20000 "$4" "$5" "$(vm_bounded "$1")"
    [ -x "$tmp/$1" ] || build_native "$1"
    [ -x "$tmp/$1" ] && row "$1 deadline native" "$2" TERM - "$3" 20000 "$4" "$5" "$(native_bounded "$1")"
}

# The three parks, and the three statuses on one of them.
both stop_recv plain TERM - 143 4000 0 cleanup
both stop_sleep plain TERM - 143 4000 0 cleanup
both stop_accept plain TERM - 143 4000 0 cleanup
both stop_sleep plain INT - 130 4000 0 cleanup
both stop_sleep plain HUP - 129 4000 0 cleanup
both stop_sleep group INT - 130 4000 0 cleanup

# A signal ignored at the start stays ignored: the SIGTERM after it is the first.
both stop_sleep hupign HUP then:TERM 143 4000 0 cleanup

# A second signal ends a defer that hangs at once, with the first one's status;
# the bound is under the 5 s a single signal would take.
both stop_hang plain TERM TERM 143 3500 0 -
both stop_hang plain INT TERM 130 3500 0 -

# Alone, a hanging defer ends at the deadline and the drain's grace. What it
# printed still gets out.
bounded stop_hang plain 143 1000 cleanup
row "stop_hang default deadline vm" plain TERM - 143 12000 4500 cleanup "$(vm stop_hang)"
row "stop_hang default deadline native" plain TERM - 143 12000 4500 cleanup "$(native stop_hang)"

# What no TERMINATE reaches, each ended by the deadline: its defer never runs.
bounded stop_spin plain 143 1000 ""
bounded stop_print fifo 143 1000 -
bounded stop_extern fifoin 143 1000 ""

# A subprocess's tree is gone when the program is, SIGTERM-immune part included.
expect_tree_gone() {
    pid=$(sed -n 1p "$tmp/stop.ready")
    [ -n "$pid" ] || { fail "$1: no pid"; return; }
    if [ -e "$tmp/tree_left" ]; then
        kill -9 "$pid" 2>/dev/null
        fail "$1: pid $pid outlived the stop"
    fi
}
both_tree() { # <fixture> <mode> <sig> <status> <min-ms>
    row "$1 $3 vm" "$2" "$3" - "$4" 8000 "$5" cleanup "$(vm "$1")"
    expect_tree_gone "$1 $3 vm"
    [ -x "$tmp/$1" ] || build_native "$1"
    [ -x "$tmp/$1" ] || return
    row "$1 $3 native" "$2" "$3" - "$4" 8000 "$5" cleanup "$(native "$1")"
    expect_tree_gone "$1 $3 native"
}
# The floor is the launcher's grace: stop_tree's inner sleep ignores SIGTERM, so a
# program that waited for its tree cannot end sooner. It pins that wait, which the
# leftover check cannot see, as the tree dies at the grace either way.
both_tree stop_tree plain TERM 143 1900
# The children's grace outlasts a short drain, and the deadline waits for it.
row "stop_tree deadline vm" plain TERM - 143 8000 1900 cleanup "$(vm_bounded stop_tree)"
expect_tree_gone "stop_tree deadline vm"
row "stop_tree deadline native" plain TERM - 143 8000 1900 cleanup "$(native_bounded stop_tree)"
expect_tree_gone "stop_tree deadline native"
both_tree stop_tree_group group INT 130 0

# Tasks parked on four schedulers: every defer ran.
eight="child child child child child child child child cleanup"
row "stop_cores vm" plain TERM - 143 4000 0 "$eight" \
    "'$velo' --quiet --cores 4 '$scripts/stop_cores.velo'"
if build_native stop_cores; then
    row "stop_cores native" plain TERM - 143 4000 0 "$eight" \
        "env VELO_CORES=4 '$tmp/stop_cores'"
fi

# A loop that yields is stopped by the first signal, its defer run: no deadline.
both stop_coop plain TERM - 143 2000 0 cleanup

# exit() while a sibling never parks: the cleanup cannot reach it, so the
# deadline's hard exit ends the process with exit()'s status, not 0.
overrun_ok=abandon
row "stop_exit_spin vm" plain WINCH - 15 12000 4000 - \
    "'$velo' --quiet --cores 4 '$scripts/stop_exit_spin.velo'"
if build_native stop_exit_spin; then
    row "stop_exit_spin native" plain WINCH - 15 12000 4000 - \
        "env VELO_CORES=4 '$tmp/stop_exit_spin'"
fi
overrun_ok=no

# A stop that lands while main spawns: its join does not wait for a core that
# has gone, under the budget that would otherwise run out.
overrun_ok=yes
row "stop_spawning vm" plain TERM - 143 2500 0 - \
    "'$velo' --quiet --cores 4 '$scripts/stop_spawning.velo'"
if build_native stop_spawning; then
    row "stop_spawning native" plain TERM - 143 2500 0 - \
        "env VELO_CORES=4 '$tmp/stop_spawning'"
fi
overrun_ok=no

# both, for a fixture that returns: the native driver prints main's value.
both_ret() { # <fixture> <mode> <sig> <sig2> <status> <max> <min> <out>
    row "$1 $3 vm" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$(vm "$1")"
    [ -x "$tmp/$1" ] || build_native "$1"
    [ -x "$tmp/$1" ] && row "$1 $3 native" "$2" "$3" "$4" "$5" "$6" "$7" "$5 $8" "$(native "$1")"
}

# A program that takes Ctrl-C (the `signals` module, docs/async-terminate.md
# section 11). It answers with a status of its own and stays alive with only the
# receive parked; a terminal's Ctrl-C to the group is the same; an untaken
# SIGTERM and SIGHUP still stop it.
both_ret stop_int_take plain INT - 3 4000 0 "cleanup interrupt 2"
both_ret stop_int_take group INT - 3 4000 0 "cleanup interrupt 2"
both stop_int_take plain TERM - 143 4000 0 cleanup
both stop_int_take plain HUP - 129 4000 0 cleanup
# Never received: the second SIGINT ends it at once, its defer not run.
both stop_int_deaf plain INT INT 130 3500 0 ""
# The task that took it ended: the next SIGINT is the default stop.
both stop_int_gone plain INT INT 130 4000 0 "cleanup listener 2"
# Eight listeners on four schedulers all hear one SIGINT.
eightc="child 2 child 2 child 2 child 2 child 2 child 2 child 2 child 2 joined"
row "stop_int_cores vm" plain INT - 4 4000 0 "$eightc" \
    "'$velo' --quiet --cores 4 '$scripts/stop_int_cores.velo'"
if build_native stop_int_cores; then
    row "stop_int_cores native" plain INT - 4 4000 0 "4 $eightc" \
        "env VELO_CORES=4 '$tmp/stop_int_cores'"
fi

# A program that takes SIGTERM (docs/async-terminate.md section 11): it drains
# and returns 0 with only its receive parked; a Ctrl-C it does not take still
# stops it. Never received, the second SIGTERM is the default stop, its defer
# run, 143 (not Ctrl-C's instant 130).
both_ret stop_term_take plain TERM - 0 4000 0 "cleanup term 15"
both stop_term_take plain INT - 130 4000 0 cleanup
both stop_term_deaf plain TERM TERM 143 4000 0 cleanup
# Eight channels on four schedulers, each taking INT and TERM, all hear one
# SIGTERM by its number.
eightt="child 15 child 15 child 15 child 15 child 15 child 15 child 15 child 15 joined"
row "stop_term_cores vm" plain TERM - 4 4000 0 "$eightt" \
    "'$velo' --quiet --cores 4 '$scripts/stop_term_cores.velo'"
if build_native stop_term_cores; then
    row "stop_term_cores native" plain TERM - 4 4000 0 "4 $eightt" \
        "env VELO_CORES=4 '$tmp/stop_term_cores'"
fi

# SIGUSR1 (POSIX) is never a stop. Untaken it keeps the default action, the
# process ends at once (128 + the host's SIGUSR1: 138 on Linux, 158 on macOS),
# its defer not run. Taken, each one arrives by its number and the program
# goes on; SIGTERM still stops it. Released, the next one has the default
# action again. The max-ms bound fails a first SIGUSR1 that killed the
# program, as the row then waits for stop.hanging in vain.
usr1_killed=$((128 + $(python3 -c "import signal; print(int(signal.SIGUSR1))")))
both stop_sleep plain USR1 - "$usr1_killed" 4000 0 ""
both_ret stop_usr1_take plain USR1 USR1 0 4000 0 "cleanup usr1 10 usr1 10"
both stop_usr1_take plain TERM - 143 4000 0 cleanup
both stop_usr1_gone plain USR1 USR1 "$usr1_killed" 4000 0 -

if [ "$fails" -ne 0 ]; then
    echo "stop_signals: $fails failure(s)" >&2
    exit 1
fi
echo "stop_signals: ok"
