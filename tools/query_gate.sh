#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The compiler queries, docs/compiler-queries.md.
#
#   query_gate.sh <velo> <source-root> golden [--update]
#       Every row of tests/query_cases/rows.tsv: exit status and stdout against
#       goldens/<name>.out, and the same bytes from a second cwd (a query
#       prints no path, so it can be diffed and cached). A refusal is one line.
#   query_gate.sh <velo> <source-root> sweep
#       Every stdlib module and example: outline, slice, facts, uses, callers,
#       each caged. A status outside 0/1/3 is a crash; stdlib must outline
#       clean.
#
#   query_gate.sh <velo> <source-root> selftest
#       Pins that a missing or unrunnable binary is refused (exit 2) before
#       `golden --update` can write a golden, and that `stdlib-lines=off`
#       drops a stdlib site's line but never a fixture's.
#
# Every run is caged: these are compiler runs on arbitrary programs.
set -u
velo=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
root=$(cd "$2" && pwd)
mode=$3
here=$(dirname "$0")
. "$here/memcap.sh"
if [ ! -f "$velo" ] || [ ! -x "$velo" ]; then
    printf 'query_gate: %s is not an executable file\n' "$velo" >&2
    exit 2
fi
velo_memcap_guard_binary "$velo"
CAP_KB=2097152
CAP_SECS=120

# run <stdout-file> <stderr-file> <cmd...>: the status in $status.
run() {
    _o=$1
    _e=$2
    shift 2
    _cmd=""
    for _a in "$@"; do
        _cmd="$_cmd '$_a'"
    done
    velo_memcap_run_capped "$scratch/rc.$$" "$CAP_KB" "$CAP_SECS" \
        "$_cmd >'$_o' 2>'$_e'"
    status=$?
    # 126/127: the binary did not run at all; its "output" is no verdict, and
    # `golden --update` must never copy it over a golden.
    if [ "$status" = 126 ] || [ "$status" = 127 ]; then
        printf 'query_gate: cannot run %s (exit %s); refusing\n' "$velo" \
            "$status" >&2
        exit 2
    fi
}

# norm_stdlib_lines <file>: a row marked `stdlib-lines=off` in rows.tsv keeps
# its site rows but not where in a stdlib module they are, so a line added
# above a call site is no golden churn: `mod:L:C ...` becomes `mod:*:* ...`.
# A fixture row (a `.velo` file) keeps its line, which is what pins the
# query's own accuracy.
norm_stdlib_lines() {
    sed -E -e '/\.velo:/b' \
        -e 's/^([A-Za-z_][A-Za-z_0-9.]*):[0-9]+:[0-9]+ /\1:*:* /' \
        "$1" >"$1.n" && mv "$1.n" "$1"
}

fails=0
complain() {
    printf 'query_gate: %s\n' "$*" >&2
    fails=$((fails + 1))
}

