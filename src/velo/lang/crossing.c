/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The crossing table's SEMANTIC half (crossing.h
 * says what a cell means and who reads it). Every cell below is the answer
 * its readers computed on their own before S7, moved here unchanged:
 *
 *   E1 is the VM's spawn snapshot set (VELO_OP_SPAWN: a mutable compound or
 *      an Array is COPIED, a Socket/File MOVES, everything else is SHARED)
 *      and the checker's MOVE rule (mark_moved_spawn_args reads the
 *      CHECKER_MOVE req);
 *   E7 is chan_elem_boundary_ok's admission (int/float/bool/enum/char/any
 *      by value, a Chan shared by a counted reference,
 *      str/bytes/List/Set/Dict/struct/sum/protocol/tuple by deep copy,
 *      everything else refused) and the VM's envelope set
 *      (velo_lang_chan_elem_is_byref, below: exactly the COPY cells);
 *   E8 is the parallel-for buffer both backends leave uncopied;
 *   E2-E6 are the mode/req columns of codegen_cross.c's cells
 *      (byte-identical emission is the proof that
 *      nothing moved). A cell the C backend cannot realize still states the
 *      semantic answer here; codegen_cross.c declines it as a native
 *      capability limit (the DECLINE column stays there).
 *
 * The FUNC row (docs/function-values-design.md §3.4) was the
 * first row written AFTER S7; the rest of the OTHER row is split into FUTURE /
 * RANGE / NONE / TYPEVAR (each row's doc in crossing.h, the result edges'
 * below). FUNC: a function value is a record of its captures (closure.h), so it
 * crosses where a STRUCT does -- COPIED by its capture layout on E1 / E5 / E6
 * (a heap capture is then private to the child, as a struct field is), SHARED
 * on E2 / E4 (a plain call; the captures are an immutable snapshot, so there is
 * nothing to write through), REFUSED on E3 / E8, and COPIED on E7 for a bare
 * pure function value (the checker's chan_elem_ok refuses a parking or
 * mutating one and one nested in an element). A capture that is itself a handle
 * or a conduit has no per-slot MOVE / REFUSE cell to ride, so the CHECKER
 * refuses that lambda at the lambda (typecheck_expr.c
 * lambda_capture_crosses_ok) -- a rule beside the table.
 *
 * Each edge's function is a `switch (row)` with no `default:` (the
 * -Werror=switch pattern), and velo_lang_crossing's own switch over the
 * edge likewise. */

#include "velo/lang/crossing.h"

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/type.h"

static velo_lang_crossing_t
cell(velo_lang_cross_mode_t mode, velo_lang_cross_req_t req)
{
    velo_lang_crossing_t c;
    c.mode = mode;
    c.req = req;
    return c;
}

