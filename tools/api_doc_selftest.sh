#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the Doxygen API-doc pipeline (gitea #54 slice b):
# tools/velodoc_filter.sh + tools/velodoc_filter.awk + tools/api_doc_adjacency.awk
# through the repo-root Doxyfile's FILTER_PATTERNS. Registered as the ctest
# case `api_doc_tooling`.
#
# A DOC PIPELINE THAT ALWAYS "SUCCEEDS" PROVES NOTHING (the project's
# standing rule for a new gate, api_documented_selftest.sh's own opening
# line). This builds a tiny THROWAWAY stdlib corpus under mktemp — never the
# real one — runs the real filter+doxygen pipeline over it, and asserts the
# generated HTML contains specific docstring text for one row per mechanism
# class the filter has to get right: an @extern row's hoisted `#` comment, a
# bodied task's own triple-quoted docstring, and a struct's docstring. Case 4
# is the mandatory teeth proof: remove the extern row's comment and the SAME
# text must vanish from a FRESH run of the SAME pipeline — proving this
# reads real, current output rather than a stale or unrelated fixture.
#
# Skips 77 without a `doxygen` binary, the same shape every doxygen-gated
# case in this ladder uses (see tools/gen_api_doc.sh).
set -u

self=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$self/.." && pwd)

command -v doxygen >/dev/null 2>&1 || {
    echo "doxygen not found -- skipping" >&2
    exit 77
}

fails=0
cases=0
check() {
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (got=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: got=%s want=%s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_api_doc_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM

# Builds <sandbox>/<name>/src/velo/lang/stdlib and echoes that directory.
mkstdlib() {
    d=$sandbox/$1/src/velo/lang/stdlib
    rm -rf "$sandbox/$1"
    mkdir -p "$d"
    printf '%s\n' "$d"
}

# Runs the REAL pipeline (this repo's Doxyfile settings, pointed at a
# throwaway INPUT) over $1's stdlib corpus, writing HTML under $2.
run_doxygen() {
    dxroot=$1
    out=$2
    mkdir -p "$out"
    (
        cd "$dxroot" || exit 1
        {
            printf 'PROJECT_NAME = "selftest"\n'
            printf 'OUTPUT_DIRECTORY = %s\n' "$out"
            printf 'INPUT = %s\n' "$dxroot/src/velo/lang/stdlib"
            printf 'FILE_PATTERNS = *.velo\n'
            printf 'EXTENSION_MAPPING = velo=Python\n'
            printf 'FILTER_PATTERNS = *.velo=%s\n' "$root/tools/velodoc_filter.sh"
            printf 'GENERATE_LATEX = NO\n'
            printf 'GENERATE_HTML = YES\n'
            printf 'HAVE_DOT = NO\n'
            printf 'GENERATE_TREEVIEW = NO\n'
            printf 'QUIET = YES\n'
            printf 'WARN_IF_UNDOCUMENTED = NO\n'
        } | doxygen -
    ) >"$out.log" 2>&1
}

contains() {
    grep -rlF "$2" "$1/html" 2>/dev/null | wc -l | tr -d ' '
}

# 1-3: a fully documented module -- one row per mechanism class.
d=$(mkstdlib clean)
dxroot=$sandbox/clean
cat >"$d/demo.velo" <<'EOF'
"""demo module."""

# Doubles the given value, a plain C bridge.
@extern[header="<demo.h>", name="demo_dbl", lib="demo"]
task dbl(x: int) -> int

task triple(x: int) -> int:
    """Triples the given value, computed natively in velo."""
    return x * 3

struct Widget:
    """A demo widget: one counter field."""
    count: int
EOF
out=$sandbox/clean_out
run_doxygen "$dxroot" "$out"

hit=$(contains "$out" "Doubles the given value, a plain C bridge")
check "an @extern row's hoisted comment reaches the generated doc" "$hit" 1

hit=$(contains "$out" "Triples the given value, computed natively in velo")
check "a bodied task's own docstring reaches the generated doc" "$hit" 1

hit=$(contains "$out" "A demo widget: one counter field")
check "a struct's docstring reaches the generated doc" "$hit" 1

# 4. THE MANDATORY TEETH PROOF: the same corpus, minus the extern row's
# comment. Its text must vanish from a FRESH run of the same pipeline.
d=$(mkstdlib bare)
dxroot=$sandbox/bare
cat >"$d/demo.velo" <<'EOF'
"""demo module."""

@extern[header="<demo.h>", name="demo_dbl", lib="demo"]
task dbl(x: int) -> int
EOF
out=$sandbox/bare_out
run_doxygen "$dxroot" "$out"
hit=$(contains "$out" "Doubles the given value, a plain C bridge")
check "dropping the comment removes it from the generated doc" "$hit" 0

# 5-8. A protocol: its docstring and its body-less method rows (a multi-line
# one, then a single-line one) reach the doc. Cases 5-6 and 8 fail with the
# filter's protocol arms removed; 7 is a control (the needle is the
# docstring's text, not doxygen boilerplate).
d=$(mkstdlib proto)
dxroot=$sandbox/proto
cat >"$d/demo.velo" <<'EOF2'
"""demo module."""

protocol Shape:
    """A shape that reports its area, any struct with an area method."""
    def area(self) -> int
    def named(self,
              prefix: str) -> str
EOF2
out=$sandbox/proto_out
run_doxygen "$dxroot" "$out"
hit=$(contains "$out" "A shape that reports its area")
check "a protocol's docstring reaches the generated doc" "$hit" 1
hit=$(contains "$out" "named")
[ "$hit" -ge 1 ] && hit=1
check "a protocol's multi-line method row reaches the generated doc" "$hit" 1

d=$(mkstdlib proto_bare)
dxroot=$sandbox/proto_bare
cat >"$d/demo.velo" <<'EOF2'
"""demo module."""

protocol Shape:
    def area(self) -> int
EOF2
out=$sandbox/proto_bare_out
run_doxygen "$dxroot" "$out"
hit=$(contains "$out" "A shape that reports its area")
check "a protocol without the docstring has none in the generated doc" "$hit" 0
# doxygen 1.15 names the page classdemo_1_1Shape-members.html, 1.18 (macOS)
# classdemo_1_1_shape-members.html: match both.
hit=$(ls "$out/html" | grep -ci 'classdemo_1_1_\{0,1\}shape-members\.html')
check "a protocol's single-line method row reaches the generated doc" "$hit" 1

printf '\napi_doc_selftest: %d/%d passed\n' "$((cases - fails))" "$cases"
[ "$fails" -eq 0 ] || exit 1
exit 0
