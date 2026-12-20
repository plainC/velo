/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file slot.h
 * @brief The VM's VALUE slot codec: one 8-byte slot per element, its meaning
 *        fixed by the container's STATIC kind (renamed and
 *        shared in S3c-1; docs/vm-native-layouts-design.md §11, §12.3).
 *
 * A dict's value column and a list's body (since S3c-2, velo/lang/list.h)
 * ride it (§11's census table IS the list's table, row for row). The KEY column
 * has its own, narrower codec (dict.h's velo_lang_keyed_slot / _value): keys
 * are the cell-free subset and its ANY arm reads back as an int -- a different
 * rule for a different column.
 *
 * A slot of static kind K holds:
 *
 *   int / enum / char / bool   its integer (a bool 0/1)
 *   float                      its IEEE bits (velo_cg_f64_to_slot, cgkeyed.h)
 *   None                       0
 *   a struct                   its pointer, 0 = None (a nullable struct, the
 *                              native CT_STRUCT slot verbatim)
 *   every other heap object    its pointer (str/bytes, list/tuple -- a tuple
 *                              IS a list on the VM --, dict, set, chan, range,
 *                              File, Socket, function value, Array, future)
 *   an `@extern` handle        the foreign pointer, 0 = None (VELO_LT_HANDLE,
 *                              UNMANAGED, never a velo object)
 *   a CELL kind                a pointer to a {tag, obj} cell
 *                              (velo_lang_cell_t, value.h)
 *
 * The CELL kinds are those whose runtime tag the static type does NOT fix: a
 * sum or protocol (a variant struct OR None -- native's velo_cgproto cell), an
 * error union (the ok value OR an error struct), and the fallbacks:
 * VELO_LT_ANY (an unrecorded type --
 * not an `@extern` handle, which has its own bare HANDLE kind; a
 * handle inside a sum / error union rides that cell tagged
 * VELO_LANG_EXTERN) and an unresolved VELO_LT_VAR. The cell is a
 * velo_lang_cell_t -- its {tag, as} pair is the same two words as
 * velo_cgproto's {velo__tag, velo__obj} -- minted by the STORE in the arena the
 * container passes (its own, DEC-412-4 (b)) and read through on every LOAD.
 * It is the ONLY tagged representation: a bare kind's value
 * is a velo_lang_value_t with no tag at all.
 *
 * SLOT 0 (an unwritten slot) LOADS AS None for every POINTER kind, a cell kind
 * included (the cell arm NULL-checks, as native's NULL cgproto); a scalar
 * kind's zero slot is its zero value (0, False, 0.0). One predicate,
 * velo_lang_slot_is_cell, decides bare vs cell for both halves.
 */
#ifndef VELO_LANG_SLOT_H
#define VELO_LANG_SLOT_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/arena.h"     /* velo_arena_t (where a cell is minted) */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (the static kind) */
#include "velo/lang/value.h"

/** Whether a value of static kind @p kind rides its slot as a CELL (a
 *  velo_lang_cell_t: a pointer to one in a container, the inline pair on the
 *  stack and in a struct body) rather than as its bare 8-byte payload (see
 *  above). THE one predicate every caller asks to pick the bare half
 *  (velo_lang_slot_value / _of) or the cell half (velo_lang_cell_*). */
bool velo_lang_slot_is_cell(velo_lang_type_kind_t kind);

/** The slot kind a value of static type @p t is stamped with: the type's own
 *  kind, except an `@extern` handle -- statically a STRUCT, but at run time
 *  a foreign pointer (VELO_LANG_EXTERN), not a velo struct -- which is
 *  VELO_LT_HANDLE, its own bare kind (an ANY cell before);
 *  VELO_LT_ANY if unrecorded (a cell: always correct, never a guess). THE
 *  one copy of the rule: the compiler's container stamps (compiler.c
 *  dict_value_kind) and the struct field store check (struct.c) both ask
 *  it (S2's struct layouts will too). Not resolved through
 *  generic bindings: the caller passes an already-resolved type. */
velo_lang_type_kind_t velo_lang_slot_kind_of_type(const velo_lang_type_t *t);

/** Whether static type @p t is an `@extern` HANDLE: an extern struct, at run
 *  time a bare foreign pointer (VELO_LANG_EXTERN), not a velo struct. The VM
 *  side's one copy of the test (the C backend's twin is
 *  struct_is_extern_handle, codegen_classify_call.c):
 * velo_lang_slot_kind_of_type stamps such a value HANDLE, and the VM's
 * copy-on-write and deep copy pass it through by value on this static answer
 * instead of the value's runtime tag. NULL is not one. */
bool velo_lang_type_is_extern_handle(const velo_lang_type_t *t);

/**
 * @brief The runtime tag every value of BARE static kind @p stamp carries,
 *        into @p out (may be NULL) -- the one copy of the kind-to-tag map:
 * ENUM/CHAR are INT, BYTES is STRING, TUPLE is LIST, a
 *        STRUCT is STRUCT (its nullable None is velo_lang_slot_admits' extra
 *        arm), a HANDLE is EXTERN (its NULL None likewise). false for a
 *        CELL kind (SUM, PROTOCOL, ERRUNION, OPTIONAL, ANY, VAR) and any kind
 * with no bare slot: there the tag is the cell's own data.
 */
bool velo_lang_slot_bare_tag(velo_lang_type_kind_t stamp,
                             velo_lang_value_kind_t *out);

/**
 * @brief Whether a value whose runtime tag is @p tag may be stored BARE in a
 *        slot of static kind @p stamp -- the admissibility column of the slot
 *        rule. A bare slot is read back by its
 *        STAMP, never the value's tag, so a store this answers false for is
 *        silently garbage in an 8-byte slot. A CELL kind admits every tag (the
 *        cell carries it); an ENUM/CHAR stamp admits INT (they are
 *        int-represented), a STRUCT or HANDLE stamp admits NONE (a
 *        nullable struct, a NULL foreign pointer), a TUPLE stamp admits LIST
 *        (a tuple is a runtime list).
 */
bool velo_lang_slot_admits(velo_lang_type_kind_t stamp,
                           velo_lang_value_kind_t tag);

/** Whether a BARE slot whose tag is @p bare admits NONE as its ZERO: every
 *  pointer kind does (the zero slot, which the load half reads back as None
 *  -- a nullable struct's None, an unassigned `mut x: T`'s 0), a scalar (int
 *  / float / bool) does not. THE one copy of that rule (DEC-72-S4-4), asked
 * by velo_lang_slot_admits_zero and the kind walker's velo_lang_vm_kind_admits.
 * A CONTAINER or struct-field store keeps the strict velo_lang_slot_admits (a
 * None element in a List[str] stays a Debug abort); the zero is a LOCAL slot's
 * business. */
bool velo_lang_slot_bare_admits_none(velo_lang_value_kind_t bare);

/** velo_lang_slot_admits, plus the zero slot: the rule for a LOCAL /
 *  operand slot (the Debug shadow-kind lane's oracle, vm_kinds_lane.c), where a
 *  value-less declaration's None is the pointer kind's 0. */
bool velo_lang_slot_admits_zero(velo_lang_type_kind_t stamp,
                                velo_lang_value_kind_t tag);

/* ---- The two halves of the encoding, by WIDTH ----------
 *
 * A BARE kind's slot decodes to a bare value view (velo_lang_value_t, no
 * tag: the kind IS the meaning); a CELL kind's slot is a cell
 * (velo_lang_cell_t, its tag real data). The bare entry points abort in a
 * Debug build when handed a cell kind -- that would be a tag dropped on the
 * floor -- and there is no generic entry point: a caller whose kind may be
 * either asks velo_lang_slot_is_cell and takes the matching half. */

/** The bare value of slot @p slot of BARE static kind @p kind (slot 0 of a
 *  pointer kind is None, a scalar's its zero). */
velo_lang_value_t velo_lang_slot_value(int64_t slot,
                                       velo_lang_type_kind_t kind);

/** The slot a bare value @p value of BARE static kind @p kind is stored as:
 *  its payload read by the kind (a bool 0/1, a float its bits, a str its
 *  velo_cgstr body, a pointer its address). Never allocates. */
int64_t velo_lang_slot_of(velo_lang_type_kind_t kind, velo_lang_value_t value);

/** The cell a CELL-kinded container slot @p slot points at, copied out
 *  (slot 0, an unwritten slot, is the None cell). */
velo_lang_cell_t velo_lang_cell_load(int64_t slot);

/** Mint a copy of @p c in @p cells and store its address into @p out: a
 *  cell-kinded container slot (DEC-412-4 (b): the container's own arena).
 *  false on OOM (nothing written). */
bool velo_lang_cell_store(velo_arena_t *cells, velo_lang_cell_t c,
                          int64_t *out);

/** The INLINE cell at @p at: the 16-byte {tag, obj} pair stored in place
 *  (a struct field, a stack pair), copied out
 *  so nothing aliases it. @p at is 8-aligned; the all-zero pair is None. */
velo_lang_cell_t velo_lang_cell_load_inline(const int64_t *at);

/** Overwrite the inline pair at @p at with @p c, whole. Never allocates. */
void velo_lang_cell_store_inline(int64_t *at, velo_lang_cell_t c);

/** WIDEN: the cell of a bare value @p value of BARE static kind @p kind --
 *  the tag is velo_lang_slot_bare_tag of the KIND (never read from the
 *  value), a NULL pointer is the None cell. THE one copy of the rule the
 *  `WIDEN` opcode applies. */
velo_lang_cell_t velo_lang_cell_of(velo_lang_type_kind_t kind,
                                   velo_lang_value_t value);

/** The cell of container slot @p slot of static kind @p kind, whichever its
 *  width: a cell kind's cell (velo_lang_cell_load), a bare kind's value
 *  widened (velo_lang_cell_of). What a cell-width READER of a container
 *  whose runtime stamp may be narrower reads (a literal's stamp can be a
 *  variant while its binding is the sum). */
velo_lang_cell_t velo_lang_cell_of_slot(int64_t slot,
                                        velo_lang_type_kind_t kind);

/** NARROW: cell @p c's payload as the slot of BARE kind @p kind -- the `!`
 *  ok value, a matched variant, a reference test's object. The payload is
 *  read by the TARGET kind; the one tag read is the int-like pair (a bool
 *  keeps `as.b`, an int `as.i`). THE one copy of the `NARROW` opcode's
 *  decoding. */
int64_t velo_lang_cell_narrow_slot(velo_lang_cell_t c,
                                   velo_lang_type_kind_t kind);

/** The value at @p at -- the inline representation of static kind @p kind
 *  (one slot, or a cell kind's pair: a stack span, a struct field, a frame
 *  local) -- as a CELL: the pair itself, or the bare slot widened by its kind.
 *  The boundary read of a value whose consumer is a cell (a value view that
 *  crosses a task or a host boundary). */
velo_lang_cell_t velo_lang_cell_load_as(const int64_t *at,
                                        velo_lang_type_kind_t kind);

/** The inverse: store cell @p c at @p at in the inline representation of
 *  static kind @p kind -- the pair for a cell kind, the payload narrowed for
 *  a bare one (a Debug build aborts on a tag the kind does not admit). */
void velo_lang_cell_store_as(int64_t *at, velo_lang_type_kind_t kind,
                             velo_lang_cell_t c);

#endif /* VELO_LANG_SLOT_H */
