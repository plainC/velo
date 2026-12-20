#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/cores_sweep.sh -- program-level sweep over `velo --cores N` (gitea #336,
# pass 2): for each of N = 1 2 4 8 16, run a CPU-bound `parallel for`, the
# same work as an automatic parallel comprehension (`autopar`), a 500-child
# Domain fan-out, and the stdlib web server under concurrent
# httpbench clients, and print wall time, speedup against the first N, and (for
# the web row) requests/s and p99, plus a `timed` req/s column from a
# fixed-duration httpbench run (no client sets the wall time).
#
#   tools/cores_sweep.sh [--velo PATH] [--cores "1 2 4 8 16"] [--scale full|small]
#                        [--timeout S] [--cpu-affinity off|compact|spread|LIST]
#                        [pfor] [autopar] [domain] [web]
#
# (no program names = all four). Every run is CHECKED: the three compute
# programs verify a checksum computed independently of the VM (the script holds
# it) and exit non-zero on a mismatch, httpbench exits non-zero when any request
# failed; a failing run fails the script (exit 1). Timings are NEVER gated.
#
# WHAT THE NUMBERS MEAN (gitea #447; the ~1.0x everywhere was the finding
# that motivated this script and the design round docs/multicore-runtime-
# design.md). Since #447 S1 a `.velo` program on the VM honours `--cores N`
# (default 1): it boots N schedulers in one termination group and PLACES its
# `parallel for` children across them at spawn (velo/core/lang_cluster.h), so
# the pfor row scales (~7x at 8 cores on the 32-thread desktop, Release).
# Since #447 S3 the channel ring is cross-core (velo/chan.h: a spinlocked
# ring, receivers on one home, senders anywhere), so the Domain fan-out's
# children — each SENDS its result, the owner receives — are placed too and
# that row scales (measured 1.00 → 1.95 → 3.73 → 7.03x at 1/2/4/8 on a
# loaded Debug box for the 500 x 3000 shape, the same run §8.6 of the design
# doc quotes). Since #447 S2 the stdlib web server's
# per-connection HANDLERS are placed (`spawn _handle_conn(c, h, …)` in
# http.velo's accept loop: a moved Socket, a copied protocol value, two ints
# — the S2 shape), and since S3 httpbench's one-shot clients (`worker`, which
# only SENDS its Stats) and the in-process server's own `serve_ready` spawn
# spread as well; its keep-alive clients (`worker_ka`, whose session loop
# RECEIVES replies over a channel) stay on core 0 by DEC-447-5, so the
# `--self` number is still a client+server round trip on one box.
# The autopar row is pfor's work written as `[lcg(i, steps) for i in
# range(slots)]` with no keyword (docs/auto-parallel-design.md): the
# checker proves it touches nothing and the runtime fans it out over the
# run's cores once its first stride extrapolates past ~100 us, so it scales
# like pfor; its checksum is pfor's, and the sweep refuses to time it unless
# `velo --why-parallel` reads the comprehension `eligible`.
# Since #447 S1n an emitted native binary boots
# the same cluster from VELO_CORES (velo_cg_run_task, cg_engine.c) and places
# the same children, so every row carries a NATIVE column too: the program
# is emitted (`velo --emit-c`), linked with tests/system/codegen_driver.c
# against the libvelo_*.a beside the velo binary (flags:
# tools/codegen_parity.cflags plus -O2), and run with VELO_CORES=N —
# checksum-checked like the VM run (the web row's native column is httpbench
# itself, emitted, run `--self C N` with the same failed==0 check). When the
# program cannot be emitted or compiled (a stub velo, no compiler) the column
# says why and the VM column stands alone. The scheduler-count scaling at the
# engine level is bench/bench_multicore.
#
# --cpu-affinity exports VELO_CPU_AFFINITY, which both the VM and the emitted
# binaries read; the placement heads the output. Default: the environment's,
# else off.
#
# Numbers are only meaningful for a RELEASE build on an idle box; the ctest
# case `cores_sweep_tooling` runs it on a stub and on the real binary at
# --scale small and checks shape and exit status only.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
velo=${VELO:-$root/build/src/velo}
cores="1 2 4 8 16"
scale=full
tmo=600
progs=""

while [ $# -gt 0 ]; do
    case "$1" in
    --velo | --cores | --scale | --timeout | --cpu-affinity)
        [ $# -ge 2 ] || { echo "cores_sweep: $1 needs a value" >&2; exit 2; } ;;
    esac
    case "$1" in
    --velo) velo=$2; shift 2 ;;
    --cores) cores=$2; shift 2 ;;
    --scale) scale=$2; shift 2 ;;
    --timeout) tmo=$2; shift 2 ;;
    --cpu-affinity) VELO_CPU_AFFINITY=$2; export VELO_CPU_AFFINITY; shift 2 ;;
    pfor | autopar | domain | web) progs="$progs $1"; shift ;;
    -h | --help) sed -n '4,35p' "$0"; exit 0 ;;
    *) echo "cores_sweep: unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$progs" ] || progs="pfor autopar domain web"
