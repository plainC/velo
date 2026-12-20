#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/c_query.py, docs/dev/c-query.md. Skips 77 with no python3 or no gcc that
# writes a call graph, decided here: past that a 77 from the tool is a failure,
# or a regression that stops every compile would read as a skip.
#
#   c_query_gate.sh <source-root> <build-dir> golden [--update]
#       Every row of tests/c_query_cases/rows.tsv: exit status and stdout
#       against goldens/<name>.out, and the same bytes from a second cwd. Then
#       the cache follows an edit, and a missing gcc is a 77.
#   c_query_gate.sh <source-root> <build-dir> sweep
#       A fresh index of the real tree against its own source, outlining every
#       compiler file; two builds of the index answer in the same bytes.
set -u
root=$(cd "$1" && pwd)
build=$(cd "$2" && pwd)
mode=$3
update=${4:-}
tool=$root/tools/c_query.py
py=$(command -v python3) || {
    echo "c_query_gate: SKIP: no python3"
    exit 77
}
scratch=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/velo-c-query-XXXXXX")
trap 'rm -rf "${scratch:?}"' EXIT
echo 'int c_query_probe;' >"$scratch/probe.c"
# The tool's candidates, probed here on their own: $VELO_GCC when set, else
# `gcc` and each `gcc-<N>` on the PATH (macOS: `gcc` is Apple clang). Any one
# that writes a call graph means the tool can index; it may pick another.
callgraph_gcc() {
    if [ -n "${VELO_GCC:-}" ]; then
        set -- "$VELO_GCC"
    else
        set -- gcc
        _ifs=$IFS
        IFS=:
        for _d in $PATH; do
            for _g in "${_d:-.}"/gcc-[0-9]*; do
                case ${_g##*/} in gcc-*[!0-9]*) continue ;; esac
                [ -x "$_g" ] && set -- "$@" "$_g"
            done
        done
        IFS=$_ifs
    fi
    for _g in "$@"; do
        command -v "$_g" >/dev/null 2>&1 || continue
        rm -f "$scratch/probe.ci"
        if "$_g" -fcallgraph-info -c -o "$scratch/probe.o" "$scratch/probe.c" \
            >/dev/null 2>&1 && [ -f "$scratch/probe.ci" ]; then
            echo "$_g"
            return 0
        fi
    done
    return 1
}
gcc=$(callgraph_gcc) || {
    echo "c_query_gate: SKIP: no gcc that writes a call graph"
    exit 77
}
echo "c_query_gate: the probe found call graphs by $gcc"

fails=0
complain() {
    printf 'c_query_gate: %s\n' "$*" >&2
    fails=$((fails + 1))
}

# write_db <dir> <source-dir> <file>...: a compile database of plain compiles.
write_db() {
    _db=$1
    _src=$2
    shift 2
    mkdir -p "$_db"
    {
        printf '['
        _sep=
        for _f in "$@"; do
            printf '%s{"directory":"%s","file":"%s","command":"cc -c %s"}' \
                "$_sep" "$_src" "$_f" "$_f"
            _sep=,
        done
        printf ']\n'
    } >"$_db/compile_commands.json"
}

golden() {
    cases=$root/tests/c_query_cases
    write_db "$scratch/good" "$cases" a.c b.c c.c objc_skipped.m
    write_db "$scratch/broken" "$cases" a.c b.c c.c broken.c
    other=$scratch/elsewhere
    mkdir -p "$other"
    nrows=0
    tab=$(printf '\t')
    while IFS="$tab" read -r name want db args; do
        case "$name" in '#'* | '') continue ;; esac
        nrows=$((nrows + 1))
        for cwd in "$cases" "$other"; do
            cd "$cwd" || exit 2
            # shellcheck disable=SC2086
            "$py" "$tool" --root "$cases" \
                --db "$scratch/$db/compile_commands.json" \
                --cache "$scratch/$db/c" $args \
                >"$scratch/o" 2>"$scratch/e"
            status=$?
            [ "$status" = "$want" ] ||
                complain "$name: exit $status from $cwd, want $want"
            gold=$cases/goldens/$name.out
            if [ -n "$update" ]; then
                cp "$scratch/o" "$gold"
            elif ! cmp -s "$scratch/o" "$gold"; then
                complain "$name: stdout differs from its golden in $cwd"
                diff "$gold" "$scratch/o" | head -20 >&2
            fi
            if [ "$want" = 1 ]; then
                lines=$(wc -l <"$scratch/e")
                [ "$lines" -eq 1 ] || complain "$name: refusal is $lines lines"
            fi
            grep -q "$root" "$scratch/o" &&
                complain "$name: prints an absolute path"
        done
    done <"$cases/rows.tsv"
    [ "$nrows" -ge 30 ] || complain "only $nrows rows ran"

    # The cached index follows an edit: a stale one answers confidently wrong.
    copy=$scratch/copy
    mkdir -p "$copy"
    cp "$cases"/*.c "$cases"/*.h "$cases"/*.inc "$copy"
    write_db "$scratch/edit" "$copy" a.c b.c c.c
    ask() {
        "$py" "$tool" --root "$copy" --db "$scratch/edit/compile_commands.json" \
            --cache "$scratch/edit/c" callers pair_bump --count
    }
    ask >/dev/null
    cat >>"$copy/b.c" <<'EOT'

int
added_caller(pair_t *p)
{
    return pair_bump(p, 3);
}
EOT
    # A ref reads live text, so only the call count shows the index moved.
    ask | grep -q ': 3 calls,' || complain "the cache missed an edit"

    # A tool that is missing must not break the ladder: 77, one line.
    (unset VELO_GCC; PATH=/nonexistent "$py" "$tool" --root "$copy" \
        --db "$scratch/edit/compile_commands.json" \
        --cache "$scratch/nogcc" find . >"$scratch/o" 2>"$scratch/e")
    status=$?
    [ "$status" = 77 ] || complain "no gcc: exit $status, want 77"
    "$py" "$tool" --root "$copy" --db "$scratch/nope/compile_commands.json" \
        --cache "$scratch/nodb" find . >"$scratch/o" 2>"$scratch/e"
    status=$?
    [ "$status" = 77 ] || complain "no compile database: exit $status, want 77"
    echo '[{}]' >"$scratch/bad.json"
    "$py" "$tool" --root "$copy" --db "$scratch/bad.json" \
        --cache "$scratch/baddb" find . >"$scratch/o" 2>"$scratch/e"
    status=$?
    [ "$status" = 77 ] || complain "a malformed database: exit $status, want 77"
    # A cache that cannot be written costs a rebuild, not the answer.
    "$py" "$tool" --root "$copy" --db "$scratch/edit/compile_commands.json" \
        --cache "$scratch/bad.json/c" find . >"$scratch/o" 2>"$scratch/e"
    status=$?
    [ "$status" = 0 ] || complain "an unwritable cache: exit $status, want 0"
    # selfcheck: a header only a generated unit (its source lives in a build
    # dir) includes is indexed; one no unit includes is counted, and fails the
    # gate past its limit.
    sc=$scratch/sc
    mkdir -p "$sc/src" "$sc/inc" "$sc/build/gen"
    cat >"$sc/inc/h.h" <<'EOT'
static inline int
used_by_gen(int v)
{
    return v + 1;
}
EOT
    cat >"$sc/inc/orphan.h" <<'EOT'
static inline int
used_by_none(int v)
{
    return v + 2;
}
EOT
    printf 'int\nhand(void)\n{\n    return 0;\n}\n' >"$sc/src/u.c"
    printf '#include "../../inc/h.h"\nint\ngen(void)\n{\n    return used_by_gen(1);\n}\n' \
        >"$sc/build/gen/x.gen.c"
    write_db "$scratch/sc_with" "$sc" src/u.c build/gen/x.gen.c
    write_db "$scratch/sc_without" "$sc" src/u.c
    sel() {
        _db=$1
        shift
        "$py" "$tool" --root "$sc" --db "$scratch/$_db/compile_commands.json" \
            --cache "$scratch/$_db/c" selfcheck --under inc "$@" 2>&1
    }
    sel sc_with --max-missing-inline 1 --list-missing >"$scratch/o"
    status=$?
    [ "$status" = 0 ] || complain "selfcheck with a generated unit: exit $status"
    grep -q 'used_by_none is not indexed' "$scratch/o" ||
        complain "selfcheck does not list the unused header definition"
    grep -q 'used_by_gen is not indexed' "$scratch/o" &&
        complain "a generated unit's header use is not indexed"
    # A regenerated unit moves the index (its build dir is not walked).
    printf 'int\ngen(void)\n{\n    return 0;\n}\n' >"$sc/build/gen/x.gen.c"
    sel sc_with --max-missing-inline 2 --list-missing >"$scratch/o"
    grep -q 'used_by_gen is not indexed' "$scratch/o" ||
        complain "a regenerated unit left a stale index"
    sel sc_with --max-missing-inline 0 >/dev/null
    [ $? = 1 ] || complain "selfcheck passes with an unused header definition"
    # Both headers miss one definition by now (the regenerated unit no
    # longer calls used_by_gen): naming both leaves nothing to count, naming
    # one leaves the other's.
    sel sc_with --max-missing-inline 0 --emitted-only inc/orphan.h \
        --emitted-only inc/h.h >/dev/null
    [ $? = 0 ] || complain "--emitted-only does not leave its headers out"
    sel sc_with --max-missing-inline 0 --emitted-only inc/h.h >/dev/null
    [ $? = 1 ] || complain "--emitted-only leaves out a header it does not name"
    sel sc_without --max-missing-inline 1 >/dev/null
    [ $? = 1 ] || complain "selfcheck ignores the generated unit it was given"
    # Vendored code keeps its own layout: two one-line functions overlap and
    # end on no column-0 `}`. A file the root's tools/check_spdx.areas gives
    # `skip` (first match wins) is not held to it; every other file is.
    vd=$scratch/vd
    mkdir -p "$vd/tools" "$vd/vend" "$vd/src"
    printf '%s\n' '# fixture' 'vend/own.c GPL-2.0-only' 'vend/ skip' \
        'src/ GPL-2.0-only' >"$vd/tools/check_spdx.areas"
    printf 'static float g, s;\nvoid   ga(float v) { g = v; }\nvoid   sc(float v) { s = v; }\n' \
        >"$vd/vend/third.c"
    cp "$vd/vend/third.c" "$vd/vend/own.c"
    cp "$vd/vend/third.c" "$vd/src/ours.c"
    vsel() {
        _vdb=$scratch/$1
        shift
        write_db "$_vdb" "$vd" "$@"
        "$py" "$tool" --root "$vd" --db "$_vdb/compile_commands.json" \
            --cache "$_vdb/c" selfcheck --under src 2>&1
    }
    vsel vd_skip vend/third.c >"$scratch/o"
    [ $? = 0 ] || complain "selfcheck holds a skipped dir to the layout"
    vsel vd_own vend/third.c vend/own.c >"$scratch/o"
    [ $? = 1 ] || complain "a file row above a skip dir is not checked"
    grep -q 'vend/own.c: ga overlaps sc' "$scratch/o" ||
        complain "the overlap in vend/own.c is not named"
    grep -q 'vend/third.c' "$scratch/o" &&
        complain "a skipped file is named next to a checked one"
    vsel vd_ours vend/third.c src/ours.c >"$scratch/o"
    [ $? = 1 ] || complain "selfcheck passes an overlap outside a skip dir"
    grep -q 'src/ours.c: ga overlaps sc' "$scratch/o" ||
        complain "the overlap in src/ours.c is not named"
    "$py" "$tool" --root "$vd" --db "$scratch/vd_skip/compile_commands.json" \
        --cache "$scratch/vd_skip/c" selfcheck --under src \
        --areas "$vd/nope" >"$scratch/o" 2>&1
    [ $? = 1 ] || complain "an unreadable --areas table is not refused"
    echo "c_query_gate golden: $nrows rows, $fails failures"
}

sweep() {
    db=$build/compile_commands.json
    if [ ! -f "$db" ]; then
        echo "c_query_gate: SKIP: no compile database in $build"
        exit 77
    fi
    q() {
        "$py" "$tool" --root "$root" --db "$db" --cache "$scratch/c1" "$@"
    }
    # The EMITTED-ONLY runtime headers: their static inline helpers are
    # called by generated programs alone (a tensor kernel's native wrapper, a
    # shared or served op, a TLS call, a parallel comprehension's chunk
    # run), so no compiled unit indexes them and
    # they are not counted. cgtls.h: test_tls_shim.c includes it for its shim
    # only. Every other header is held to the inline cap below.
    emitted=
    for h in cgarray.h cgpar.h cgserved.h cgshared.h cgtls.h; do
        emitted="$emitted --emitted-only include/velo/lang/$h"
    done
    # shellcheck disable=SC2086
    q selfcheck --under src/velo/lang --under include/velo/lang \
        --max-missing 20 --max-missing-inline 0 $emitted \
        --min-functions 5000 --min-edges 30000
    status=$?
    [ "$status" = 0 ] || complain "selfcheck: exit $status"
    n=0
    for f in "$root"/src/velo/lang/*.c "$root"/src/velo/lang/*.h \
        "$root"/include/velo/lang/*.h; do
        n=$((n + 1))
        q outline "$f" >"$scratch/o" 2>"$scratch/e"
        status=$?
        [ "$status" = 0 ] || complain "outline $f: exit $status"
        grep -q "$root" "$scratch/o" && complain "$f: prints an absolute path"
    done
    [ "$n" -ge 200 ] || complain "only $n files outlined"
    for name in velo_cg_decline native_expr_ok; do
        q callers "$name" >"$scratch/one" || complain "callers $name"
        [ "$(wc -l <"$scratch/one")" -ge 3 ] ||
            complain "callers $name found nothing"
        "$py" "$tool" --root "$root" --db "$db" --cache "$scratch/c2" \
            callers "$name" >"$scratch/two"
        cmp -s "$scratch/one" "$scratch/two" ||
            complain "two indexes differ on $name"
    done
    echo "c_query_gate sweep: $n files, $fails failures"
}

case "$mode" in
golden) golden ;;
sweep) sweep ;;
*)
    echo "usage: c_query_gate.sh <source-root> <build-dir> golden|sweep" >&2
    exit 2
    ;;
esac
[ "$fails" -eq 0 ]
