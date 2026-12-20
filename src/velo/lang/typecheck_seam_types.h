/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_seam_types.h
 * @brief Cross-TU declarations of the checker's type algebra, lookups,
 * annotation, macro and flow helpers.
 *
 * A part of the checker's cross-TU seam, split out of typecheck_internal.h,
 * which includes it at its end: a checker TU includes
 * "velo/lang/typecheck_internal.h" and sees these declarations.
 */

#ifndef VELO_LANG_TYPECHECK_SEAM_TYPES_H
#define VELO_LANG_TYPECHECK_SEAM_TYPES_H

#include "velo/lang/typecheck_internal.h"

/* ===========================================================================
 * Cross-TU function seam: every declaration below is DEFINED in exactly one
 * of the checker's split TUs (typecheck.c, typecheck_macro.c,
 * typecheck_decl.c, ...) and CALLED from at least one of the others
 * (the mechanical split, ongoing). Grouped by the FIRST slice that
 * needed each one crossing a TU boundary, not by current defining file --
 * a later slice moving one of these declarations' definitions to yet
 * another TU does not move its declaration here. =========================
 * ====================================================================== */

/* ---- (typecheck_macro.c split) ----------------------- */

tvar_binding_t *tc_bindings_push(tc_t *tc);

void tc_bindings_pop(tc_t *tc);

tc_sig_t *tc_sig_push(tc_t *tc);

void tc_sig_pop(tc_t *tc);

const velo_ast_node_t **tc_nodeptr_push(tc_t *tc);

void tc_nodeptr_pop(tc_t *tc);

type_t scalar(ty_kind_t k);

const char *tn(type_t t);

/** "a X" or "an X" for the diagnostic word @p name (a tn() result, a kind
 * name): "an" before a vowel sound, so a message says "an int" and "an
 * Array[...]", never "a int". The result is one of a small ring of buffers,
 * valid to the end of the diagnostic's format call like tn()'s. */
const char *tc_a(const char *name);

/** The user spelling of an error set @p sdecl into @p buf (@p cap bytes): the
 *  variant list `A | B` of a minted multi-error union (never its internal
 *  `eu___I___...` name), else the error struct's own name. @p cap is > 0. */
void errset_name(const velo_ast_node_t *sdecl, char *buf, size_t cap);

uint16_t node_fail_mod(const tc_t *tc, const velo_ast_node_t *at);

uint32_t node_fail_line(const velo_ast_node_t *at);

uint32_t node_fail_col(const velo_ast_node_t *at);

void tc_fail(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
             const char *fmt, ...);

bool type_same(const type_t *a, const type_t *b);

/* (typecheck_types_diag.c) Is @p e a size literal (`300KB`: an INT whose text
 * ends in a size unit)? */
bool tc_is_size_literal(const velo_ast_node_t *e);

/**
 * (typecheck_types_diag.c) Is @p bytes a memory budget a Domain may take: 0
 * (unbounded) or at least VELO_MEMORY_BUDGET_FLOOR? ONE COPY of the floor
 * rule, read by both the `with Domain(memory=...)` check
 * (tc_check_domain_memory) and the `@test[memory=...]` check
 * (tc_check_test_task, typecheck_decl_extern.c).
 */
bool tc_memory_budget_ok(int64_t bytes);

/* (typecheck_types_diag.c) Check a `with Domain(memory=...)` budget (the WITH
 * node's item that is not its `session=`): an int literal, a size or 0, never
 * a duration, at least VELO_MEMORY_BUDGET_FLOOR unless 0. Copies the bytes
 * onto @p with's `ival`, which both backends read. */
void tc_check_domain_memory(tc_t *tc, velo_ast_node_t *with);

/* (typecheck_types_diag.c) Check a `with Domain(session=...)` value, which
 * must be an `os.Session`, and rewrite it into its `_id` read (once: the
 * KWARG's `flag` says it is done, so the recording re-check only reads it).
 * The value is walked once per check. */
void tc_check_domain_session(tc_t *tc, velo_ast_node_t *with);

/* (typecheck_types_diag.c) Refuse a size literal where a duration goes (@p what
 * names the place: "sleep", "Domain", ...): both are ints, so `time.sleep(4KB)`
 * would silently sleep 4096 ms. Reported at @p e; no-op once failed. */
void tc_refuse_size_as_duration(tc_t *tc, const velo_ast_node_t *e,
                                const char *what);

/* (typecheck_types_diag.c) Refuse a LITERAL `Domain(<deadline>)` the run time
 * would fault on (under 1 ms, negative, or past 2^32-1), at the literal, with
 * the fault's own range text; a computed deadline is left to the run-time
 * fault. No-op once failed. */
void tc_check_domain_deadline_literal(tc_t *tc,
                                      const velo_ast_node_t *deadline);

/* (typecheck_types_diag.c) `@positive[a, b]` on a task: the names a task's
 * decorator lists must be parameters of it (checked at the declaration), and a
 * call whose argument for one is a LITERAL under 1 (an int or a duration, a
 * `-`/`+` of either) is refused at the literal; a computed argument keeps the
 * task's own run-time fault. No-op once failed. */
void tc_check_positive_decl(tc_t *tc, const velo_ast_node_t *task);
void tc_check_positive_args(tc_t *tc, const velo_ast_node_t *task,
                            const velo_bind_result_t *res);

