/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file crossing.h
 * @brief THE CROSSING TABLE's SEMANTIC half (design in
 *        docs/crossing-table-design.md and
 *        docs/convergence-root-cause-design.md §5): for every task-boundary
 *        EDGE and every type ROW, what happens to a value's identity at
 *        the crossing (@ref velo_lang_cross_mode_t) and which proof that
 *        answer rests on (@ref velo_lang_cross_req_t) — no C mechanism.
 *
 * ONE COPY, FOUR READERS. Before S7 the checker, the VM, the scoped-pool
 * predicate and the native gate each restated these cells: the checker's
 * Socket/File spawn MOVE
 * (`mark_moved_spawn_args`) and its channel-element admission
 * (`chan_elem_boundary_ok`), the VM's spawn-argument snapshot set
 * (`VELO_OP_SPAWN`'s copy / move / share arms) and its by-reference channel
 * envelope (@ref velo_lang_chan_elem_is_byref), the scoped-pool
 * predicate's copy classes (escape.h, velo_lang_cross_class_of), and the C
 * backend's
 * `cg_crossing` cells (codegen_cross.c). Now all of them ask
 * @ref velo_lang_crossing; `cg_crossing` keeps only the MECHANISM column
 * (which C deep copy, `arg_copy_kind_t`) and the native capability column
 * (a shape the C backend cannot copy DECLINES there — a native limit, never
 * a semantic one).
 *
 * WHAT A CELL MEANS. A REFUSE cell is a value that does not cross that
 * edge. On the edges with a VM boundary the CHECKER refuses it (since gitea
 * a spawn result / await / select capture and a channel element, at
 * the top and, through the member column, at any depth), so the VM's
 * run-time refusals and native's REFUSE-cell declines on E5-E7 are belts
 * (an assert, then the old fault / decline). On E2-E4 (no VM boundary: a
 * plain call) a REFUSE is enforced by the native reader alone.
 * A non-REFUSE cell is the identity contract both backends realize: SHARE
 * (one object, both sides see it; for an immutable value indistinguishable
 * from a copy, which is why the native mechanism may still copy a str or
 * collapse a COPY of a by-value scalar to a plain share), COPY (independent
 * objects afterwards), BORROW (one object, one side touches it while the
 * other is suspended or writes a disjoint part), MOVE (ownership transfers;
 * the source never reads it again). The REQ column names the proof a cell's
 * answer depends on and WHO owns it: CHECKER_MOVE is discharged by the
 * checker (`mark_moved_spawn_args`), the others by native AST walkers
 * (`cg_cross_req_ok`, codegen_classify_call.c), because the VM's plain call
 * needs none of them.
 *
 * The edges a VM never sees as a boundary (E2-E4: the C backend's hidden
 * child behind a sync call to an async task) still have their cells here,
 * so the native gate reads mode and proof from the one table and keeps no
 * semantic answer of its own.
 */
#ifndef VELO_LANG_CROSSING_H
#define VELO_LANG_CROSSING_H

#include <stdbool.h>

#include "velo/lang/type.h" /* velo_lang_type_kind_t */

/** The crossing EDGES (E1..E8). The two the scoped-pool
 *  predicate's copy-class table asks about (escape.h,
 *  velo_lang_cross_class_of: a spawn argument and a channel element) are
 *  the same edges. */
typedef enum velo_lang_cross_edge {
    VELO_LANG_CROSS_SPAWN_ARG,         /**< E1: `spawn task(arg, ...)` */
    VELO_LANG_CROSS_SYNC_ASYNC_ARG,    /**< E2: a sync-call-to-async argument */
    VELO_LANG_CROSS_METHOD_RECEIVER,   /**< E3: a sync-call-to-async receiver
                                        * (and the RW tier of
                                        * every struct parameter) */
    VELO_LANG_CROSS_SYNC_ASYNC_RESULT, /**< E4: a sync-call-to-async result */
    VELO_LANG_CROSS_AWAIT_RESULT,      /**< E5: `name = await <future>` */
    VELO_LANG_CROSS_SELECT_CAPTURE,    /**< E6: `case name = await <f>:` */
    VELO_LANG_CROSS_CHAN_ELEM,         /**< E7: a channel send/recv element
                                        * (or a request channel's reply) */
    VELO_LANG_CROSS_PFOR_BUFFER,       /**< E8: a `parallel for` child's
                                        * shared result buffer */
    VELO_LANG_CROSS_DEEPCOPY,          /**< `x.deepcopy()` (DEC-802-6): no task
                                        * boundary, a deep copy inside one task -- its
                                        * MEMBER cells are E1's */
} velo_lang_cross_edge_t;

/** The type ROWS a cell is keyed on — one per crossing behaviour, coarser
 *  than a type kind. @ref velo_lang_cross_row_of maps a static kind onto
 *  one; the C backend projects its own ctype-keyed class onto the same set
 *  (`cg_cross_row`, codegen_cross.c). */
typedef enum velo_lang_cross_row {
    VELO_LANG_CROSS_ROW_SCALAR, /**< int / float / bool */
    VELO_LANG_CROSS_ROW_CHAR,   /**< a char: a by-value scalar everywhere but
                                 * a channel (no packing yet). The C backend
                                 * lowers it as an int, so its own class
                                 * projects onto SCALAR — the two agree on
                                 * every edge native realizes */
    VELO_LANG_CROSS_ROW_ENUM,
    VELO_LANG_CROSS_ROW_STRING, /**< str, and bytes (the same runtime object) */
    VELO_LANG_CROSS_ROW_CHAN,
    VELO_LANG_CROSS_ROW_SHARED_COLL, /**< a shared Dict / shared Set handle:
                                      * Chan's cells on every edge (one
                                      * collection every holder sees, owned by
                                      * the minting task's channel pool;
                                      * shared-collections §5.3) */
    VELO_LANG_CROSS_ROW_SOCKET,
    VELO_LANG_CROSS_ROW_FILE,
    VELO_LANG_CROSS_ROW_STRUCT,
    VELO_LANG_CROSS_ROW_SUM_PROTOCOL,
    VELO_LANG_CROSS_ROW_TUPLE,
    VELO_LANG_CROSS_ROW_CONTAINER, /**< List / Set / Dict */
    VELO_LANG_CROSS_ROW_ARRAY,     /**< Array / Tensor */
    VELO_LANG_CROSS_ROW_ERRUNION,  /**< a fallible `T ! E` value */
    VELO_LANG_CROSS_ROW_FUNC, /**< a function value (a lambda or a task read
                               * as a value, closure.h): a record of its
                               * captures, COPIED by its capture layout
                               * where a struct is copied (*
                               * docs/function-values-design.md §3.4). A capture
                               * that is itself a handle or a conduit has no
                               * per-slot MOVE / REFUSE, so the CHECKER refuses
                               * such a lambda at the lambda
                               * (lambda_capture_crosses_ok) */
    /* the coarse OTHER row is SPLIT, one
     * row per member, each with the cells the backends implement. */
    VELO_LANG_CROSS_ROW_FUTURE,     /**< a future: a conduit owned by the task
                                     * that spawned it, so it never crosses OUT
                                     * (E4-E7 REFUSE; the checker refuses it as a
                                     * spawn result and a channel element) */
    VELO_LANG_CROSS_ROW_RANGE,      /**< a range: immutable, so a result SHARES
                                     * it (what the VM does); native has no
                                     * result form for it (a capability
                                     * decline, never a belt) */
    VELO_LANG_CROSS_ROW_NONE,       /**< None (a `-> None` result): nothing to
                                     * copy, a result SHARES it; native declines
                                     * binding one (capability) */
    VELO_LANG_CROSS_ROW_TYPEVAR,    /**< an unbound type parameter (TY_VAR, a
                                     * generic body before monomorphization):
                                     * no backend sees one; a result is
                                     * permissive like UNRESOLVED (each clone is
                                     * asked again), a
                                     * channel element refused (the checker's
                                     * "Chan[T]" rule: name a concrete type) */
    VELO_LANG_CROSS_ROW_UNRESOLVED, /**< no static type yet (`any` inside a
                                     * generic body before monomorphization):
                                     * permissive, each clone is asked again */
} velo_lang_cross_row_t;

/** What happens to the value's identity at the crossing. */
typedef enum velo_lang_cross_mode {
    VELO_LANG_CROSS_MODE_SHARE,  /**< the same object crosses; both sides see it
                                  */
    VELO_LANG_CROSS_MODE_COPY,   /**< a deep copy; independent afterwards */
    VELO_LANG_CROSS_MODE_BORROW, /**< the same object, touched by one side at a
                                    time */
    VELO_LANG_CROSS_MODE_MOVE, /**< ownership transfers; the source stops owning
                                  it */
    VELO_LANG_CROSS_MODE_REFUSE, /**< does not cross this edge on either backend
                                  */
} velo_lang_cross_mode_t;

/** The proof a cell's answer rests on. */
typedef enum velo_lang_cross_req {
    VELO_LANG_CROSS_REQ_NONE,
    VELO_LANG_CROSS_REQ_READ_ONLY, /**< the callee never writes through it (the
                                    * VM shares; a native copy is then
                                    * indistinguishable) */
    VELO_LANG_CROSS_REQ_RW_DIRECT, /**< a borrow the callee writes only by
                                    * direct field stores and never retains */
    VELO_LANG_CROSS_REQ_CHECKER_MOVE, /**< the checker proves the source binding
                                       * is never read again (Socket/File spawn
                                       * arguments, mark_moved_spawn_args) */
    VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN, /**< a borrowed handle is never moved
                                           * into a further spawn
                                           */
} velo_lang_cross_req_t;

/** One cell. */
typedef struct {
    velo_lang_cross_mode_t mode;
    velo_lang_cross_req_t req;
} velo_lang_crossing_t;

/** The row of a value whose static kind is @p kind. Total over
 *  velo_lang_type_kind_t (a switch with no `default:`). */
velo_lang_cross_row_t velo_lang_cross_row_of(velo_lang_type_kind_t kind);

/** Does a `parallel for` child's argument of static type @p t cross on E8,
 *  by pointer, rather than E1? An Array (the result buffer, or a read
 *  capture), or a List of int, float or bool (a read capture: the body may
 *  not write it, and the spawner waits at the join). */
bool velo_lang_cross_pfor_shares(const struct velo_lang_type *t);

/** THE TABLE: how a value of row @p row crosses edge @p edge. A switch over
 *  the edge, each arm a switch over the row, none with a `default:`, so a
 *  new edge or row is a compile error until every cell is written. */
velo_lang_crossing_t velo_lang_crossing(velo_lang_cross_edge_t edge,
                                        velo_lang_cross_row_t row);

/** THE MEMBER COLUMN: how a value of row @p row
 *  crosses edge @p edge as a MEMBER of a value whose own cell on that edge
 *  COPIES it -- a struct field, a container element or key, a tuple
 *  position, a sum variant's or a protocol implementor's field. A member is
 *  carried by the same deep copy as its holder (the VM's
 *  lang_value_deepcopy, native's per-shape copy), so it has no MOVE of its
 *  own: a Socket that MOVES as a bare result is REFUSED nested in one. The
 *  top-level cell's "not carried yet" refusals (an enum / char / range /
 *  Array channel element: no slot packing) are not member refusals: the
 *  deep copy carries them. The checker reads this column through ONE reach
 *  walk (typecheck_annot_reach.c tc_type_cross_refused) on E5 / E6 / E7, the
 *  edges it owns; E2-E4 and E8 make no member copy on the VM (a plain call
 *  or a borrow shares the whole value), so every member SHAREs there. */
velo_lang_crossing_t velo_lang_crossing_member(velo_lang_cross_edge_t edge,
                                               velo_lang_cross_row_t row);

/** Whether a channel element of static kind @p kind crosses the task boundary
 *  BY REFERENCE (an envelope pointer in the slot: the E7 cell COPIES it)
 *  rather than as raw bits in the slot itself (a SHARE cell: a scalar). The
 *  one definition the compiler (which decides whether to bake the element's
 *  full type into the send/recv instruction) and the VM (which decides how
 *  to read the slot) read; the checker's chan_elem_boundary_ok reads the
 *  same cells. */
bool velo_lang_chan_elem_is_byref(velo_lang_type_kind_t kind);

#endif /* VELO_LANG_CROSSING_H */