case "$scale" in full | small) ;; *)
    echo "cores_sweep: --scale must be full or small" >&2; exit 2 ;;
esac
case "${VELO_CPU_AFFINITY:-off}" in off | compact | spread | [0-9]*) ;; *)
    echo "cores_sweep: --cpu-affinity must be off, compact, spread or a CPU list" >&2
    exit 2 ;;
esac
if [ ! -x "$velo" ]; then
    echo "cores_sweep: no velo at $velo (build first, or --velo)" >&2
    exit 77
fi

# Sizes and the INDEPENDENTLY computed expected checksums (Python, 64-bit
# exact; the pfor total is sum(out) mod 1000003, autopar's the same, and the
# domain total is the sum of the children's `a % 1000`).
if [ "$scale" = full ]; then
    pf_slots=2000; pf_steps=3000; pf_want=705894
    dm_kids=500; dm_steps=3000; dm_want=251390
    web_clients=16; web_reqs=200; web_dur=1000
else
    pf_slots=100; pf_steps=100; pf_want=724580
    dm_kids=40; dm_steps=100; dm_want=20136
    web_clients=2; web_reqs=10; web_dur=100
fi

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_cores_sweep_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
libdir=$(dirname -- "$velo")

cat >"$tmp/pfor.velo" <<EOF
"""parallel for sweep program"""
task main() -> int:
    """CPU-bound parallel for, checksum verified."""
    out: Array[I64] = parallel for i in range($pf_slots):
        mut a: int = i
        mut k: int = 0
        while k < $pf_steps:
            a = (a * 1103515245 + 12345) % 2147483647
            k += 1
        a
    mut total: int = 0
    mut j: int = 0
    while j < $pf_slots:
        total = (total + out[j]) % 1000003
        j += 1
    mut ok: int = 0
    if total == $pf_want:
        ok = 1
    return 1 // ok - 1
EOF

cat >"$tmp/autopar.velo" <<EOF
"""automatic parallel comprehension sweep program"""
task lcg(seed: int, steps: int) -> int:
    """pfor's element: a CPU-bound LCG that touches nothing."""
    mut a: int = seed
    mut k: int = 0
    while k < steps:
        a = (a * 1103515245 + 12345) % 2147483647
        k += 1
    return a

task main() -> int:
    """The same work as pfor with no keyword, checksum verified."""
    out: Array[I64] = [lcg(i, $pf_steps) for i in range($pf_slots)]
    mut total: int = 0
    mut j: int = 0
    while j < $pf_slots:
        total = (total + out[j]) % 1000003
        j += 1
    mut ok: int = 0
    if total == $pf_want:
        ok = 1
    return 1 // ok - 1
EOF

cat >"$tmp/domain.velo" <<EOF
"""Domain fan-out sweep program"""
task work(seed: int, out: Chan[int]) -> int:
    """CPU-bound child; sends its result."""
    mut a: int = seed
    mut k: int = 0
    while k < $dm_steps:
        a = (a * 1103515245 + 12345) % 2147483647
        k += 1
    r: int = a % 1000
    send(out, r)
    return r

task main() -> int:
    """Fan out, join, verify the children's results."""
    mut total: int = 0
    with Domain() as d:
        results: Chan[int] = Chan()
        mut i: int = 0
        while i < $dm_kids:
            spawn work(i, results) inside d
            i += 1
        i = 0
        while i < $dm_kids:
            total += recv(results)
            i += 1
    mut ok: int = 0
    if total == $dm_want:
        ok = 1
    return 1 // ok - 1
EOF

# GNU date (%N); a BSD date prints a literal N, caught just below.
now_ns() { date +%s%N; }
case $(now_ns) in *[!0-9]*)
    echo "cores_sweep: needs a date(1) with %N (GNU)" >&2; exit 77 ;; esac

# run_one <label-for-errors> <n> -- <command...>: runs the command under a
# clock, leaves stdout in $tmp/out and the elapsed seconds in $elapsed.
#
# THE CLOCK IS READ INSIDE THE `timeout`, around the command alone (gitea
# #447 S1n): this box's timeout(1) is uutils', which was measured adding up to
# 100 ms to every run (`time timeout 10 true` = 0.102 s) — every elapsed
# below would be quantised to 0.1 s, hiding the whole native column
# (a 10 ms native run would read as 0.10 s at every N).
run_one() {
    what=$1; n=$2; shift 3
    rm -f "$tmp/clock"
    # shellcheck disable=SC2016
    if ! timeout "$tmo" sh -c 't0=$(date +%s%N); "$@"; rc=$?
        echo "$t0 $(date +%s%N)" >"$0"; exit $rc' "$tmp/clock" "$@" \
        >"$tmp/out" 2>"$tmp/err"; then
        echo "cores_sweep: FAIL: $what at --cores $n (exit nonzero or" \
            "timeout ${tmo}s)" >&2
        sed 's/^/  | /' "$tmp/err" | head -5 >&2
        return 1
    fi
    elapsed=$(awk '{ printf "%.4f", ($2 - $1) / 1e9 }' "$tmp/clock")
}