golden() {
    update=${1:-}
    cases=$root/tests/query_cases
    other=$scratch/elsewhere
    mkdir -p "$other"
    nrows=0
    tab=$(printf '\t')
    while IFS="$tab" read -r name want args mark; do
        case "$name" in '#'* | '') continue ;; esac
        nrows=$((nrows + 1))
        cd "$cases" || exit 2
        # shellcheck disable=SC2086
        run "$scratch/o" "$scratch/e" "$velo" $args
        [ "$status" = "$want" ] || complain "$name: exit $status, want $want"
        [ "$mark" = stdlib-lines=off ] && norm_stdlib_lines "$scratch/o"
        gold=$cases/goldens/$name.out
        if [ -n "$update" ]; then
            # a run that is not the row's verdict (a crash, a cage kill) is
            # no golden
            [ "$status" = "$want" ] && cp "$scratch/o" "$gold"
        elif ! cmp -s "$scratch/o" "$gold"; then
            complain "$name: stdout differs from its golden"
            diff "$gold" "$scratch/o" | head -20 >&2
        fi
        if [ "$want" = 1 ]; then
            lines=$(wc -l <"$scratch/e")
            [ "$lines" -eq 1 ] || complain "$name: refusal is $lines lines"
            [ -s "$scratch/o" ] && complain "$name: refusal wrote to stdout"
        fi
        # A second cwd, the module by absolute path.
        abs=$(printf '%s' "$args" |
            sed -e "s| \\(q_[a-z_]*\\.velo\\)| $cases/\\1|g" \
                -e "s| \\(uses/u_[a-z_]*\\.velo\\)| $cases/\\1|g" \
                -e "s| \\(uses_test/t_[a-z_]*\\.velo\\)| $cases/\\1|g" \
                -e "s| \\(cases/c_[a-z_]*\\.velo\\)| $cases/\\1|g" \
                -e "s| --in uses| --in $cases/uses|" \
                -e "s| --in cases| --in $cases/cases|")
        cd "$other" || exit 2
        # shellcheck disable=SC2086
        run "$scratch/o2" "$scratch/e2" "$velo" $abs
        [ "$status" = "$want" ] ||
            complain "$name: exit $status from a second cwd, want $want"
        [ "$mark" = stdlib-lines=off ] && norm_stdlib_lines "$scratch/o2"
        # An absolute --in root is stripped; a relative one is the spelling.
        sed -e 's|assertuses/||g' -e 's|uses/||g' -e 's|uses_test/||g' -e 's|cases/||g' "$scratch/o" >"$scratch/o1"
        sed -i -e 's|assertuses/||g' -e 's|uses/||g' -e 's|uses_test/||g' -e 's|cases/||g' "$scratch/o2"
        cmp -s "$scratch/o1" "$scratch/o2" ||
            complain "$name: bytes depend on the cwd"
        grep -q "$root" "$scratch/o2" &&
            complain "$name: prints an absolute path"
    done <"$cases/rows.tsv"
    # A pattern holds spaces, so these rows take their fields whole.
    while IFS="$tab" read -r name want in pattern; do
        case "$name" in '#'* | '') continue ;; esac
        nrows=$((nrows + 1))
        pattern=$(printf '%b' "$pattern")
        cd "$cases" || exit 2
        run "$scratch/o" "$scratch/e" "$velo" --match "$pattern" --in "$in"
        [ "$status" = "$want" ] || complain "$name: exit $status, want $want"
        gold=$cases/goldens/$name.out
        if [ -n "$update" ]; then
            # a run that is not the row's verdict (a crash, a cage kill) is
            # no golden
            [ "$status" = "$want" ] && cp "$scratch/o" "$gold"
        elif ! cmp -s "$scratch/o" "$gold"; then
            complain "$name: stdout differs from its golden"
            diff "$gold" "$scratch/o" | head -20 >&2
        fi
        if [ "$want" = 1 ]; then
            grep -q '^velo: --match: ' "$scratch/e" ||
                complain "$name: no refusal on stderr"
        fi
        cd "$other" || exit 2
        run "$scratch/o2" "$scratch/e2" "$velo" --match "$pattern" \
            --in "$cases/$in"
        [ "$status" = "$want" ] ||
            complain "$name: exit $status from a second cwd, want $want"
        sed -e 's|assertuses/||g' -e 's|uses/||g' -e 's|uses_test/||g' -e 's|cases/||g' "$scratch/o" >"$scratch/o1"
        sed -i -e 's|assertuses/||g' -e 's|uses/||g' -e 's|uses_test/||g' -e 's|cases/||g' "$scratch/o2"
        cmp -s "$scratch/o1" "$scratch/o2" ||
            complain "$name: bytes depend on the cwd"
    done <"$cases/match_rows.tsv"
    # Package modules: named by their path under the working directory, so
    # these rows run from tests/query_cases alone (no second cwd).
    while IFS="$tab" read -r name want args; do
        case "$name" in '#'* | '') continue ;; esac
        nrows=$((nrows + 1))
        cd "$cases" || exit 2
        # shellcheck disable=SC2086
        run "$scratch/o" "$scratch/e" "$velo" $args
        [ "$status" = "$want" ] || complain "$name: exit $status, want $want"
        gold=$cases/goldens/$name.out
        if [ -n "$update" ]; then
            [ "$status" = "$want" ] && cp "$scratch/o" "$gold"
        elif ! cmp -s "$scratch/o" "$gold"; then
            complain "$name: stdout differs from its golden"
            diff "$gold" "$scratch/o" | head -20 >&2
        fi
        # A renamed module's old name answers as the new one and says so.
        case "$name" in
        *_renamed)
            grep -q "^velo: --[a-z]*: warning: module '.*' is deprecated: renamed to " \
                "$scratch/e" || complain "$name: no rename warning on stderr"
            ;;
        esac
    done <"$cases/pkg_rows.tsv"
    [ "$nrows" -ge 100 ] || complain "only $nrows rows ran"
    echo "query_gate golden: $nrows rows, $fails failures"
}

# One module's three queries; prints `<module> <query> <status>`.
sweep_one() {
    f=$1
    case "$f" in
    */stdlib/*)
        # The module path the lister names it by (`gpu/cuda.velo` is
        # `gpu.cuda`), never the basename.
        m=$(awk -F '\t' -v p="$f" 'p == (r "/" $1) { print $2 }' \
            r="$root" "$scratch/stdlib_map")
        ;;
    *)
        m=$f
        ;;
    esac
    tag=$(echo "$f" | tr '/.' '__')
    run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --outline "$m"
    printf '%s outline %s\n' "$f" "$status"
    name=$(sed -n 's/^task \([A-Za-z_0-9]*\).*/\1/p' "$scratch/$tag.o" | head -1)
    if [ -n "$name" ]; then
        run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --slice "$m.$name"
        printf '%s slice %s\n' "$f" "$status"
        run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --facts "$m.$name"
        printf '%s facts %s\n' "$f" "$status"
        (
            cd "$root/examples" || exit 2
            run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --uses "$m.$name" \
                --in "$root/tests/query_cases/uses"
            printf '%s uses %s\n' "$f" "$status"
            run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --callers \
                "$m.$name" --in "$root/tests/query_cases/uses"
            printf '%s callers %s\n' "$f" "$status"
            run "$scratch/$tag.o" "$scratch/$tag.e" "$velo" --match "$name(\$...)" \
                --in "$root/tests/query_cases/uses"
            printf '%s match %s\n' "$f" "$status"
        )
    fi
}

