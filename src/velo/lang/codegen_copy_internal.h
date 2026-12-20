/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_copy_internal.h
 * @brief C backend seam: crossings, boundary copies, per-declaration admission.
 *
 * The crossing table's native half (codegen_cross.c), the copy mechanism and
 * its argument kinds (codegen_copy.c), and the per-declaration native gate
 * with boundary-copy admissibility (codegen_native.c,
 * codegen_native_boundary.c, the struct-graph classification in
 * codegen_native_graph.c, the run-time refusal's walk in
 * codegen_refusal_walk.c). One exception to the
 * by-definer rule: codegen_borrow.c's copied_arg_reaches_struct lives here
 * because its parameter is a cg_cross_class_t. Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_COPY_INTERNAL_H
#define VELO_LANG_CODEGEN_COPY_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h" /* the crossing cells' semantic half */

/* Which by-reference deep copy a value needs once a crossing cell (below)
 * answers COPY — the mechanism half of a cell, kept as its own enum because
 * an emitter reads it with a plain switch to pick which C helper to call
 * (velo_cgstr_dup, velo_cguser_<T>___I___copy, ...), independent of which EDGE
 * or TYPE CLASS decided COPY in the first place. */
typedef enum {
    ARG_COPY_NONE,
    ARG_COPY_STR,           /* velo_cgstr_dup */
    ARG_COPY_STRUCT,        /* velo_cguser_<T>___I___copy */
    ARG_COPY_CGPROTO,       /* velo_cgproto_copy (sum / protocol) */
    ARG_COPY_CONTAINER_REC, /* <pfx><S>__rec (container OF structs, seen-map) */
    ARG_COPY_CONTAINER_DUP, /* container_dup_fn (List/Set/Dict of scalars/str)
                             */
    ARG_COPY_TUPLE,         /* velo_cgtupN_<shape>_copy (by value; str
                               positions re-mint into the region) */
    ARG_COPY_ARRAY,         /* velo_cgarray_copy (Array/Tensor: descriptor +
                               the 64-aligned block, a view materialized) */
    ARG_COPY_CLOSURE,       /* velo_cgclosure_copy_<m> (a function value:
                               its record, through the per-lambda copy its
                               layout word names) */
    ARG_COPY_CONTAINER_FN,  /* <container_fn_dup_pfx><m> (a List / Dict whose
                               element / value is a function value: each slot
                               through velo_cgclosure_copy_<m>___I___rec, the
                               seen-map threaded) */
    ARG_COPY_CONTAINER_DC,  /* velo_cgdc_<token>, DEEP mode (a container
                               the flat dup cannot copy: the minted helper,
                               codegen_copy.c; produced
                               ONLY by the DEEPCOPY edge) */
    ARG_COPY_CONTAINER_CC,  /* velo_cgdc_<token>, CROSSING mode (the same
                               generator, every by-reference slot re-minted
                               into the crossing region;
                               produced by the E1 / E2 / E5 / E7 container
                               cells after the flat mechanism declined) */
} arg_copy_kind_t;

/* The MODE of a minted container copy (codegen_copy.c): where the
 * copy lives decides which slots must be re-minted. DEEP is `x.deepcopy()`
 * (the task's own arena: an immutable str value / leaf tuple may stay
 * shared); CROSSING is a spawn / await / channel / capture copy (a region
 * that outlives the source arena: every by-reference slot re-minted). The
 * SHALLOW `x.copy()` is the flat runtime dup (container_dup_fn) and mints
 * nothing. */
typedef enum {
    CG_COPY_DEEP,
    CG_COPY_CROSSING,
} cg_copy_mode_t;

/* THE CROSSING TABLE: one description of "how does a value of
 * this TYPE CLASS cross this EDGE (kind of task/Domain boundary)", read by
 * every gate that admits a crossing and every emitter that performs one.
 * Full design: docs/crossing-table-design.md. S1 migrated the five edges
 * whose admission/mechanism were each their own hand-rolled disjunction
 * before this (native_spawn_ok's arg loop, domain_await_ok, native_select_
 * ok's capture arm, the channel element predicates, and the parallel-for
 * shared-buffer marker). S2 adds E2/E3/E4 (a sync-call-to-async argument, a
 * method receiver, a sync-call result) — the slice where the `req` column
 * (velo_lang_cross_req_t, below) becomes LIVE rather than informational: a
 * cell's SHARE/COPY/BORROW answer may depend on a proof (read-only use, a
 * direct field write and nothing more, no further spawn) that `cg_cross_req_ok`
 * (codegen_classify_call.c, beside the AST walkers it dispatches to) checks, so
 * every E2/E3 call site asks the SAME way. Adding a further
 * edge is still an outer-switch case in codegen_cross.c, never a change to
 * an existing edge's cells.
 *
 * The EDGES (velo_lang_cross_edge_t, E1..E8), the MODE and the REQ columns
 * live below codegen (velo/lang/crossing.h): the
 * checker and the VM read the same cells. What stays here is the native
 * half — the ctype-keyed class (below), the copy MECHANISM, and the native
 * capability DECLINE (a shape the C backend cannot copy). */

/* The type classes a crossing cell is keyed on — coarser than cg_ctype_t
 * (which has no single tag for "a container", and a bare ctype cannot tell a
 * Dict whose VALUE is a sum/protocol apart from one that is not), finer than
 * "by-ref vs by-value" (the whole point of the table is that two by-ref
 * classes, e.g. struct vs tuple, cross differently). cg_cross_classify maps
 * a concrete (ctype, type) pair onto one of these; see its own doc for the
 * container/dict-of-cgproto split. Each projects onto exactly one SEMANTIC
 * class (velo_lang_cross_row_t, codegen_cross.c's cg_cross_row) —
 * DICT_CGPROTO onto CONTAINER: it is a native mechanism gap, not a
 * different crossing. */
