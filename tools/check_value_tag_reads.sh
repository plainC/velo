#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# CELL-tag gate (gitea #72: slice S0 built it for the uniform value's tag,
# slice S5 NARROWED it to the cell; docs/vm-debox-design.md DEC-72-6, §R8).
#
# WHAT IS LEFT TO GUARD. Since S5 the VM's bare value view
# (velo_lang_value_t) has NO tag at all: it is the 8-byte payload, and the
# compiler itself proves no reader of a uniform tag exists (the field is
# gone; value.h asserts the 8-byte size). The one tagged type is the CELL
# (velo_lang_cell_t, {tag, as}): a value whose static kind is a cell kind (a
# sum, a protocol, an error union, ANY), whose tag is real data. Every READ of
# a cell's tag goes through VELO_LANG_CELL_TAG_READ() (include/velo/lang/
# value.h), so this gate (1) FAILS on a BARE `.tag` read in the scanned files
# and (2) PINS the number of sanctioned reads, so a slice that adds or
# retires one says so in the same commit.
#
# THE SCOPE IS A FIXED FILE LIST, DOT FORM ONLY (`.tag`, never `->tag`): the
# VM/runtime sources that hold cells. `.tag` is also the field name of
# unrelated structs elsewhere (an `@export` sum mirror's `m.tag`, codegen's
# emitted `velo__tag`), so a tree-wide grep cannot tell them apart; in every
# listed file a genuine cell read is dot form and nothing else spells `.tag`
# (verified by hand at S5). A line is a COMMENT line (skipped) only when it
# starts `/*`, or `*` followed by a space or the line end (a block comment's
# continuation) -- the count pin's own filter; a line starting with a pointer
# dereference (`*out = v.tag;`) is code and IS scanned (gitea #641).
# WHAT THIS DOES NOT CATCH: a new file holding
# cells that is not on the list (add it -- a deliberate, visible edit); a
# `->tag` read through a cell pointer (prefer a by-value cell, as the tree
# does); a `/* ... */` trailing comment mentioning `.tag` on a code line
# (none exist; rephrase if one appears). A WRITE (`.tag =`, a designated
# `{.tag = ...}`) is never flagged; a write and a read on one line are masked
# per OCCURRENCE, so the read is still caught.
#
# Usage: check_value_tag_reads.sh <repo-root>
# Exit: 0 clean; 1 a bare cell-tag read; 2 a missing/unlisted file; 3 the
# sanctioned read count differs from the pin (expected_reads below).
set -eu

root=$1

# The fixed set of VM/runtime sources that hold cells (the list S0 built for
# the uniform value, amended by gitea #72 S3a, DEC-72-R5, and widened by S5
# to every file that names the cell API -- enforced just below).
# value.h owns the type AND defines VELO_LANG_CELL_TAG_READ: its accessor's
# one `return c.tag;` is definitional, and it alone is excluded below (the
# DEFINITION exclusion), by file AND exact line.
files="
include/velo/lang/value.h
src/velo/lang/list.c
src/velo/lang/slot.c
src/velo/lang/struct.c
src/velo/lang/ast_roundtrip.c
src/velo/lang/vm.c
src/velo/lang/vm_child_fault.inc
src/velo/lang/vm_cow.inc
src/velo/lang/vm_debug.inc
src/velo/lang/vm_eq.inc
src/velo/lang/vm_frame.inc
src/velo/lang/vm_gen.inc
src/velo/lang/vm_macro.inc
src/velo/lang/vm_render.inc
src/velo/lang/vm_par.inc
src/velo/lang/vm_scope.inc
src/velo/lang/vm_subvm.inc
src/velo/lang/vm_task.inc
src/velo/lang/vm_run.inc
src/velo/lang/native.c
src/velo/lang/native_modules.inc
src/velo/lang/native_io.c
src/velo/lang/native_list.c
src/velo/lang/native_setops.c
src/velo/lang/native_debug.c
src/velo/lang/string.c
src/velo/lang/array.c
src/velo/lang/dict.c
src/velo/lang/set.c
src/velo/lang/astvalue.c
src/velo/lang/astvalue_internal.h
src/velo/lang/astvalue_reflect.c
src/velo/lang/astvalue_reify.c
src/velo/lang/exportvalue.c
src/velo/main.c
src/velo/main_lang.c
src/velo/main_test.c
src/velo/main_emit.c
bench/bench_lang_eval.c
src/velo/lang/vm_ops_async.inc
src/velo/lang/vm_ops_call.inc
src/velo/lang/vm_ops_chan.inc
src/velo/lang/vm_ops_control.inc
src/velo/lang/vm_ops_gen.inc
src/velo/lang/vm_ops_io.inc
src/velo/lang/vm_ops_keyed.inc
src/velo/lang/vm_ops_list.inc
src/velo/lang/vm_ops_scalar.inc
src/velo/lang/vm_ops_shared.inc
src/velo/lang/vm_ops_str.inc
src/velo/lang/vm_ops_struct.inc
src/velo/lang/vm_ops_tensor.inc
src/velo/lang/vm_kinds.c
src/velo/lang/vm_kinds_lane.c
src/velo/lang/bytecode_dump.c
src/velo/lang/extern_ffi.c
src/velo/lang/typecheck_macro.c
src/velo/lang/typecheck_macro_internal.h
src/velo/lang/typecheck_macro_item.c
src/velo/lang/typecheck_macro_procedural.c
src/velo/apps/debug_dap.c
src/velo/apps/debug_shell.c
include/velo/lang/array.h
include/velo/lang/astvalue.h
include/velo/lang/dict.h
include/velo/lang/exportvalue.h
include/velo/lang/list.h
include/velo/lang/native.h
include/velo/lang/slot.h
include/velo/lang/struct.h
include/velo/lang/vm.h
"

