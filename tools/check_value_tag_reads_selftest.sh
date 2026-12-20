#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_value_tag_reads.sh. Registered as the ctest case
# `value_tag_reads_tooling`. Since gitea #72 S5 the gate guards the CELL's
# tag (velo_lang_cell_t.tag through VELO_LANG_CELL_TAG_READ): the bare value
# view has no tag left to read, so every fixture below speaks cells; the
# cases are S0's, one for one.
#
# WHY THIS EXISTS: check_value_tag_reads.sh's whole job is to prove a claim
# by absence -- "no bare cell tag read exists outside
# VELO_LANG_CELL_TAG_READ()" -- and a gate that has never been watched to
# FAIL is a claim, not a gate (the same lesson tools/cases_gate_selftest.sh
# and tools/scratch_selftest.sh already encode for their own gates). This
# file plants the exact defect the gate exists to catch (a stray bare `.tag`
# read) into a THROWAWAY fixture and asserts the gate goes red, then asserts
# the clean tree stays green -- and separately pins the heuristics that make
# the gate's file-scoped, dot-form-only, occurrence-masked design SAFE rather
# than merely convenient: a WRITE (`.tag = ...`) must never be flagged (a
# cell constructor writes its tag) EVEN WHEN a read sits on the SAME LINE (an
# independent review found the first cut of this gate masked writes
# per-LINE, which silently hid a read that shared a line with a write); an
# unrelated struct's `->tag` must never be flagged either -- a false
# positive there would be indistinguishable from a real finding and would
# train the next reader to ignore the gate.
#
# Every case runs against a THROWAWAY fixture under mktemp, never the real
# tree, so this suite can never disturb src/velo/lang itself.
set -u

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_value_tag_reads.sh
# A fixture is not the tree: its sanctioned-read count is its own, so every
# fixture run turns the count pin off; the count cases below set it.
VELO_VALUE_TAG_READS_EXPECTED=any
export VELO_VALUE_TAG_READS_EXPECTED
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_value_tag_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

check() {
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

# A minimal fixture the gate accepts: every file the gate's `files` list
# names must exist (it exits 2 loudly if one is missing, on purpose — see
# case "missing file fails loudly" below), each seeded with an innocuous
# accessor-routed read so a fresh fixture starts CLEAN. Kept in sync BY HAND
# with check_value_tag_reads.sh's own `files` list — if that list grows
# again (as it already has once, adding src/velo/main.c and
# bench/bench_lang_eval.c after an independent review found both missing),
# this list must grow with it or case 7 below stops proving anything.
scanned_files="include/velo/lang/value.h src/velo/lang/list.c src/velo/lang/slot.c src/velo/lang/struct.c src/velo/lang/ast_roundtrip.c src/velo/lang/vm.c src/velo/lang/native.c src/velo/lang/native_modules.inc src/velo/lang/native_io.c src/velo/lang/native_list.c src/velo/lang/native_setops.c src/velo/lang/native_debug.c src/velo/lang/string.c src/velo/lang/array.c src/velo/lang/dict.c src/velo/lang/set.c src/velo/lang/astvalue.c src/velo/lang/astvalue_internal.h src/velo/lang/astvalue_reflect.c src/velo/lang/astvalue_reify.c src/velo/lang/exportvalue.c src/velo/main.c src/velo/main_lang.c src/velo/main_test.c src/velo/main_emit.c bench/bench_lang_eval.c src/velo/lang/vm_kinds.c src/velo/lang/vm_kinds_lane.c src/velo/lang/bytecode_dump.c src/velo/lang/extern_ffi.c src/velo/lang/typecheck_macro.c src/velo/lang/typecheck_macro_internal.h src/velo/lang/typecheck_macro_item.c src/velo/lang/typecheck_macro_procedural.c src/velo/apps/debug_dap.c src/velo/apps/debug_shell.c include/velo/lang/array.h include/velo/lang/astvalue.h include/velo/lang/dict.h include/velo/lang/exportvalue.h include/velo/lang/list.h include/velo/lang/native.h include/velo/lang/slot.h include/velo/lang/struct.h include/velo/lang/vm.h"
# vm.c's dispatch-switch fragments (gitea #410 S2) -- the gate lists each.
for frag in async call chan control gen io keyed list scalar shared str struct \
    tensor; do
    scanned_files="$scanned_files src/velo/lang/vm_ops_$frag.inc"
done
# vm.c's file-scope fragments -- likewise listed one by one.
for frag in child_fault cow debug eq frame gen macro par render run scope subvm task; do
    scanned_files="$scanned_files src/velo/lang/vm_$frag.inc"
done

mkroot() {
    root=$sandbox/$1
    rm -rf "$root"
    for rel in $scanned_files; do
        mkdir -p "$root/$(dirname "$rel")"
        printf '%s\n' \
            'static bool ok(velo_lang_cell_t v) {' \
            '    return VELO_LANG_CELL_TAG_READ(v) == VELO_LANG_INT;' \
            '}' \
            >"$root/$rel"
    done
    echo "$root"
}

# 1. A clean fixture passes.
root=$(mkroot clean)
sh "$gate" "$root" >/dev/null 2>&1
check "clean fixture passes" "$?" 0

# 2. THE TEETH: plant a stray bare `.tag` read (the exact defect class this
#    gate exists to catch) and watch it go red, naming the file and line.
root=$(mkroot planted)
printf '%s\n' \
    'static bool bad(velo_lang_cell_t v) {' \
    '    return v.tag == VELO_LANG_INT;' \
    '}' \
    >"$root/src/velo/lang/vm.c"
out=$(sh "$gate" "$root" 2>&1)
rc=$?
case $out in
*"vm.c:2:"*"v.tag == VELO_LANG_INT"*) msg_ok=0 ;;
*) msg_ok=1 ;;
esac
check "planted bare read fails" "$rc" 1
check "planted bare read is named (file:line)" "$msg_ok" 0

