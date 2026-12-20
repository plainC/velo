#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The PER-RELEASE MEMORY REPORT (gitea #388, part of the report epic #390; the
# sibling of tools/bench_report.sh). For each program it measures, on BOTH
# backends, the process's PEAK RSS and WALL TIME, and reads the runtime's own
# arena / pool high-water counters (the opt-in `VELO_MEMSTATS=1` hook,
# include/velo/memstats.h). It is a REPORTING tool, not a gate: no threshold,
# no pass/fail on a number, a by-hand IDLE-BOX run (docs/reports/README.md).
#
# Usage: tools/memory_report.sh [--build-dir <dir>] [--out <dir>] [--trial]
#                               [--set <examples|apps|workloads>]...
#                               [--no-native] [--no-lsan] [--asan-dir <dir>]
#                               [--baseline <release-dir>] [<prog.velo>...]
#   --baseline <dir>   the release directory the DELTA column reads (default:
#                      the highest earlier docs/reports/<version> with a
#                      memory-*.tsv)
#   --build-dir <dir>  Build to measure (default build-rel: a Release build).
#                      Needs <dir>/src/velo and, for the native arm, the
#                      static libvelo_*.a under it. Relative to the repo root.
#   --out <dir>        Default docs/reports/<version> (version read from
#                      `velo --version`, as bench_report.sh does).
#   --trial            Stamp the title TRIAL RUN (box not idle). A trial
#                      report belongs in a scratch directory, never under
#                      docs/reports/.
#   --set <name>       Restrict to a program set (repeatable). Default: all of
#                      examples/ (examples), apps-velo/ (apps) and the #228
#                      workload fixtures in tests/rss/ (workloads).
#   --no-native        VM column only (no C compiler / no libs needed).
#   --asan-dir <dir>   The ASan/LSan build for the LIVE-AT-EXIT column
#                      (default build-asan, the CLAUDE.md recipe). Missing ->
#                      the column reads n/a and the preamble says so. A STALE
#                      or unstamped build is refused (exit 1, names
#                      tools/asan_rebuild.sh); under --trial the column reads
#                      n/a with that reason instead.
#   --no-lsan          Skip the live-at-exit column (n/a); it costs an
#                      instrumented compile + run per program.
#   <prog.velo>...     Explicit programs (a set called "args"), replacing the
#                      sets above — the self-test's and a quick probe's route.
#
# MEASURED per program, per backend (VM = `velo --quiet`; native = the
# emitted C + tests/system/codegen_driver.c compiled with
# tools/codegen_parity.cflags against the static libs, tools/parity.sh's
# pipeline):
#   * peak RSS and wall time of one run, read by the ONE helper
#     velo_memcap_measure (tools/memcap.sh; tools/rss_pin.sh prints the same
#     reading), inside the memory cage;
#   * a SECOND run with VELO_MEMSTATS=1 whose stderr `velo-memstats:` lines
#     give the arena (reserved peak; largest single arena's used/capacity) and
#     the pools' peak counts. A separate run, so the timed/measured one carries
#     no counter work at all.
#   * LIVE AT EXIT: one run per backend under AddressSanitizer +
#     LeakSanitizer, the byte count read from LSan's `SUMMARY: AddressSanitizer:
#     N byte(s) leaked in M allocation(s)` (0 = clean). VM: the ASan build's
#     `velo` (<asan-dir>/src/velo), caged by the cgroup or macOS's footprint
#     cage (`ulimit -v` is illegal for ASan). Native: tools/parity-asan.sh's pipeline (instrumented
#     libs + emitted C), the whole script run inside the same cage.
#     n/a when the ASan build is missing or has no LeakSanitizer (macOS), or
#     --no-lsan, or the C backend declined; asan-error / killed / timeout when the run could not judge.
# SKIPPED with a reason, never run: a program that reads stdin (unless a
# fixture is registered in stdin_fixture below), takes arguments, or really
# opens sockets (a listen/accept/connect/serve/sock_* CALL, or an httpclient/
# tls import; a comment or an `import http` that only parses text does not
# count) — it would hang or measure
# nothing. A decline of the C backend is a row, not an error.
#
# Outputs, under <out>/ (nothing is overwritten: names carry a UTC stamp):
#   memory-<stamp>.md    the report (preamble, one table per program set)
#   memory-<stamp>.tsv   every measured field, one row per program — the
#                        machine form; the DELTA column of a later release's
#                        report reads the previous version's newest .tsv
#   raw/memory-<stamp>/  per-program stderr of the stats runs
#
# Exit: 0 report written (rows may show skips/declines/non-zero program
# exits); 2 environment/usage problem (no velo binary, no cage, unreadable
# version). A cage kill of one program is a ROW ("killed"), not an exit.
#
# KNOBS: VELO_MEMORY_REPORT_MEM_KB (per-run cage, default 4194304; the ASan
# runs get twice that), VELO_MEMORY_REPORT_TIMEOUT_S (per run, default 60;
# the ASan runs get three times that).
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$root/tools/memcap.sh"
. "$root/tools/report_preamble.sh"
. "$root/tools/scratch_root.sh"

