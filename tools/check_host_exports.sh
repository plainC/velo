#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The generated Windows EXPORTS .def must name EVERY host-symbol @extern of the
# embedded stdlib — and nothing else.
#
# WHY. On Windows the VM resolves a host @extern (no `lib=`, no `module=`) with
# GetProcAddress against the running image, which finds only what the image
# EXPORTS. MinGW exports everything (--export-all-symbols); MSVC exports only
# the .def cmake/host_exports.cmake writes. A host @extern missing from that
# list is invisible on every POSIX box and every MinGW build, and fails only on
# MSVC, at run time: "@extern: symbol '...' not found in the host process" —
# the 2026-10-13 maintainer run lost regex/datetime/secrets/sys/tls that way.
#
# HOW. Runs the real generator (cmake -P) over src/velo/lang/stdlib and
# modules/, the two trees whose .velo the VM runs from this binary, then
# re-derives the set with an INDEPENDENT line-based awk scan and diffs the two.
# A generator that drops a symbol (a regex that stops matching a multi-line
# attribute, a filter that grows too eager) fails here, on Linux, in ctest.
#
# The generator's second output, the GNU ld keep-alive script of EXTERN lines, is
# held to the same set, and no CMakeLists may carry a hand-kept --undefined list.
#
# TEETH, CHECKED EVERY RUN: (1) the comparison against a copy of the list with
# one known entry deleted MUST fail; (2) a throwaway stdlib whose host bindings
# are separated from their task by a comment and by a stacked decorator (both
# legal velo) must be exported by the generator AND found by the oracle;
# (3) an @extern on neither a task nor a struct must make the generator refuse. A checker that
# has stopped being able to fail fails itself.
#
# Usage: check_host_exports.sh <repo-root>      (ctest `host_exports_complete`)
# Needs: cmake, awk, sort, comm.

set -eu

root=${1:?usage: check_host_exports.sh <repo-root>}
stdlib="$root/src/velo/lang/stdlib"
gen="$root/cmake/host_exports.cmake"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/host_exports.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

fail() {
    echo "host_exports_complete: FAIL: $*" >&2
    exit 1
}