sweep() {
    list=$scratch/list
    sh "$here/stdlib_files.sh" "$root" >"$scratch/stdlib_map" ||
        complain "tools/stdlib_files.sh failed"
    {
        cut -f1 "$scratch/stdlib_map" | sed "s|^|$root/|"
        find "$root/examples" -name '*.velo'
    } | LC_ALL=C sort >"$list"
    n=$(wc -l <"$list")
    [ "$n" -ge 200 ] || complain "only $n modules found"
    cd "$scratch" || exit 2
    QUERY_SCRATCH=$scratch xargs -P4 -n1 sh "$root/tools/query_gate.sh" \
        "$velo" "$root" one <"$list" >"$scratch/verdicts"
    bad=$(awk '$3 != 0 && $3 != 1 && $3 != 3' "$scratch/verdicts")
    if [ -n "$bad" ]; then
        complain "crash or cage kill:"
        printf '%s\n' "$bad" | head -20 >&2
    fi
    badlib=$(awk '/\/stdlib\// && $2 == "outline" && $3 != 0' "$scratch/verdicts")
    if [ -n "$badlib" ]; then
        complain "a stdlib module does not outline clean:"
        printf '%s\n' "$badlib" | head -20 >&2
    fi
    rows=$(wc -l <"$scratch/verdicts")
    [ "$rows" -ge "$n" ] || complain "only $rows verdicts for $n modules"
    echo "query_gate sweep: $n modules, $rows queries, $fails failures," \
        "$(awk '$3 == 3' "$scratch/verdicts" | wc -l) on broken modules"
}

if [ "$mode" = selftest ]; then
    # A binary that is executable but cannot run (a bad interpreter): the
    # run exits 126/127, and --update must refuse and leave the goldens alone.
    st=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/velo-query-self-XXXXXX")
    trap 'rm -rf "${st:?}"' EXIT
    mkdir -p "$st/tests"
    cp -R "$root/tests/query_cases" "$st/tests/query_cases" || exit 2
    printf '#!/nonexistent/interp\n' >"$st/velo"
    chmod +x "$st/velo"
    before=$(cat "$st"/tests/query_cases/goldens/* | cksum)
    rc=0
    sh "$here/query_gate.sh" "$st/velo" "$st" golden --update \
        >/dev/null 2>&1 || rc=$?
    after=$(cat "$st"/tests/query_cases/goldens/* | cksum)
    [ "$rc" = 2 ] || complain "an unrunnable binary exited $rc, want 2"
    [ "$before" = "$after" ] || complain "an unrunnable binary rewrote goldens"
    before=$after
    rc=0
    sh "$here/query_gate.sh" "$st/missing" "$st" golden --update \
        >/dev/null 2>"$st/err" || rc=$?
    [ "$rc" = 2 ] || complain "a missing binary exited $rc, want 2"
    grep -q 'is not an executable file' "$st/err" ||
        complain "a missing binary is not refused up front"
    after=$(cat "$st"/tests/query_cases/goldens/* | cksum)
    [ "$before" = "$after" ] || complain "a missing binary rewrote goldens"
    # stdlib-lines=off drops the line of a stdlib site, never a fixture's.
    printf 'http:10:5 f call\nq_time.velo:3:1 main call\n' >"$st/n1"
    printf 'http:99:7 f call\nq_time.velo:3:1 main call\n' >"$st/n2"
    printf 'http:10:5 f call\nq_time.velo:4:1 main call\n' >"$st/n3"
    norm_stdlib_lines "$st/n1"
    norm_stdlib_lines "$st/n2"
    norm_stdlib_lines "$st/n3"
    cmp -s "$st/n1" "$st/n2" ||
        complain "a shifted stdlib line is not normalised away"
    cmp -s "$st/n1" "$st/n3" &&
        complain "a shifted fixture line is normalised away"
    echo "query_gate selftest: $fails failures"
    [ "$fails" -eq 0 ]
    exit
fi
if [ "$mode" = one ]; then
    # A worker of `sweep`, in its scratch.
    scratch=$QUERY_SCRATCH
    sweep_one "$4"
    exit 0
fi
scratch=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/velo-query-XXXXXX")
trap 'rm -rf "${scratch:?}"' EXIT
case "$mode" in
golden)
    golden "${4:-}"
    ;;
sweep)
    sweep
    ;;
*)
    echo "usage: query_gate.sh <velo> <source-root> golden|sweep|selftest" >&2
    exit 2
    ;;
esac
[ "$fails" -eq 0 ]