/* @ref velo_lang_cross_row_of (crossing.h). */
velo_lang_cross_row_t
velo_lang_cross_row_of(velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_ANY:
        return VELO_LANG_CROSS_ROW_UNRESOLVED;
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    /* a by-value optional mints nothing: its payload plus a word
     * (docs/optional-design.md DEC-OPT-11) */
    case VELO_LT_OPTIONAL:
        return VELO_LANG_CROSS_ROW_SCALAR;
    case VELO_LT_ENUM:
        return VELO_LANG_CROSS_ROW_ENUM;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return VELO_LANG_CROSS_ROW_STRING;
    case VELO_LT_CHAN:
        return VELO_LANG_CROSS_ROW_CHAN;
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT: /* a handle the minting task's pool owns */
        return VELO_LANG_CROSS_ROW_SHARED_COLL;
    case VELO_LT_SOCKET:
        return VELO_LANG_CROSS_ROW_SOCKET;
    case VELO_LT_FILE:
        return VELO_LANG_CROSS_ROW_FILE;
    case VELO_LT_STRUCT:
    case VELO_LT_HANDLE:
        /* A HANDLE is a slot kind only (type.h): its static
         * type is its extern STRUCT, whose row the checker and the C
         * backend ask. The copy of a handle is the pointer by value (the
         * deep copy's static-type arm, velo_lang_type_is_extern_handle;
         * native's byref_copy_kind), so the STRUCT row's COPY cells move
         * it unchanged -- the VM's channel envelope included. */
        return VELO_LANG_CROSS_ROW_STRUCT;
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
        return VELO_LANG_CROSS_ROW_SUM_PROTOCOL;
    case VELO_LT_TUPLE:
        return VELO_LANG_CROSS_ROW_TUPLE;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_DICT:
        return VELO_LANG_CROSS_ROW_CONTAINER;
    case VELO_LT_ARRAY:
        return VELO_LANG_CROSS_ROW_ARRAY;
    case VELO_LT_ERRUNION:
        return VELO_LANG_CROSS_ROW_ERRUNION;
    case VELO_LT_CHAR:
        return VELO_LANG_CROSS_ROW_CHAR;
    case VELO_LT_FUNC:
        return VELO_LANG_CROSS_ROW_FUNC;
    case VELO_LT_NONE:
        return VELO_LANG_CROSS_ROW_NONE;
    case VELO_LT_FUTURE:
        return VELO_LANG_CROSS_ROW_FUTURE;
    case VELO_LT_RANGE:
        return VELO_LANG_CROSS_ROW_RANGE;
    case VELO_LT_VAR:
        return VELO_LANG_CROSS_ROW_TYPEVAR;
    }
    return VELO_LANG_CROSS_ROW_UNRESOLVED;
}

/* E1: a spawn argument. The parent outlives the joined child, so an
 * immutable value (and a channel, which is MEANT to cross, and a range
 * handle) is SHARED; a mutable compound is SNAPSHOTTED (a later parent
 * write stays private); a single-owner handle MOVES on the checker's proof
 * that the parent never reads the binding again. A
 * function value is a record of its captures and is SNAPSHOTTED like a
 * struct: a scalar capture makes the copy indistinguishable
 * from the share, a heap capture (a List, a struct) becomes private to the
 * child -- the rule a struct argument already follows (p17-heap pins it).
 * An ERRUNION is never a parameter type; it shares like any other value
 * would. No REFUSE cell for the value itself (a bare Socket/File MOVES); a
 * File / Socket HELD by a copied argument meets the MEMBER column's REFUSE,
 * which the checker enforces at the spawn (check_spawn_arg_members)
 * -- behind a PROTOCOL it stays the VM's run-time refusal (DEC-741 (a)). */