/* (typecheck_types_diag.c) Check the value of a socket or TLS call's
 * `timeout=` keyword (@p kw, a KWARG) for the call @p callee: a duration, an
 * `int | None`, or the literal `None` (no deadline;
 * velo/lang/io_timeout.h). */
void tc_check_timeout(tc_t *tc, const velo_ast_node_t *kw,
                      const velo_ast_node_t *callee);

const velo_ast_node_t *struct_lookup(const tc_t *tc, const char *name,
                                     uint32_t len);

/* The name indexes and the pointer map: typecheck_index.h. tc_aliases_build
 * reads the program's `from X import y as z` rows and IMPORT nodes once;
 * false = out of memory. */
bool tc_aliases_build(tc_t *tc);
/* tc->item_idx: tc->program's items by name, row i = item i, for a pass that
 * asks whether an item spells a name. tc_items_idx_sync indexes the items
 * appended since its last call (false = out of memory); tc_items_idx_next is
 * the next item after @p i (-1: from the newest) whose text is @p name, or -1.
 * Valid only while the items are appended to, never reordered or dropped, so
 * the pass that syncs it frees it (tc_nameidx_free) before it returns. */
bool tc_items_idx_sync(tc_t *tc);
int tc_items_idx_next(const tc_t *tc, int i, const char *name, uint32_t len);
/* The row of refine_ctors whose `ref` (or, @p by_task, `task`) is @p key, the
 * lowest such row, or -1. tc_refine_ctor_add appends the next row (room is the
 * caller's: ctor_table_has_room) and indexes it; false = out of memory. */
int tc_refine_ctor_find(const tc_t *tc, const void *key, bool by_task);
bool tc_refine_ctor_add(tc_t *tc, const velo_ast_node_t *ref,
                        const velo_ast_node_t *task);
/* The oldest row of tc->struct_insts recording an instance of @p decl, or -1;
 * the next row of the same decl is the row's next_of_decl. */
int tc_struct_inst_first(const tc_t *tc, const velo_ast_node_t *decl);
/* The declaration tables of tc_t that a name index covers. */
typedef enum {
    TC_TABLE_STRUCTS,
    TC_TABLE_SIGS,
    TC_TABLE_PROTOCOLS,
    TC_TABLE_ENUMS,
    TC_TABLE_SUMS,
    TC_TABLE_REFINES,
    TC_TABLE_CONSTS
} tc_decl_table_t;
/* Does @p table hold a declaration named @p name, other than @p except, in
 * module @p mod (any module when negative)? The collision rules' question
 * (declared_kind_of_except), flat -- no import scope; through the table's
 * name index. */
bool tc_nameidx_has(const tc_t *tc, tc_decl_table_t table, const char *name,
                    uint32_t len, const velo_ast_node_t *except, int mod);

const velo_ast_node_t *const_lookup(const tc_t *tc, const char *name,
                                    uint32_t len);

const velo_ast_node_t *enum_lookup(const tc_t *tc, const char *name,
                                   uint32_t len);

int module_lookup(const tc_t *tc, const char *name, uint32_t len);

/* The module a dotted base IDENT names (no local hides it), else -1; a local
 * hiding a package qualifier's head is a compile error. */
int tc_module_base(tc_t *tc, const velo_ast_node_t *base);

bool mod_qualifier(const tc_t *tc, uint16_t mod, const char **name,
                   uint32_t *len);
bool mod_qualifier_c(const tc_t *tc, uint16_t mod, const char **name,
                     uint32_t *len);

const velo_ast_node_t *module_member_struct(const tc_t *tc, int mod,
                                            const char *name, uint32_t len);

const velo_ast_node_t *module_member_enum(const tc_t *tc, int mod,
                                          const char *name, uint32_t len);

const velo_ast_node_t *module_member_protocol(const tc_t *tc, int mod,
                                              const char *name, uint32_t len);

const velo_ast_node_t *module_member_sum(const tc_t *tc, int mod,
                                         const char *name, uint32_t len);

const velo_ast_node_t *protocol_lookup(const tc_t *tc, const char *name,
                                       uint32_t len);

const velo_ast_node_t *sum_lookup(const tc_t *tc, const char *name,
                                  uint32_t len);

const velo_ast_node_t *refine_lookup(const tc_t *tc, const char *name,
                                     uint32_t len);

const velo_ast_node_t *module_member_refine(const tc_t *tc, int mod,
                                            const char *name, uint32_t len);

const velo_ast_node_t *method_lookup(const velo_ast_node_t *sdecl,
                                     const char *name, uint32_t len);

type_t ty_from_annotation(tc_t *tc, const velo_ast_node_t *type_node);
/* @p ann with any `| None` wrapper removed: the held type's spelling. A reader
 * that matches an annotation by how it is WRITTEN asks this first, since
 * `P | None` is the type `P`. NULL stays NULL. */
const velo_ast_node_t *tc_ann_strip_optional(const velo_ast_node_t *ann);

type_t ty_from_annotation_impl(tc_t *tc, const velo_ast_node_t *type_node);

type_t tc_field_type(tc_t *tc, const velo_ast_node_t *field);

/* A struct FIELD's recorded type descriptor, or NULL when unrecorded. The
 * annotation's own record is absent for `float` (tc_field_type resolves it
 * through the extern-alias branch without recording), so a reader that wants
 * the field's type asks this, never `field->a->rtype`. */
const velo_lang_type_t *tc_field_rtype(const velo_ast_node_t *field);

int field_index(const velo_ast_node_t *sdecl, const char *name, uint32_t len);