usage() {
    echo "Usage: $0 [--build-dir <dir>] [--out <dir>] [--trial]" \
        "[--set examples|apps|workloads]... [--no-native] [--no-lsan]" \
        "[--asan-dir <dir>] [--baseline <release-dir>] [<prog.velo>...]" >&2
    exit 2
}

build_dir=build-rel
out_dir=""
trial=0
native=1
lsan=1
asan_dir=build-asan
sets=""
progs=""
baseline=""
while [ $# -gt 0 ]; do
    case $1 in
    --build-dir)
        [ $# -ge 2 ] || usage
        build_dir=$2
        shift 2
        ;;
    --out)
        [ $# -ge 2 ] || usage
        out_dir=$2
        shift 2
        ;;
    --set)
        [ $# -ge 2 ] || usage
        case $2 in
        examples | apps | workloads) sets="$sets $2" ;;
        *) usage ;;
        esac
        shift 2
        ;;
    --trial)
        trial=1
        shift
        ;;
    --no-native)
        native=0
        shift
        ;;
    --no-lsan)
        lsan=0
        shift
        ;;
    --asan-dir)
        [ $# -ge 2 ] || usage
        asan_dir=$2
        shift 2
        ;;
    --baseline)
        [ $# -ge 2 ] || usage
        baseline=$2
        shift 2
        ;;
    -h | --help) usage ;;
    -*) usage ;;
    *)
        progs="$progs $1"
        shift
        ;;
    esac
done

