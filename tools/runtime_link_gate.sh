#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE RUNTIME/TOOL LINK BOUNDARY (docs/dev/architecture-layers.md). Registered
# as the ctest case `runtime_link_boundary`. Three checks:
#
#   1. CLOSURE: every member of the runtime archives, whole-archive, links with
#      nothing but the runtime's system dependencies. A runtime->compiler
#      reference fails here even if no program reaches the object yet.
#   2. SAMPLE: each program below emits, compiles and links against ONLY the
#      runtime archives plus its own `velo --link-libs`, the line the docs give
#      users. Its link map may name no compiler object.
#   3. EXACTNESS: the sample together pulls EVERY member of libvelo_lang_rt.a,
#      so that archive holds what apps link and nothing else. A compiler object
#      moved down fails here. A new runtime object adds a sample program.
#   4. NO LAUNCHER: a sample that never reaches `subprocess` ($no_launcher)
#      links no launcher.c: the cluster boot and the stop signal reach the
#      launcher only through the hooks velo_launcher_request installs.
#
# tools/runtime_census.py is the whole-corpus measurement this samples.
#
# Usage: runtime_link_gate.sh <velo-binary> <velo-source-root> <include-dir>
#                             <runtime-libs> <compiler-archive>
#        <runtime-libs> is a ;-separated list, as CMake spells one: the
#        archives, then any system libraries.
# ENV:   VELO_RUNTIME_GATE_MEM_KB  cap per emit/compile/link (default 2097152)
#        VELO_RUNTIME_GATE_SECS    wall clock per step (default 120)
#        VELO_RUNTIME_GATE_SQLITE3 0 on a box without SQLite: the sqlite3
#                                  sample cannot link, so its glue object
#                                  (sqlite3lang.c) leaves check 3 (default 1)
set -eu

# GNU ld and Apple's ld spell three things differently: a whole-archive link,
# the link map, and archive groups (Apple's ld searches every archive until
# nothing resolves, so it has none). The map names `libx.a(member)` in both.
if [ "$(uname -s)" = Darwin ]; then
    whole_open="-Wl,-all_load"
    whole_close=
    map_flag="-Wl,-map,"
    group_open=
    group_close=
else
    whole_open="-Wl,--whole-archive"
    whole_close="-Wl,--no-whole-archive"
    map_flag="-Wl,-Map="
    group_open="-Wl,--start-group"
    group_close="-Wl,--end-group"
fi

# comm(1) needs sort(1)'s collation to be its own.
LC_ALL=C
export LC_ALL

velo=$1
root=$2
incdir=$3
libs=$4
compiler=$5

. "$(dirname "$0")/memcap.sh"

mem_kb=${VELO_RUNTIME_GATE_MEM_KB:-2097152}
secs=${VELO_RUNTIME_GATE_SECS:-120}
velo_memcap_require_kb "$mem_kb" VELO_RUNTIME_GATE_MEM_KB
velo_memcap_guard_binary "$velo"

cc=${CC:-cc}
# `prog` or `prog:--emit-flag`. tls_no_session binds OpenSSL with no `@extern`
# in the unit, the shape a declaration walk cannot see; gen_trace.c is linked
# only by a `--trace-gen` emit; csvscan.c by a program reading csv.
samples="examples/classifier_serve.velo examples/http_counter.velo examples/regex.velo
bench/csv/bench_csv.velo
modules/cd/cd.velo modules/dap/dap.velo modules/version/version.velo
examples/tls_no_session.velo
examples/socket_struct_helper.velo
examples/shared_counter.velo
examples/served_counter.velo
examples/logging_basics.velo
examples/sys.velo
examples/subprocess.velo
examples/datetime.velo
examples/zlib.velo
examples/sodium.velo
examples/image.velo
examples/fs_seek.velo
examples/os_sessions.velo
examples/sim_world.velo
tests/system/scripts/coop_heavy_body.velo
tests/system/scripts/cores_par_comp.velo
tests/system/scripts/cores_par_lgamma.velo
tests/system/scripts/lexer_line_tokens.velo
examples/fallible_generator.velo:--trace-gen"
# sqlite3lang.c, the sqlite3 module's glue, is reached only by a program that
# links SQLite.
sqlite_glue=sqlite3lang.c.o
if [ "${VELO_RUNTIME_GATE_SQLITE3:-1}" = 1 ]; then
    samples="$samples
examples/sqlite3.velo"
fi
# Reaches no `subprocess`: check 4 holds its link map to no launcher.c.
no_launcher=examples/regex.velo

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_runtime_link_XXXXXX") ||
    exit 2
trap 'rm -rf "$sandbox"' EXIT
trap 'rm -rf "$sandbox"; exit 130' INT
trap 'rm -rf "$sandbox"; exit 143' TERM
cd "$sandbox"

