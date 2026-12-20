# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/report_preamble.sh -- the ONE shared environment preamble of every
# per-release reporter (gitea #390 pass 1). SOURCED, never run: bench_report.sh,
# memory_report.sh, latency_report.sh and release_report.sh all read the CPU,
# memory, cache, OS, compiler, libc, git state, load average and build
# configuration through this file, so the preamble of one report can never
# drift from another's.
#
#   report_preamble_gather <build-dir> <velo-binary> <out-dir>
#       Fills the rp_* variables below. <out-dir> is excluded from the git
#       dirty check (a report's own directory is untracked until committed).
#   report_preamble_rows
#       Prints the "| Field | Value |" data rows (no header), after a gather.
#   report_title <what> <trial 0|1>
#       Prints "Velo <version> <what>", prefixed "TRIAL RUN (box not idle:
#       load N) -- " for a trial.
#   report_load_over <threshold>
#       Returns 0 when the 1-minute load average is above <threshold>.
#   report_preamble_fields
#       Prints the field NAMES of the shared rows, one per line.
#   report_embed_md <md-file> <shared-fields-file>
#       A reporter's markdown prepared for embedding in the release report:
#       the title and the leading "| Field | Value |" table dropped EXCEPT
#       rows whose field is not in the shared set (a reporter's own preamble
#       rows, re-emitted as a small table), and every heading demoted two
#       levels -- OUTSIDE code fences only (a '#'-led line inside a fence,
#       e.g. a bench's raw output, is data, not a heading). Its own SPDX /
#       copyright comment lines are dropped wherever they sit: a second
#       header inside the combined report fails spdx_headers.
#
# The 1/5/15-minute load averages ONLY (/proc/loadavg's 4th and 5th fields are
# a process count and a PID, not load). The idle-box rule that motivates the
# load figure is in docs/reports/README.md. Nothing here gates on a number.