type_t subst(tc_t *tc, type_t t, const tvar_binding_t *b, int nb);

int struct_instance_bindings(const type_t *inst, tvar_binding_t *b);

void annotate(const velo_ast_node_t *node, int32_t aux);

sym_t *sym_find(tc_t *tc, const char *name, uint32_t len);

/** Open the scope a parameter's DEFAULT is checked in: its declaration
 *  scope, where no local of the current table is visible (Python's rule; a
 *  caller local named like a task or module the default reads must not
 *  capture it). Returns the floor to hand back to tc_default_scope_leave. */
int tc_default_scope_enter(tc_t *tc);

/** Close the scope tc_default_scope_enter opened. */
void tc_default_scope_leave(tc_t *tc, int saved_floor);

/** Does @p name, at the current scope, name what the user bound or declared
 *  (a local, parameter or capture, a task, a struct or a const), so a bare
 *  call of it is not the builtin of that spelling? An enum is not counted:
 *  `sorted(xs)` beside an `enum sorted` still calls the builtin. */
bool tc_name_user_bound(tc_t *tc, const char *name, uint32_t len);

/** Is @p s the `self` of the read-only dunder being checked
 * (tc->cur_ro_dunder)? A direct mutation through it is left to
 * tc_check_dunder_readonly; only an alias of it meets the frozen doors. */
bool tc_sym_is_ro_dunder_self(const tc_t *tc, const sym_t *s);

type_t method_ret_type(tc_t *tc, const velo_ast_node_t *m);

bool inst_type_same(const type_t *a, const type_t *b);
/** Same storage: dtype, rank, extents, device (TY_ARRAY only; the caller has
 * checked both are arrays). The ONE shape comparison; its callers are
 * listed at the definition (typecheck_types.c), plus inst_type_same and
 * desc_type_same. */
bool tensor_same(const type_t *a, const type_t *b);
/** inst_type_same that also compares refinements at every node. */
bool inst_type_same_refined(const type_t *a, const type_t *b);

bool struct_is_extern(const velo_ast_node_t *sdecl);
/* Is @p t an OPAQUE `@extern` handle whose C type is EXACTLY @p cname (e.g.
 * "velo_tls_conn_t *")? The C TYPE, not the struct's name, is what a backend
 * hands to the shim, so it is what is checked (typecheck_decl_extern.c). */
bool tc_type_is_extern_handle(type_t t, const char *cname);

/** Does @p t carry a `tls.TlsConn` (`velo_tls_conn_t *`) anywhere -- itself,
 *  a container element/key, a tuple position, a fallible result's ok half, a
 *  struct FIELD (a generic instance's with its type arguments substituted) or
 *  a sum VARIANT? A session is freed with the Socket it rides
 *  when the owning task ends, so a TlsConn must not leave that task as a
 *  spawned result or a channel element -- and the VM's deep copy carries an
 *  `@extern` handle as a raw pointer, so nothing at run time would catch one
 *  riding a struct. A PROTOCOL walks every struct in the program that
 *  satisfies it. @p open (may be NULL) is set when the walk met a generic
 *  implementor / sum variant, whose instances this first check cannot
 *  enumerate: the caller then tc_defer_reach()es the question. */
bool tc_type_reaches_tls_conn(tc_t *tc, type_t t, bool *open);

/** Does @p t carry a `Chan` anywhere -- itself, a container element/key, a
 *  tuple position, a fallible result's ok half, a struct FIELD or a sum
 *  VARIANT? The same walk as tc_type_reaches_tls_conn with a
 *  channel as the leaf. Read by the spawn edge (a spawned task's RESULT may
 *  not carry one, docs/channel-lifetime.md) and by `await`. */
bool tc_type_reaches_chan(tc_t *tc, type_t t, bool *open);
/* The task-bound walk: does @p t reach a value that cannot be
 * COPIED across a task boundary at all -- a Socket, a File, a Chan, a Future
 * or a TlsConn -- directly or through a struct / sum / protocol field, a
 * container element, a tuple position, an error union's halves? @p open as
 * tc_type_reaches_tls_conn's. Read by lambda_capture_crosses_ok: a lambda may
 * not capture such a value, since a function value crosses by copying its
 * captures (crossing.c's FUNC row) and a capture slot has no MOVE / REFUSE
 * cell of its own. */
bool tc_type_reaches_task_bound(tc_t *tc, type_t t, bool *open);
/** Can a value of @p t hold a `Chan` -- itself, or through a field, a
 *  variant, a container element, a tuple position, or the element of a
 *  channel it holds -- whose element is @p *elem_of (any Chan when @p elem_of
 *  is NULL)? With @p elem_of = &t it answers whether a channel of @p t could
 *  hold itself (chan_elem_boundary_ok refuses that type: the counted
 *  reference cycle would never be freed); with NULL, whether a request
 *  channel's request or reply carries a channel. @p hit is the `Chan` met
 *  (TY_ANY when the walk gave up, which refuses too). A protocol's
 *  implementors are not walked (a channel element's copy never carries a Chan
 *  behind one). */
bool tc_type_chan_member(tc_t *tc, type_t t, const type_t *elem_of,
                         type_t *hit);
/** Defer the reach question a first walk left @p open: ask again after the
 *  fixpoint over the RECORDED instances of every generic implementor / sum
 *  variant, and refuse then (tc_reach_fail) only when one reaches the leaf.
 *  @p t is the type walked, @p shown the type the refusal names, @p at where
 *  it is reported. No-op in the quiet pre-pass. */
