#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/rss_pin.sh — the ABSOLUTE peak-RSS pin for scoped pools (gitea #228,
# docs/scoped-pools-design.md §5.1, DEC-SP-7 (a)); ctest cases
# `scoped_pools_rss` and, in a TLS build, `scoped_pools_rss_tls`.
#
#   rss_pin.sh <velo> <libdir> <fixture.velo>...
#
# <libdir> is where the static libvelo_*.a live (the native arm links the
# emitted C against them, exactly as tools/perf_smoke_run.sh does).
#
# Each fixture under tests/rss/ is a residue program — one that grew LINEARLY
# in its iteration count before its loop became a rewinding scope — and
# carries its own bound in header lines:
#
#   # rss-cap-kb: <n>      the per-program cap, in KB
#   # rss-arms: vm native   which backends this gate runs it on
#   # rss-expect: <stdout>   the program's exact one-line output
#   # rss-stdin-mb: <n>      optional: stdin is a PIPE carrying n MiB of zero
#                            bytes (default /dev/null), for a streaming read
#   # rss-args: <words>      optional: the program's command-line words, on
#                            both arms; `@TLS@` names tests/fixtures/tls (a
#                            fixture that serves a loopback TLS session).
#                            Words split on whitespace and pass unquoted (no
#                            space inside a word but through `@TLS@`); a
#                            relative word resolves in the run's temp dir,
#                            where both arms run
#   # rss-secs: <n>          optional: the clock of each arm (and of its
#                            emit), in seconds, for a fixture that runs long
#                            on purpose; the larger of it and
#                            VELO_RSS_PIN_SECS (default 60) applies
#
# Each listed arm runs under velo_memcap_run_capped with the fixture's OWN cap
# as the cgroup's MemoryMax. Unlike perf_smoke_run (a RUNAWAY detector with
# one 2 GiB cap), this is an absolute bound per program: a result tens of MB
# over the flat post-fix figure is a FAILURE. Peak RSS does not move under
# ladder contention (it is not a timing), which is what makes an absolute
# cap ladder-safe where a time threshold would not be.
#
# Outcomes per arm: 137 (the cage killed it) = "PEAK RSS OVER CAP", FAIL;
# 124 = the clock, FAIL; any other nonzero, or output other than the
# `rss-expect` line, = FIXTURE ROT (or a miscompile), FAIL.
#
# THE SCOPE CAGE IS REQUIRED. The `ulimit -v` fallback bounds ADDRESS SPACE,
# not RSS, and a velo binary's address space alone exceeds these caps, so
# without a session bus the gate SKIPS (77) visibly rather than measure the
# wrong resource.
#
# THE NATIVE ARM (gitea #228 S3) follows tools/perf_smoke_run.sh's recipe:
# `--emit-c` (itself caged), the driver appended, compiled with the ONE flag
# file tools/codegen_parity.cflags against <libdir>'s libvelo_*.a, and the
# binary run under the fixture's cap. The driver prints main's result line
# after the program's own output (`None` for these fixtures), so the native
# arm compares the output with that LAST line dropped.
#
# TEETH (proven by hand in a scratch copy, the mandatory replant): neuter
# VELO_OP_SCOPE_REWIND to a no-op and every VM arm dies with 137; drop the
# native rewind emission (codegen's lower_scope_rewind) and the select_loop,
# str_loop and gen_instances native arms die with 137 (the two spawn_await
# native arms are flat without it — the per-binding recycle — and guard that
# recycle, not the rewind). S4 (the generator-INSTANCE scope): neutering the
# instance's rewind on both backends kills the gen_instance_only and
# gen_instance_break arms of both with 137; dropping the VM's GEN_FREE on the
# return edge kills gen_instance_return's VM arm (its native arm is flat by
# construction — the native instance is a C local). gitea #502: dropping
# velo_arena_grow_last from velo_cglist_i64_append, or its chunk move, kills
# the list_slots_1m and list_grow_turns native arms with 137.
set -eu