case $build_dir in
/*) ;;
*) build_dir=$root/$build_dir ;;
esac
velo=$build_dir/src/velo
if [ ! -x "$velo" ]; then
    echo "memory_report: no velo binary at $velo — build it first" \
        "(cmake -B $build_dir -DCMAKE_BUILD_TYPE=Release &&" \
        "cmake --build $build_dir)" >&2
    exit 2
fi

mem_kb=${VELO_MEMORY_REPORT_MEM_KB:-4194304}
run_s=${VELO_MEMORY_REPORT_TIMEOUT_S:-60}
velo_memcap_require_kb "$mem_kb" VELO_MEMORY_REPORT_MEM_KB
velo_memcap_guard_binary "$velo"
# A peak-RSS number read under the `ulimit -v` fallback would be a number
# measured under a cap that bounds the wrong resource, and an accel build
# cannot even start there; refuse rather than report it.
if ! velo_memcap_have_cage; then
    echo "memory_report: no cgroup scope cage (no user session bus) and no" \
        "footprint cage (macOS: build macos_cage) —" \
        "cannot cage the generated programs this runs; refusing" >&2
    exit 2
fi
if ! velo_memcap_have_gnu_time; then
    echo "memory_report: no GNU time (/usr/bin/time or gtime; it must" \
        "support -f '%M %e' -o <file>) — peak RSS cannot be read" \
        "(velo_memcap_measure); install the 'time' package" >&2
    exit 2
fi
case $asan_dir in
/*) ;;
*) asan_dir=$root/$asan_dir ;;
esac
asan_velo=$asan_dir/src/velo
lsan_note=""
if [ "$lsan" -eq 0 ]; then
    lsan_note="n/a — --no-lsan"
elif ! velo_memcap_have_lsan; then
    lsan=0
    lsan_note="n/a — this platform's ASan has no LeakSanitizer"
    echo "memory_report: live-at-exit: $lsan_note" >&2
elif [ ! -x "$asan_velo" ]; then
    lsan=0
    lsan_note="n/a — no ASan build at $asan_dir (cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS=\"-fsanitize=address -fno-omit-frame-pointer -g\" -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address)"
    echo "memory_report: live-at-exit: $lsan_note" >&2
else
    # A build-asan built from another tree measures old code: refuse it.
    arc=0
    stamp_msg=$(VELO_ASAN_BUILD=$asan_dir sh "$root/tools/build_stamp.sh" \
        check asan 2>&1) || arc=$?
    if [ "$arc" -ne 0 ] && [ "$arc" -ne 77 ]; then
        if [ "$trial" -eq 0 ]; then
            printf '%s\n' "$stamp_msg" >&2
            exit 1
        fi
        # A trial run is a scratch sanity run: a stale or unstamped ASan build
        # skips the live-at-exit column, naming why, instead of failing it.
        lsan=0
        lsan_note="n/a — SKIPPED (trial): $stamp_msg"
        echo "memory_report: live-at-exit: $lsan_note" >&2
    else
        lsan_note="LSan, ASan build $asan_dir"
    fi
fi

version=$("$velo" --version 2>/dev/null | awk '{print $NF}')
[ -n "$version" ] || {
    echo "memory_report: could not read a version from '$velo --version'" >&2
    exit 2
}
if [ -z "$out_dir" ]; then
    out_dir=$root/docs/reports/$version
fi
case $out_dir in
/*) ;;
*) out_dir=$root/$out_dir ;;
esac

cflags_file=$root/tools/codegen_parity.cflags
driver=$root/tests/system/codegen_driver.c
libs=""
cc=${CC:-cc}
cflags=""
if [ "$native" -eq 1 ]; then
    libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" "$build_dir")
    link_libs=$(sh "$(dirname -- "$0")/runtime_archives.sh" --link "$build_dir")
    if [ -z "$libs" ] || [ ! -f "$cflags_file" ] || [ ! -f "$driver" ]; then
        echo "memory_report: native arm needs libvelo_*.a under $build_dir," \
            "$cflags_file and $driver (or pass --no-native)" >&2
        exit 2
    fi
    cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$cflags_file" | tr '\n' ' ')
fi

stamp=$(date -u +%Y%m%dT%H%M%SZ)
mkdir -p "$out_dir"
raw_dir=$out_dir/raw/memory-$stamp
mkdir -p "$raw_dir"
tsv=$out_dir/memory-$stamp.tsv
report=$out_dir/memory-$stamp.md

# On the scratch root (disk), never /tmp: the compiled programs and ASan
# builds land here (CLAUDE.md: repo copies and build dirs go on disk).
tmp=$(mktemp -d "$VELO_SCRATCH/velo_memreport_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

# --- program sets -----------------------------------------------------------

list_set() {
    case $1 in
    examples) ls "$root"/examples/*.velo 2>/dev/null ;;
    apps) ls "$root"/apps-velo/*.velo 2>/dev/null ;;
    workloads) ls "$root"/tests/rss/*.velo 2>/dev/null ;;
    esac
}

work=$tmp/work
: >"$work"
if [ -n "$progs" ]; then
    for p in $progs; do
        printf 'args\t%s\n' "$p" >>"$work"
    done
else
    [ -n "$sets" ] || sets="examples apps workloads"
    for s in $sets; do
        for p in $(list_set "$s"); do
            printf '%s\t%s\n' "$s" "$p" >>"$work"
        done
    done
fi
[ -s "$work" ] || {
    echo "memory_report: no programs found" >&2
    exit 2
}

# --- helpers ----------------------------------------------------------------

# Why a program is not run, or nothing. Conservative on purpose: a skipped
# program is a visible row; a hung or half-measured one is a wrong number.
skip_reason() {
    _sr_r=""
    # Comments are stripped at the first `#`, which also cuts a `#` inside a
    # string literal: a socket call after one on the same line is missed.
    _sr_code=$(sed 's/#.*//' "$1")
    if printf '%s\n' "$_sr_code" | grep -Eq 'stdin\(\)|read_line|input\('; then
        if [ -z "$(stdin_fixture "$1")" ]; then
            _sr_r="reads stdin"
        fi
    fi
    if [ -n "$_sr_r" ]; then
        :
    elif printf '%s\n' "$_sr_code" | grep -Eq '^task main\([^)]+\)'; then
        _sr_r="main takes arguments"
    elif printf '%s\n' "$_sr_code" | grep -Eq '(^|[^[:alnum:]_])(listen|accept|serve|serve_ready|sock_[a-z_]+)\(|(^|[^.[:alnum:]_])connect\(|^(import|from) +(httpclient|tls|socket)'; then
        # A CALL that opens or drives a socket, comments stripped: an
        # `import http` for its pure parsers (http_parse, http_response) opens
        # nothing and is measured.
        _sr_r="opens sockets"
    fi
    printf '%s' "$_sr_r"
}