archives=
syslibs=
rt=
old_ifs=$IFS
IFS=';'
for l in $libs; do
    case $l in
    *.a)
        archives="$archives \"$l\""
        case $l in */libvelo_lang_rt.a) rt=$l ;; esac
        ;;
    /*) syslibs="$syslibs \"$l\"" ;;
    '') ;;
    -*) syslibs="$syslibs \"$l\"" ;;
    *) syslibs="$syslibs \"-l$l\"" ;;
    esac
done
IFS=$old_ifs
[ -n "$rt" ] && [ -f "$rt" ] || {
    echo "runtime_link_gate: no libvelo_lang_rt.a in the list: $libs" >&2
    exit 2
}

step() { # step <shell command, run from the sandbox>
    velo_memcap_run_capped "$sandbox/.rc" "$mem_kb" "$secs" "$1"
}

echo 'int main(void) { return 0; }' >main.c
if ! step "\"$cc\" main.c $whole_open $archives \
    $whole_close $syslibs -o closure >closure.out 2>&1"; then
    echo "runtime_link_gate: FAIL: the runtime archives do not link alone" >&2
    grep -m 20 -e 'undefined reference' -e 'Undefined symbols' -e 'symbol(s)' \
        closure.out >&2 || head -20 closure.out >&2
    exit 1
fi

# The pipeline by object name, whatever archive it landed in: a floor, not the
# whole of velo_lang. Check 3 is what holds velo_lang_rt exact. `lexer.c` by
# its whole name: the line lexer (lexer_line.c) is the runtime's.
ar t "$compiler" | grep -v '^__\.SYMDEF' | sort -u >compiler.members
compiler_objects='\(((ast|bytecode|codegen|compiler|exit_plan|extern_ffi|fault_plan|gen_plan|loader|meta|parser|typecheck|vm)[a-z_]*|lexer)\.c'
: >pulled.members
fail=0
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
for sample in $samples; do
    rel=${sample%%:*}
    emit_flag=
    case $sample in *:*) emit_flag=${sample#*:} ;; esac
    prog=$root/$rel
    base=$(basename "$rel" .velo)
    if ! step "\"$velo\" --emit-c $emit_flag \"$prog\" >$base.c 2>$base.err"; then
        echo "runtime_link_gate: FAIL: $rel did not emit" >&2
        head -5 "$base.err" >&2
        fail=1
        continue
    fi
    printf '\n' >>"$base.c"
    cat "$root/tests/system/codegen_driver.c" >>"$base.c"
    step "\"$velo\" --link-libs \"$prog\" >$base.libs 2>$base.err" || {
        echo "runtime_link_gate: FAIL: $rel: --link-libs failed" >&2
        head -5 "$base.err" >&2
        fail=1
        continue
    }
    extra=$(sed -e '/^$/d' -e 's/.*/"&"/' "$base.libs" | tr '\n' ' ')
    if ! step "\"$cc\" $cflags -I \"$incdir\" $base.c ${map_flag}$base.map \
        $group_open $archives $group_close -lm -lpthread $extra \
        -o $base.bin >$base.out 2>&1"; then
        echo "runtime_link_gate: FAIL: $rel does not link on the runtime" >&2
        grep -m 20 -E 'undefined reference|Undefined symbols|error:' \
            "$base.out" >&2 ||
            head -20 "$base.out" >&2
        fail=1
        continue
    fi
    grep -oE 'libvelo_[a-z_]+\.a\([^)]+\)' "$base.map" | sort -u >"$base.m"
    if grep -E "$compiler_objects" "$base.m" >leak.txt; then
        echo "runtime_link_gate: FAIL: $rel linked a compiler object:" >&2
        head -5 leak.txt >&2
        fail=1
    fi
    if [ "$rel" = "$no_launcher" ]; then
        # The cluster object proves the map names core objects this way.
        if ! grep -q '^libvelo_core\.a(lang_cluster\.c' "$base.m"; then
            echo "runtime_link_gate: FAIL: $rel: no lang_cluster object in" \
                "its link map; check 4 cannot read it" >&2
            fail=1
        elif grep -q '^libvelo_core\.a(launcher\.c' "$base.m"; then
            echo "runtime_link_gate: FAIL: $rel reaches no subprocess but" \
                "links the launcher (call it through launcher_hook.h)" >&2
            fail=1
        fi
    fi
    sed -n 's/^libvelo_lang_rt\.a(\(.*\))$/\1/p' "$base.m" >>pulled.members
done

sort -u pulled.members >pulled.sorted
# One source listed in both targets would hide behind the archive check.
if comm -12 pulled.sorted compiler.members | grep . >dup.txt; then
    echo "runtime_link_gate: FAIL: members in both velo_lang_rt and velo_lang:" >&2
    cat dup.txt >&2
    fail=1
fi
if [ "${VELO_RUNTIME_GATE_SQLITE3:-1}" = 1 ]; then
    ar t "$rt" | grep -v '^__\.SYMDEF' | sort -u >rt.members
else
    ar t "$rt" | grep -v -e '^__\.SYMDEF' -e "^$sqlite_glue\$" | sort -u \
        >rt.members
fi
if comm -23 rt.members pulled.sorted | grep . >unpulled.txt; then
    echo "runtime_link_gate: FAIL: no sample links these members of" \
        "libvelo_lang_rt.a. A compiler object moved down, or a new runtime" \
        "object needs a sample program:" >&2
    cat unpulled.txt >&2
    fail=1
fi
[ "$fail" -eq 0 ] || exit 1
echo "runtime_link_gate: ok: $(wc -l <rt.members | tr -d ' ') runtime members," \
    "$(echo "$samples" | wc -w | tr -d ' ') programs"