typedef enum {
    CG_CROSS_SCALAR, /* int / float / bool (ct_is_scalar) */
    CG_CROSS_ENUM,
    CG_CROSS_STRING,
    CG_CROSS_CHAN,
    CG_CROSS_SHARED, /* a shared Dict / Set / List handle (CT_SHARED): Chan's
                        cells, the pointer shared */
    CG_CROSS_SOCKET,
    CG_CROSS_FILE,
    CG_CROSS_STRUCT,
    CG_CROSS_SUM_PROTOCOL, /* CT_SUM (a sum) or CT_PROTOCOL */
    CG_CROSS_TUPLE,
    CG_CROSS_CONTAINER,    /* List/Set of scalar|str|struct|sum-protocol, or a
                            * Dict (int/str key; a
                            * sum/protocol VALUE) — container_crosses_
                            * boundary_ok is the one recursive shape test
                            * every such cell reads */
    CG_CROSS_DICT_CGPROTO, /* a STRUCT-keyed Dict (CT_DICT_STRUCT) whose VALUE
                            * is a sum/protocol — no per-value dup exists yet
                            * (container_crosses_boundary_ok already answers
                            * false for this shape; this class exists so a
                            * gate can name the reason instead of falling
                            * into the generic funnel) */
    CG_CROSS_ARRAY,        /* Array / Tensor (type_crosses_by_aligned_copy) */
    CG_CROSS_ERRUNION,     /* a fallible `T ! E` result (await/select only —
                            * a spawn argument is never itself fallible) */
    CG_CROSS_FUNC,         /* a function value (CT_FUNC): a
                            * record of its captures, copied by its per-lambda
                            * copy helper where a struct is copied; crosses
                            * iff every lambda of its signature has
                            * boundary-copyable captures
                            * (fn_sig_crosses_boundary_ok) */
    CG_CROSS_OTHER,        /* any other shape with no crossing form at all */
} cg_cross_class_t;

/* cg_crossing_t.mode: the NATIVE answer — the shared cell's mode
 * (velo_lang_crossing, crossing.h) as the C backend realizes it, plus
 * DECLINE. BORROW and MOVE are the cell's own; a SHARE or COPY cell reads
 * COPY exactly when the mechanism (.copy) is a real deep copy and SHARE
 * otherwise (a by-value scalar, an `@extern` handle, a str the parent
 * outlives: for an immutable or by-value object the two are one
 * observable behaviour). DECLINE is a REFUSE cell, or a shape the C
 * backend cannot copy (a native capability limit, never a semantic one). */
typedef enum {
    CG_CROSS_MODE_SHARE,   /* the same pointer/handle crosses; both sides see
                            * one object (a str, an `@extern` handle struct,
                            * a Chan) */
    CG_CROSS_MODE_COPY,    /* a deep copy is made at the crossing; the two
                            * sides' objects are independent afterward */
    CG_CROSS_MODE_BORROW,  /* the pointer crosses uncopied, but — unlike
                            * SHARE — only one side is expected to touch it
                            * (the parallel-for shared buffer: every child
                            * writes a disjoint slot) */
    CG_CROSS_MODE_MOVE,    /* ownership transfers; the source stops owning it
                            * (a Socket/File spawn argument) */
    CG_CROSS_MODE_DECLINE, /* this (edge, class) pair does not cross
                            * natively; .reason is the decline text, or NULL
                            * where the historical gate produced none */
} cg_cross_mode_t;

/* cg_crossing_t.req: the cell's proof obligation (velo_lang_cross_req_t,
 * crossing.h) — LIVE on E2/E3: VELO_LANG_CROSS_REQ_READ_ONLY
 * (param_is_read_only) gates a sync-call-to-async struct / sum-protocol /
 * List-Set-Dict argument's COPY and a receiver's preferred COPY tier;
 * VELO_LANG_CROSS_REQ_RW_DIRECT (param_rw_borrow_ok) a written struct's
 * BORROW tier; VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN
 * (node_spawns_with_bare_name) a Socket/File argument's BORROW.
 * Every E2/E3 call site checks it through the ONE dispatcher,
 * cg_cross_req_ok (codegen_classify_call.c) — the table never performs the AST
 * walk; it only names which proof its answer needs. CHECKER_MOVE (E1's
 * Socket/File) is discharged by the checker, never here. */

/* One cell's answer. */
typedef struct {
    cg_cross_mode_t mode;
    arg_copy_kind_t copy; /* meaningful iff mode == COPY and the
                           * class's mechanism is one of the
                           * arg_copy_kind_t forms (every class
                           * except ERRUNION, whose crossing is
                           * the separate eu_cname_buf/fulfill
                           * machinery) */
    velo_lang_cross_req_t req;
    bool aliasing_preserved; /* does a shared source object stay
                              * shared (SHARE/BORROW) or does the
                              * crossing sever it (COPY/MOVE) */
    const char *reason;      /* non-NULL only when mode == DECLINE
                              * and the historical gate named one */
    bool refused; /* the DECLINE is the shared cell's REFUSE (crossing.c),
                   * not a native capability limit. On E5 / E6 / E7 the
                   * checker owns those cells, so a gate that
                   * reads this declines through CG_CHECKER_BELT */
} cg_crossing_t;

/* The caller-side context a cell needs beyond (edge, class): the concrete
 * ctype (a few cells key a further decision on it, e.g. the spawn-argument
 * funnel's `is_container` set excludes CT_DICT_STRUCT where the channel-
 * element funnel's does not — a real, preserved asymmetry, not drift) and
 * the static type (what every recursive shape predicate — struct_decl_*,
 * container_crosses_boundary_ok, tuple_crosses_boundary_ok,
 * cgproto_elem_type_crosses_boundary_ok — reads). */
typedef struct {
    cg_ctype_t ct;
    const struct velo_lang_type *t;
} cg_cross_ctx_t;

/* Max async resume states a native task may have — the C11 minimum
 * translation limit on case labels in one switch (5.2.4.1), which is what the
 * emitted resume dispatch is. A task with more park points than this stays
 * boxed. */
#define VELO_CG_MAX_TASK_STATES 1023

/* The cap on struct-graph nesting depth the recursive copyability check (and
 * the generated copy) supports — a chain of that many DISTINCT struct types
 * boxes conservatively (pathological; a cycle re-enters a visited type well
 * before). */
#define VELO_CG_MAX_STRUCT_COPY_DEPTH 64

/* Defined in codegen.c and codegen_borrow.c. */
bool copied_arg_reaches_struct(cg_cross_class_t cls,
                               const struct velo_lang_type *t);
bool copied_arg_aliases_borrow(const cg_t *cg, const velo_ast_node_t *decl,
                               cg_cross_class_t cls,
                               const struct velo_lang_type *t);

/* Defined in codegen_native.c, codegen_native_boundary.c and
 * codegen_native_graph.c. */
/* struct_decl_boundary_copyable's cycle-guarded recursion: @p path holds
 * the struct decls already on the walk, @p depth its length. */
bool struct_decl_boundary_copyable_rec(const cg_t *cg,
                                       const velo_ast_node_t *sdecl,
                                       const struct velo_lang_type *inst,
                                       const velo_ast_node_t **path, int depth);
/* Could @p sdecl sit behind a field of cgproto type @p ct (struct_is_ref_target
 * asks, through field_cgproto_type)? */
bool cgproto_type_admits_struct(const cg_t *cg, const struct velo_lang_type *ct,
                                const velo_ast_node_t *sdecl);