# vm.c's dispatch-switch bodies and its file-scope helpers live in textual
# fragments next to it (src/velo/lang/vm_*.inc): they ARE vm.c code, so each is
# listed above, and a fragment that exists on disk but is NOT listed fails
# loudly (exit 2) -- otherwise the next fragment, or a renamed one, would move
# its arms out of this gate's sight with no failure anywhere.
for f in "$root"/src/velo/lang/vm_*.inc; do
    [ -f "$f" ] || continue
    rel=${f#"$root"/}
    case "
$files" in
    *"
$rel
"*) ;;
    *)
        echo "check_value_tag_reads: $rel is a vm.c fragment this gate" \
            "does not scan -- add it to the files list" >&2
        exit 2
        ;;
    esac
done

# THE LIST CANNOT DRIFT (gitea #72 S5 review): every file under src/,
# include/ or bench/ that names the cell API (velo_lang_cell...) holds cells,
# so it must be listed above -- an unlisted one fails loudly (exit 2), the
# fragment rule's twin, rather than letting a bare `.tag` read there go
# unseen.
for f in $(grep -rlE 'velo_lang_cell' "$root/src" "$root/include" \
    "$root/bench" 2>/dev/null); do
    rel=${f#"$root"/}
    case "
$files" in
    *"
$rel
"*) ;;
    *)
        echo "check_value_tag_reads: $rel uses the cell API but this gate" \
            "does not scan it -- add it to the files list" >&2
        exit 2
        ;;
    esac
done

hits=$(mktemp)
trap 'rm -f "$hits"' EXIT INT TERM
: >"$hits"

for rel in $files; do
    f="$root/$rel"
    [ -f "$f" ] || {
        echo "check_value_tag_reads: missing expected source: $rel" >&2
        exit 2
    }

    # A READ is `.tag` NOT immediately followed by a single `=` (that shape
    # is a WRITE -- a plain assignment or a compound-literal designated init
    # `{.tag = ...}`). The write shape is masked PER OCCURRENCE, not per
    # LINE: a line that both writes and reads the tag must not let the write
    # hide the read. A `//` trailing comment is stripped first; a `/*...*/`
    # line is instead dropped by the line-start check below.
    numbers=$(sed -E 's@//.*$@@
        s@\.tag([[:space:]]*=)([^=]|$)@.TAGWRITE\1\2@g' "$f" |
        grep -nE '\.tag\b' |
        grep -vE '^[0-9]+:[[:space:]]*(\*[[:space:]]|\*$|/\*)' |
        cut -d: -f1) || true
    if [ "$rel" = include/velo/lang/value.h ]; then
        # The DEFINITION exclusion (see the files list): the accessor's own
        # body, exactly one line, matched exactly.
        def=$(grep -nxE '    return c\.tag;' "$f" | cut -d: -f1 | head -n 1)
        numbers=$(printf '%s\n' $numbers | grep -vx "${def:-x}") || true
    fi
    for ln in $numbers; do
        sed -n "${ln}p" "$f" | sed "s|^|$rel:$ln:|" >>"$hits"
    done
done