void tc_defer_reach(tc_t *tc, tc_reach_site_t site, type_t t, type_t shown,
                    const velo_ast_node_t *at);
/** Settle every deferred question (after monomorphization, before the
 *  generics leave the program); reports the first that reaches its leaf. */
void tc_check_deferred_reach(tc_t *tc);
/** The refusal for a reach @p site (typecheck_expr.c). */
void tc_reach_fail(tc_t *tc, tc_reach_site_t site, type_t shown,
                   const velo_ast_node_t *at);
/* Does @p t reach a FUNCTION VALUE at any depth (the same walk, strict; a
 * protocol's implementors ARE enumerated, unlike tc_type_cross_refused's)? Read
 * by chan_elem_boundary_ok: the E7 FUNC cell REFUSES, and a closure nested in
 * a struct field / container element / implementor field would otherwise
 * ride the element's own COPY cell past it. @p open as
 * tc_type_reaches_tls_conn's (the caller defers TC_REACH_CHAN_FUNC). */
bool tc_type_reaches_func(tc_t *tc, type_t t, bool *open);
/** Is @p t, or does it hold, a `@nocopy` struct -- itself, through a field,
 *  a sum variant, a protocol implementor (enumerated), a container element
 *  or a tuple position, but not past a `Chan`? A `.copy()` of such a struct,
 *  sum or protocol value would give a second value over state only one may
 *  own (DEC-NOCOPY-1). @p hit is the marked struct met (TY_ANY when the walk
 *  gave up, which refuses too); @p open as tc_type_reaches_tls_conn's (the
 *  caller defers TC_REACH_COPY). */
bool tc_type_reaches_nocopy(tc_t *tc, type_t t, type_t *hit, bool *open);
/* THE CROSSING REFUSE WALK (DEC-546-2 (a)): does a value of
 * type @p t meet a REFUSE cell when it crosses @p edge -- its own cell
 * (crossing.c velo_lang_crossing), or, when that cell COPIES it, the MEMBER
 * cell (velo_lang_crossing_member) of anything inside it at any depth: a
 * struct field (a generic instance's substituted), a container element or
 * key, a tuple position, a sum variant's field? A PROTOCOL's implementors are
 * not enumerated (an open set: see the walk), so a refused member behind one
 * stays the VM's run-time refusal. A fallible value crosses as its ok half (a
 * `Socket ! E` result moves). The
 * walk is tls_reach's, FIRST-PASS (a generic implementor's instances are the
 * deferred reach question's, tc_defer_reach). On true, @p hit is the type
 * that met the refusal (TY_ANY when the walk refused for a reason of its
 * own: too deep, an unresolvable variant, an allocation failure; the cause
 * is tc->cross_any_why), so a caller names the shape. Read
 * by the edges the checker owns: spawn_result_ok and the AWAIT arm (E5), the
 * select CASE arm (E6), chan_elem_boundary_ok (E7), mark_moved_spawn_args (E1,
 * a copied spawn argument HOLDING a File / Socket). A generic variant's
 * instances are settled after the fixpoint (deferred inside
 * tc_type_cross_refused), so a false answer with a pending question is not
 * final. @p at is where that
 * refusal is reported. */
bool tc_type_cross_refused(tc_t *tc, type_t t, velo_lang_cross_edge_t edge,
                           type_t *hit, const velo_ast_node_t *at);
/** Report the crossing refusal of @p shown on @p edge at @p at, @p hit being
 *  the type that met the REFUSE cell: the one text every edge's caller and
 *  the deferred re-ask print. */
void tc_cross_fail(tc_t *tc, velo_lang_cross_edge_t edge, type_t shown,
                   type_t hit, const velo_ast_node_t *at);
/* Did the last reach walk answer true because it GAVE UP (depth bound,
 * unresolvable variant, out of memory)? Then writes the reason into @p buf. */
bool tc_reach_gave_up(const tc_t *tc, char *buf, size_t bufsz);
/* The reason clause naming a tc_type_cross_refused @p hit on @p edge (a
 * File, a nested Socket, a future, a channel, a function value), for the
 * caller's "<subject> %s: %s" diagnostic. */
const char *tc_cross_refuse_why(type_t hit, velo_lang_cross_edge_t edge);

type_t check_expr(tc_t *tc, const velo_ast_node_t *node);

/* CHECK EACH ARGUMENT ONCE. A builtin or rewrite arm that types an argument
 * and then hands the call, or the call it rewrote, to a path that checks the
 * same node again must type it through tc_check_arg_once (or arm the type it
 * already has with tc_arm_checked_arg), never with a second check_expr:
 * checking a node twice per call doubles the work per nesting level, so a
 * nesting 24 deep is 2^24 walks. An armed node's next
 * check_expr returns the armed type without walking it, and so does its next
 * check_expr_expected when the armed type is resolved and fits the expected
 * one (a literal the expectation would type differently is walked again).
 * The arming check reports its own notes (never under suppress_notes):
 * the armed check that follows does not walk the node to report them.
 * Each arming answers one check; check_call drops what it armed when it
 * returns, so an arming never outlives its call. An arm site whose check is
 * not inside that call's own core saves tc->narmed and restores it after the
 * check it arms for. Pinned by
 * test_tc_nested_calls_are_linear (test_lang_typecheck_scaling.c). */