/* Set whether the crossing edge under query delivers a run-time refusal
 * (DEC-ND-6): while set, a protocol's satisfier that holds a File / Socket
 * (and satisfies no other protocol) counts as boundary-copyable, its copy
 * preceded by the per-value check velo_cgrefuse_<S>. Returns the previous
 * setting; cg_crossing sets it for the edges whose emitter checks the
 * refusal after the copy. */
bool cg_refuse_edge_set(bool ok);
/* Set whether the refusing edge also rejects the conduits (a Chan, a shared
 * collection): a channel element does, a spawn argument shares them. Returns
 * the previous setting; read with cg_refuse_edge_set's. */
bool cg_refuse_conduits_set(bool conduits);
/* Is struct @p s a variant of a sum type? A sum carries no protocol frame, so
 * the refusal dispatch (keyed on the struct's tag) leaves its variants out. */
bool struct_is_sum_variant(const cg_t *cg, const velo_ast_node_t *s);
/* Does struct @p sdecl copy only through the run-time refusal: not
 * boundary-copyable as it is, but so once a File / Socket it may hold is
 * refused per value (every wired edge's walk), or a Chan / shared collection
 * it holds behind a protocol is refused on a channel element? Such a struct
 * has a copy function (the handle fields carried bitwise, reached only past
 * the check) and a check function; one that is no sum variant also has a
 * case in the cgproto dispatch. */
bool struct_decl_refusal_capable(const cg_t *cg, const velo_ast_node_t *sdecl);
/* Does the program have such a struct? Then each crossing's emitter clears
 * the refusal slot before its copy and raises the note after it
 * (velo_cgcross_open / _close / _fault, cgrt.h). */
bool program_has_refusal_capable(const cg_t *cg);
/* Does @p n's subtree contain a channel `send(...)` call? Such a program
 * latches the send's refusal (native_has_fallible). */
bool node_has_chan_send(const velo_ast_node_t *n);
/* Does @p n's subtree contain an `x.deepcopy()` call? Such a program latches
 * the copy's refusal (native_has_fallible). */
bool node_has_deepcopy(const velo_ast_node_t *n);
/* Set whether a struct's `Chan` FIELD is boundary-copyable (shared by
 * pointer); returns the previous setting. cg_crossing clears it for the
 * edges OUT of a child; everything else sees true. */
bool cg_chan_field_share_set(bool share);
/* Whether a nested `Chan` member (a struct field, a tuple position, a
 * container slot) is boundary-copyable now: the setting cg_chan_field_share_set
 * holds. */
bool cg_chan_field_shared(void);
/* Set whether a shared `Chan` member is COUNTED (a channel element's copy:
 * velo_chan_copy_share takes a reference into the envelope); returns the
 * previous setting. While set, a Chan member is shared at any depth outside a
 * protocol, and a tuple's Chan position and a List / Dict slot cross too;
 * behind a protocol it declines (the VM refuses it at run time). cg_crossing
 * sets it for E7. */
bool cg_chan_field_counted_set(bool counted);
/* Whether a channel element's copy counts a shared Chan member now (the
 * setting cg_chan_field_counted_set holds). */
bool cg_chan_field_counted(void);
/* Can a value of @p t reach a `Chan` at any depth (a protocol through every
 * satisfier; a generic struct or a shape the walk cannot resolve answers
 * true)? The channel send gate's decline wording reads it; the same walk
 * (decl_reaches_chan) decides protocol_decl_boundary_copyable_rec under a
 * counted query. */
bool cg_type_reaches_chan(const cg_t *cg, const struct velo_lang_type *t);
/* Free the struct copy walk's memo (codegen_native_boundary.c), which lives
 * for one emit: called once at its end, before tsubst_deep_fini. */
void cg_copy_walk_fini(void);
const velo_ast_node_t *protocol_decl_of_type(const struct velo_lang_type *t);
const velo_ast_node_t *field_ref_struct(const cg_t *cg,
                                        const velo_ast_node_t *sdecl,
                                        const velo_ast_node_t *f);
bool struct_is_graph_node(const cg_t *cg, const velo_ast_node_t *sdecl);
/* True when some registered lambda captures a local whose resolved static
 * type satisfies @p pred (called with @p ctx) -- the ONE walk over the
 * capture plan the emission predicates read (struct_is_graph_node's capture
 * disjunct in codegen_native.c, program_needs_proto_copy's in
 * codegen_struct_proto.c and struct_needs_container_copy's in
 * codegen_struct.c), so a capture-reached helper is emitted exactly when a copy
 * helper references it. */
bool program_any_lambda_capture(const cg_t *cg,
                                bool (*pred)(const cg_t *,
                                             const struct velo_lang_type *,
                                             const void *),
                                const void *ctx);
bool struct_is_graph_node_inst(const cg_t *cg, const velo_ast_node_t *sdecl,
                               const struct velo_lang_type *inst);
int struct_copy_insts(const cg_t *cg, const velo_ast_node_t *d,
                      const struct velo_lang_type *insts[VELO_CG_MAX_INSTS]);
/* The instantiations of decl @p d whose boundary copy fn IS emitted (into
 * @p insts; the count returned): every one of a boundary-copyable struct
 * (struct_copy_insts), and of a multi generic that is not copyable as a whole
 * the instantiations that are, one by one -- an enclosing struct's copy names
 * its field's instantiation alone. 0 for anything else. The one answer the
 * copy emission loops, the __rec forward declarations and every "is a copy
 * fn emitted" scan read. */
int struct_copy_emitted_insts(
    const cg_t *cg, const velo_ast_node_t *d,
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS]);
bool program_has_struct_graph_copy(const cg_t *cg);
bool program_has_structs(const cg_t *cg);
bool program_has_protocols(const cg_t *cg);
bool program_has_chan_of_container_of_struct(const cg_t *cg,
                                             const velo_ast_node_t *es,
                                             cg_ctype_t ft);
/** Is there an `x.deepcopy()` whose receiver is a container of ctype @p ft
 *  (any ctype with a copy helper when @p ft is CT_OTHER) over element /
 *  value struct @p es (non-NULL)? Memoized on @p cg: one collecting
 *  walk, then a scan of the distinct pairs. */
bool program_deepcopies_container_of(const cg_t *cg, const velo_ast_node_t *es,
                                     cg_ctype_t ft);
/* The unmemoized walk the memoized answer above must equal. */
bool program_deepcopies_container_of_walk(const cg_t *cg,
                                          const velo_ast_node_t *es,
                                          cg_ctype_t ft);
/* The unmemoized whole-program walk the memoized answer above (@p es
 * non-NULL) must equal. */
bool program_has_chan_of_container_of_struct_walk(const cg_t *cg,
                                                  const velo_ast_node_t *es,
                                                  cg_ctype_t ft);

