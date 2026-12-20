#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/tsan_cores.sh (gitea #447 S1), ctest case
# `tsan_cores_tooling`, on the cores_sweep_selftest pattern: a FAKE build-tsan
# under mktemp whose `velo` is a stub, so the gate's own arms are proven
# without the real sanitizer build:
#   1. a stub that prints the right checksums silently passes the gate, and
#      its native rows (S1n; no instrumented libs here) say they skipped
#   2. TEETH: a stub that prints one "WARNING: ThreadSanitizer" line on stderr
#      (and the right answer) FAILS the gate — a race report is never passed
#   3. a stub that prints a wrong checksum fails it
#   4. a stub that exits nonzero fails it
#   5. a present-but-not-SanitizeThread dir fails loudly (1); a missing dir
#      skips (77); usage exits 2
#   6. the rows file: every row of a clean run says ok, a wrong checksum is
#      a FAIL-answer row, a failing gate names the file, and a rows path
#      that cannot be written never fails a clean run
#   7. (checked inside 1, 2 and 4) a failing run keeps its rows'
#      stdout/stderr and the rows file in a dir of its own that it names;
#      a clean run keeps none
#   8. a row still running near its clock has its threads backtraced into
#      the rows file (a fake gdb, attached to the row's own pid); a missing
#      or refused gdb is a note there, never a failure of its own
# Never a timing, and never the real build-tsan/.
# Usage: tsan_cores_selftest.sh <repo-root>
set -eu

[ $# -ge 1 ] || { echo "usage: tsan_cores_selftest.sh <repo-root>" >&2; exit 2; }
root=$1
gate=$root/tools/tsan_cores.sh

# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_tsan_selftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
# The gate's scratch (and its rows file) inside this run's own dir: never
# the real gate's rows file of the same tree.
VELO_SCRATCH=$tmp/scratch
export VELO_SCRATCH
mkdir -p "$VELO_SCRATCH"
rowsf=$VELO_SCRATCH/tsan_cores.$(printf '%s' "$(cd "$root" && pwd)" |
    cksum | cut -d' ' -f1).rows
fail=0
check() {
    if [ "$2" != ok ]; then
        echo "tsan_cores_selftest: FAIL: $1" >&2
        fail=1
    fi
}

# A fake SanitizeThread build dir with a stub velo that answers each script.
mk_build() { # <dir> <mode>
    mkdir -p "$1/src"
    # The FFI flag the S2 extern row gates on and the TLS flag the #460
    # https row gates on: present, so the stub exercises those rows too
    # (the real gate reads the same cache lines).
    printf 'CMAKE_BUILD_TYPE:STRING=SanitizeThread\nVELO_HAVE_FFI:INTERNAL=1\nVELO_HAVE_TLS:INTERNAL=1\n' \
        >"$1/CMakeCache.txt"
    cat >"$1/src/velo" <<EOT
#!/bin/sh
mode=$2
for a in "\$@"; do last=\$a; done
case "\$*" in *bench_smallbank.velo*) last=bench_smallbank.velo ;; esac
case \$last in
*cores_pfor_burst.velo) want=1498500 ;;
*cores_stages.velo) want=640000 ;;
"yes | head"*) want=n ;;
"eval 1 | top"*) want=3 ;;
*cores_pfor_print.velo) want=64 ;;
*cores_pfor_cwd.velo) want=64 ;;
*cores_par_lgamma.velo) want=-21760800 ;;
*cores_log_fault.velo) want=done ;;
*cores_http.velo) want="oneshot ok 200 bad 0
keepalive ok 400 bad 0
contained 1
drained 1" ;;
*cores_deadline.velo) want="deadline cut
cancel cut
deadline values 8" ;;
*cores_stdio.velo) want="stdio 1040000" ;;
*cores_chan.velo) want="fanout 251390
byref 31577 182
bounded 1409800
closed 4950 0
contained 28
deadline cut
cancel cut
closewake cut" ;;
*cores_chan_race.velo) want="race 11504000 0" ;;
*cores_borrow_frame.velo) want=16800 ;;
*cores_shared.velo) want="32000 1600 32000 16000" ;;
*cores_shared_str.velo) want="32000 1600 32000 16000 6
32000 64 374" ;;
*cores_shared_txn.velo) want="8000 16000 200 200 0 40 4 5644" ;;
*cores_shared_pfor.velo) want="1000 2000 True 999" ;;
*cores_pfor_chan.velo) want=409600 ;;
*cores_shared_bulk.velo) want="0 0 1032 64 0" ;;
*cores_shared_snapshot.velo) want="0 64 1024 64" ;;
*cores_shared_setdefault.velo) want="128 128 1024 8 32 32" ;;
*cores_shared_list.velo) want="961 256 4601120 True True" ;;
*cores_shared_len.velo) want="0 256 256" ;;
*bench_smallbank.velo) want="smallbank ok" ;;
*cores_chan_ask.velo) want="ask 217353 0" ;;
*cores_chan_ask_close.velo) want="ask-close 8 True" ;;
*cores_chan_ask_return.velo) want="ask-return 8 True
successor 60" ;;
*cores_extern.velo) want=64 ;;
*stop_cores.velo)
    trap 'kill \$!; exit 143' TERM
    sleep 30 &
    : >stop.ready
    printf 'c\nc\nc\nc\nc\nc\nc\nc\nc\n'
    wait
    ;;