type_t tc_check_arg_once(tc_t *tc, const velo_ast_node_t *arg);
void tc_arm_checked_arg(tc_t *tc, const velo_ast_node_t *arg, type_t t);
/* The armed type of @p node into @p out, disarming it; false if unarmed. */
bool tc_take_checked_arg(tc_t *tc, const velo_ast_node_t *node, type_t *out);
/* Is @p node armed (its next check answered without a walk)? */
bool tc_is_armed(const tc_t *tc, const velo_ast_node_t *node);

bool program_append(tc_t *tc, velo_ast_node_t *program, velo_ast_node_t *decl);

bool derive_inject(velo_ast_node_t *sdecl, velo_ast_node_t *method);

/* ---- continued (defined in typecheck_macro.c and its satellites
 * typecheck_meta.c, typecheck_meta_fold.c, typecheck_macro_*.c) ------- */

bool ast_items_append(velo_ast_list_t *list, velo_ast_node_t *node);

bool ast_items_prepend(velo_ast_list_t *list, velo_ast_node_t *node);

const char *ty_spelling(type_t t, uint32_t *out_len);

velo_ast_node_t *type_to_annotation(const tc_t *tc, type_t t, uint32_t line,
                                    uint32_t col);

/* The meta layer's compile-time EXPRESSIONS, standing where a TYPE (`@typeof`,
 * meta_type_expr) or a VALUE (`@typename`, check_meta_expr below) does. Both
 * are defined with the rest of the meta expansion in typecheck_meta_fold.c
 * and typecheck_meta.c, and
 * both need check_expr, since what they yield is made from the type of an
 * expression. */
type_t meta_type_expr(tc_t *tc, const velo_ast_node_t *meta);

bool struct_record_layout(tc_t *tc, const velo_ast_node_t *sdecl,
                          struct_layout_t *out, char *why, size_t whysz);

bool meta_is_cmp_op(velo_token_kind_t op);

const_fold_t try_fold_int(tc_t *tc, const velo_ast_node_t *e, int64_t *out,
                          const velo_ast_node_t **bad);

bool fold_generic_value_arg(tc_t *tc, const velo_ast_node_t *e, int64_t *out);

bool has_macro_attr(const velo_ast_node_t *decl);

bool macro_syntax_default_param(tc_t *tc, const velo_ast_node_t *p);

macro_stmt_outcome_t try_expand_macro_stmt(tc_t *tc, velo_ast_node_t *block,
                                           size_t at);

type_t check_meta_expr(tc_t *tc, const velo_ast_node_t *node);

/* `spawn … priority <expr>`'s band check. Defined with the other meta/spawn
 * helpers in typecheck_meta.c; it calls check_expr. */
void check_spawn_priority(tc_t *tc, const velo_ast_node_t *expr);

bool fold_type_expr(tc_t *tc, const velo_ast_node_t *e, type_t *out,
                    const char *bad);

void check_assert_actions(tc_t *tc);

velo_ast_node_t *live_arm(tc_t *tc, velo_ast_node_t *node);

bool expand_meta_if(tc_t *tc, velo_ast_node_t *block, size_t at);

bool expand_meta_for(tc_t *tc, velo_ast_node_t *block, size_t at);

void synthesize_item_macros(tc_t *tc);

/* ---- (defined in typecheck_types_proto.c) ----------------------------- */

/* Structural satisfaction: does struct @p sdecl provide every one of protocol
 * @p proto's methods (typecheck_types_proto.c; also read by typecheck_defer.c's
 * protocol dispatch, which must fan out to IMPLEMENTATIONS only, and by
 * codegen_native.c's protocol walks). */
bool struct_satisfies_protocol(const velo_ast_node_t *sdecl,
                               const velo_ast_node_t *proto);
/* The rows of tc->structs that satisfy protocol @p pd (a STRUCT_DECL row
 * struct_satisfies_protocol accepts), ascending: one test per row and
 * protocol per check, the rows appended since the last ask tested on the
 * ask. NULL when no list applies (before tc->satisfiers_live, or out of
 * memory): the caller tests every row itself. The list lives as long as the
 * check; a later ask may grow its rows, so a caller reads rows[k] afresh. */
typedef struct tc_satisfiers {
    const velo_ast_node_t *proto;
    int *rows;
    int n;
    int cap;
    int seen; /* rows of tc->structs tested */
} tc_satisfiers_t;
const tc_satisfiers_t *tc_protocol_satisfiers(tc_t *tc,
                                              const velo_ast_node_t *pd);
/* Release tc's satisfier lists. */
void tc_protocol_satisfiers_free(tc_t *tc);
/* Does every variant of sum @p sum satisfy protocol @p proto? Then a sum
 * value converts to the protocol: one representation ({tag, obj} natively, a
 * struct reference on the VM), dispatched by the variant's own methods. The
 * variants are read off their named_decl, stamped by every check. */
bool sum_satisfies_protocol(const velo_ast_node_t *sum,
                            const velo_ast_node_t *proto);

/* The hint a "expects <protocol>, got <struct>" diagnostic appends when the
 * ONLY thing keeping @p from from satisfying @p to is a method's receiver
 * spelling (`mut self` vs `self`): "; 'Counter.handle'
 * declares `mut self`, the slot `self`". Kept short -- the diagnostic buffer
 * is VELO_LANG_EVAL_ERROR_MAX bytes. Also a plain Dict/Set in its `shared`
 * form's slot. Fills @p buf (empty for any other pair) and returns it, so a
 * call site passes it straight to a "%s". */