[ $# -ge 3 ] || {
    echo "rss_pin: NOTHING RUN — usage: rss_pin.sh <velo> <libdir>" \
        "<fixture>..." >&2
    exit 2
}
velo=$1
libdir=$2
shift 2
# Both arms run in the run's temp dir (a fixture may write files there), so
# every path they name is absolute.
case $velo in /*) ;; *) velo=$(pwd)/$velo ;; esac
[ $# -ge 1 ] || {
    echo "rss_pin: NOTHING RUN — no fixtures given" >&2
    exit 2
}
[ -x "$velo" ] || {
    echo "rss_pin: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}

. "$(dirname "$0")/memcap.sh"

# The scope check comes FIRST: on an accel build with no session bus the
# guard below would refuse (exit 2) the fallback cage, and this gate
# promises a visible skip there instead.
if ! velo_memcap_have_scope; then
    echo "rss_pin: SKIP — no cgroup scope cage (no user session bus); the" \
        "ulimit fallback bounds address space, not RSS" >&2
    exit 77
fi
# An instrumented velo's shadow memory alone breaks every cap: not a
# measurement of the pools.
if velo_memcap_looks_instrumented "$velo"; then
    echo "rss_pin: SKIP — $velo looks sanitizer-instrumented; its shadow" \
        "memory is not what these caps bound" >&2
    exit 77
fi
velo_memcap_guard_binary "$velo"
run_s=${VELO_RSS_PIN_SECS:-60}

root=$(dirname "$0")/..
VELO_RSS_TLS_DIR=$(cd "$root" && pwd)/tests/fixtures/tls
export VELO_RSS_TLS_DIR
cflags_file=$root/tools/codegen_parity.cflags
driver=$root/tests/system/codegen_driver.c
[ -f "$cflags_file" ] && [ -f "$driver" ] || {
    echo "rss_pin: missing $cflags_file or $driver" >&2
    exit 2
}
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$libdir")
link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$libdir")
cc=${CC:-cc}
# The emit's own cage: a runaway EMITTER is perf_smoke's business, but this
# gate must not be the one that lets it take the box.
emit_kb=2097152

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_rss_pin_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

fail=0
n=0
for f in "$@"; do
    case $f in /*) ;; *) f=$(pwd)/$f ;; esac
    base=$(basename "$f" .velo)
    cap=$(sed -n 's/^# rss-cap-kb:[[:space:]]*\([0-9][0-9]*\)[[:space:]]*$/\1/p' "$f" | head -1)
    arms=$(sed -n 's/^# rss-arms:[[:space:]]*//p' "$f" | head -1)
    expect=$(sed -n 's/^# rss-expect:[[:space:]]*//p' "$f" | head -1)
    stdin_mb=$(sed -n 's/^# rss-stdin-mb:[[:space:]]*\([0-9][0-9]*\)[[:space:]]*$/\1/p' "$f" | head -1)
    secs=$(sed -n 's/^# rss-secs:[[:space:]]*\([0-9][0-9]*\)[[:space:]]*$/\1/p' "$f" | head -1)
    arm_s=$run_s
    if [ -n "$secs" ] && [ "$secs" -gt "$run_s" ]; then
        arm_s=$secs
    fi
    # @TLS@ stays a quoted variable reference until the arm's shell runs
    # the command, so a root path with spaces or `&` passes through intact.
    pargs=$(sed -n 's/^# rss-args:[[:space:]]*//p' "$f" | head -1 |
        sed 's|@TLS@|"$VELO_RSS_TLS_DIR"|g')
    if [ -n "$stdin_mb" ]; then
        feed="head -c $((stdin_mb * 1048576)) /dev/zero |"
        devnull=
    else
        feed=
        devnull="</dev/null"
    fi
    if [ -z "$cap" ] || [ -z "$arms" ] || [ -z "$expect" ]; then
        echo "rss_pin: $base: FIXTURE ROT — no '# rss-cap-kb:' /" \
            "'# rss-arms:' / '# rss-expect:' header line"
        fail=1
        continue
    fi
    velo_memcap_require_kb "$cap" "$base rss-cap-kb"
    for arm in $arms; do
        case $arm in
        vm)
            cmd="cd '$tmp' && $feed exec '$velo' --quiet '$f' $pargs $devnull"
            ;;
        native)
            if [ -z "$libs" ]; then
                echo "rss_pin: $base [native]: no libvelo_*.a under $libdir"
                fail=1
                continue
            fi
            rm -f "$tmp/prog.c" "$tmp/prog"
            erc=0
            velo_memcap_run_capped "$tmp/.rc" "$emit_kb" "$arm_s" \
                "exec '$velo' --quiet --emit-c '$f' </dev/null" \
                >"$tmp/prog.c" 2>"$tmp/err" || erc=$?
            if [ "$erc" -ne 0 ]; then
                echo "rss_pin: $base [native]: FIXTURE ROT — the emit" \
                    "failed (exit $erc):"
                head -5 "$tmp/err"
                fail=1
                continue
            fi
            printf '\n' >>"$tmp/prog.c"
            cat "$driver" >>"$tmp/prog.c"
            # The libraries the fixture's `@extern` bindings need — the same
            # seam perf_smoke_run.sh / parity.sh use, so a fixture that binds
            # one is not misread as "did not compile".
            extra_libs=$("$velo" --link-libs "$f" 2>/dev/null | tr '\n' ' ')
            # The program's own header search path (an @extern's include=),
            # as compiler_report.sh and parity.sh pass it (gitea #531).
            extra_inc=$("$velo" --include-flags "$f" 2>/dev/null | tr '\n' ' ')
            # shellcheck disable=SC2086
            if ! $cc $cflags -I "$root/include" $extra_inc "$tmp/prog.c" \
                $link_libs -lm -lpthread \
                $extra_libs -o "$tmp/prog" 2>"$tmp/err"; then
                echo "rss_pin: $base [native]: FIXTURE ROT — the emitted C" \
                    "did not compile:"
                head -10 "$tmp/err"
                fail=1
                continue
            fi
            cmd="cd '$tmp' && $feed exec ./prog $pargs $devnull"
            ;;
        *)
            echo "rss_pin: $base: FIXTURE ROT — unknown arm '$arm'"
            fail=1
            continue
            ;;
        esac
        rc=0
        velo_memcap_measure "$tmp/.rc" "$cap" "$arm_s" "$cmd" 65536 \
            >"$tmp/out" 2>"$tmp/err" || rc=$?
        n=$((n + 1))
        outcome=$(velo_memcap_outcome "$rc") # the cage's evidence (gitea #679)
        if [ "$outcome" = memory ]; then
            echo "rss_pin: $base [$arm]: PEAK RSS OVER CAP — the cage" \
                "($(velo_memcap_cage_note "$cap")) killed it"
            fail=1
        elif [ "$outcome" = clock ]; then
            echo "rss_pin: $base [$arm]: TIMED OUT after ${arm_s}s"
            fail=1
        elif [ "$arm" = native ] &&
            { [ "$rc" -ne 0 ] ||
                [ "$(sed '$d' "$tmp/out")" != "$expect" ]; }; then
            echo "rss_pin: $base [$arm]: FIXTURE ROT — exit $rc, output:"
            head -5 "$tmp/out" "$tmp/err"
            fail=1
        elif [ "$arm" = vm ] &&
            { [ "$rc" -ne 0 ] || [ "$(cat "$tmp/out")" != "$expect" ]; }; then
            echo "rss_pin: $base [$arm]: FIXTURE ROT — exit $rc, output:"
            head -5 "$tmp/out" "$tmp/err"
            fail=1
        else
            echo "rss_pin: $base [$arm]: ok under ${cap} KB" \
                "(peak ${VELO_MEMCAP_PEAK_KB:-n/a} KB)"
        fi
    done
done
if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "rss_pin: $n arm(s) within their caps"