/** True iff `x.copy()` has a native SHALLOW-copy lowering for the
 *  receiver @p recv: a List, a Set, a Dict (int, str or struct keys), a
 *  struct, a sum / protocol, or an Array. The gate (codegen_gate.c) asks it
 *  and the emitter's `.copy()` arm (codegen_expr_builtin.c) asserts it before
 * its per-ctype switch. */
bool native_copy_shape_ok(const velo_ast_node_t *recv);

/** True iff `x.deepcopy()` has a native DEEP copy for the
 *  receiver @p recv: the DEEPCOPY crossing cell (codegen_cross.c, whose
 *  native half is E1's -- the spawn argument's copy machinery) answers COPY.
 *  @p kind (may be NULL) receives the mechanism push_byref_copy_call emits;
 *  @p why (may be NULL) the decline text otherwise. The gate (codegen_gate.c)
 *  asks it and the emitter's `.deepcopy()` arm (codegen_expr_builtin.c)
 * re-reads it for the mechanism, asserting the same answer -- one predicate,
 * two readers. */
bool native_deepcopy_shape_ok(const cg_t *cg, const velo_ast_node_t *recv,
                              arg_copy_kind_t *kind, const char **why);
/* True if the struct VALUE @p node (a spawn argument or an await-result
 * annotation) may cross a task boundary: it is a struct every field of which is
 * a by-value slot, so the generated velo_cguser_<T>___I___copy deep-copies it
 * into the destination arena. The gate (native_spawn_ok / domain_await_ok) and
 * the emitter reach the same predicate, so they cannot drift. */
bool struct_crosses_boundary_ok(const cg_t *cg, const velo_ast_node_t *node);
/* True if some task or struct/enum METHOD signature takes or returns a
 * container whose element / value is struct @p es — of container ctype @p ft,
 * or of any container ctype when @p ft is CT_OTHER: the bare boundary a spawn
 * deep-copies through `container_copy_pfx(ft)<es>__rec`. Read by
 * struct_is_boundary_container_elem (graph-node-ness) and
 * struct_needs_container_copy (which helpers to emit), so the two agree. */
bool program_sig_has_container_of_struct(const cg_t *cg,
                                         const velo_ast_node_t *es,
                                         cg_ctype_t ft);
/* Does child @p task's protocol result cross only through the run-time
 * refusal at its await or select (DEC-ND-6)? A sync call of it as an async
 * callee keeps its decline: the E4 cell refuses that result. */
bool task_ret_refused_at_await(const cg_t *cg, const velo_ast_node_t *task);
/* True if @p task RETURNS a boundary-copyable sum or protocol — the awaited
 * result is deep-copied into the owner's result arena via velo_cgproto_copy. */
bool task_ret_cgproto_crosses_boundary_ok(const cg_t *cg,
                                          const velo_ast_node_t *task);
/* True if type @p t is a boundary-copyable sum or protocol — for a select case
 * future whose element (ft->elem) is a cgproto value. */
bool cgproto_elem_type_crosses_boundary_ok(const cg_t *cg,
                                           const struct velo_lang_type *t);
/* True if a value of type @p t crosses a task boundary BY ALIGNED DEEP COPY —
 * an `Array[T]` / `Tensor[T, [dims]]` (the T3 crossing fence).
 *
 * THE NAMED PREDICATE every site that admits an array at a crossing asks, so
 * the admission has one copy rather than one per gate. DIRECT READERS, checked
 * against `grep`: the struct-field copyability walk
 * (struct_decl_boundary_copyable_rec, codegen_native.c), the CONTAINER-ELEMENT
 * crossing rule (container_crosses_boundary_ok_rec's two arms,
 * codegen_native.c), the fallible OK-HALF namer (eu_cname_buf, codegen_eq.c),
 * the child's result fulfill (lower_child_future_fulfill,
 * codegen_async_fulfill.c) and the copy classifier (byref_copy_kind, now in
 * codegen_cross.c). The spawn-argument, `await`-result and `select`-capture
 * gates do not call it themselves: they reach the same answer through the
 * crossing table's CG_CROSS_ARRAY class (cg_cross_classify maps CT_ARRAY there,
 * the identical membership test), so the table is where a new array crossing
 * edge is added. The EMITTER half is velo_cgarray_copy (cgarray.h), whose own
 * doc lists the matching emission sites — gate and emitter naming each other is
 * what keeps the pair from drifting into a segfault, which is this backend's
 * documented failure mode for an admitted-but-unlowered construct.
 *
 * READERS SEVEN AND EIGHT arrived with slice C1b, in the two
 * places this doc had reserved for them rather than as inline ctype tests:
 * the fallible OK-HALF admission (eu_cname_buf, codegen_eq.c) and the CONTAINER
 * ELEMENT rule (container_crosses_boundary_ok_rec's List-element and
 * Dict-value arms, codegen_native.c). Their emitters are velo_cgarray_copy's
 * sites 4 and 5 — the error-union arm of lower_child_future_fulfill, and the
 * three per-element dups container_dup_fn names.
 *
 * It carries NO sub-shape test, deliberately, unlike its struct and container
 * siblings: an array that reached CT_ARRAY has a valid dtype and a concrete
 * shape already (ctype_of_type refuses a symbolic extent), and the copy is
 * total over both — so there is nothing a particular array could fail at.
 *
 * SEPARATE FROM THE PARALLEL-FOR SHARE, which is a property of the EDGE and
 * not of the type: a pfor child's buffer crosses uncopied, keyed on the
 * `pfor_spawn` marker at both ends (ast.h). This predicate answers "can it be
 * copied", never "should it be". */
bool type_crosses_by_aligned_copy(const struct velo_lang_type *t);
/* True iff heterogeneous-tuple SHAPE @p tt (NULL-safe; false if not a
 * VELO_LT_TUPLE) is safe to deep-copy across a task boundary: at most ONE
 * of its positions is a kind that can ALIAS another reachable object
 * (CT_STRUCT, CT_SUM, CT_PROTOCOL). The tuple's own per-shape `___I___copy`
 * helper deep-copies each such position with its OWN independent call
 * (velo_cguser_<S>___I___copy / velo_cgproto_copy) — no src->copy map is
 * threaded ACROSS positions the way a single struct's own graph-node
 * worker threads one through its fields. Two or more aliasable positions
 * that reach a SHARED object (`Tuple[H, G]` where `G`'s own field is the
 * SAME `H` as position 0) would each get an independent, private copy, so
 * a mutation through one position after the crossing would not be
 * visible through the other — an OBSERVABLE divergence from the VM, which
 * shares the awaited object (velo-reviewer finding). NOT a
 * property of the type ALONE the way struct_decl_boundary_copyable is —
 * it is a property of the SHAPE, so it belongs beside tup_cname_buf's own
 * per-position walk rather than duplicated at each crossing gate; read
 * by the crossing table's TUPLE cells for the spawn-argument, await-result,
 * select-capture and channel-element edges (codegen_cross.c)
 * and by eu_cname_buf (a fallible tuple ok half), so every crossing
 * answers one question. A SYNC
 * in-task `!`/plain use crosses no arena boundary and needs no such
 * fence — this predicate is asked only at the two crossing gates, never
 * at ctype_of_type's or emit_ct_token's in-task admission. A CONTAINER
 * position counts as aliasable too (`(xs, xs)` names one list
 * twice; any number of them count as ONE group, copied under one seen-map),
 * and every container position must deep-copy in `___I___copy`
 * (tup_pos_copies). */