# derive <stdlib-dir> <out-prefix> [modules-dir]: the generator's list ->
# <out>.gen, the independent oracle's -> <out>.oracle. Returns nonzero if the
# generator itself refuses (its total-or-loud checks).
derive() {
    modules_arg=
    [ $# -ge 3 ] && modules_arg=-DVELO_MODULES_DIR=$3
    # shellcheck disable=SC2086 # empty means no argument; paths have no blank
    cmake -DVELO_STDLIB_DIR="$1" $modules_arg \
          -DVELO_HOST_EXPORTS_OUT="$2.def" \
          -DVELO_HOST_EXPORTS_LD_OUT="$2.ld" -P "$gen" || return 1
    # The EXPORTS entries: every indented line after the EXPORTS header.
    awk 'f && NF { print $1 } /^EXPORTS/ { f = 1 }' "$2.def" \
        | sort -u > "$2.gen"

    # The oracle. Line-based on purpose (the generator matches a regex over
    # the whole file): an `@extern[` at a line start opens an attribute that
    # may span lines and ends at the line whose last non-blank character is
    # `]`; blank, `#` and `@decorator` lines after it are skipped, and the
    # first other line decides -- `task` makes it a binding, `struct` a
    # handle (whose name= is a C TYPE), anything else is UNCLASSIFIED and
    # fails the comparison. lib=/module= bindings resolve elsewhere; a host
    # binding with free= has a releaser no list here covers, so it fails too.
    # Recursive like the generator's GLOB_RECURSE: a package's modules count.
    { find "$1" -name '*.velo' | LC_ALL=C sort
        [ $# -lt 3 ] || find "$3" -name '*.velo'; } |
    while IFS= read -r f; do
        awk '
            /^[ \t]*@extern\[/ && !pending { inattr = 1; attr = "" }
            inattr {
                attr = attr " " $0
                if ($0 ~ /\][ \t]*$/) { inattr = 0; pending = 1 }
                next
            }
            pending {
                if ($0 ~ /^[ \t]*$/ || $0 ~ /^[ \t]*[#@]/) next
                pending = 0
                if ($0 ~ /^[ \t]*struct[ \t]/) next
                if ($0 !~ /^[ \t]*task[ \t]/) {
                    print "UNCLASSIFIED:" FILENAME ":" FNR
                    next
                }
                if (attr ~ /[ \t,[](lib|module)[ \t]*=/) next
                if (attr ~ /[ \t,[]free[ \t]*=/) {
                    print "HOST-FREE:" FILENAME ":" FNR
                    next
                }
                if (match(attr, /name[ \t]*=[ \t]*"[^"]*"/)) {
                    s = substr(attr, RSTART, RLENGTH)
                    sub(/^name[ \t]*=[ \t]*"/, "", s)
                    sub(/"$/, "", s)
                    print s
                } else {
                    print "MISSING-NAME:" FILENAME ":" FNR
                }
            }
        ' "$f"
    done | sort -u > "$2.oracle"
}

derive "$stdlib" "$tmp/real" "$root/modules" ||
    fail "the generator itself failed"

compare() { # <generated-list> <oracle-list> -> 0 iff they are equal
    missing=$(comm -13 "$1" "$2")
    extra=$(comm -23 "$1" "$2")
    [ -z "$missing" ] && [ -z "$extra" ] && return 0
    [ -n "$missing" ] && echo "  host @extern NOT exported: $missing" >&2
    [ -n "$extra" ] && echo "  exported but not a host @extern: $extra" >&2
    return 1
}

[ -s "$tmp/real.gen" ] || fail "the generated .def exports nothing"
for must in velo_tls_conn_free velo_apps_shell_take_interrupt; do
    grep -qx "$must" "$tmp/real.gen" ||
        fail "the generated .def does not export $must"
done
compare "$tmp/real.gen" "$tmp/real.oracle" ||
    fail "the generated .def and the stdlib's host @extern set differ"

# The GNU ld keep-alive script is written from the SAME list: its EXTERN set
# must equal the .def's. No CMakeLists may carry a hand-kept `--undefined=`
# list again (the one copy is the generated script).
[ -s "$tmp/real.ld" ] || fail "the generated ld keep-alive script is empty"
sed -n 's/^EXTERN(\(.*\))$/\1/p' "$tmp/real.ld" | sort -u > "$tmp/real.ldset"
compare "$tmp/real.ldset" "$tmp/real.oracle" ||
    fail "the generated ld keep-alive script and the host @extern set differ"
grep -vx 'EXTERN(velo_tls_conn_free)' "$tmp/real.ld" |
    sed -n 's/^EXTERN(\(.*\))$/\1/p' | sort -u > "$tmp/planted.ldset"
if compare "$tmp/planted.ldset" "$tmp/real.oracle" 2>/dev/null; then
    fail "self-test: an ld script missing velo_tls_conn_free still compared equal"
fi
hand_list() { # <file>...: lines that spell a hand-kept keep-alive entry
    grep -nE '(--undefined[=, ]|-Wl,-u[, ]|LINKER:-u[, ])' "$@" 2>/dev/null |
        head -n 3 || true
}
hand=$(hand_list "$root/src/CMakeLists.txt" "$root/bench/CMakeLists.txt" \
    "$root"/tests/*/CMakeLists.txt "$root/tests/CMakeLists.txt" \
    "$root"/tests/system/*.cmake)
[ -z "$hand" ] ||
    fail "a hand-kept --undefined= keep-alive list is back: $hand"
for spelling in 'LINKER:--undefined=velo_foo' '-Wl,--undefined,velo_foo' \
                '-Wl,-u,velo_foo'; do
    printf 'target_link_options(x PRIVATE %s)\n' "$spelling" \
        > "$tmp/planted.cmake"
    [ -n "$(hand_list "$tmp/planted.cmake")" ] ||
        fail "self-test: the hand-list detector misses $spelling"
done

# Teeth 1: drop one entry and the comparison must notice.
grep -vx velo_tls_conn_free "$tmp/real.gen" > "$tmp/planted.gen"
if compare "$tmp/planted.gen" "$tmp/real.oracle" 2>/dev/null; then
    fail "self-test: a list missing velo_tls_conn_free still compared equal"
fi

# Teeth 2: the SHAPES both scanners must see through. A throwaway stdlib whose
# host bindings are separated from their task by a comment and by a stacked
# decorator (both accepted by velo), beside a struct handle and a lib= row.
# Both must be exported, by the generator AND found by the oracle.
mkdir "$tmp/shapes"
cat > "$tmp/shapes/m.velo" <<'VELO'
@extern[header="h.h", name="velo_shape_comment"]
# a comment between the attribute and its task
task _a() -> int

@extern[header="h.h",
        name="velo_shape_decorated"]
@deprecated
task _b() -> int

@extern[header="h.h", name="velo_shape_t *"]
struct Shape

@extern[header="h.h", name="shape_lib", lib="shape"]
task _c() -> int
VELO
derive "$tmp/shapes" "$tmp/shapes" ||
    fail "self-test: the generator refused the comment/decorator shapes"
printf 'velo_shape_comment\nvelo_shape_decorated\n' > "$tmp/shapes.want"
compare "$tmp/shapes.gen" "$tmp/shapes.want" ||
    fail "self-test: the generator missed a comment/decorator-separated binding"
compare "$tmp/shapes.oracle" "$tmp/shapes.want" ||
    fail "self-test: the oracle missed a comment/decorator-separated binding"

# Teeth 3: a shape neither scanner understands must be LOUD in both.
mkdir "$tmp/odd"
# (A valid binding rides along, so only the classification check -- not the
# empty-list guard -- can be what refuses it.)
printf '%s\n' '@extern[header="h.h", name="velo_ok"]' 'task _ok() -> int' \
    '@extern[header="h.h", name="velo_odd"]' 'const x: int = 1' \
    > "$tmp/odd/m.velo"
if derive "$tmp/odd" "$tmp/odd" 2>/dev/null; then
    fail "self-test: the generator accepted an @extern on neither task nor struct"
fi

n=$(wc -l < "$tmp/real.gen" | tr -d ' ')
echo "host_exports_complete: OK ($n host @extern symbols exported)"