# build_native <program>: emit + compile $tmp/<program>.velo to
# $tmp/<program>.native; on failure leave the reason in $native_why and
# return 1 (the native column is then skipped, never failed — a stub velo
# or a box without a compiler is a supported configuration of this tool).
build_native() {
    native_why=""
    cc=${CC:-cc}
    if ! "$velo" --emit-c "$tmp/$1.velo" >"$tmp/$1.c" 2>"$tmp/$1.emit.err" ||
        [ ! -s "$tmp/$1.c" ]; then
        native_why="emit failed"
        return 1
    fi
    cat "$root/tests/system/codegen_driver.c" >>"$tmp/$1.c"
    libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$libdir")
    link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$libdir")
    if [ -z "$libs" ]; then
        native_why="no libvelo_*.a beside $velo"
        return 1
    fi
    cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
        "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
    # The libraries THIS program needs (OpenSSL with its -L, the CBLAS row),
    # from velo itself as tools/parity.sh asks: velo knows the -L for an
    # OpenSSL off the linker's default path (Homebrew).
    rt=$("$velo" --link-libs "$tmp/$1.velo" 2>/dev/null | tr '\n' ' ')
    # shellcheck disable=SC2086
    if ! $cc $cflags -O2 -I "$root/include" "$tmp/$1.c" \
        $link_libs -lm -lpthread $rt \
        -o "$tmp/$1.native" 2>"$tmp/$1.cc.err"; then
        native_why="generated C did not compile"
        return 1
    fi
    return 0
}

note_flat() { # <program> <speedup at top N>
    awk -v s="$2" 'BEGIN { exit !(s < 1.3) }' || return 0
    case $1 in
    pfor) echo "  NOTE: flat -- parallel for should scale since #447 S1;" \
        "a loaded box, a Debug build, or a lost placement (see the header)" ;;
    autopar) echo "  NOTE: flat -- an eligible comprehension fans out once" \
        "its first stride extrapolates past ~100 us; a loaded box, a Debug" \
        "build, or the cost rule kept it inline (see the header)" ;;
    domain) echo "  NOTE: flat -- a Domain fan-out should scale since #447 S3" \
        "(its senders are placed; \`velo --why-pinned\` on the program says" \
        "so); a loaded box, a Debug build, or a lost placement" ;;
    web) echo "  NOTE: flat -- the stdlib server's handlers (#447 S2) and" \
        "httpbench's one-shot clients (S3) are placed; the keep-alive" \
        "clients stay on core 0; a loaded box or a Debug build flattens it" \
        "further (see the header)" ;;
    esac
    return 0
}

