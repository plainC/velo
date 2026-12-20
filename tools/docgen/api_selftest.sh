#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of the generated API reference (ctest docgen_api_tooling): the
# stdlib page generator against a fake `velo` that answers --outline with
# canned JSON, so no build is needed. It pins the cross-check with the
# api_documented gate: a public declaration with no documentation fails the
# generator (naming it), a body-less row's `#` comment (decorators skipped)
# becomes its page text, a bodied docstring is dedented, and a comma-grouped
# enum line (`A, B, C`) is listed once. Then the real tree: docs/api/stdlib
# has exactly one page per stdlib module.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-api-st.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM
fail=0
bad() { echo "FAIL $1" >&2; fail=1; }

mkdir -p "$tmp/stdlib" "$tmp/out"
cat >"$tmp/stdlib/m.velo" <<'EOF'
"""m module."""

# Doubles x,
# in place of a real binding.
@native[module="m", name="dbl"]
task dbl(x: int) -> int

task triple(x: int) -> int:
    """Triples x.

    Second paragraph."""
    return x * 3

@native[module="m", name="bare"]
task bare(x: int) -> int
EOF
cat >"$tmp/velo" <<'EOF'
#!/bin/sh
cat <<'JSON'
{"module":"m","errors":[],"doc":"m module.","decls":[
{"kind":"task","name":"dbl","owner":null,"line":6,"signature":"task dbl(x: int) -> int","decorators":"@native","doc":null},
{"kind":"task","name":"triple","owner":null,"line":9,"signature":"task triple(x: int) -> int","decorators":"","doc":"Triples x.\n\n    Second paragraph."},
{"kind":"task","name":"bare","owner":null,"line":14,"signature":"task bare(x: int) -> int","decorators":"@native","doc":null}]}
JSON
EOF
chmod +x "$tmp/velo"
gen() { python3 -I "$here/api_stdlib.py" --velo "$tmp/velo" --stdlib "$tmp/stdlib" --out "$tmp/out" --index "$tmp/index.json"; }

out=$(gen 2>&1)
rc=$?
[ "$rc" -ne 0 ] || bad "an undocumented public declaration did not fail the generator"
case $out in *"m:14: public task \`bare\`"*) ;; *) bad "the failure does not name the declaration: $out" ;; esac

# Document it: the same corpus now passes and the pages carry the text.
cat >"$tmp/stdlib/m.velo" <<'EOF'
"""m module."""

# Doubles x,
# in place of a real binding.
@native[module="m", name="dbl"]
task dbl(x: int) -> int

task triple(x: int) -> int:
    """Triples x.

    Second paragraph."""
    return x * 3

# Bare.
@native[module="m", name="bare"]
task bare(x: int) -> int
EOF
sed 's|"line":14|"line":15|' "$tmp/velo" >"$tmp/velo.new" && mv "$tmp/velo.new" "$tmp/velo"
chmod +x "$tmp/velo"
gen >/dev/null 2>&1 || bad "a documented corpus failed: $(gen 2>&1)"
page=$tmp/out/m.md
grep -q '^Doubles x,$' "$page" && grep -q '^in place of a real binding\.$' "$page" ||
    bad "the body-less row's comment block is not its page text"
grep -q '^Second paragraph\.$' "$page" || bad "a docstring was not dedented"
grep -q '^Bare\.$' "$page" || bad "the newly added comment is missing"

# A comma-grouped enum line is one outline entry per member, each carrying
# the whole line: the page lists the line once, the other members as usual.
cat >"$tmp/stdlib/m.velo" <<'EOF'
"""m module."""

enum Side:
    """Sides."""
    NONE = 0
    TOP, RIGHT, LEFT
    ALL = 7
EOF
cat >"$tmp/velo" <<'EOF'
#!/bin/sh
cat <<'JSON'
{"module":"m","errors":[],"doc":"m module.","decls":[
{"kind":"enum","name":"Side","owner":null,"line":3,"signature":"enum Side","decorators":"","doc":"Sides."},
{"kind":"member","name":"NONE","owner":"Side","line":5,"signature":"NONE = 0","decorators":"","doc":null},
{"kind":"member","name":"LEFT","owner":"Side","line":6,"signature":"TOP, RIGHT, LEFT","decorators":"","doc":null},
{"kind":"member","name":"RIGHT","owner":"Side","line":6,"signature":"TOP, RIGHT, LEFT","decorators":"","doc":null},
{"kind":"member","name":"TOP","owner":"Side","line":6,"signature":"TOP, RIGHT, LEFT","decorators":"","doc":null},
{"kind":"member","name":"ALL","owner":"Side","line":7,"signature":"ALL = 7","decorators":"","doc":null}]}
JSON
EOF
chmod +x "$tmp/velo"
gen >/dev/null 2>&1 || bad "the enum corpus failed: $(gen 2>&1)"
members=$(grep '^- `' "$page" | tr '\n' '|')
[ "$members" = '- `NONE = 0`|- `TOP, RIGHT, LEFT`|- `ALL = 7`|' ] ||
    bad "a comma-grouped enum line is not listed once, in place: $members"

# The real tree: one page per public stdlib module (a `_name` module or
# package is internal and has none), no more.
want=$(cd "$root/src/velo/lang/stdlib" && find . -name '*.velo' |
    sed 's|^\./||; s|\.velo$||; s|/|.|g' | grep -v -e '^_' -e '\._' | sort)
have=$(cd "$root/docs/api/stdlib" 2>/dev/null && ls | sed 's|\.md$||' | sort)
[ "$want" = "$have" ] || bad "docs/api/stdlib is not one page per stdlib module"

[ "$fail" -eq 0 ] && echo "docgen_api_selftest: ok"
exit $fail