# 3. A DIFFERENT scanned file (native.c) with the same planted defect is also
#    caught -- the gate is not accidentally special-cased to vm.c.
root=$(mkroot planted_native)
printf '%s\n' \
    'static bool bad(velo_lang_cell_t v) {' \
    '    return v.tag != VELO_LANG_STRING;' \
    '}' \
    >"$root/src/velo/lang/native.c"
sh "$gate" "$root" >/dev/null 2>&1
check "planted bare read in native.c fails" "$?" 1

# 4. A WRITE is never flagged (a cell constructor writes its tag).
#    Both a plain assignment and a compound-literal designated init.
root=$(mkroot writes)
printf '%s\n' \
    'static velo_lang_cell_t mk(void) {' \
    '    velo_lang_cell_t v;' \
    '    v.tag = VELO_LANG_INT;' \
    '    return (velo_lang_cell_t){.tag = VELO_LANG_NONE, .as = {.i = 0}};' \
    '}' \
    >"$root/src/velo/lang/dict.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a write (.tag = ...) is not flagged" "$?" 0

# 5. A comment MENTIONING `.tag` is never flagged.
root=$(mkroot comment)
printf '%s\n' \
    '/* this reads no v.tag, deliberately. */' \
    'static void noop(void) {}' \
    >"$root/src/velo/lang/string.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a comment mentioning .tag is not flagged" "$?" 0

# 6. THE DOT-ONLY DESIGN'S OWN TEETH: an UNRELATED struct's `->tag`, read
#    via pointer, must NOT be flagged. If this regresses (someone "fixes" the gate
#    to also scan arrow form without the per-file exemption this design
#    relies on) astvalue.c's real, permanent AST-kind reads would turn the
#    gate red on the CLEAN tree — the worst kind of false positive.
root=$(mkroot arrow_ast)
printf '%s\n' \
    'static bool is_call(const struct mirror *item) {' \
    '    return item->tag == MIRROR_CALL;' \
    '}' \
    >"$root/src/velo/lang/astvalue.c"
sh "$gate" "$root" >/dev/null 2>&1
check "an unrelated struct's ->tag is not flagged" "$?" 0

# 7. A MISSING scanned file fails LOUDLY (exit 2), not silently — the same
#    "a suite that cannot fail" trap check_cases_registered.sh's own header
#    warns about. A moved/renamed source must not make this gate vacuously
#    green.
root=$(mkroot missing)
rm -f "$root/src/velo/lang/array.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a missing scanned file fails loudly" "$?" 2