static velo_lang_crossing_t
cross_spawn_arg(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUTURE: /* a parent-owned conduit the child may
                                      * await: the parent outlives it */
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
        return cell(VELO_LANG_CROSS_MODE_MOVE,
                    VELO_LANG_CROSS_REQ_CHECKER_MOVE);
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_FUNC:
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* E2: a sync-call-to-async argument. The VM makes a plain call and SHARES
 * every argument; the native hidden child may stand in for that share only
 * where it is indistinguishable from it — a mutable struct / sum / protocol
 * / container is copied (or, for a shape no copy can duplicate, borrowed)
 * only when the callee never writes through it (READ_ONLY), and a borrowed
 * Socket/File must not be moved on into a further spawn. */
static velo_lang_crossing_t
cross_sync_async_arg(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
        return cell(VELO_LANG_CROSS_MODE_BORROW,
                    VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN);
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_READ_ONLY);
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUNC: /* an immutable snapshot of its captures:
                                    * nothing to write through (§3.4) */
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* E3: a receiver (and every struct parameter's write-through tier)
 * BORROWS on the proof that its writes are direct field stores. A
 * receiver is always a struct; every other class is refused. */
static velo_lang_crossing_t
cross_method_receiver(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_STRUCT:
        return cell(VELO_LANG_CROSS_MODE_BORROW, VELO_LANG_CROSS_REQ_RW_DIRECT);
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUNC:
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* The result edges (E4 sync-call result, E5 await, E6 select capture): a
 * value LEAVING a finishing task. A by-value scalar shares, a by-reference
 * value is copied out of the child's storage, a Socket or a File MOVES into
 * the awaiter (velo_lang_{socket,file}_fulfill_moved / _adopt_moved). A
 * conduit never crosses OUT (its cell dies with the minting task's pool: the
 * VM's reject_conduit) -- a Chan, and a FUTURE (it is owned by the task that
 * spawned it).
 * The checker refuses each of these on E5 / E6 (spawn_result_ok, the await
 * and select arms), at any depth through the member column. A RANGE and
 * None are immutable and SHARE on E5 / E6 (DEC-546-3 (a): what
 * the VM does; native declines binding one by capability, its E5 / E6
 * arms). A type parameter is permissive there (each monomorphized clone is
 * asked again). On E4 the old OTHER refusal stands for all four: native-only,
 * the VM's plain call shares. A FUNCTION VALUE leaves a finishing task as a
 * struct does: COPIED out of the child's pools by its
 * capture layout on E5/E6 (p29 is legal), SHARED on E4 like a str -- the
 * sync caller is suspended on the call, so the child's record is read
 * before anything can free it. A capture that is a conduit / handle never
 * reaches here: the checker refuses that lambda (lambda_capture_crosses_ok).
 * On E4 every REFUSE is native-only: the VM makes a plain call there. E4's
 * str SHARES where E5/E6 copy, for the reason the FUNC cell gives. */
static velo_lang_crossing_t
cross_result(velo_lang_cross_edge_t edge, velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
        return cell(edge == VELO_LANG_CROSS_SYNC_ASYNC_RESULT
                        ? VELO_LANG_CROSS_MODE_REFUSE
                        : VELO_LANG_CROSS_MODE_SHARE,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_FUNC:
        return cell(edge == VELO_LANG_CROSS_SYNC_ASYNC_RESULT
                        ? VELO_LANG_CROSS_MODE_SHARE
                        : VELO_LANG_CROSS_MODE_COPY,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
        return cell(VELO_LANG_CROSS_MODE_MOVE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
        /* A handle a sync-called callee returns is the caller's: the VM's
         * plain call shares it, and native's callee mints into the caller's
         * channel pool (task_borrows_caller_chans). */
        return cell(edge == VELO_LANG_CROSS_SYNC_ASYNC_RESULT
                        ? VELO_LANG_CROSS_MODE_SHARE
                        : VELO_LANG_CROSS_MODE_REFUSE,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_FUTURE:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* E7: a channel element. A value may outlive its sender, so a by-reference
 * element is deep-copied into storage the receiver adopts (the VM's
 * envelope, native's region); a scalar, an enum and a char ride the slot by
 * value (int-represented on both backends). A channel
 * is SHARED: the slot carries a counted reference (velo_chan_retain at the
 * send, adopted into the receiver's pool), so it outlives a sender that
 * ends. A single-owner handle or another conduit (a future, a shared
 * collection) cannot cross, an Array / fallible / range / None value is
 * not carried (yet) as the element itself -- the checker's
 * chan_elem_boundary_ok names both reasons in one message -- and a type
 * parameter is refused (name a concrete type; the checker's "Chan[T]" rule).
 * NESTED in an element, the member column decides instead
 * (velo_lang_crossing_member). An unresolved `any` is admitted, each
 * monomorphized clone is checked again. A tuple crosses per position (the
 * checker's own recursion). */
static velo_lang_crossing_t
cross_chan_elem(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
    case VELO_LANG_CROSS_ROW_CHAN:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_FUNC: /* bare and pure only: chan_elem_ok */
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* @ref velo_lang_cross_pfor_shares (crossing.h). */
bool
velo_lang_cross_pfor_shares(const struct velo_lang_type *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == VELO_LT_ARRAY) {
        return true;
    }
    const struct velo_lang_type *e = t->kind == VELO_LT_LIST ? t->elem : NULL;
    return e != NULL && (e->kind == VELO_LT_INT || e->kind == VELO_LT_FLOAT ||
                         e->kind == VELO_LT_BOOL);
}

/* E8: a parallel-for child's by-pointer argument (velo_lang_cross_pfor_shares
 * picks it): an Array buffer or capture, or a List of scalars it only reads,
 * always BORROWED (children write disjoint slots of the buffer; the Domain
 * drain is the join). */
static velo_lang_crossing_t
cross_pfor_buffer(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_CONTAINER:
        return cell(VELO_LANG_CROSS_MODE_BORROW, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUNC:
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* `x.deepcopy()` (docs/mutability-design.md 2.3): a
 * deep copy INSIDE one task, so no task boundary -- the copy is minted in the
 * task's own pools / arena and lives where its other locals live. It is E1's
 * copy without the spawn: a compound (struct, sum / protocol, tuple, List /
 * Set / Dict, Array, a function value by its capture layout) is COPIED; an
 * immutable value or a by-value scalar SHARES (the two are one observable
 * behaviour); a Chan / future SHARES (a conduit cell the same task keeps
 * owning, so the E5-E7 "dies with its minting task" refusal does not apply);
 * a File / Socket is REFUSED (a single-owner handle with no copy, and unlike
 * a spawn argument there is no receiving task to MOVE it to). The checker
 * reads this cell and its member column through tc_type_cross_refused (the
 * reach walk); behind a PROTOCOL value a refused member stays the VM's
 * run-time refusal (the DEC-741 (a) residue the spawn argument has). The
 * receiver kinds `.deepcopy()` admits at all are the checker's table
 * (check_call_method_deepcopy); a cell here never admits a spelling. */
static velo_lang_crossing_t
cross_deepcopy(velo_lang_cross_row_t row)
{
    switch (row) {
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_CHAN:
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_FUTURE:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR:
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
    case VELO_LANG_CROSS_ROW_FUNC:
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* @ref velo_lang_crossing_member (crossing.h). The cells are what the deep
 * copy does to a member: the VM's lang_value_deepcopy (vm.c) re-mints a
 * compound (COPY), re-mints an immutable str / range (SHARE: the same
 * observable behaviour), copies a closure by its capture layout,
 * carries a scalar / enum / char by value, and refuses a File / Socket
 * on every edge (a single-owner handle; no nested move), a future on a
 * RESULT or CHANNEL copy and a Chan on a RESULT copy (reject_conduit: the
 * result counts no reference, so the cell could die with its minting task);
 * a CHANNEL copy shares a nested Chan by a counted reference, and a
 * spawn-ARGUMENT copy shares a nested conduit (the parent outlives the
 * joined child). A function value NESTED in a channel element is refused
 * (a bare pure one is the E7 cell's COPY). E1's File / Socket member
 * REFUSE is enforced by the checker at the spawn (like
 * E5-E7); behind a PROTOCOL value it stays the VM's run-time refusal. */
static velo_lang_crossing_t
member_copied(velo_lang_cross_edge_t edge, velo_lang_cross_row_t row)
{
    /* A spawn ARGUMENT and a `.deepcopy()` (E1's member cells,
     * DEC-802-6) share a nested conduit; the result and channel edges refuse
     * it. */
    bool conduit_refused =
        edge != VELO_LANG_CROSS_SPAWN_ARG && edge != VELO_LANG_CROSS_DEEPCOPY;
    switch (row) {
    case VELO_LANG_CROSS_ROW_SCALAR:
    case VELO_LANG_CROSS_ROW_CHAR:
    case VELO_LANG_CROSS_ROW_ENUM:
    case VELO_LANG_CROSS_ROW_STRING:
    case VELO_LANG_CROSS_ROW_RANGE:
    case VELO_LANG_CROSS_ROW_NONE:
    case VELO_LANG_CROSS_ROW_TYPEVAR: /* a generic's parameter: each clone is
                                       * asked again */
    case VELO_LANG_CROSS_ROW_UNRESOLVED:
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_STRUCT:
    case VELO_LANG_CROSS_ROW_SUM_PROTOCOL:
    case VELO_LANG_CROSS_ROW_TUPLE:
    case VELO_LANG_CROSS_ROW_CONTAINER:
    case VELO_LANG_CROSS_ROW_ARRAY:
    case VELO_LANG_CROSS_ROW_ERRUNION:
        return cell(VELO_LANG_CROSS_MODE_COPY, VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_FUNC:
        return cell(edge == VELO_LANG_CROSS_CHAN_ELEM
                        ? VELO_LANG_CROSS_MODE_REFUSE
                        : VELO_LANG_CROSS_MODE_COPY,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_CHAN:
        /* A channel element's deep copy counts a reference to every
         * channel inside it (the VM's envelope holder, native's
         * velo_cgchan_env hold pool), so a nested Chan rides it too. */
        return cell(conduit_refused && edge != VELO_LANG_CROSS_CHAN_ELEM
                        ? VELO_LANG_CROSS_MODE_REFUSE
                        : VELO_LANG_CROSS_MODE_SHARE,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SHARED_COLL:
    case VELO_LANG_CROSS_ROW_FUTURE:
        return cell(conduit_refused ? VELO_LANG_CROSS_MODE_REFUSE
                                    : VELO_LANG_CROSS_MODE_SHARE,
                    VELO_LANG_CROSS_REQ_NONE);
    case VELO_LANG_CROSS_ROW_SOCKET:
    case VELO_LANG_CROSS_ROW_FILE:
        return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* @ref velo_lang_crossing_member (crossing.h). */
velo_lang_crossing_t
velo_lang_crossing_member(velo_lang_cross_edge_t edge,
                          velo_lang_cross_row_t row)
{
    switch (edge) {
    case VELO_LANG_CROSS_SPAWN_ARG:
    case VELO_LANG_CROSS_AWAIT_RESULT:
    case VELO_LANG_CROSS_SELECT_CAPTURE:
    case VELO_LANG_CROSS_CHAN_ELEM:
    case VELO_LANG_CROSS_DEEPCOPY:
        return member_copied(edge, row);
    case VELO_LANG_CROSS_SYNC_ASYNC_ARG:
    case VELO_LANG_CROSS_METHOD_RECEIVER:
    case VELO_LANG_CROSS_SYNC_ASYNC_RESULT:
    case VELO_LANG_CROSS_PFOR_BUFFER:
        /* No member copy on the VM: a plain call / a borrow shares the whole
         * value, members and all. Native's own copy on E2 / E4 is a
         * capability question (codegen_cross.c). */
        return cell(VELO_LANG_CROSS_MODE_SHARE, VELO_LANG_CROSS_REQ_NONE);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* @ref velo_lang_crossing (crossing.h). */
velo_lang_crossing_t
velo_lang_crossing(velo_lang_cross_edge_t edge, velo_lang_cross_row_t row)
{
    switch (edge) {
    case VELO_LANG_CROSS_SPAWN_ARG:
        return cross_spawn_arg(row);
    case VELO_LANG_CROSS_SYNC_ASYNC_ARG:
        return cross_sync_async_arg(row);
    case VELO_LANG_CROSS_METHOD_RECEIVER:
        return cross_method_receiver(row);
    case VELO_LANG_CROSS_SYNC_ASYNC_RESULT:
    case VELO_LANG_CROSS_AWAIT_RESULT:
    case VELO_LANG_CROSS_SELECT_CAPTURE:
        return cross_result(edge, row);
    case VELO_LANG_CROSS_CHAN_ELEM:
        return cross_chan_elem(row);
    case VELO_LANG_CROSS_PFOR_BUFFER:
        return cross_pfor_buffer(row);
    case VELO_LANG_CROSS_DEEPCOPY:
        return cross_deepcopy(row);
    }
    return cell(VELO_LANG_CROSS_MODE_REFUSE, VELO_LANG_CROSS_REQ_NONE);
}

/* @ref velo_lang_chan_elem_is_byref (crossing.h). */
bool
velo_lang_chan_elem_is_byref(velo_lang_type_kind_t kind)
{
    return velo_lang_crossing(VELO_LANG_CROSS_CHAN_ELEM,
                              velo_lang_cross_row_of(kind))
               .mode == VELO_LANG_CROSS_MODE_COPY;
}