*stop_int_cores.velo)
    trap 'printf "c\\nc\\nc\\nc\\nc\\nc\\nc\\nc\\nj\\n"; kill \$!; exit 4' INT
    sleep 30 &
    : >stop.ready
    wait
    ;;
*stop_term_cores.velo)
    trap 'printf "c\\nc\\nc\\nc\\nc\\nc\\nc\\nc\\nj\\n"; kill \$!; exit 4' TERM
    sleep 30 &
    : >stop.ready
    wait
    ;;
*localhost.key.pem) want="oneshot ok 200 bad 0
contained 1
silent 1
accepted 203" ;;
*) want=705894 ;;
esac
case \$mode in
hang)
    # The burst row hangs until the gate's watcher has written the burst
    # row's result, then fails: synced on the event, no clock.
    case \$last in
    *cores_pfor_burst.velo)
        sleep 120 &
        child=\$!
        while ! grep -q -e 'backtrace of burst --cores 8: pid [0-9]* (sleep)' \
            -e 'no backtrace of burst --cores 8 pid [0-9]* (ptrace' \
            -e 'on PATH' "\$VELO_SCRATCH"/tsan_cores.*.rows 2>/dev/null; do
            sleep 1
        done
        kill \$child
        exit 5
        ;;
    esac
    ;;
race) echo "==1==WARNING: ThreadSanitizer: data race (pid=1)" >&2 ;;
wrong) want=1 ;;
die) exit 3 ;;
esac
echo "\$want"
exit 0
EOT
    chmod +x "$1/src/velo"
}

# 1. a clean stub passes
mk_build "$tmp/good" clean
sh "$gate" "$root" "$tmp/good" >"$tmp/o1" 2>"$tmp/e1" || check "clean stub failed: $(cat "$tmp/e1")" bad
grep -q '^tsan_cores: ok$' "$tmp/o1" || check "clean stub: no ok line" bad
[ "$(grep -c '^tsan_cores: ok: ' "$tmp/o1")" = 37 ] || check "want 37 rows" bad
# A stub build has no instrumented libs: the native rows (gitea #447 S1n)
# must SAY they were skipped, never vanish silently.
grep -q '^tsan_cores: native rows skipped' "$tmp/o1" ||
    check "stub build: native rows not visibly skipped" bad
[ -f "$rowsf" ] || check "clean stub: no rows file" bad
[ "$(grep -c ' ok ' "$rowsf" 2>/dev/null)" = \
  "$(grep -c '^tsan_cores: ok: ' "$tmp/o1")" ] ||
    check "clean stub: the rows file's ok rows are not the printed ones" bad
! grep -q FAIL "$rowsf" 2>/dev/null || check "clean stub: a FAIL row" bad
! grep -q 'backtrace' "$rowsf" 2>/dev/null ||
    check "clean stub: a row was backtraced" bad
[ ! -d "$VELO_SCRATCH/tsan_cores-fail" ] ||
    check "clean stub: a failure dir was kept" bad

# 2. TEETH: a TSan report fails the gate
mk_build "$tmp/race" race
if sh "$gate" "$root" "$tmp/race" >"$tmp/o2" 2>"$tmp/e2"; then
    check "a ThreadSanitizer report was NOT failed (the gate is dead)" bad
fi
grep -q 'ThreadSanitizer report' "$tmp/e2" || check "report not named" bad
grep -q "every row's time and verdict: $rowsf" "$tmp/e2" ||
    check "a failing gate did not name its rows file" bad
grep -q ' FAIL-report ' "$rowsf" 2>/dev/null ||
    check "a report is not a FAIL-report row" bad
# The failing rows' own stderr outlives the run (the rows file and ctest's
# log are rewritten by the next one), in a dir the gate names.
keepd=$(sed -n 's/^tsan_cores: the failing rows.* kept in //p' "$tmp/e2")
if [ -z "$keepd" ] || [ ! -d "$keepd" ]; then
    check "a failing gate kept no output dir" bad