bool tuple_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *tt);
/** tuple_crosses_boundary_ok, also admitting a tuple that holds a handle
 *  (a Chan or a shared collection): the slot is a pool-owned pointer copied
 *  by value, safe only where the pool that owns it outlives the copy (a
 *  spawn argument, a deep copy, a sync call's result: its callee mints into
 *  the caller's pool, task_borrows_caller_chans), never for an await result
 *  or a channel element. */
bool tuple_crosses_boundary_to_callee_ok(const cg_t *cg,
                                         const struct velo_lang_type *tt);
/* The `VELO_DTYPE_<X>` suffix naming @p t's element format (`"F32"`, `"BF16"`,
 * …), or NULL if @p t is not an array type. Every emitter that writes an array
 * helper call needs it, because a velo_cgarray deliberately does not carry its
 * dtype — the type system already knows it (cgarray.h's opening note). */
const char *cg_array_dtype_name(const struct velo_lang_type *t);
/* Does @p t HOLD a File or Socket one level or more below itself (a bare File
 * / Socket root is a MOVE, not held)? Through struct fields (a generic struct
 * under its own instance), sum variants, a fallible value's ok half and error
 * struct / sum, List / Set / Dict elements and tuple positions (the checker's
 * crossing walk, typecheck_annot_reach.c tls_reach); @p behind_protocol selects
 * WHICH refusal the answer names: false = the handle sits OUTSIDE any protocol
 * (the checker's static refusal of a spawn argument -- a
 * gate decline for such a type is a CG_CHECKER_BELT), true = it sits in a
 * satisfying struct of a PROTOCOL on the way (the VM's run-time refusal, the
 * checker cannot enumerate an open implementor set -- and the
 * native decline). Still a SUBSET of the checker's walk (a generic struct met
 * again as another instance, an unresolvable variant, a depth past the guard
 * answer false): a miss keeps a plain decline, never a belt asserted wrongly.
 */
bool cg_type_holds_handle(const cg_t *cg, const struct velo_lang_type *t,
                          bool behind_protocol);
/* True if struct DECL @p sdecl (NULL-safe) can be deep-copied across a task
 * boundary — every field a by-value slot, non-generic. The async emitter uses
 * it (via task_ret_struct) to decide the region-copy fulfill for a
 * struct-returning child (the copy lands in a region the child owns and the
 * owner adopts on await). */
bool struct_decl_boundary_copyable(const cg_t *cg,
                                   const velo_ast_node_t *sdecl);
/* True if a List/Set/Dict of type @p t (NULL-safe) is boundary-copyable by a
 * velo_cg*_dup helper — a Set/List of scalar/str, or a Dict of scalar values
 * (int/str keys). Read by the crossing table's CONTAINER cells for the
 * spawn-argument, await-result and channel-element edges (codegen_cross.c),
 * which gates and emitters both consult, so they cannot
 * drift. */
bool container_crosses_boundary_ok(const cg_t *cg,
                                   const struct velo_lang_type *t);
/* container_crosses_boundary_ok on the caller's struct-decl cycle-guard
 * stack @p path / @p depth (a struct's own admission asking a field's inner
 * container of structs), so a struct reached again is assumed copyable. */
bool container_crosses_boundary_path_ok(const cg_t *cg,
                                        const struct velo_lang_type *t,
                                        const velo_ast_node_t **path,
                                        int depth);
/* True if @p t (NULL-safe) is a List/Dict whose element (List) or VALUE (Dict)
 * is a sum/protocol (ct_is_cgproto). LG-S6/DEC-LG-8 gave the LIST axis a
 * per-element velo_cgproto_copy dup (velo_cglist_proto_dup, named by
 * container_dup_fn), so a List of a boundary-copyable sum/protocol
 * crosses via container_crosses_boundary_ok like any other list — this
 * predicate is not consulted for that axis. The DICT axis still has no
 * per-value dup (velo_cgdict_si_dup/velo_cgdict_ii_dup copy slots RAW, so a
 * cell pointer crossing would dangle once the source arena dies), so it stays
 * NAMED here rather than folding into a funnel's generic "no crossing form"
 * message — the spawn-arg funnel (codegen_gate_spawn.c) and the `await` result
 * gate (codegen_gate_domain.c) both check this (now DICT-only) BEFORE falling
 * through to their existing disjunction, so the two keep answering the SAME
 * question one way. */
bool container_elem_is_cgproto(const struct velo_lang_type *t);
/* True if @p t is a List / str-keyed Dict / int-keyed Dict whose element /
 * value is a FUNCTION VALUE -- the shape the per-signature
 * dups (container_fn_dup_pfx) copy. The ONE spelling of that test: read by
 * byref_copy_kind (ARG_COPY_CONTAINER_FN), emit_native_struct_copy_fields,
 * cg_copy_value_push and lower_child_future_fulfill. */
bool container_elem_is_fn(const struct velo_lang_type *t);
/* True when a List/Set/Dict @p ok half of an error union crosses a task
 * boundary: boundary-copyable, and re-minted by a flat dup or a struct
 * element's __rec (no function or sum/protocol elements). Read by
 * eu_cname_buf_impl (the crossing namer the gates ask) and asserted by
 * lower_child_future_fulfill's container ok-half copy. */
bool eu_ok_container_copies(const cg_t *cg, const struct velo_lang_type *ok);
/* The velo_cg*_dup helper name for a boundary-copyable container ctype (List/
 * Set/Dict); @p elem_ct is the List ELEMENT (or Dict VALUE) ctype (CT_OTHER
 * for a set) — a sum/protocol list element (LG-S6/DEC-LG-8) names
 * velo_cglist_proto_dup, which re-mints each element's cell via
 * velo_cgproto_copy rather than copying the raw slot; an ARRAY element or dict
 * value names velo_cglist_array_dup /
 * velo_cgdict_si_array_dup / velo_cgdict_ii_array_dup, which deep-copy each
 * storage block with velo_cgarray_copy. NULL for a non-container ctype. The
 * single owner of the container->dup mapping (struct-field copy + async
 * boundary). */