# The fixed stdin a stdin-reading program is fed, by program basename, or
# nothing (then skip_reason skips it). Each run opens the file afresh, so the
# VM, native and stats runs never share a descriptor. Fixtures are small and
# committed; a new stdin program gets a row here.
stdin_fixture() {
    case $(basename "$1" .velo) in
    read_input) echo "$root/tests/system/fixtures/memory_report_stdin.txt" ;;
    velofmt | velodump) echo "$root/tests/system/fixtures/fmt_input.velo" ;;
    esac
}

# Fold a stats run's `velo-memstats:` stderr into "<used>/<reserved>" (the
# arena) and a pools summary ("list 12, str 400"; empty when no pool held an
# item). Prints two lines.
fold_stats() {
    awk '
        /^velo-memstats: arena / {
            for (i = 3; i <= NF; i++) { split($i, kv, "="); a[kv[1]] = kv[2] }
            arena = (a["samples"] + 0 == 0) ? "unsampled" : a["used_peak"] "/" a["reserved_peak"]
        }
        /^velo-memstats: pool\./ {
            split($2, nm, "."); name = nm[2]
            for (i = 3; i <= NF; i++) { split($i, kv, "="); p[kv[1]] = kv[2] }
            if (p["count_peak"] + 0 > 0) {
                # pool.struct is an arena since gitea #560 S4: BYTES, not items
                unit = (name == "struct") ? "B" : ""
                pools = pools (pools == "" ? "" : ", ") name " " p["count_peak"] unit
            }
        }
        END { print (arena == "" ? "-" : arena); print (pools == "" ? "-" : pools) }
    ' "$1"
}

# run_arm <label> <cmd-string> -> sets arm_status arm_rc arm_peak arm_wall
# arm_arena arm_pools. The measured run first, then the stats run.
run_arm() {
    _ra_label=$1
    _ra_cmd=$2
    rc=0
    velo_memcap_measure "$tmp/.rc" "$mem_kb" "$run_s" "$_ra_cmd" 65536 \
        >/dev/null 2>"$tmp/arm.err" || rc=$?
    arm_rc=$rc
    arm_peak=${VELO_MEMCAP_PEAK_KB:--}
    arm_wall=${VELO_MEMCAP_WALL_S:--}
    arm_arena=-
    arm_pools=-
    # The kill is the cage's own evidence, not a 137/124 status a program can
    # return (velo_memcap_outcome, gitea #679).
    case $(velo_memcap_outcome "$rc") in
    memory)
        arm_status=killed-memory
        return
        ;;
    clock)
        arm_status=killed-timeout
        return
        ;;
    signal)
        # The wait status said so (GNU time), not the range of the exit
        # code: 128+N is ambiguous with a main that returns it (gitea #517).
        arm_status=crashed
        ;;
    *)
        arm_status=ok # a non-zero rc is main's own result (gitea #271)
        ;;
    esac
    rc=0
    velo_memcap_run_capped "$tmp/.rc" "$mem_kb" "$run_s" \
        "export VELO_MEMSTATS=1; $_ra_cmd" 65536 \
        >/dev/null 2>"$tmp/stats.err" || rc=$?
    cp "$tmp/stats.err" "$raw_dir/$_ra_label.stderr" 2>/dev/null || true
    _ra_fold=$(fold_stats "$tmp/stats.err")
    arm_arena=$(printf '%s\n' "$_ra_fold" | sed -n 1p)
    arm_pools=$(printf '%s\n' "$_ra_fold" | sed -n 2p)
}

