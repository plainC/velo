/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_kinds_lane.c
 * @brief The Debug shadow-kind lane (see vm_kinds.h,
 *        docs/vm-debox-design.md §R7).
 *
 * velo_lang_vm_kinds_lane_check: at each instruction the dispatch loop runs in
 * a Debug build, the lane STAMP of every operand slot and local is checked
 * against the kind map the walker (vm_kinds.c) left on the chunk;
 * velo_lang_vm_kinds_lane_fail is an arm's own finding. A finding aborts, or
 * is counted under VELO_VM_KINDS_LANE=report
 * (velo_lang_vm_kinds_lane_findings).
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/slot.h" /* the admissibility column */
#include "velo/lang/type.h"
#include "velo/lang/vm_kinds.h"
#include "velo/text_out.h"

/* ------------------------------------------------------------------------ */
/* The lane (S4c)                                                            */
/* ------------------------------------------------------------------------ */

/* Written on a finding only, but the dispatch loop runs on every
 * scheduler thread (`--cores N`), so the count and the once-read mode are
 * atomics. */
static _Atomic size_t g_lane_findings;
static _Atomic int g_lane_mode = -1; /* -1 unread, 0 abort, 1 report */

size_t
velo_lang_vm_kinds_lane_findings(void)
{
    return g_lane_findings;
}

void
velo_lang_vm_kinds_lane_reset(void)
{
    g_lane_findings = 0;
}

static bool
lane_report_mode(void)
{
    if (g_lane_mode < 0) {
        const char *m = getenv("VELO_VM_KINDS_LANE");
        g_lane_mode = m != NULL && strcmp(m, "report") == 0 ? 1 : 0;
    }
    return g_lane_mode == 1;
}

static void
lane_fail(const velo_chunk_t *chunk, size_t pc, const char *fmt, ...)
{
    g_lane_findings++;
    if (lane_report_mode() && g_lane_findings > 1) {
        return; /* count the rest quietly */
    }
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    bool has_pos = velo_chunk_position(chunk, pc, &line, &col, &path);
    velo_text_printf(stderr, "velo: vm kinds lane: ");
    if (has_pos) {
        velo_text_printf(stderr, "%s:%u:%u: ", path != NULL ? path : "<main>",
                         line, col);
    }
    velo_text_printf(stderr, "chunk %p (%zu instrs, %zu locals)@%zu %s: ",
                     (const void *)chunk, chunk->count, chunk->nlocals, pc,
                     pc < chunk->count ? velo_op_name(chunk->code[pc].op)
                                       : "?");
    va_list ap;
    va_start(ap, fmt);
    velo_text_vprintf(stderr, fmt, ap);
    va_end(ap);
    velo_text_putc('\n', stderr);
    if (!lane_report_mode()) {
        abort();
    }
}

/* Whether a slot whose lane STAMP is @p stamp may sit where the map says
 * @p k. A map HI byte wants the HI stamp (the
 * high half of a cell pair); a map CELL kind (a sum / protocol / error
 * union / ANY / VAR) wants the CELL stamp; a bare map kind wants a bare
 * stamp whose tag the kind admits (slot.h's velo_lang_slot_admits_zero: an
 * int-like tag under an int-like kind, None under a pointer kind --
 * DEC-72-S4-4). GEN wants GEN; MIXED (a merge the walker gave up on) admits
 * anything, as before: only a cell consumer reads it. An UNSET stamp (0 = ANY,
 * what a fresh lane byte holds) is admitted by nothing but a cell map -- and
 * there it is not CELL, so it is a finding: an arm pushed without stamping. */
static bool
lane_admits_stamp(velo_vm_kind_t k, uint8_t stamp)
{
    if (k == VELO_VM_KIND_HI) {
        return stamp == VELO_VM_KIND_HI;
    }
    if (k == VELO_VM_KIND_GEN) {
        return stamp == VELO_VM_KIND_GEN;
    }
    if (k == VELO_VM_KIND_MIXED || k >= VELO_LT_KIND_COUNT) {
        return true;
    }
    if (velo_lang_slot_is_cell((velo_lang_type_kind_t)k)) {
        return stamp == VELO_VM_KIND_CELL;
    }
    velo_lang_value_kind_t tag;
    if (stamp >= VELO_LT_KIND_COUNT ||
        !velo_lang_slot_bare_tag((velo_lang_type_kind_t)stamp, &tag)) {
        return false; /* a cell / HI / GEN / unset stamp under a bare kind */
    }
    return velo_lang_slot_admits_zero((velo_lang_type_kind_t)k, tag);
}

/* The slots row @p r of @p chunk occupies: a cell row's HI twin follows it. */
static size_t
lane_row_slots(const velo_local_entry_t *r)
{
    return r->slot_kind < VELO_LT_KIND_COUNT &&
                   velo_lang_slot_is_cell((velo_lang_type_kind_t)r->slot_kind)
               ? 2
               : 1;
}

/* A local row @p r at slot @p slot against the frame's lane bytes: the low
 * slot's stamp under the row's kind, and a cell row's twin under HI. */
static bool
lane_local_ok(const velo_local_entry_t *r, size_t slot, const uint8_t *lstamps)
{
    if (!lane_admits_stamp(r->slot_kind, lstamps[slot])) {
        return false;
    }
    return lane_row_slots(r) == 1 || lstamps[slot + 1] == VELO_VM_KIND_HI;
}

void
velo_lang_vm_kinds_lane_fail(const velo_chunk_t *chunk, size_t pc,
                             const char *what)
{
    lane_fail(chunk, pc, "%s", what);
}