# 8. THE TWO FILES ADDED AFTER REVIEW (src/velo/main.c,
#    bench/bench_lang_eval.c) are ACTUALLY scanned, not just present in the
#    fixture — a planted defect in each must be caught exactly like the
#    original six.
root=$(mkroot planted_main)
printf '%s\n' \
    'static void bad(velo_lang_cell_t v) {' \
    '    velo_lang_value_kind_t vk = v.tag;' \
    '    (void)vk;' \
    '}' \
    >"$root/src/velo/main.c"
sh "$gate" "$root" >/dev/null 2>&1
check "planted bare read in main.c fails" "$?" 1

root=$(mkroot planted_bench)
printf '%s\n' \
    'static void bad(velo_lang_cell_t out) {' \
    '    int64_t i = out.tag == VELO_LANG_INT ? out.as.i : 0;' \
    '    (void)i;' \
    '}' \
    >"$root/bench/bench_lang_eval.c"
sh "$gate" "$root" >/dev/null 2>&1
check "planted bare read in bench_lang_eval.c fails" "$?" 1

# 9. THE OCCURRENCE-MASKED WRITE FIX'S OWN TEETH: a line that WRITES and
#    READS the tag in the same statement must still be caught — the exact
#    regression an independent review found in the first cut of this gate
#    (a per-LINE write mask hid the read). Two shapes: a plain
#    assignment-then-read, and a compound-literal designated init whose
#    VALUE expression is itself a read.
root=$(mkroot same_line_assign)
printf '%s\n' \
    'static void bad(velo_lang_cell_t *probe, velo_lang_cell_t key) {' \
    '    probe->tag = key.tag;' \
    '}' \
    >"$root/src/velo/lang/dict.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a same-line write-then-read (assignment) is still caught" "$?" 1

root=$(mkroot same_line_literal)
printf '%s\n' \
    'static velo_lang_cell_t bad(velo_lang_cell_t v) {' \
    '    return (velo_lang_cell_t){.tag = v.tag, .as = v.as};' \
    '}' \
    >"$root/src/velo/lang/string.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a same-line write-then-read (compound literal) is still caught" "$?" 1

# 10. vm.c's dispatch-switch FRAGMENTS (gitea #410 S2) are scanned: the
#     arms moved out of vm.c must not move out of the gate with them. A
#     planted read in one is caught, and a fragment on disk that the gate's
#     list does not name fails loudly (exit 2) rather than going unscanned.
root=$(mkroot planted_fragment)
printf '%s\n' \
    '            if (key.tag == VELO_LANG_STRUCT) {' \
    '            }' \
    >"$root/src/velo/lang/vm_ops_keyed.inc"
sh "$gate" "$root" >/dev/null 2>&1
check "planted bare read in a vm_ops fragment fails" "$?" 1

root=$(mkroot unlisted_fragment)
printf '%s\n' '            VM_NEXT;' >"$root/src/velo/lang/vm_ops_zz.inc"
sh "$gate" "$root" >/dev/null 2>&1
check "an unlisted vm_ops fragment fails loudly" "$?" 2

# 11. set.c (added by gitea #412 S1, when every VM set took the shared keyed
#     body) is ACTUALLY scanned, like dict.c beside it.
root=$(mkroot planted_set)
printf '%s\n' \
    'static bool bad(velo_lang_cell_t elem) {' \
    '    return elem.tag == VELO_LANG_STRUCT;' \
    '}' \
    >"$root/src/velo/lang/set.c"
sh "$gate" "$root" >/dev/null 2>&1
check "planted bare read in set.c fails" "$?" 1

# gitea #72 S3a (DEC-72-R5): the five files the list gained. A bare read in
# each is caught; value.h's ONE definitional line is not, and nothing else in
# the header is excused by it.
for rel in src/velo/lang/list.c src/velo/lang/slot.c src/velo/lang/struct.c \
    src/velo/lang/ast_roundtrip.c; do
    root=$(mkroot "planted_$(basename "$rel" .c)")
    printf '%s\n' \
        'static bool bad(velo_lang_cell_t v) {' \
        '    return v.tag == VELO_LANG_INT;' \
        '}' \
        >"$root/$rel"
    sh "$gate" "$root" >/dev/null 2>&1
    # Saved first: bash expands the $(basename) below before "$?".
    rc=$?
    check "planted bare read in $(basename "$rel") fails" "$rc" 1
done