const char *protocol_receiver_hint(type_t from, type_t to, char *buf,
                                   size_t cap);

/* ---- continued (defined in typecheck.c) ------------- */

void record_node_type(tc_t *tc, const velo_ast_node_t *node, type_t t);
/** Restamp an EMPTY literal inside @p n with the type @p t its join settled on;
 * defined in typecheck_expr_literal.c beside the joins. */
void adopt_join_type(tc_t *tc, const velo_ast_node_t *n, type_t t);
/* A field's or parameter's DEFAULT that is an empty list literal (`pos:
 * List[SourcePos] = []`) is checked without an expectation, so its own type
 * is a `List` with no element; once the default is accepted, record the
 * DECLARED type on it instead, so the VM stamps the list's element kind
 * (MAKE_LIST) -- the list outlives the default and is
 * appended to. Any other default is left alone. */
void type_empty_list_default(tc_t *tc, const velo_ast_node_t *dflt,
                             type_t declared);

void tc_check_param_default(tc_t *tc, const velo_ast_node_t *p, type_t pt);

type_t list_of(const type_t *elem);

type_t dict_of(const type_t *key, const type_t *val);

type_t chan_of(const type_t *elem);

type_t tuple_of_n(tc_t *tc, const type_t *const *elems, uint32_t n);
type_t type_uncontained(tc_t *tc, type_t t);

type_t struct_self_type(tc_t *tc, const velo_ast_node_t *sdecl);
/* The type of `self` in a method of @p sdecl: struct_self_type, except in a
 * monomorphized clone, where it is the generic instantiated at the clone's
 * arguments (`W[int]`), the form every other `W[int]` in the clone's body has
 * until the repoint walk. */
type_t method_self_type(tc_t *tc, const velo_ast_node_t *sdecl);

bool decl_has_value_tparams(const velo_ast_node_t *decl);

void validate_type_params(tc_t *tc, const velo_ast_node_t *decl,
                          size_t max_params);

type_t enum_type(const velo_ast_node_t *decl);

const type_t *elem_ptr(tc_t *tc, type_t t);

/* (typecheck_types_diag.c) Prefix the sticky error with @p fmt's context,
 * for a rule that reports through a shared check (a no-op unless failed). */
void tc_fail_context(tc_t *tc, const char *fmt, ...);
void tc_note(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
             const char *fmt, ...);
/* tc_note, but raised in a divergence re-check too (suppress_notes), and
 * once per position and text: for a note only a re-check can find (the loop
 * fixpoint's widening). */
void tc_note_once(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
                  const char *fmt, ...);
/* tc_note's twin at WARNING severity (same once-per-visit silences). */
void tc_warning(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
                const char *fmt, ...);
/* The constant-narrowing WARNING for one `@extern` parameter and the value
 * bound to it; typecheck_sig_inst.c's tc_extern_const_narrowing has the rule.
 */
void tc_extern_const_narrowing(tc_t *tc, const velo_ast_node_t *param,
                               const velo_ast_node_t *value);

bool assignable(type_t from, type_t to);
/** Do two function signatures agree on every parameter and the return
 *  (invariant, an `any` position a wildcard)? `mut` positions are not
 *  compared: type_join keeps the union of them. */
bool fn_sig_positions_eq(const struct sig_s *a, const struct sig_s *b);
/* (typecheck_types_diag.c): a function type's effect set AS A COMPARISON
 * READS IT -- every assignability, invariance, join and clone-fit test asks
 * this, never sig->effects directly. While tc_fx_probing (a settling copy
 * of the program, typecheck_impl) it is empty: a copy's stamps may still be
 * too small, and no effect may refuse a copy before its settle runs. */
extern VELO_THREAD_LOCAL bool tc_fx_probing;
uint8_t tc_fx_cmp(const struct sig_s *s);

const velo_ast_node_t *struct_lookup_any(const tc_t *tc, const char *name,
                                         uint32_t len);
/** Where struct_clashing_task found a clash: the shared local @c name, and
 *  @c at, the import that brings the task into the module seeing both (NULL
 *  when that module is the task's own). */
typedef struct {
    const char *name;
    uint32_t len;
    const velo_ast_node_t *at;
} tc_name_clash_t;
/** A struct that some module can reach under the same local name as task
 *  @p task (its real name or an import alias, in the task's module or any
 *  module that imports), or NULL; @p clash (may be NULL) says where. A struct
 *  and a task in two modules no module sees together do not clash. */
const velo_ast_node_t *struct_clashing_task(const tc_t *tc,
                                            const velo_ast_node_t *task,
                                            tc_name_clash_t *clash);

bool struct_is_monomorphized(const velo_ast_node_t *sdecl);

bool array_fence(tc_t *tc, type_t t, const velo_ast_node_t *at,
                 const char *what);

type_t type_join(tc_t *tc, type_t a, type_t b);

type_t type_from_rtype(tc_t *tc, const velo_lang_type_t *rt);

/* Record whether the binding @p name owns its handle (sym_flow_t.owns_handle).
 */
void sym_set_owns_handle(tc_t *tc, const char *name, uint32_t len, bool owns);
/* Whether a value of type @p t, stored into a `T | None` local, proves it
 * present (the `present` flow fact): anything but None or an optional. */
bool tc_value_present(type_t t);
/* Whether a `T | None` over @p payload rides the payload's null pointer
 * (docs/optional-design.md DEC-OPT-4 (a)): str, bytes, List / Dict / Set and
 * a uniform tuple. Its projection is the payload's descriptor marked
 * `nullable`; every other admitted payload is a TY_OPTIONAL record/cell.
 * Answered by the descriptor's velo_lang_type_rides_null_niche (type.h). */