void
velo_lang_vm_kinds_lane_check(const velo_chunk_t *chunk, size_t pc,
                              const uint8_t *stamps, size_t depth,
                              const uint8_t *lstamps, const int64_t *locals)
{
    if (chunk->kind_map == NULL || pc >= chunk->count || stamps == NULL ||
        lstamps == NULL) {
        return;
    }
    const uint8_t *row = chunk->kind_map + pc * chunk->kind_map_width;
    if (row[0] == VELO_VM_KIND_MAP_UNREACHED) {
        lane_fail(chunk, pc, "executing a pc the kind walk never reached");
        return;
    }
    /* THE FRAME DEPTH the VM reserved at entry (velo_chunk_t::max_depth):
     * no body pc, a guard's included, may run deeper -- an undercount here
     * is a stack overflow in waiting (a landing runs above its park's span,
     * which the reservation's landing term covers). */
    if (row[0] != VELO_VM_KIND_MAP_LANDING && depth > chunk->max_depth) {
        lane_fail(chunk, pc,
                  "operand depth is %zu, past the frame's walked depth %u",
                  depth, (unsigned)chunk->max_depth);
        return;
    }
    bool span_checked =
        row[0] != VELO_VM_KIND_MAP_LANDING && row[0] != VELO_VM_KIND_MAP_GUARD;
    if (row[0] == VELO_VM_KIND_MAP_GUARD && pc > 0 &&
        chunk->code[pc].op == VELO_OP_JUMP_IF_FALSE_BOOL &&
        chunk->code[pc - 1].op == VELO_OP_CHAN_FOR_NEXT) {
        /* CHAN_FOR_NEXT's two-shape flag branch (w_write_map): the span is
         * [chan, elem.., true] or [false], so its depth is not one number
         * -- but the FLAG on top is a bool on both edges, and that much
         * the lane checks (the closed edge's push
         * was otherwise unchecked). */
        if (depth == 0 || !lane_admits_stamp(VELO_LT_BOOL, stamps[depth - 1])) {
            lane_fail(chunk, pc, "CHAN_FOR_NEXT's flag is stamped %s, not bool",
                      depth == 0 ? "(nothing)"
                                 : velo_lang_vm_kind_name(
                                       (velo_vm_kind_t)stamps[depth - 1]));
        }
        return;
    }
    /* THE FLIP (S4d): the map counts SLOTS, and so does the live span; each
     * slot's STAMP (what the pushing arm claimed) under the map's kind. */
    if (span_checked && (size_t)row[0] != depth) {
        lane_fail(chunk, pc, "operand depth is %zu, the map says %u", depth,
                  (unsigned)row[0]);
        return;
    }
    for (size_t i = 0; span_checked && i < row[0]; i++) {
        if (!lane_admits_stamp(row[1 + i], stamps[i])) {
            lane_fail(chunk, pc,
                      "operand slot %zu is stamped %s, the map says %s", i,
                      velo_lang_vm_kind_name((velo_vm_kind_t)stamps[i]),
                      velo_lang_vm_kind_name(row[1 + i]));
            return;
        }
    }
    /* The locals: every parameter at a frame's first instruction (the
     * caller bound them; FIRST, since pc 0 is usually a LOAD), then the
     * touched one at a LOAD / STORE. */
    if (pc == 0) {
        size_t slot = 0;
        for (size_t p = 0; p < chunk->nparam_types && slot < chunk->nlocals;
             p++) {
            const velo_local_entry_t *r = &chunk->locals[slot];
            if (!lane_local_ok(r, slot, lstamps)) {
                lane_fail(chunk, pc,
                          "parameter %zu is stamped %s, its row says %s", p,
                          velo_lang_vm_kind_name((velo_vm_kind_t)lstamps[slot]),
                          velo_lang_vm_kind_name(r->slot_kind));
                return;
            }
            slot += lane_row_slots(r);
        }
    }
    uint8_t op = chunk->code[pc].op;
    int32_t arg = chunk->code[pc].arg;
    if ((op == VELO_OP_LOAD || op == VELO_OP_LOAD_W) && arg >= 0 &&
        (size_t)arg < chunk->nlocals) {
        const velo_local_entry_t *r = &chunk->locals[arg];
        /* The frame's written bitmap sits in front of locals[0]: word w is
         * the (w+1)-th uint64_t before it (vm.c's frame_written_word, the
         * one layout; DEC-72-R4 (a)). A parameter row (0) is the caller's
         * write. */
        const uint64_t *word =
            (const uint64_t *)locals - (1 + (size_t)arg / 64);
        bool written = r->first_defined_at == 0 ||
                       ((*word >> ((size_t)arg % 64)) & 1U) != 0;
        if (written && !lane_local_ok(r, (size_t)arg, lstamps)) {
            lane_fail(chunk, pc, "local %d is stamped %s, its row says %s",
                      (int)arg,
                      velo_lang_vm_kind_name((velo_vm_kind_t)lstamps[arg]),
                      velo_lang_vm_kind_name(r->slot_kind));
        }
        return;
    }
    if ((op == VELO_OP_STORE || op == VELO_OP_STORE_W) && arg >= 0 &&
        (size_t)arg < chunk->nlocals && depth > 0) {
        const velo_local_entry_t *r = &chunk->locals[arg];
        size_t w = lane_row_slots(r);
        if (depth < w) {
            lane_fail(chunk, pc,
                      "storing %zu slot(s) into local %d, which "
                      "is %zu wide",
                      depth, (int)arg, w);
            return;
        }
        if (!lane_admits_stamp(r->slot_kind, stamps[depth - w])) {
            lane_fail(chunk, pc,
                      "storing a slot stamped %s into local %d, its row says "
                      "%s",
                      velo_lang_vm_kind_name((velo_vm_kind_t)stamps[depth - w]),
                      (int)arg, velo_lang_vm_kind_name(r->slot_kind));
        }
        return;
    }
}
