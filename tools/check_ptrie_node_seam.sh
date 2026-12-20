#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# PTRIE NODE-ACCESS SEAM GATE (docs/shared-collections-runtime.md §7.2 (f)).
# src/velo/lib/ptrie_node.inc owns every read and write of a ptrie node's
# fields and poisons the field names after its last accessor, so a walker in
# ptrie.c that touches a field does not compile. This gate proves the poison
# is live: it compiles ptrie.c as it is (must succeed) and a copy with one
# planted field read appended (must fail, naming the poisoned field).
#
# Usage: check_ptrie_node_seam.sh <repo-root> <c-compiler>
# Exit: 0 the seam holds; 1 the planted read compiled (the poison is gone) or
# the clean file did not compile; 77 the compiler has no `#pragma GCC poison`
# (not GCC/clang).
set -eu

root=$1
cc=$2
lib=$root/src/velo/lib

if ! printf '#if !defined(__GNUC__)\n#error no\n#endif\n' |
    "$cc" -E -x c - >/dev/null 2>&1; then
    echo "check_ptrie_node_seam: $cc is not GCC/clang; skipping" >&2
    exit 77
fi

. "$root/tools/scratch_root.sh"
work=$(mktemp -d "$VELO_SCRATCH/velo_ptrie_seam_XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

compile() {
    "$cc" -std=c11 -fsyntax-only -I"$root/include" -I"$root/src" -I"$lib" \
        "$1" \
        >"$work/log" 2>&1
}

if ! compile "$lib/ptrie.c"; then
    echo "check_ptrie_node_seam: ptrie.c does not compile as it is:" >&2
    cat "$work/log" >&2
    exit 1
fi

# The fields are read off the struct itself, so a field added later is
# probed too: every member line between `typedef struct velo_ptrie_node {`
# and `} velo_ptrie_node_t;` (comments stripped), each of its declarators
# split on `,`, a bit-field width or array bound dropped, the name the last
# identifier left. A member line that yields no name fails the gate rather
# than going unprobed.
fields=$(sed -n '/^typedef struct velo_ptrie_node {/,/^} velo_ptrie_node_t;/p' \
    "$lib/ptrie_node.inc" | sed '1d;$d' | awk '
    {
        sub(/\/\/.*/, "")
        gsub(/\/\*[^*]*\*+([^\/*][^*]*\*+)*\//, "")
        if ($0 ~ /^[[:space:]]*$/) next
        line = $0
        sub(/;[[:space:]]*$/, "", line)
        n = split(line, decl, ",")
        for (i = 1; i <= n; i++) {
            d = decl[i]
            sub(/:.*/, "", d)
            sub(/\[.*/, "", d)
            if (match(d, /[A-Za-z_][A-Za-z0-9_]*[[:space:]]*$/)) {
                name = substr(d, RSTART, RLENGTH)
                sub(/[[:space:]]+$/, "", name)
                print name
            } else {
                print "UNREAD:" $0
            }
        }
    }')
case "$fields" in
'' | *UNREAD:*)
    echo "check_ptrie_node_seam: cannot read every field of" \
        "ptrie_node.inc's velo_ptrie_node_t:" >&2
    printf '%s\n' "$fields" >&2
    exit 1
    ;;
esac

for field in $fields; do
    cp "$lib/ptrie.c" "$work/planted.c"
    printf '%s\n' "" \
        "unsigned long seam_probe(const velo_ptrie_node_t *n);" \
        "unsigned long" \
        "seam_probe(const velo_ptrie_node_t *n)" \
        "{" \
        "    return (unsigned long)(uintptr_t)n->$field;" \
        "}" >>"$work/planted.c"
    if compile "$work/planted.c"; then
        echo "check_ptrie_node_seam: a walker reading node->$field" \
            "compiled: ptrie_node.inc no longer poisons the field names" >&2
        exit 1
    fi
    if ! grep -qi poison "$work/log" || ! grep -q "$field" "$work/log"; then
        echo "check_ptrie_node_seam: the planted read of $field failed for" \
            "a reason other than the poison:" >&2
        cat "$work/log" >&2
        exit 1
    fi
done
exit 0