echo "cpu affinity: ${VELO_CPU_AFFINITY:-off}"
fail=0
for p in $progs; do
    case $p in
    pfor)
        echo "== parallel for: $pf_slots slots x $pf_steps-step LCG (VM and native)"
        ;;
    autopar)
        echo "== automatic parallel comprehension: $pf_slots elements x $pf_steps-step LCG (VM and native)"
        ;;
    domain)
        echo "== Domain fan-out: $dm_kids children x $dm_steps-step LCG (VM and native; senders placed since #447 S3)"
        ;;
    web)
        echo "== stdlib web server, $web_clients concurrent clients x $web_reqs requests (apps-velo/httpbench.velo --self; VM and native)"
        ;;
    esac
    base=""
    last=""
    nbase=""
    nlast=""
    native=no
    if [ "$p" = autopar ]; then
        # Timing a comprehension the checker kept sequential would report a
        # flat row as if it were the feature's: refuse it instead.
        if ! timeout "$tmo" "$velo" --why-parallel "$tmp/autopar.velo" >"$tmp/why" 2>&1 ||
            ! grep -q ': eligible:' "$tmp/why"; then
            echo "cores_sweep: FAIL: autopar: the comprehension is not" \
                "eligible (velo --why-parallel):" >&2
            sed 's/^/  | /' "$tmp/why" | head -5 >&2
            fail=1
            continue
        fi
    fi
    case $p in
    pfor | autopar | domain)
        if build_native "$p"; then
            native=yes
        else
            echo "  (native column skipped: $native_why)"
        fi
        ;;
    web)
        # The native web column is httpbench ITSELF emitted (gitea #447 S2):
        # the driver hands the binary's argv to main, so `--self C N` works
        # exactly as under the VM.
        cp "$root/apps-velo/httpbench.velo" "$tmp/web.velo"
        if build_native web; then
            native=yes
        else
            echo "  (native column skipped: $native_why)"
        fi
        ;;
    esac
    for n in $cores; do
        case $p in
        pfor | autopar | domain)
            run_one "$p" "$n" -- "$velo" --quiet --cores "$n" "$tmp/$p.velo" ||
                { fail=1; continue; }
            vm_el=$elapsed
            [ -n "$base" ] || base=$elapsed
            last=$(awk -v b="$base" -v e="$elapsed" 'BEGIN { printf "%.2f", b / e }')
            ncol=""
            if [ "$native" = yes ]; then
                if run_one "$p (native)" "$n" -- env VELO_CORES="$n" \
                    "$tmp/$p.native"; then
                    [ -n "$nbase" ] || nbase=$elapsed
                    nlast=$(awk -v b="$nbase" -v e="$elapsed" \
                        'BEGIN { printf "%.2f", b / e }')
                    ncol=$(printf '   native %9s s  speedup %5sx' \
                        "$elapsed" "$nlast")
                else
                    fail=1
                    ncol="   native FAILED"
                fi
            fi
            printf '  cores %-3s %9s s  speedup %5sx%s\n' "$n" "$vm_el" \
                "$last" "$ncol"
            ;;
        web)
            run_one "web" "$n" -- "$velo" --quiet --cores "$n" \
                "$root/apps-velo/httpbench.velo" --self "$web_clients" "$web_reqs" ||
                { fail=1; continue; }
            rps=$(awk '$1 == "req/s" { print $2 }' "$tmp/out")
            p99=$(awk '$1 == "p99" { print $2 }' "$tmp/out")
            bad=$(awk '$1 == "failed" { print $2 }' "$tmp/out")
            if [ -z "$rps" ] || [ -z "$p99" ] || [ "${bad:-1}" != 0 ]; then
                echo "cores_sweep: FAIL: web at --cores $n: unparsable or" \
                    "failed requests (failed=${bad:-?})" >&2
                fail=1
                continue
            fi
            [ -n "$base" ] || base=$rps
            last=$(awk -v b="$base" -v r="$rps" 'BEGIN { printf "%.2f", r / b }')
            ncol=""
            if [ "$native" = yes ]; then
                if run_one "web (native)" "$n" -- env VELO_CORES="$n" \
                    "$tmp/web.native" --self "$web_clients" "$web_reqs"; then
                    nrps=$(awk '$1 == "req/s" { print $2 }' "$tmp/out")
                    nbad=$(awk '$1 == "failed" { print $2 }' "$tmp/out")
                    if [ -z "$nrps" ] || [ "${nbad:-1}" != 0 ]; then
                        echo "cores_sweep: FAIL: web (native) at" \
                            "VELO_CORES=$n: unparsable or failed requests" \
                            "(failed=${nbad:-?})" >&2
                        fail=1
                        ncol="   native FAILED"
                    else
                        [ -n "$nbase" ] || nbase=$nrps
                        nlast=$(awk -v b="$nbase" -v r="$nrps" \
                            'BEGIN { printf "%.2f", r / b }')
                        ncol=$(printf '   native %9s req/s  speedup %5sx' \
                            "$nrps" "$nlast")
                    fi
                else
                    fail=1
                    ncol="   native FAILED"
                fi
            fi
            # The TIMED column: the same clients for a fixed duration, so the
            # slowest client does not set the wall time (gitea #914). The
            # fixed-work columns above stay as they were, for old reports.
            tcol=""
            if run_one "web (timed)" "$n" -- "$velo" --quiet --cores "$n" \
                "$root/apps-velo/httpbench.velo" --duration "$web_dur" \
                --self "$web_clients"; then
                trps=$(awk '$1 == "req/s" { print $2 }' "$tmp/out")
                tbad=$(awk '$1 == "failed" { print $2 }' "$tmp/out")
                if [ -z "$trps" ] || [ "${tbad:-1}" != 0 ]; then
                    echo "cores_sweep: FAIL: web (timed) at --cores $n:" \
                        "unparsable or failed requests (failed=${tbad:-?})" >&2
                    fail=1
                    tcol="   timed FAILED"
                else
                    tcol=$(printf '   timed %9s req/s' "$trps")
                fi
            else
                fail=1
                tcol="   timed FAILED"
            fi
            printf '  cores %-3s %9s req/s  p99 %8s us  speedup %5sx%s%s\n' \
                "$n" "$rps" "$p99" "$last" "$ncol" "$tcol"
            ;;
        esac
    done
    [ -z "$last" ] || note_flat "$p" "$last"
done
exit $fail