root=$(mkroot value_h_definition)
printf '%s\n' \
    'static inline velo_lang_value_kind_t' \
    'velo_lang_cell_tag_read(velo_lang_cell_t c)' \
    '{' \
    '    return c.tag;' \
    '}' \
    '#define VELO_LANG_CELL_TAG_READ(v) velo_lang_cell_tag_read(v)' \
    >"$root/include/velo/lang/value.h"
sh "$gate" "$root" >/dev/null 2>&1
check "value.h's definitional accessor line is not flagged" "$?" 0

root=$(mkroot value_h_planted)
printf '%s\n' \
    'static inline velo_lang_value_kind_t' \
    'velo_lang_cell_tag_read(velo_lang_cell_t c)' \
    '{' \
    '    return c.tag;' \
    '}' \
    'static inline bool bad(velo_lang_cell_t v) {' \
    '    return v.tag == VELO_LANG_BOOL;' \
    '}' \
    >"$root/include/velo/lang/value.h"
sh "$gate" "$root" >/dev/null 2>&1
check "a second bare read in value.h is still caught" "$?" 1

# THE COUNT PIN: the clean fixture holds one sanctioned read per scanned file.
root=$(mkroot count)
nfiles=$(printf '%s\n' $scanned_files | wc -l | tr -d ' ')
VELO_VALUE_TAG_READS_EXPECTED=$nfiles sh "$gate" "$root" >/dev/null 2>&1
check "the count pin passes at the fixture's own count" "$?" 0
VELO_VALUE_TAG_READS_EXPECTED=$((nfiles + 1)) sh "$gate" "$root" \
    >/dev/null 2>&1
check "a count below the pin fails (a retired read not recorded)" "$?" 3
printf '%s\n' \
    'static bool more(velo_lang_cell_t v) {' \
    '    return VELO_LANG_CELL_TAG_READ(v) == VELO_LANG_FLOAT;' \
    '}' \
    >>"$root/src/velo/lang/vm.c"
VELO_VALUE_TAG_READS_EXPECTED=$nfiles sh "$gate" "$root" >/dev/null 2>&1
check "a count above the pin fails (a new read not recorded)" "$?" 3

# 11b. A file that names the cell API but is not on the list fails loudly
#      (exit 2): the list cannot drift (gitea #72 S5 review).
root=$(mkroot unlisted_cell_user)
mkdir -p "$root/src/velo/lang"
printf '%s\n' 'static velo_lang_cell_t c;' >"$root/src/velo/lang/zz_new.c"
sh "$gate" "$root" >/dev/null 2>&1
check "an unlisted file using the cell API fails loudly" "$?" 2

# 11c. gitea #641: bytecode_dump.c (it prints constants and holds cells' kind
#      column) is ACTUALLY scanned, and a line that STARTS with a pointer
#      dereference is code, not a comment: `*out = v.tag;` must be caught
#      (the old filter skipped every line beginning `*`), while a block
#      comment's continuation line mentioning `.tag` still is not flagged.
root=$(mkroot planted_dump)
printf '%s\n' \
    'static void bad(velo_lang_cell_t v, int *out) {' \
    '    *out = v.tag;' \
    '}' \
    >"$root/src/velo/lang/bytecode_dump.c"
out=$(sh "$gate" "$root" 2>&1)
rc=$?
case $out in
*"bytecode_dump.c:2:"*"*out = v.tag"*) msg_ok=0 ;;
*) msg_ok=1 ;;
esac
check "a deref-led bare read in bytecode_dump.c fails" "$rc" 1
check "the deref-led bare read is named (file:line)" "$msg_ok" 0

root=$(mkroot comment_continuation)
printf '%s\n' \
    '/*' \
    ' * the v.tag of a cell is read through the accessor,' \
    ' *' \
    ' */' \
    'static void noop(void) {}' \
    >"$root/src/velo/lang/bytecode_dump.c"
sh "$gate" "$root" >/dev/null 2>&1
check "a comment continuation mentioning .tag is not flagged" "$?" 0

# 12. THE REAL TREE stays green. Not a fixture case — confirms this gate
#     actually passes against the repo it ships in, so cases 1-11 above are
#     not accidentally exercising a gate that would fail for real.
realroot=$(cd "$self/.." && pwd)
env -u VELO_VALUE_TAG_READS_EXPECTED sh "$gate" "$realroot" >/dev/null 2>&1
check "the real tree passes (count pin on)" "$?" 0

echo ""
echo "$cases case(s), $fails failure(s)"
[ "$fails" -eq 0 ]