report_preamble_gather() {
    rp_build_dir=$1
    rp_velo=$2
    rp_out_dir=$3
    rp_root=${root:?report_preamble: the sourcing script must set root}
    rp_cc=${CC:-cc}
    # macOS has no /proc, lscpu or ldd: sysctl, sw_vers and otool answer. A
    # reading that fails is "unknown", never the end of a `set -e` caller.
    rp_darwin=0
    [ "$(uname -s 2>/dev/null)" != Darwin ] || rp_darwin=1

    rp_ts_utc=$(date -u +'%Y-%m-%dT%H:%M:%SZ' 2>/dev/null || echo unknown)
    rp_ts_local=$(date +'%Y-%m-%d %H:%M:%S %z' 2>/dev/null || echo unknown)
    rp_version=$("$rp_velo" --version 2>/dev/null | awk '{print $NF}')

    rp_cpu_model=$(awk -F': ' '/^model name/{print $2; exit}' /proc/cpuinfo 2>/dev/null || true)
    rp_cpu_threads=$(nproc 2>/dev/null || echo unknown)
    rp_cpu_cores=""
    if [ "$rp_darwin" -eq 1 ]; then
        rp_cpu_model=$(sysctl -n machdep.cpu.brand_string 2>/dev/null || true)
        rp_cpu_threads=$(sysctl -n hw.logicalcpu 2>/dev/null || echo unknown)
        rp_cpu_cores=$(sysctl -n hw.physicalcpu 2>/dev/null || true)
    fi
    [ -n "$rp_cpu_model" ] || rp_cpu_model=unknown
    if command -v lscpu >/dev/null 2>&1; then
        rp_cpu_cores=$(lscpu 2>/dev/null | awk -F: '
            /^Core\(s\) per socket:/ {gsub(/^[ \t]+/, "", $2); cps = $2}
            /^Socket\(s\):/         {gsub(/^[ \t]+/, "", $2); sk = $2}
            END { if (cps != "" && sk != "") print cps * sk }')
    fi
    [ -n "$rp_cpu_cores" ] ||
        rp_cpu_cores="$rp_cpu_threads (physical count unavailable, no lscpu)"
    rp_cpu_line="$rp_cpu_model ($rp_cpu_cores cores / $rp_cpu_threads threads)"

    rp_mem_gb=$(awk '/^MemTotal:/{printf "%.1f", $2 / 1024 / 1024; exit}' /proc/meminfo 2>/dev/null || true)
    if [ "$rp_darwin" -eq 1 ]; then
        rp_mem_gb=$(sysctl -n hw.memsize 2>/dev/null |
            awk '{printf "%.1f", $1 / 1024 / 1024 / 1024}' || true)
    fi
    [ -n "$rp_mem_gb" ] || rp_mem_gb=unknown

    # Cache sizes: lscpu first, else the sysfs cache-index tree for cpu0 (read
    # the TYPE file, not the index number, which is not stable across kernels).
    rp_l1d="" rp_l2="" rp_l3=""
    if command -v lscpu >/dev/null 2>&1; then
        rp_l1d=$(lscpu 2>/dev/null | awk -F: '/^L1d cache:/{gsub(/^[ \t]+/,"",$2); print $2; exit}')
        rp_l2=$(lscpu 2>/dev/null | awk -F: '/^L2 cache:/{gsub(/^[ \t]+/,"",$2); print $2; exit}')
        rp_l3=$(lscpu 2>/dev/null | awk -F: '/^L3 cache:/{gsub(/^[ \t]+/,"",$2); print $2; exit}')
    fi
    if [ -z "$rp_l1d" ] && [ -d /sys/devices/system/cpu/cpu0/cache ]; then
        for rp_idx in /sys/devices/system/cpu/cpu0/cache/index*; do
            [ -d "$rp_idx" ] || continue
            rp_lvl=$(cat "$rp_idx/level" 2>/dev/null || echo "")
            rp_typ=$(cat "$rp_idx/type" 2>/dev/null || echo "")
            rp_sz=$(cat "$rp_idx/size" 2>/dev/null || echo "")
            [ -n "$rp_sz" ] || continue
            case "$rp_lvl:$rp_typ" in
            1:Data) rp_l1d=$rp_sz ;;
            2:*) rp_l2=$rp_sz ;;
            3:*) rp_l3=$rp_sz ;;
            esac
        done
    fi
    # The performance cores' caches where a chip has two kinds (perflevel0).
    if [ -z "$rp_l1d" ] && [ "$rp_darwin" -eq 1 ]; then
        for rp_lvl in l1d l2 l3; do
            rp_sz=$(sysctl -n "hw.perflevel0.${rp_lvl}cachesize" 2>/dev/null ||
                sysctl -n "hw.${rp_lvl}cachesize" 2>/dev/null || true)
            [ -z "$rp_sz" ] || rp_sz="$((rp_sz / 1024)) KiB"
            case $rp_lvl in
            l1d) rp_l1d=$rp_sz ;;
            l2) rp_l2=$rp_sz ;;
            l3) rp_l3=$rp_sz ;;
            esac
        done
    fi
    # Apple silicon reports no L3 (hw.l3cachesize is unset), not an unknown.
    if [ -z "$rp_l3" ] && [ -n "$rp_l2" ] && [ "$rp_darwin" -eq 1 ]; then
        rp_l3="n/a (sysctl reports no L3 cache)"
    fi
    rp_cache_line="L1d ${rp_l1d:-?} / L2 ${rp_l2:-?} / L3 ${rp_l3:-?}"

    rp_os_pretty=$(awk -F= '/^PRETTY_NAME=/{gsub(/"/,"",$2); print $2; exit}' /etc/os-release 2>/dev/null || true)
    if [ "$rp_darwin" -eq 1 ]; then
        rp_os_pretty=$(sw_vers 2>/dev/null | awk -F':[ \t]*' '
            /^ProductName/ {n = $2} /^ProductVersion/ {v = $2}
            /^BuildVersion/ {b = $2}
            END { if (n != "") printf "%s %s (%s)", n, v, b }' || true)
    fi
    [ -n "$rp_os_pretty" ] || rp_os_pretty="unknown OS"
    rp_os_line="$rp_os_pretty (kernel $(uname -r 2>/dev/null || echo unknown))"

    rp_cc_version=$("$rp_cc" --version 2>/dev/null | head -1)
    [ -n "$rp_cc_version" ] || rp_cc_version="unknown compiler"

    rp_libc_version=$(ldd --version 2>/dev/null | head -1 || true)
    if [ "$rp_darwin" -eq 1 ]; then
        rp_libc_version="libSystem (macOS $(sw_vers -productVersion 2>/dev/null || echo unknown))"
        # libSystem is macOS's libc; otool calls a script "not an object file".
        rp_ldd_out=$(otool -L "$rp_velo" 2>&1 || true)
        case "$rp_ldd_out" in
        *libSystem*) rp_libc_linkage=dynamic ;;
        *"not an object"*) rp_libc_linkage=static ;;
        *) rp_libc_linkage="dynamic (libSystem not named by otool; see raw/ldd.txt where written)" ;;
        esac
    else
        rp_ldd_out=$(ldd "$rp_velo" 2>&1 || true)
        case "$rp_ldd_out" in
        *"not a dynamic executable"*) rp_libc_linkage=static ;;
        *libc.so*) rp_libc_linkage=dynamic ;;
        *) rp_libc_linkage="dynamic (libc.so not named by ldd; see raw/ldd.txt where written)" ;;
        esac
    fi
    [ -n "$rp_libc_version" ] || rp_libc_version="unknown libc"

    rp_git_short=unknown
    rp_git_full=unknown
    rp_git_dirty=unknown
    if command -v git >/dev/null 2>&1 &&
        git -C "$rp_root" rev-parse HEAD >/dev/null 2>&1; then
        rp_git_short=$(git -C "$rp_root" rev-parse --short HEAD)
        rp_git_full=$(git -C "$rp_root" rev-parse HEAD)
        # The report's OWN directory is untracked until committed: exclude it
        # (the first 0.1.0 run reported DIRTY on a clean tree for that alone).
        # An --out outside the tree needs no exclusion (git refuses one).
        rp_root_abs=$(cd "$rp_root" 2>/dev/null && pwd -P || echo "$rp_root")
        rp_out_abs=$(cd "$rp_out_dir" 2>/dev/null && pwd -P || echo "$rp_out_dir")
        case $rp_out_abs in
        "$rp_root_abs"/*) rp_spec=":!${rp_out_abs#"$rp_root_abs/"}" ;;
        *) rp_spec="" ;;
        esac
        if rp_git_status=$(git -C "$rp_root" status --porcelain -- . \
            ${rp_spec:+"$rp_spec"} 2>/dev/null); then
            if [ -z "$rp_git_status" ]; then
                rp_git_dirty=clean
            else
                # Name what made it dirty (a log written into the tree, say).
                rp_git_dirty="DIRTY (uncommitted changes present: $(
                    printf '%s\n' "$rp_git_status" | awk '
                        { p = substr($0, 4); n++ }
                        n <= 3 { s = s (n > 1 ? ", " : "") p }
                        END { if (n > 3) s = s " and " n - 3 " more"; print s }'))"
            fi
        fi
    fi

    rp_build_type=unknown rp_tensor_accel=unknown rp_have_cblas=unknown
    rp_have_ffi=unknown rp_have_sqlite3=unknown
    if [ -f "$rp_build_dir/CMakeCache.txt" ]; then
        rp_build_type=$(rp_cache_get CMAKE_BUILD_TYPE)
        rp_tensor_accel=$(rp_cache_get VELO_TENSOR_ACCEL)
        rp_have_cblas=$(rp_cache_get VELO_HAVE_CBLAS)
        rp_have_ffi=$(rp_cache_get VELO_EXTERN)
        rp_have_sqlite3=$(rp_cache_get VELO_HAVE_SQLITE3)
        [ -n "$rp_build_type" ] || rp_build_type="(unset -- default)"
        [ -n "$rp_tensor_accel" ] || rp_tensor_accel=unknown
        [ -n "$rp_have_cblas" ] || rp_have_cblas=unknown
        [ -n "$rp_have_ffi" ] || rp_have_ffi=unknown
        [ -n "$rp_have_sqlite3" ] || rp_have_sqlite3=unknown
    fi

    # The placement of every scheduler-count row (gitea #677): reports taken
    # under different policies are not comparable.
    rp_cpu_affinity=${VELO_CPU_AFFINITY:-off}

    # VELO_REPORT_LOADAVG_FILE exists for the driver's self-test (a fabricated
    # busy box); it is never set in a real run.
    rp_loadavg=$(awk '{print $1, $2, $3}' "${VELO_REPORT_LOADAVG_FILE:-/proc/loadavg}" 2>/dev/null || true)
    if [ -z "${VELO_REPORT_LOADAVG_FILE:-}" ] && [ "$rp_darwin" -eq 1 ]; then
        rp_loadavg=$(sysctl -n vm.loadavg 2>/dev/null | tr -d '{}' |
            awk '{print $1, $2, $3}' || true)
    fi
    [ -n "$rp_loadavg" ] || rp_loadavg=unknown
}

# rp_cache_get <KEY>: a CMakeCache.txt value (KEY:TYPE=value or KEY=value).
rp_cache_get() {
    awk -F'=' -v k="$1" '
        index($0, k ":") == 1 || index($0, k "=") == 1 {
            sub(/^[^=]*=/, "")
            print
            exit
        }' "$rp_build_dir/CMakeCache.txt"
}

report_preamble_rows() {
    echo "| Timestamp (UTC) | $rp_ts_utc |"
    echo "| Timestamp (local) | $rp_ts_local |"
    echo "| Velo version | $rp_version |"
    echo "| CPU | $rp_cpu_line |"
    echo "| Cache | $rp_cache_line |"
    echo "| Memory | $rp_mem_gb GB |"
    echo "| OS | $rp_os_line |"
    echo "| Compiler | $rp_cc_version |"
    echo "| libc | $rp_libc_version ($rp_libc_linkage) |"
    echo "| Git hash | $rp_git_short ($rp_git_dirty) |"
    echo "| Git hash (full) | $rp_git_full |"
    echo "| Build type | $rp_build_type |"
    echo "| VELO_TENSOR_ACCEL | $rp_tensor_accel |"
    echo "| VELO_HAVE_CBLAS | $rp_have_cblas |"
    echo "| VELO_EXTERN (FFI) | $rp_have_ffi |"
    echo "| VELO_HAVE_SQLITE3 | $rp_have_sqlite3 |"
    echo "| CPU affinity | $rp_cpu_affinity |"
    echo "| Load average (1/5/15m) | $rp_loadavg |"
}

report_title() {
    if [ "$2" -eq 1 ]; then
        echo "TRIAL RUN (box not idle: load $rp_loadavg) -- Velo $rp_version $1"
    else
        echo "Velo $rp_version $1"
    fi
}

report_load_over() {
    awk -v t="$1" -v l="${rp_loadavg%% *}" \
        'BEGIN { exit !(l ~ /^[0-9.]+$/ && l + 0 > t + 0) }'
}

report_preamble_fields() {
    report_preamble_rows | awk -F'|' '{ f = $2; gsub(/^ +| +$/, "", f); print f }'
}

report_embed_md() {
    awk -v shared="$2" '
        BEGIN {
            while ((getline line < shared) > 0) sh[line] = 1
        }
        /^<!-- (SPDX-License-Identifier|Copyright)[: ].* -->$/ { next }
        state == 0 && /^\|/ { state = 1 }
        state == 0 { next }
        state == 1 && /^\|/ {
            row++
            if (row > 2) {
                split($0, c, "|")
                f = c[2]; gsub(/^ +| +$/, "", f)
                if (!(f in sh)) extra = extra $0 "\n"
            }
            next
        }
        state == 1 {
            state = 2
            if (extra != "") printf "| Field | Value |\n|---|---|\n%s\n", extra
            if ($0 ~ /^$/) next
        }
        /^(```|~~~)/ { infence = !infence; print; next }
        !infence && /^#+ / { print "##" $0; next }
        { print }
        END {
            if (state == 1 && extra != "")
                printf "| Field | Value |\n|---|---|\n%s", extra
        }' "$1"
}