else
    grep -lq 'WARNING: ThreadSanitizer' "$keepd"/*.err 2>/dev/null ||
        check "the kept dir holds no row's TSan report" bad
    cmp -s "$keepd/rows" "$rowsf" ||
        check "the kept dir holds no copy of the rows file" bad
fi

# 3. a wrong checksum fails
mk_build "$tmp/wrong" wrong
if sh "$gate" "$root" "$tmp/wrong" >/dev/null 2>"$tmp/e3"; then
    check "a wrong checksum passed" bad
fi
grep -q "want '705894'" "$tmp/e3" || check "wrong checksum not named" bad
grep -q ' FAIL-answer ' "$rowsf" 2>/dev/null ||
    check "a wrong checksum is not a FAIL-answer row" bad

# 4. a nonzero exit fails
mk_build "$tmp/die" die
if sh "$gate" "$root" "$tmp/die" >/dev/null 2>"$tmp/e4"; then
    check "a nonzero run passed" bad
fi
grep -q 'exit 3' "$tmp/e4" || check "nonzero exit not named" bad
grep -q ' FAIL-exit ' "$rowsf" 2>/dev/null ||
    check "a nonzero exit is not a FAIL-exit row" bad
[ "$(ls -1d "$VELO_SCRATCH"/tsan_cores-fail/*/ 2>/dev/null | wc -l)" -eq 3 ] ||
    check "three failing runs did not keep three dirs" bad


# 5. environment arms
mkdir -p "$tmp/debug/src"
echo 'CMAKE_BUILD_TYPE:STRING=Debug' >"$tmp/debug/CMakeCache.txt"
rc=0; sh "$gate" "$root" "$tmp/debug" >/dev/null 2>&1 || rc=$?
[ "$rc" = 1 ] || check "non-SanitizeThread dir exit $rc, want 1" bad
rc=0; sh "$gate" "$root" "$tmp/nope" >/dev/null 2>&1 || rc=$?
[ "$rc" = 77 ] || check "missing dir exit $rc, want 77" bad
rc=0; sh "$gate" >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || check "usage exit $rc, want 2" bad

# 6. a rows path that cannot be written: a clean run still passes
rm -f "$rowsf"
mkdir "$rowsf"
sh "$gate" "$root" "$tmp/good" >/dev/null 2>"$tmp/e6" ||
    check "an unwritable rows file failed a clean run: $(cat "$tmp/e6")" bad
rmdir "$rowsf"

# 8. the backtrace of a row near its clock. The watcher fires 1 s into each
# row (a 120 s clock, 119 s of lead); only the hanging row is still there.
mk_build "$tmp/hang" hang
mkdir -p "$tmp/gdbok" "$tmp/gdbno"
printf '#!/bin/sh\necho "#0 fake frame $*"\n' >"$tmp/gdbok/gdb"
printf '#!/bin/sh\necho "ptrace: Operation not permitted."\nexit 1\n' \
    >"$tmp/gdbno/gdb"
chmod +x "$tmp/gdbok/gdb" "$tmp/gdbno/gdb"
# hang_run <gdb> <tag>: one gate run; it must fail on the hung row only.
hang_run() {
    rc=0
    VELO_TSAN_ROW_SECS=120 VELO_TSAN_BT_SECS=119 VELO_TSAN_GDB=$1 \
        sh "$gate" "$root" "$tmp/hang" >"$tmp/o8$2" 2>"$tmp/e8$2" || rc=$?
    [ "$rc" = 1 ] || check "hang $2: gate exit $rc, want 1" bad
    grep -q 'FAIL: burst --cores 8: exit 5' "$tmp/e8$2" ||
        check "hang $2: the hung row did not fail on its own exit" bad
    [ "$(grep -c '^tsan_cores: ok: ' "$tmp/o8$2")" = 36 ] ||
        check "hang $2: want the other 36 rows ok" bad
}
hang_run "$tmp/gdbok/gdb" ok
grep -q '^backtrace of burst --cores 8: pid [0-9]* (sleep)' "$rowsf" ||
    check "the row's child process was not backtraced" bad
grep -q '^backtrace of burst --cores 8: pid [0-9]* (velo)' "$rowsf" ||
    check "no backtrace line naming the row's own process" bad
grep -q '^  bt| #0 fake frame -batch -p [0-9]* -ex thread apply all bt$' \
    "$rowsf" || check "the backtrace did not land in the rows file" bad
hang_run "$tmp/gdbno/gdb" refused
grep -q '^note: no backtrace of burst --cores 8 pid [0-9]* (ptrace_scope .*not permitted' \
    "$rowsf" || check "a refused ptrace is not a note" bad
hang_run "$tmp/no-such-gdb" missing
grep -q '^note: no backtrace of burst --cores 8: no .*no-such-gdb on PATH' \
    "$rowsf" || check "a missing gdb is not a note" bad
grep -q 'backtrace of' "$tmp/e8missing" &&
    check "a missing gdb reached the gate's stderr" bad

[ "$fail" = 0 ] || exit 1
echo "tsan_cores_selftest: ok"