const char *container_dup_fn(cg_ctype_t ct, cg_ctype_t elem_ct);
/* The `VELO_DTYPE_<X>` suffix an ARRAY-element container dup needs as its
 * second argument, or NULL when @p t's element/value is not an array — the
 * ONE owner of "does this container dup take a dtype, and which". @p t is the
 * CONTAINER type (a List/Set/Dict), not its element.
 *
 * IT EXISTS BECAUSE THE DTYPE IS NOWHERE ELSE. A velo_cgarray deliberately
 * does not carry its element format (cgarray.h's opening note) and a
 * velo_list_i64 carries no element type at all, so the per-element copy has to
 * be told — exactly as velo_cgarray_copy and every array accessor are told,
 * by a compile-time constant written between the arena and the value.
 *
 * READ AT THE SAME FOUR SITES AS container_dup_fn, and only there: the
 * generated struct-field copy (emit_native_struct_copy_fields,
 * codegen_struct.c), the spawn-argument region snapshot
 * (emit_native_spawn_arg), the child's result fulfill
 * (lower_child_future_fulfill) and the channel send (push_region_copy_expr) —
 * the last three in codegen_async_spawn.c and codegen_async_fulfill.c. A site
 * that writes the dup's name and forgets this argument does not COMPILE (the
 * helper takes three parameters), which is the mechanical pairing; this doc is
 * the reminder, not the enforcement. */
const char *container_dup_dtype_name(const struct velo_lang_type *t);
/* The C runtime type name for a container ctype (velo_list_i64 / velo_cgdict /
 * velo_cgdict_ii). NULL for a non-container ctype. */
const char *container_c_type(cg_ctype_t ct);
/* The ctype of a container TYPE's element (List/Set element or Dict VALUE) —
 * t->elem, CT_OTHER if NULL. For a TU that only forward-declares
 * velo_lang_type. */
cg_ctype_t container_elem_ctype_of(const struct velo_lang_type *t);
/* The element TYPE of an elem-bearing type (List[T]/Chan[T] -> T, a Dict's
 * VALUE), NULL if absent — the pointer form of container_elem_ctype_of. */
const struct velo_lang_type *
container_elem_type_of(const struct velo_lang_type *t);
/* The struct decl of a container TYPE's element/value, or NULL if not a struct.
 * For a bare List/Dict of structs crossing a boundary (codegen_async.c).
 * Also NULL for an @extern handle element (no __rec); a reader that spells the
 * element's C type asks container_elem_decl_of instead. */
const velo_ast_node_t *container_elem_struct_of(const struct velo_lang_type *t);
/** The nominal decl of a container TYPE's struct-ctyped element, an @extern
 * handle included (its C type still needs the decl), NULL for any other
 * element. Readers: container_elem_struct_of, which drops the handle for the
 * copy helpers, and gen_elem_of, which spells the step's out slot. */
const velo_ast_node_t *container_elem_decl_of(const struct velo_lang_type *t);
/* The SUM_DECL @p t names, or NULL if @p t is not a sum — see its own doc
 * comment in codegen_native.c. Exported for the same reason as
 * find_struct_by_name (codegen_internal.h): the escape gate's print/__str__ arm
 * must enumerate a sum's variants exactly as the render descriptor does. */
const velo_ast_node_t *sum_decl_of_type(const struct velo_lang_type *t);
/* THE FUNC CROSSING ADMISSION (docs/function-values-design.md
 * §3.4): true when a function value of type @p t may cross a task boundary
 * natively -- fn_type_native, and EVERY registered lambda of that signature
 * (cg->lambdas, the registry's own set) has only boundary-copyable captures
 * (capture_type_crosses_boundary_ok: a scalar / enum / str, a
 * boundary-copyable struct / sum / protocol / container / tuple, an Array, a
 * function value whose own signature passes this predicate). The static
 * type names only the signature, never the lambda, so the value's record at
 * run time may be any of those lambdas (or a capture-less static record):
 * all of them must copy. READ BY: codegen_cross.c's CG_CROSS_FUNC cells (E1,
 * E4, E5) and the struct field / container element / tuple position
 * copyability walks (struct_decl_boundary_copyable_rec,
 * container_crosses_boundary_ok_rec, tuple_fn_positions_cross_ok under
 * tuple_crosses_boundary_ok) -- every path that can hand a record to
 * velo_cgclosure_copy_<m>___I___rec. The per-lambda emission reads the
 * per-capture half instead (codegen_struct_closure.c lambda_caps_cross_ok). A
 * signature currently being asked about (a lambda capturing a function of
 * its own type) is admitted by the cycle guard: the capture copies through
 * the same dispatcher. */
bool fn_sig_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *t);
/* Whether a COPY of a function value of signature @p t cannot be told from
 * the VM's shared reference: it crosses (fn_sig_crosses_boundary_ok) and every
 * lambda of the signature captures only values no one can mutate through the
 * record (a scalar, an enum, a str, or a function value of such a signature).
 * A lambda capturing anything else stays out: the VM shares
 * what it captures across a synchronous call and a copy would not. */
bool fn_sig_copy_is_share(const cg_t *cg, const struct velo_lang_type *t);
/* The per-capture half of fn_sig_crosses_boundary_ok: may a captured local of
 * static type @p t be copied into a crossing record natively? */
bool capture_type_crosses_boundary_ok(const cg_t *cg,
                                      const struct velo_lang_type *t);
bool task_is_native(const cg_t *cg, const velo_ast_node_t *task);
/* True iff dispatching method @p name/@p len against a protocol-typed
 * receiver of type @p proto_ty lowers natively — every satisfying struct's
 * own implementation of that one method must emit a plain symbol
 * (task_emits_plain_fn, codegen_feature_internal.h), since the dispatch helper
 * calls it unconditionally with no `_run`-machine fallback. a protocol method
 * that PARKS declines here until dispatch-through-async lands. The
 * protocol-call arm of native_expr_ok (codegen_gate.c) is this predicate's
 * one caller. */
bool protocol_dispatch_ok(const cg_t *cg, const struct velo_lang_type *proto_ty,
                          const char *name, uint32_t len);
/* The same rule from the protocol DECLARATION — read by
 * emit_native_dispatch_helpers, which must write a thunk for exactly the pairs
 * the gate admits a plain call to. */
bool protocol_decl_dispatch_ok(const cg_t *cg, const velo_ast_node_t *proto,
                               const char *name, uint32_t len);

/* Defined in codegen_native.c and codegen_native_boundary.c. */
bool struct_is_native(const cg_t *cg, const velo_ast_node_t *sdecl);
bool enum_is_native(const cg_t *cg, const velo_ast_node_t *edecl);
/* Defined in codegen_native_boundary.c with the rest of the protocol-dispatch
 * machinery; codegen_classify.c needs it too, where the
 * sync-call-to-async family's shape test lives. */