# lsan_verdict <outcome> <outfile> -> prints the live-at-exit cell for one
# instrumented run: leaked bytes (0 = clean), or a word for a run that could
# not judge. <outcome> is velo_memcap_outcome's word (gitea #679): the cage's
# own evidence of a kill, never a 137/124 status a main can return. A cage kill
# is no verdict; any other end is a RETURNED status (gitea #517: 128+N is
# ambiguous with a main that returns it, and this path sees no wait status), so
# the OUTPUT decides: an ASan-caught fault reads asan-error.
lsan_verdict() {
    case $1 in
    memory) echo killed ;;
    clock) echo timeout ;;
    *) velo_memcap_lsan_parse "$2" ;;
    esac
}

# lsan_vm <path> <stdin-file> -> the VM cell (the ASan build's velo, caged).
lsan_vm() {
    _lv_rc=0
    velo_memcap_lsan_run "$tmp/.rc" $((mem_kb * 2)) $((run_s * 3)) \
        "cd '$tmp/cwd' && exec '$asan_velo' --quiet '$1' <'$2'" \
        "$tmp/lsan.out" 65536 || _lv_rc=$?
    lsan_verdict "$(velo_memcap_outcome "$_lv_rc")" "$tmp/lsan.out"
}

# lsan_native <path> <stdin-file> -> the native cell: tools/parity-asan.sh (the
# one instrumented emit -> compile -> run pipeline) inside the cage. Its
# statuses are folded into words; a finding's SUMMARY line is what is parsed.
lsan_native() {
    _ln_rc=0
    velo_memcap_lsan_run "$tmp/.rc" $((mem_kb * 2)) $((run_s * 3)) \
        "cd '$root' && export CC='$cc' TMPDIR='$tmp' VELO_BIN='$velo' VELO_ASAN_BUILD='$asan_dir' VELO_PARITY_STDIN='$2' VELO_PARITY_ASAN_DIFF=0 VELO_PARITY_MEM_MB=$((mem_kb * 2 / 1024)) && exec sh '$root/tools/parity-asan.sh' '$1'" \
        "$tmp/lsan.out" 65536 || _ln_rc=$?
    if [ "$_ln_rc" -eq 77 ]; then
        echo "n/a"
    elif grep -qE 'EMIT DECLINED|SKIP \(no' "$tmp/lsan.out"; then
        echo "n/a"
    elif grep -q 'INSTRUMENTED BUILD FAILED' "$tmp/lsan.out"; then
        echo "build-failed"
    elif grep -qE 'EMIT CRASHED|EMIT EXHAUSTED' "$tmp/lsan.out"; then
        echo "emitter-died"
    elif grep -q 'EXHAUSTED MEMORY' "$tmp/lsan.out"; then
        echo killed
    elif grep -q 'ASAN RUN TIMED OUT' "$tmp/lsan.out"; then
        echo timeout
    elif grep -q 'LSAN UNAVAILABLE' "$tmp/lsan.out"; then
        echo lsan-unavailable
    elif grep -qE ': ASan clean|: SANITIZER FINDING' "$tmp/lsan.out"; then
        lsan_verdict "$(velo_memcap_outcome "$_ln_rc")" "$tmp/lsan.out"
    else
        # Anything parity-asan.sh did not name (a usage error, rc 2) is not a
        # clean run: never a silent 0.
        echo error
    fi
}

# --- measure ----------------------------------------------------------------

printf 'set\tprogram\tskip\tvm_status\tvm_rc\tvm_peak_kb\tvm_wall_s\tvm_arena\tvm_pools\tnat_status\tnat_rc\tnat_peak_kb\tnat_wall_s\tnat_arena\tnat_pools\tvm_live_bytes\tnat_live_bytes\n' >"$tsv"

