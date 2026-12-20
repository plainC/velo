#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/check_docgen_fresh.sh (ctest docgen_fresh_tooling): a new
# gate is a claim until its bug is replanted. A throwaway tree under mktemp
# with one fake generator; the real manifest and pages are never touched.
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-docgen-st.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM
mkdir -p "$tmp/tools/docgen" "$tmp/docs"
printf 'docs/x.md tools/docgen/x.sh\n' >"$tmp/tools/docgen/manifest.txt"
printf '#!/bin/sh\necho "page for $1 v1"\n' >"$tmp/tools/docgen/x.sh"
fail=0
expect() { # <name> <want-rc> <cmd...>
    name=$1 want=$2
    shift 2
    "$@" >/dev/null 2>&1
    got=$?
    if [ "$got" -ne "$want" ]; then
        echo "FAIL $name: exit $got, want $want" >&2
        fail=1
    fi
}
printf 'page for %s v1\n' "$tmp" >"$tmp/docs/x.md"
expect fresh 0 sh "$here/check_docgen_fresh.sh" "$tmp"
printf 'stale\n' >"$tmp/docs/x.md"
expect stale 1 sh "$here/check_docgen_fresh.sh" "$tmp"
expect fix 0 sh "$here/check_docgen_fresh.sh" --fix "$tmp"
expect fixed 0 sh "$here/check_docgen_fresh.sh" "$tmp"
printf '#!/bin/sh\nexit 3\n' >"$tmp/tools/docgen/x.sh"
expect generator_fails 2 sh "$here/check_docgen_fresh.sh" "$tmp"
# A TREE row (`<dir>/ <generator>`): the generator writes into $2 and the
# whole directory is compared; a file only one side has is stale; --fix removes
# it; without --velo the row is SKIPPED loudly (exit 77).
mkdir -p "$tmp/tree/tools/docgen" "$tmp/tree/docs/t"
printf 'docs/t/ tools/docgen/t.sh\n' >"$tmp/tree/tools/docgen/manifest.txt"
cat >"$tmp/tree/tools/docgen/t.sh" <<'EOF'
#!/bin/sh
echo "$VELO_BIN" >"$2/a.md"
echo b >"$2/b.md"
EOF
printf 'fake-velo\n' >"$tmp/tree/docs/t/a.md"
printf 'b\n' >"$tmp/tree/docs/t/b.md"
expect tree_fresh 0 sh "$here/check_docgen_fresh.sh" --velo fake-velo "$tmp/tree"
expect tree_without_velo_skips 77 sh "$here/check_docgen_fresh.sh" "$tmp/tree"
out=$(sh "$here/check_docgen_fresh.sh" "$tmp/tree" 2>&1 >/dev/null)
case $out in *SKIPPED*"NOT CHECKED"*) ;; *) echo "FAIL tree_skip_is_loud: $out" >&2; fail=1 ;; esac
printf 'x\n' >"$tmp/tree/docs/t/b.md"
expect tree_stale_content 1 sh "$here/check_docgen_fresh.sh" --velo fake-velo "$tmp/tree"
printf 'b\n' >"$tmp/tree/docs/t/b.md"
printf 'extra\n' >"$tmp/tree/docs/t/extra.md"
expect tree_extra_file 1 sh "$here/check_docgen_fresh.sh" --velo fake-velo "$tmp/tree"
expect tree_fix_removes_extra 0 sh "$here/check_docgen_fresh.sh" --fix --velo fake-velo "$tmp/tree"
[ ! -e "$tmp/tree/docs/t/extra.md" ] || { echo "FAIL tree_fix_left_the_extra_file" >&2; fail=1; }
rm "$tmp/tree/docs/t/b.md"
expect tree_missing_file 1 sh "$here/check_docgen_fresh.sh" --velo fake-velo "$tmp/tree"
expect tree_fixed 0 sh "$here/check_docgen_fresh.sh" --fix --velo fake-velo "$tmp/tree"
expect tree_fresh_again 0 sh "$here/check_docgen_fresh.sh" --velo fake-velo "$tmp/tree"
# A tree row outside docs/<dir>/ is refused (it would let --fix delete there).
mkdir -p "$tmp/bad/tools/docgen"
printf 'docs/ tools/docgen/t.sh\n' >"$tmp/bad/tools/docgen/manifest.txt"
expect tree_row_outside_docs_dir_refused 2 sh "$here/check_docgen_fresh.sh" --fix --velo fake-velo "$tmp/bad"
[ "$fail" -eq 0 ] && echo "check_docgen_fresh_selftest: ok"
exit $fail