bool cgproto_type_boundary_copyable(const cg_t *cg,
                                    const struct velo_lang_type *t);

/* Defined in codegen_copy.c and codegen_native_boundary.c. */
/** THE MINTED COPY GENERATOR (codegen_copy.c): the per-shape
 *  deep copy `velo_cgdc_<token>(arena, src, seen)` of a container no flat
 *  runtime dup copies (a container of containers / of str values / of
 *  immutable tuples / of containers of structs), keyed by the TYPE and the
 *  MODE (cg_copy_mode_t). cg_copy_minted_ok is THE admission: true iff @p t
 *  is a List, Set, Dict or uniform Tuple every slot of which the generator
 *  copies in @p mode and the helper has a name. Readers: the crossing
 *  table's container cells (codegen_cross.c, cg_container_copy_kind -- after
 * the flat mechanism declined), the tuple-position copy (codegen_eq_tuple.c)
 * and the capture copy (codegen_struct.c). */
bool cg_copy_minted_ok(const cg_t *cg, const struct velo_lang_type *t,
                       cg_copy_mode_t mode);
/** The C name `velo_cgdc_<token>` of @p t's minted copy in @p mode into
 *  @p buf; false when @p t is not cg_copy_minted_ok or @p cap is short. One
 *  name per C-distinct BODY: a shape whose modes share a body shares it. */
bool cg_copy_minted_name(const cg_t *cg, const struct velo_lang_type *t,
                         cg_copy_mode_t mode, char *buf, size_t cap);
/** Emit @p t's minted copy in @p mode (inner minted helpers first),
 *  `#ifndef`-guarded so any number of requests emit it once -- call it BEFORE
 *  the code that names it. A shape holding a container of structs names
 *  that shape's `<pfx><S>__rec`, so it may be emitted only after those
 *  copies: emit_copy_helpers and emit_closure_helpers (a capture; the
 *  closure helpers follow the struct copies in codegen_program.c) may; a
 *  tuple position (emitted with the tuple typedefs, earlier) admits only
 *  leaf nestings (tup_pos_nested). */
void emit_copy_minted(cg_t *cg, const struct velo_lang_type *t,
                      cg_copy_mode_t mode);
/** Emit every minted copy the program names at program level -- each
 *  `x.deepcopy()` receiver (DEEP) and each container an async signature or a
 *  channel carries that the flat dup declines (CROSSING), deduped by name.
 *  Called once, in codegen_program.c, after the struct / container-of-struct
 *  copies. */
void emit_copy_helpers(cg_t *cg);
/** Does the boundary copy of struct TYPE @p t, a generic under its own
 *  instantiation, exist? struct_decl_boundary_copyable for one instantiation
 *  (the _path_ok form on the caller's cycle-guard stack). */
bool struct_type_copyable_path_ok(const cg_t *cg,
                                  const struct velo_lang_type *t,
                                  const velo_ast_node_t **path, int depth);
bool struct_type_boundary_copyable(const cg_t *cg,
                                   const struct velo_lang_type *t);
/** True for a struct type no copy can cross because it holds a Socket or File,
 *  directly or through nested structs, and whose every other field copies; a
 *  generic is judged under its instantiation @p t. Its result MOVES on the
 *  sync-call edge (cross_sync_async_result): velo_cguser_move_<S> (one per
 *  instantiation, cx_struct_move_cname) copies the struct and hands each
 *  handle to a velo_lang_handle_holder_t. Read by that cell,
 *  eu_cname_buf_moved, the child's fulfill, the owner's await read and the
 *  move emitters. */
bool struct_type_moves_handles(const cg_t *cg, const struct velo_lang_type *t);
/** True when the error half of a `T ! E` whose E is @p err (a struct or sum
 *  declaration) can be deep-copied out of a finishing task. */
bool eu_err_half_copies(const cg_t *cg, const velo_ast_node_t *err);
/** struct_type_moves_handles of one instantiation @p inst of @p sdecl (NULL
 *  for a non-generic): the per-instantiation answer the move emitters loop
 *  over. */
bool struct_inst_moves_handles(const cg_t *cg, const velo_ast_node_t *sdecl,
                               const struct velo_lang_type *inst);
/** True when some instantiation of @p sdecl (the struct itself, for a
 *  non-generic) moves its handles. */
bool struct_decl_moves_handles(const cg_t *cg, const velo_ast_node_t *sdecl);
/** True when some struct has a velo_cguser_move_<S>, or the program has TLS
 *  sessions to keep (cg_result_keeps_sessions), so the unit needs
 *  velo/lang/handle_move.h and the seen map. */
bool program_has_handle_moves(const cg_t *cg);
/** True when a result of type @p t, or an unknown one (NULL), may hold a
 *  TlsConn, so a finishing child's sessions cross with it
 *  (velo/lang/handle_move.h). Read by the child's fulfill, the owner's await
 *  read and E4's `Socket ! E` refusal: its holder has no room for them. Any
 *  `@extern` handle answers true: both sides read this one answer, and a
 *  session moved needlessly lives as long as on the VM. */
bool cg_result_keeps_sessions(const cg_t *cg, const struct velo_lang_type *t);
/** True when a value of type @p t, or an unknown one (NULL), may reach a
 *  handle the task's channel pool owns (a Chan, a shared Dict / Set), however
 *  deep: the post-join census of chan_pool_frees_at_join reads it. */
bool cg_type_may_hold_pool_handle(const cg_t *cg,
                                  const struct velo_lang_type *t);
/** struct_decl_crosses_boundary_ok for one instantiation: an `@extern` handle
 *  crosses as the pointer. */
bool struct_type_crosses_boundary_ok(const cg_t *cg,
                                     const struct velo_lang_type *t);
/** cgproto_type_boundary_copyable on the caller's cycle-guard stack. */
bool cgproto_type_copyable_path_ok(const cg_t *cg,
                                   const struct velo_lang_type *t,
                                   const velo_ast_node_t **path, int depth);
/** May a struct FIELD of heterogeneous tuple type @p t copy through the
 *  shape's `_copy[__rec]`? Each position asks on the caller's stack: a struct
 *  and a sum as a field of theirs would, a function value by its signature,
 *  a container by tup_pos_copies. */
bool cg_copy_tuple_field_ok(const cg_t *cg, const struct velo_lang_type *t,
                            const velo_ast_node_t **path, int depth);
/** Do all positions of uniform-typed tuple @p t agree? A belt: the checker
 *  types `Tuple[G[str], G[int]]` heterogeneous (tuple_of_n compares the
 *  instantiations), and no one element copy or C name could serve both. */