tab=$(printf '\t')
while IFS=$tab read -r set prog <&3; do
    case $prog in
    /*) path=$prog ;;
    *) path=$(pwd)/$prog ;;
    esac
    name=$(basename "$prog" .velo)
    label=$set.$name
    if [ ! -f "$path" ]; then
        echo "memory_report: no such program: $prog" >&2
        exit 2
    fi
    skip=$(skip_reason "$path")
    if [ -n "$skip" ]; then
        printf '%s\t%s\t%s\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\n' \
            "$set" "$name" "$skip" >>"$tsv"
        echo "memory_report: $label: skipped ($skip)" >&2
        continue
    fi
    # The program runs in a scratch directory, so a relative file it writes
    # lands there and not in the tree.
    rm -rf "$tmp/cwd"
    mkdir -p "$tmp/cwd"
    stdin_f=$(stdin_fixture "$path")
    [ -n "$stdin_f" ] || stdin_f=/dev/null
    run_arm "$label.vm" "cd '$tmp/cwd' && exec '$velo' --quiet '$path' <'$stdin_f'"
    vm_status=$arm_status vm_rc=$arm_rc vm_peak=$arm_peak vm_wall=$arm_wall
    vm_arena=$arm_arena vm_pools=$arm_pools
    nat_status=- nat_rc=- nat_peak=- nat_wall=- nat_arena=- nat_pools=-
    if [ "$native" -eq 1 ]; then
        rm -f "$tmp/prog.c" "$tmp/prog"
        erc=0
        velo_memcap_run_capped "$tmp/.rc" 2097152 "$run_s" \
            "exec '$velo' --quiet --emit-c '$path' </dev/null" \
            >"$tmp/prog.c" 2>"$tmp/emit.err" || erc=$?
        if [ "$erc" -ge 124 ]; then
            nat_status=emitter-died
        elif [ "$erc" -ne 0 ]; then
            nat_status=declined
        else
            printf '\n' >>"$tmp/prog.c"
            cat "$driver" >>"$tmp/prog.c"
            extra=$("$velo" --link-libs "$path" 2>/dev/null | tr '\n' ' ')
            # Include dirs asked of the program, as parity.sh does (libpq-fe.h lives off
            # the default path; gitea #517).
            extra_inc=$("$velo" --include-flags "$path" 2>/dev/null | tr '\n' ' ')
            # shellcheck disable=SC2086
            if $cc $cflags -I "$root/include" $extra_inc "$tmp/prog.c" \
                $link_libs -lm -lpthread \
                $extra -o "$tmp/prog" 2>"$tmp/cc.err"; then
                run_arm "$label.native" "cd '$tmp/cwd' && exec '$tmp/prog' <'$stdin_f'"
                nat_status=$arm_status nat_rc=$arm_rc nat_peak=$arm_peak
                nat_wall=$arm_wall nat_arena=$arm_arena nat_pools=$arm_pools
            else
                nat_status=cc-failed
            fi
        fi
    fi
    # Live at exit: an instrumented run per backend, only for a backend whose
    # plain run completed normally (a crash or a cage kill has no leak story).
    vm_live=n/a nat_live=n/a
    if [ "$lsan" -eq 1 ]; then
        rm -rf "$tmp/cwd"
        mkdir -p "$tmp/cwd"
        if [ "$vm_status" = ok ]; then
            vm_live=$(lsan_vm "$path" "$stdin_f")
        fi
        if [ "$nat_status" = ok ]; then
            nat_live=$(lsan_native "$path" "$stdin_f")
        fi
    fi
    printf '%s\t%s\t-\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$set" "$name" "$vm_status" "$vm_rc" "$vm_peak" "$vm_wall" \
        "$vm_arena" "$vm_pools" "$nat_status" "$nat_rc" "$nat_peak" \
        "$nat_wall" "$nat_arena" "$nat_pools" "$vm_live" "$nat_live" >>"$tsv"
    echo "memory_report: $label: vm ${vm_peak} KB, native ${nat_peak} KB" >&2
done 3<"$work"

# --- preamble ---------------------------------------------------------------

report_preamble_gather "$build_dir" "$velo" "$out_dir"

# The previous release's newest memory .tsv, for the DELTA column: the highest
# version directory below this one that has one. Version sort is `sort -V`.
prev_tsv=""
prev_ver=""
for d in $(ls -d "$root"/docs/reports/*/ 2>/dev/null | sed 's|/$||' | sort -V); do
    v=$(basename "$d")
    [ "$v" = "$version" ] && continue
    # Only versions strictly below this one.
    first=$(printf '%s\n%s\n' "$v" "$version" | sort -V | head -1)
    [ "$first" = "$v" ] || continue
    t=$(ls "$d"/memory-*.tsv 2>/dev/null | sort | tail -1)
    if [ -n "$t" ]; then
        prev_tsv=$t
        prev_ver=$v
    fi
done