n=$(wc -l <"$hits" | tr -d ' ')
if [ "$n" -gt 0 ]; then
    echo "check_value_tag_reads: BARE cell tag read(s) found outside" \
        "VELO_LANG_CELL_TAG_READ() (DEC-72-6, gitea #72 S0/S5):" >&2
    sed 's|^|  |' "$hits" >&2
    echo "" >&2
    echo "Route the read through VELO_LANG_CELL_TAG_READ(c) (declared in" \
        "include/velo/lang/value.h) instead of reading .tag directly. If" \
        "this is NOT actually a velo_lang_cell_t, add a narrow, commented" \
        "exclusion instead of routing it. See docs/vm-debox-design.md" \
        "(DEC-72-6, §R8) for why the sanctioned set must stay closed." >&2
    exit 1
fi

# THE COUNT PIN (gitea #72 S3a, docs/vm-debox-design.md §R5: "each slice
# reports the §R1 count and its expected delta as a pin"). The number of
# sanctioned reads -- every VELO_LANG_CELL_TAG_READ( call in the scanned
# files, minus comment lines and the #define -- must EQUAL expected_reads. A
# slice that retires reads lowers it in the same commit; a slice that ADDS one
# must raise it, visibly, with a reason. History of the number (the uniform
# value's VELO_LANG_VALUE_TAG_READ until S5): 113 before S3a, 74 after it, 51
# after S3b, 45 after S3c, 41 after S3d (§R1), 46 after S4c (the Debug lane's
# five oracle reads), 45 after S4d (the lane's oracle became the per-push
# stamp; four reads arrived: vm_push_tagged, vm_render_run's `self` kind,
# NARROW's bool payload arm, NARROW's Debug-only payload check). S5 (§R8)
# dropped the uniform tag: every surviving read is a CELL's -- 44 (the macro
# bridge's 32, now cell reads under DEC-72-R3 (b); the codec's NARROW pair arm
# and its Debug store check; the list / struct / dict Debug store checks;
# string.c's conversion of a cell operand; vm.c's vm_push_tagged, the
# error-union / struct-shaped test, the cell deep copy, vm_render_run's
# `self`, the debugger's cell row; NARROW's Debug payload check) -- and 45
# after the S5 soundness review (+1: vm_push_cell_as's Debug-only strict
# admissibility check, the bare push's check master had), and 44
# after the gitea #742 census (-1: vm_render_run's `self` is a bare value of
# the caller's static kind, the measured-dead cell-tag fallback is gone;
# docs/vm-debox-design.md §R9), and 14 after gitea #635 (-30: the macro
# bridge's `ast` layouts are typed, so astvalue.c / exportvalue.c /
# ast_roundtrip.c read every field and element by its static kind; two bridge
# reads remain, each a genuine cell's -- a macro result's error-union
# discriminant (astvalue_reify.c velo_astvalue_macro_error_msg) and exportvalue.c's
# cell-kinded slot (a sum's variant, a checker-less ANY); §R10), and 13
# after gitea #753 (-1: vm.c's vm_push_tagged; a cell element read at a bare
# site is narrowed to the SITE's static kind, which every vm_push_elem
# caller now passes; §R12), and 15 with `T | None` (+2: vm_ops_struct.inc's
# EQ_OPT reads each optional cell's presence, which IS the tag: NONE =
# absent; docs/optional-design.md DEC-OPT-4), and 16 with pointer payloads
# (+1: STR_OPT's presence test, the same tag), and 19 with the list natives'
# cell comparators (native_list.c: sort order and element equality over a
# cell-stamped list), and 20 with an `int | None` timeout (+1: vm_ops_io.inc's
# TIMEOUT_OPT presence test, the same tag). The self-test's fixtures are
# not the tree, so it passes VELO_VALUE_TAG_READS_EXPECTED=any (or a
# fixture's own count).
expected_reads=${VELO_VALUE_TAG_READS_EXPECTED:-20}
if [ "$expected_reads" != any ]; then
    got_reads=0
    for rel in $files; do
        c=$(sed -E 's@//.*$@@' "$root/$rel" |
            grep -vE '^[[:space:]]*(\*[[:space:]]|\*$|/\*)' |
            grep -v '#define' |
            grep -o 'VELO_LANG_CELL_TAG_READ(' | wc -l | tr -d ' ')
        got_reads=$((got_reads + c))
    done
    if [ "$got_reads" -ne "$expected_reads" ]; then
        echo "check_value_tag_reads: $got_reads sanctioned cell tag read(s)" \
            "(VELO_LANG_CELL_TAG_READ), the pin expects $expected_reads." \
            "A slice that retires or adds a read updates expected_reads in" \
            "this script in the same commit (docs/vm-debox-design.md §R1," \
            "gitea #72)." >&2
        exit 3
    fi
fi

exit 0