bool tc_opt_rides_null_niche(type_t payload);
/* Set @p name's `present` fact (a declaration's initial value). */
void sym_set_present(tc_t *tc, const char *name, uint32_t len, bool present);
/* Narrow on the edge of condition @p cond where it evaluates to @p when:
 * every local a None test there proves present gets the `present` fact
 * (docs/optional-design.md DEC-OPT-7). True when it proved one. */
bool tc_narrow_cond(tc_t *tc, const velo_ast_node_t *cond, bool when);
/* Whether condition @p cond holds a None test tc_narrow_cond reads (by
 * shape: no name is looked up). */
bool tc_cond_tests_none(const velo_ast_node_t *cond);
/* The names an expression-level narrowing proved (the right operand of an
 * `and` / `or`, a conditional expression's arm), so it can be taken back
 * when the operand ends. */
#define TC_NARROW_SAVE_MAX 16
typedef struct {
    int idx[TC_NARROW_SAVE_MAX]; /* tc->syms indices */
    /* the field proof set at idx[i] (`present_fields` bit), 0 = the name */
    uint64_t field[TC_NARROW_SAVE_MAX];
    int n;
} tc_narrow_save_t;
void tc_narrow_enter(tc_t *tc, const velo_ast_node_t *cond, bool when,
                     tc_narrow_save_t *sv);
void tc_narrow_leave(tc_t *tc, const tc_narrow_save_t *sv);
/* Every `T | None` local proved present, unproved for a region that runs
 * elsewhere (a defer body), and proved again after it. */
#define TC_UNPROVE_MAX 64
typedef struct {
    int idx[TC_UNPROVE_MAX];
    bool name[TC_UNPROVE_MAX];       /* the name itself was proved */
    uint64_t fields[TC_UNPROVE_MAX]; /* its proved fields */
    int n;
} tc_unprove_save_t;
void tc_unprove_optionals(tc_t *tc, tc_unprove_save_t *sv);
void tc_reprove_optionals(tc_t *tc, const tc_unprove_save_t *sv,
                          const velo_ast_node_t *body);
/* The type a read of local @p s at IDENT @p node has: its payload T, stamped
 * (velo_ast_read_unwraps), when it is a `T | None` proved present. */
type_t tc_read_local(const velo_ast_node_t *node, const sym_t *s);
/* Whether a None test of a field of local @p s proves the field for the
 * reads that follow: @p s is frozen, unshared, and owns its object (an
 * immutable local bound to a fresh value or to a member of one; never a
 * parameter). */
bool tc_field_root_narrows(const sym_t *s);
/* Frees the unlinked node @p n at the end of the check (tc_t.retired); on
 * a failed append it is leaked (the check fails), never freed early. */
void tc_retire_node(tc_t *tc, velo_ast_node_t *n);
/* Drop every field proof (`present_fields`): at a `yield` the consumer runs
 * with what the generator handed out. A yield reaches it frozen (D10), but a
 * `mut self` call on a `mut` holder of it is not judged below `self` (the D4
 * residue, docs/mutability-design.md), so the consumer may still store to
 * it. */
void tc_unprove_fields(tc_t *tc);
/* The type a read of field @p idx of a local at ATTR @p node has, given the
 * field's type @p ft: its payload, stamped (velo_ast_read_unwraps), when it
 * is a `T | None` field proved present through a frozen binding
 * (`present_fields`); @p ft otherwise. */
type_t tc_read_field(tc_t *tc, const velo_ast_node_t *node, int idx, type_t ft);
/* `==` / `!=` at @p node with an optional operand (DEC-OPT-8): checks the
 * pair (an unwrapped read compared with None reads the optional again) and
 * answers true; false when neither side is an optional. */
bool tc_optional_eq(tc_t *tc, const velo_ast_node_t *node, type_t *l,
                    type_t *r);
/* A function VALUE (a task used as a value, a lambda) of type @p fn whose
 * signature carries a `T | None`: refused until a call through a function
 * value converts its arguments. True after reporting at @p at. */
bool tc_optional_func_refused(tc_t *tc, const velo_ast_node_t *at, type_t fn);
/* Whether `held | None` is no type (the one payload rule of
 * docs/optional-design.md DEC-OPT-3); the full message into @p buf. Readers:
 * the annotation (typecheck_annot.c) and tc_refuse_optional_binding. */
bool tc_optional_payload_refused(type_t held, char *buf, size_t cap);
/* At a generic call: refuse, at @p call, binding @p var to @p bound when
 * @p sig spells `var | None` and `bound | None` is no type. */
bool tc_refuse_optional_binding(tc_t *tc, const velo_ast_node_t *call,
                                const velo_ast_node_t *callee,
                                const tc_sig_t *sig, const velo_ast_node_t *var,
                                type_t bound);
/* The struct twin, where an instantiation is formed (record_struct_binding):
 * refuse, at @p at, a type argument whose `T | None` field is no type. */
bool tc_refuse_struct_optional_binding(tc_t *tc, const velo_ast_node_t *at,
                                       const velo_ast_node_t *sdecl,
                                       const type_t *tuple, int nt);
/* The channel twin (typecheck_types_proto.c): refuse, at @p at, an
 * instantiation whose substituted field holds a channel of an element that
 * cannot be one (a field `Chan[T]` at T = Socket). *walked: the walk ran and
 * passed, so the instance need not be walked again. */
