/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_kinds.h
 * @brief The VM's bytecode KIND WALKER and the Debug SHADOW-KIND LANE
 *        (docs/vm-debox-design.md §R3 items 2-3, §R7).
 *
 * THE INVARIANT S4 RESTS ON: every operand-stack, local and constant slot
 * has ONE static kind at every pc, the kind its producer wrote and the kind
 * its consumer reads. Since the flip (S4d) a slot is 8 bytes with no tag: a
 * float's IEEE bits read as an int, or a cell pointer read as a struct, is a
 * WRONG VALUE, not a crash, and neither ASan nor parity sees it (§R5 "Why
 * S4 alone is Fable"). So the invariant is CHECKABLE, in a Debug build, at
 * compile time and at run time:
 *
 *  - THE WALKER (velo_lang_vm_kinds_verify) abstract-interprets every chunk
 *    over a stack of slot kinds (velo_vm_kind_t) and a flow-sensitive
 *    locals vector, worklist over the successor graph, and reports every
 *    consumer whose expected kind the producer's does not satisfy (the slot
 *    codec's admissibility column, velo_lang_slot_admits, extended to the
 *    VM-only codes). It is the resolved-AST contract moved to the
 *    bytecode: a compile-time proof over the whole program, run at the end
 *    of every compile in a Debug build (an abort on a finding). It also
 *    proves every local READ is reached WRITTEN on every path (a forward
 *    must-analysis): a frame's slots start zeroed, so a read of
 *    a row no path STOREd is a silent zero, not a crash.
 *
 *  - THE LANE (velo_lang_vm_kinds_lane_check): the walker leaves each chunk
 *    its per-pc operand-stack map (velo_chunk_t::kind_map), and the
 *    dispatch loop compares the FRAME'S LIVE OPERAND SPAN against it before
 *    every instruction -- depth, and each slot's STAMP admitted by the map's
 *    static kind -- plus the touched locals at LOAD / STORE and a frame's
 *    first instruction. The STAMP is the oracle: one lane
 *    byte beside every stack and local slot, written by the pushing ARM
 *    with the kind it claims (a cell's pair stamps CELL + HI), copied by
 *    the movers; the check is "what the compiler's map claims is what the
 *    arm claimed", for every live slot, at every step -- a kind or width
 *    disagreement between an arm and the compiler, which an 8-byte slot
 *    would otherwise carry silently. It cannot see a wrong VALUE under a
 *    right stamp; that is parity's and the corpus identity's job. Release
 *    builds carry neither the map, the stamps nor the check.
 *
 * What a finding means: either a walker rule is wrong (it mirrors the arm in
 * vm_ops_*.inc; fix the rule), or the compiler and the VM disagree about a
 * slot's kind -- which is exactly the defect S4d would turn into a silent
 * wrong value. Neither is ignorable.
 */
#ifndef VELO_LANG_VM_KINDS_H
#define VELO_LANG_VM_KINDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/bytecode.h" /* velo_chunk_t, velo_vm_kind_t */
#include "velo/lang/type.h"     /* velo_lang_type_kind_t (the TLS shape) */
#include "velo/lang/vm.h"       /* velo_lang_program_t */

/**
 * @brief Walk every chunk of @p program (or @p single when @p program is
 *        NULL: the single-task API's chunk), prove each consumer's kind
 *        against its producer's, and write each chunk's per-pc stack map
 *        (velo_chunk_t::kind_map) when @p write_map is set.
 *
 * Every walked chunk's operand depth (velo_chunk_t::max_depth,
 * ::landing_depth) is written either way: the frame span the VM reserves
 * when the frame is entered.
 *
 * Every finding is printed to @p report (NULL = silent) as one line
 * `velo: vm kinds: <task>@<pc> <OP>: <what>` with the source position when
 * the chunk carries one. Returns the number of findings; 0 is the proof;
 * SIZE_MAX when a chunk could not be walked for want of memory.
 * A chunk the walk cannot finish (a merge at different depths, a jump past
 * the end) is a finding too, never a silent partial map. Idempotent: a map
 * already present is rebuilt.
 *
 * Cost: linear in the bytecode times the maximum operand depth; a few ms
 * for the largest program in the corpus. Every compile runs it
 * (compiler.c kinds_walk): a Debug build writes the map and aborts on a
 * finding; a Release build writes only the depths and refuses the program
 * on a finding (a depth the walk did not prove never runs).
 */
size_t velo_lang_vm_kinds_verify(const velo_lang_program_t *program,
                                 velo_chunk_t *single, bool write_map,
                                 FILE *report);

/** The last verify's count of UNCHECKED consumers: a typed consumer whose
 *  PRODUCER the walker does not know (ANY: an unconstrained empty
 *  literal's bottom element, a missing result row), or a chunk too deep for
 *  a map.
 *  The walker's blind spots -- a consumer that reads nothing by kind (POP,
 *  a printed value) is not one -- so a test can pin a budget
 *  (test_lang_vm_kinds pins 0 over a fixture of the shapes S4b typed);
 *  every site is named under VELO_VM_KINDS=stats. */
size_t velo_lang_vm_kinds_unchecked(void);

/**
 * @brief Heap blocks the last @ref velo_lang_vm_kinds_verify took for its
 *  per-pc states. The walk runs in every compile, so this must follow the
 *  states' bytes and never the instruction count.
 */
size_t velo_lang_vm_kinds_state_blocks(void);

/**
 * @brief Whether a slot of static kind @p expect may hold a value of static
 *        kind @p have -- the walker's compatibility rule, ONE copy: the slot
 *        codec's admissibility column (velo_lang_slot_admits) over kinds
 *        instead of tags, extended to the VM-only codes. ANY on either side
 *        admits (unknown is never a finding); a CELL consumer admits every
 *        kind; a GEN slot takes a GEN; MIXED and a cell kind are refused by
 *        a bare consumer (the finding S4d would mislower); a STRUCT consumer
 *        admits NONE (nullable); otherwise the two bare tags must agree.
 */
bool velo_lang_vm_kind_admits(velo_vm_kind_t expect, velo_vm_kind_t have);

/** The printable name of a slot kind ("int", "gen", "mixed", ...). */
const char *velo_lang_vm_kind_name(velo_vm_kind_t kind);

/**
 * @brief THE LANE CHECK, called by the
 *        dispatch loop before instruction @p pc of @p chunk in a Debug
 *        build: the frame's live operand span's STAMPS (@p stamps, @p depth
 *        slots -- one lane byte per slot, written by every pushing arm)
 *        against the chunk's map row -- and, outside a landing, its depth
 *        against the frame's walked depth (velo_chunk_t::max_depth) the VM
 *        reserved at frame entry -- and -- at a LOAD / STORE and at pc 0
 *        -- the touched locals' stamps (@p lstamps, one per local slot)
 *        against their rows; a local counts as written when its row is a
 *        parameter's (pc 0) or the frame's written bitmap -- the words just
 *        BEFORE @p locals, vm.c's frame_written_word layout -- has its bit.
 *        A chunk with no map is skipped, as is a NULL lane.
 *
 * On a mismatch prints the position, chunk, pc, opcode and slot, and
 * ABORTS -- unless the environment sets VELO_VM_KINDS_LANE=report, where it
 * only counts (velo_lang_vm_kinds_lane_findings), the unit pin's mode.
 */
void velo_lang_vm_kinds_lane_check(const velo_chunk_t *chunk, size_t pc,
                                   const uint8_t *stamps, size_t depth,
                                   const uint8_t *lstamps,
                                   const int64_t *locals);

/**
 * @brief The operand shape of a TLS_STEP of park kind @p pk (velo_nat_park_t),
 *        bottom-up into @p out: the velo-facing static kind of each operand
 *        (a ctx / session handle is an `@extern` handle, its bare HANDLE
 *        slot). The
 *        count, or 0 for an unknown kind. The ONE copy, read by the kind
 *        walker and by the VM's arm (vm_ops_io.inc).
 */
int32_t velo_lang_vm_tls_step_shape(int pk, velo_lang_type_kind_t out[4]);

/**
 * @brief An ARM's own lane finding at @p pc of @p chunk (Debug only): the
 *        same report-or-abort as the loop-top check, for a check an arm
 *        makes on data the map cannot see -- NARROW's payload tag against
 *        its target kind (vm_ops_scalar.inc). @p what is the message.
 */
void velo_lang_vm_kinds_lane_fail(const velo_chunk_t *chunk, size_t pc,
                                  const char *what);

/** Lane mismatches counted so far under VELO_VM_KINDS_LANE=report. */
size_t velo_lang_vm_kinds_lane_findings(void);

/** Reset @ref velo_lang_vm_kinds_lane_findings to zero (a test seam). */
void velo_lang_vm_kinds_lane_reset(void);

#endif /* VELO_LANG_VM_KINDS_H */