bool cg_tuple_positions_agree(const struct velo_lang_type *t);
/** Is @p t a tuple of leaves (numbers, bools, enums, strs)? Its copy threads
 *  no map, so a struct holding one needs none. */
bool cg_copy_tuple_is_leaf(const struct velo_lang_type *t);
/** Does tuple @p t, nested tuples included, hold a sum / protocol position
 *  that crosses (or a type parameter that may bind one)? Its `___I___copy`
 * names velo_cgproto_copy: read by program_needs_proto_copy. */
bool cg_copy_tuple_reaches_cgproto(const cg_t *cg,
                                   const struct velo_lang_type *t);
/** May a struct FIELD of type @p t copy through the generator's CROSSING
 *  helper? A container the generator mints whose innermost slots are ints,
 *  floats, bools, enums or strs; a
 *  slot that is a container of structs, sums, function values or Arrays
 *  (`List[List[S]]`, `Dict[str, List[Shape]]`) asks its copyability on
 *  the caller's cycle-guard stack @p path / @p depth
 *  (container_crosses_boundary_path_ok), so a struct reaching itself through
 *  its own field terminates. The struct's map-threaded worker defines the
 *  helper ahead of its own body (emit_native_struct_copy_fields) and threads
 *  its map through it. */
bool cg_copy_minted_field_ok(const cg_t *cg, const struct velo_lang_type *t,
                             const velo_ast_node_t **path, int depth);
/** Does a struct field of type @p t, copied through the generator's
 *  CROSSING helper, hold a container of struct @p es of kind @p ft
 *  (CT_OTHER: any kind) at an inner level, or (CT_OTHER) hold @p es in a
 *  slot or a tuple position? Then the copy names `<pfx><es>__rec` or the
 *  struct's own `__rec`: read by struct_needs_container_copy and
 *  struct_is_ref_target, so they exist. */
bool cg_copy_minted_field_reaches_struct(const cg_t *cg,
                                         const struct velo_lang_type *t,
                                         const velo_ast_node_t *es,
                                         cg_ctype_t ft);
/** Record the program-level copy candidates once (cg->copy_shapes), right
 *  after cg_spawn_graph_build and with no substitution bound: the types are
 *  kept unresolved and every query resolves them under its own binding, so
 *  the list answers exactly what the walk it replaces answered. */
void cg_copy_shapes_build(cg_t *cg);
/** Does a shape emit_copy_helpers mints hold, at any depth, a container of
 *  struct @p es of kind @p ft (CT_OTHER: any kind)? Then that shape names
 *  `<pfx><es>__rec` -- read by struct_needs_container_copy and
 *  struct_is_graph_node, so the helper and the struct's __rec exist. */
bool program_copy_minted_reaches_struct(const cg_t *cg,
                                        const velo_ast_node_t *es,
                                        cg_ctype_t ft);
/** Does a shape emit_copy_helpers or a capture copy mints hold a sum /
 *  protocol slot at any depth? Then its helper names velo_cgproto_copy__rec:
 *  read by program_needs_proto_copy, so the definition exists. */
bool program_copy_minted_reaches_cgproto(const cg_t *cg);
/** Does @p t, copied through the generator's CROSSING helper (no flat dup
 *  copies it), hold a sum / protocol slot at any depth? Read by
 *  program_needs_proto_copy for a struct field's minted shape. */
bool cg_copy_minted_reaches_cgproto(const cg_t *cg,
                                    const struct velo_lang_type *t);
/** The container-of-struct copy `<pfx><es>___I___rec(arena, src, seen)` for a
 *  List / str-keyed Dict / int-keyed Dict (@p ft): the generator's loop
 *  shape (the flat dup recorded, each slot through the element struct's
 *  __rec, one map). A struct Set keeps its hashed rebuild
 *  (emit_native_container_copy_one). */
void emit_copy_container_of_struct(cg_t *cg, const velo_ast_node_t *es,
                                   cg_ctype_t ft);
/** THE PER-VALUE COPY: push the deep-copy EXPRESSION of the value
 *  `<src_pfx><name>` (a mangled identifier; @p name NULL: @p src_pfx is the
 *  whole source expression) of static type @p t and C class @p ct (the
 *  caller's own reading: a field's field_ctype, whose annotation a leaf may
 *  leave unstamped, @p t NULL) into the destination
 *  `velo__arena`, threading the caller's `velo__seen` when @p threaded (a
 *  fresh map, or the class's own wrapper, otherwise). The one table every
 *  copy body reads per value: a struct worker's fields
 *  (emit_native_struct_copy_fields), a closure record's captures
 *  (emit_closure_helpers) and a tuple shape's positions
 *  (emit_native_tuple_typedefs). */
void cg_copy_value_push(cg_t *cg, cx_node_t *seq,
                        const struct velo_lang_type *t, cg_ctype_t ct,
                        const char *src_pfx, const char *name, uint32_t len,
                        bool threaded);
/** Emit ahead what cg_copy_value_push names for @p t that is defined on
 *  demand: this generator's CROSSING helper of a container no flat dup
 *  copies. A no-op for every other type. */
void cg_copy_value_define(cg_t *cg, const struct velo_lang_type *t);

/* Defined in codegen_cross.c. */

/* The (ctype, type) -> class mapping every edge classifies through before
 * calling cg_crossing. A Dict (int/str/struct key) is CG_CROSS_DICT_CGPROTO
 * when its value is a sum/protocol, else CG_CROSS_CONTAINER like any other
 * List/Set/Dict; every other ctype maps to its own class 1:1. @p t may be
 * NULL (a caller with only a bare ctype in hand); the dict/cgproto split is
 * then skipped and a Dict classifies as CG_CROSS_CONTAINER, matching how no
 * caller in this tree ever has a Dict ctype without its type alongside. */
cg_cross_class_t cg_cross_classify(cg_ctype_t ct,
                                   const struct velo_lang_type *t);

/* THE NATIVE TABLE. One answer for how a value of class @p cls crosses edge
 * @p edge natively, given @p ctx: the shared cell (velo_lang_crossing —
 * mode, req; a REFUSE cell declines) plus the native half (the mechanism,
 * and a DECLINE for a shape the C backend cannot copy). Defined in
 * codegen_cross.c as a switch over @p edge
 * with no `default:`, each arm itself a switch over @p cls with no
 * `default:` (the -Werror=switch pattern, src/CMakeLists.txt) —
 * so a new edge or a new type class is a compile error in every file this
 * header reaches, not a silently-unhandled cell. */
cg_crossing_t cg_crossing(const cg_t *cg, velo_lang_cross_edge_t edge,
                          cg_cross_class_t cls, const cg_cross_ctx_t *ctx);

#endif /* VELO_LANG_CODEGEN_COPY_INTERNAL_H */