bool tc_refuse_struct_chan_binding(tc_t *tc, const velo_ast_node_t *at,
                                   const velo_ast_node_t *sdecl,
                                   const type_t *tuple, int nt, bool *walked);
/* An optional is admitted only as a local, a parameter or a return
 * (docs/optional-design.md section 3): refuse @p t when it holds one
 * BELOW its top level, once, at the innermost annotation (@p at) that does.
 * True after reporting. Out of the annotation TU on purpose: the recursion
 * through ty_from_annotation keeps its frame small. */
bool tc_refuse_nested_optional(tc_t *tc, const velo_ast_node_t *at,
                               const type_t *t);
/* The suffix an operator's refusal appends when @p operand is an
 * unproved `T | None` (names the local when it is one). */
void tc_optional_test_hint(const velo_ast_node_t *operand, char *buf,
                           size_t cap);
/* That suffix in @p buf when @p t is a `T | None`, else "": for a refusal
 * whose operand type may be an unproved optional. */
const char *tc_optional_hint_if(type_t t, const velo_ast_node_t *operand,
                                char *buf, size_t cap);
void sym_define(tc_t *tc, const char *name, uint32_t len, type_t ty,
                bool annotated, bool mutable);

/** sym_define that always makes a NEW entry (a lambda parameter);
 *  popped by restoring nsyms. */
void sym_define_shadow(tc_t *tc, const char *name, uint32_t len, type_t ty,
                       bool annotated, bool mutable);

/** true (and fails) when @p now would retype the local @p cur
 *  that a declared, still-armed defer body reads. */
bool fail_defer_retype(tc_t *tc, const velo_ast_node_t *at, const sym_t *cur,
                       type_t now);

/** sym_define at the binding node @p at, refusing a defer-pinned retype. */
void sym_define_at(tc_t *tc, const velo_ast_node_t *at, const char *name,
                   uint32_t len, type_t ty, bool annotated, bool mutable);

const tc_sig_t *sig_lookup_any(const tc_t *tc, const char *name, uint32_t len);

void mret_widen(tc_t *tc, const velo_ast_node_t *m, type_t ret);

bool method_ret_inferable(const velo_ast_node_t *sdecl,
                          const velo_ast_node_t *m);

bool name_eq(const velo_ast_node_t *n, const char *s);

bool type_has_var(const type_t *t);
bool type_has_any(const type_t *t);

const char *decl_name(const velo_ast_node_t *d, uint32_t *len);

bool garg_tuple_same(const tc_garg_t *a, const tc_garg_t *b, int n);

void garg_from_types(const type_t *tuple, int nt, tc_garg_t *out);

void mark_widen(const velo_ast_node_t *node, type_t from, type_t to);

bool match_is_total(const velo_ast_node_t *m);

void check_block(tc_t *tc, const velo_ast_node_t *block);

/* ---- continued (defined in typecheck.c) ------------- */

const char *derived_task_lex(tc_t *tc, const velo_ast_node_t *decl,
                             const char *role);

const char *refine_of_task_lex(tc_t *tc, const velo_ast_node_t *ref);

const velo_ast_node_t *struct_invariant(const velo_ast_node_t *sd);

const char *invariant_ctor_task_lex(tc_t *tc, const velo_ast_node_t *sd);

bool ctor_table_has_room(tc_t *tc, int need, const velo_ast_node_t *at);

const char *invariant_from_task_lex(tc_t *tc, const velo_ast_node_t *sd);

const char *invariant_to_base_task_lex(tc_t *tc, const velo_ast_node_t *sd);

type_t check_task_sig_call(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *callee, const tc_sig_t *sig,
                           const tc_garg_t *explicit_args, int nexplicit);

bool user_owns_refine_error(const tc_t *tc);

int eq_class(type_t t);

void subst_self(velo_ast_node_t *n, const char *name, uint32_t len);

bool node_is_self(const velo_ast_node_t *n);

/* ---- the recorded-type arena (typecheck_record.c) and its Debug audit
 * (typecheck_audit.c) ---------------------------------------------------- */

/* An owned arena of the public type descriptors recorded on AST nodes. Each
 * descriptor is individually allocated (like tc.type_pool) and freed together
 * by velo_lang_typeinfo_free. */
struct velo_lang_typeinfo {
    velo_lang_type_t **items;
    size_t count;
    size_t cap;
    /* Owned tuple per-position arrays (velo_lang_type_t.elems), freed with
     * the descriptors. */
    const velo_lang_type_t ***arrs;
    size_t narrs;
    size_t arrs_cap;
    /* Owned array/tensor shape vectors (velo_lang_type_t.dims), freed with the
     * descriptors. A SECOND pool rather than a reuse of `arrs`: the element
     * types are freed as `velo_lang_type_t **` and these as `int64_t *`, and
     * one pool of `void *` would have made the two indistinguishable at the
     * only place that matters. */
    int64_t **dims_pool;
    size_t ndims_pool;
    size_t dims_pool_cap;
};

#ifndef NDEBUG
/* How many recorded stamps under @p program hold an unresolved position the
 * audit does not excuse (typecheck_audit.c); 0 for a clean check. */
size_t tc_stamp_audit(const velo_ast_node_t *program,
                      const velo_lang_typeinfo_t *ti);
#endif

#endif /* VELO_LANG_TYPECHECK_SEAM_TYPES_H */