# --baseline <dir> (gitea #390 pass 2) names the baseline release directory
# explicitly (e.g. a 0.1.0 report produced by the 0.1.0 checkout) instead of
# the highest earlier docs/reports/<version>.
if [ -n "$baseline" ]; then
    case "$baseline" in /*) ;; *) baseline="$root/$baseline" ;; esac
    prev_tsv=$(ls "$baseline"/memory-*.tsv 2>/dev/null | grep -v -x -F "$tsv" | sort | tail -1 || true)
    prev_ver=$(basename "$baseline")
    [ -n "$prev_tsv" ] || prev_ver=""
fi

title=$(report_title "memory report" "$trial")

# --- write the report -------------------------------------------------------

{
    echo "# $title"
    echo
    echo "| Field | Value |"
    echo "|---|---|"
    report_preamble_rows
    echo "| Per-run cage | $(velo_memcap_cage_note "$mem_kb"), ${run_s}s clock |"
    echo "| Live at exit | $lsan_note |"
    echo "| Delta baseline | ${prev_ver:-none (no earlier memory report)} |"
    echo
    echo "Peak RSS is the process's high-water INCLUDING the runtime's startup"
    echo "floor (read by \`velo_memcap_measure\`, tools/memcap.sh). **Arena** is"
    echo "\`used/reserved\`: the largest single arena's in-use bytes at a"
    echo "sampling point, over the process-wide peak of live arena chunk bytes."
    echo "**Pools** lists each value pool's peak live-item count (zero ones"
    echo "omitted); both come from a second \`VELO_MEMSTATS=1\` run of the VM and"
    echo "of the native binary. **Live at exit** is the bytes LeakSanitizer reports"
    echo "still allocated at exit, VM / native, from one instrumented run each"
    echo "(0 = clean; n/a = no ASan build, or the backend did not run; a word"
    echo "= the instrumented run could not judge). **Delta**"
    echo "is this run's peak minus the baseline release's, VM / native, in KB."
    echo "Times are one run each; on a box that was not idle they are"
    echo "indicative only."
    for s in examples apps workloads args; do
        awk -F'\t' -v s="$s" 'NR > 1 && $1 == s { found = 1 } END { exit !found }' "$tsv" || continue
        echo
        echo "## Set: $s"
        echo
        echo "| program | VM peak KB | native peak KB | arena VM | arena native | pools (VM) | live at exit | VM s | native s | delta KB (VM / native) | notes |"
        echo "|---|---:|---:|---|---|---|---|---:|---:|---|---|"
        awk -F'\t' -v s="$s" -v prev="${prev_tsv:-}" '
            BEGIN {
                if (prev != "") {
                    while ((getline line < prev) > 0) {
                        n = split(line, f, "\t")
                        if (f[1] == "set") continue
                        pv[f[1] SUBSEP f[2]] = f[6]
                        pn[f[1] SUBSEP f[2]] = f[12]
                    }
                }
            }
            NR > 1 && $1 == s {
                k = $1 SUBSEP $2
                note = ""
                if ($3 != "-") {
                    printf "| %s | - | - | - | - | - | - | - | - | - | skipped: %s |\n", $2, $3
                    next
                }
                if ($4 != "ok") note = "VM " $4
                if ($10 != "ok" && $10 != "-") note = note (note == "" ? "" : "; ") "native " $10
                if ($4 == "ok" && $5 != 0) note = note (note == "" ? "" : "; ") "VM exit " $5
                if ($10 == "ok" && $11 != 0) note = note (note == "" ? "" : "; ") "native exit " $11
                dv = "n/a"; dn = "n/a"
                if (k in pv) {
                    if ($6 ~ /^[0-9]+$/ && pv[k] ~ /^[0-9]+$/) dv = sprintf("%+d", $6 - pv[k])
                    if ($12 ~ /^[0-9]+$/ && pn[k] ~ /^[0-9]+$/) dn = sprintf("%+d", $12 - pn[k])
                }
                printf "| %s | %s | %s | %s | %s | %s | %s / %s | %s | %s | %s / %s | %s |\n", \
                    $2, $6, $12, $8, $14, $9, $16, $17, $7, $13, dv, dn, note
            }
        ' "$tsv"
    done
    echo
    echo "Machine form: \`$(basename "$tsv")\`; per-program stats-run stderr under \`raw/memory-$stamp/\`."
} >"$report"

echo "memory_report: wrote $report" >&2
