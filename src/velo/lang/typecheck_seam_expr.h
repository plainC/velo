/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_seam_expr.h
 * @brief Cross-TU declarations and shared types of the checker's symbol, flow,
 * call, expression and statement TUs.
 *
 * A part of the checker's cross-TU seam, split out of typecheck_internal.h,
 * which includes it at its end: a checker TU includes
 * "velo/lang/typecheck_internal.h" and sees these declarations.
 */

#ifndef VELO_LANG_TYPECHECK_SEAM_EXPR_H
#define VELO_LANG_TYPECHECK_SEAM_EXPR_H

#include "velo/lang/typecheck_internal.h"

/* ---- the checker's own cross-file seam --------------------- *
 *
 * typecheck.c was split by concern into typecheck.c (the scratch pools, the
 * type-descriptor projection and the program driver), typecheck_types.c (the
 * type algebra: constructors) with typecheck_types_diag.c (spelling,
 * diagnostics, assignability), typecheck_types_lookup.c (name lookups) and
 * typecheck_types_proto.c (hashability, protocols, join), typecheck_annot.c
 * (annotation resolution) with typecheck_annot_reach.c (task-boundary reach
 * walks) and typecheck_annot_subst.c (generic unification/substitution),
 * typecheck_sym.c (the per-task symbol table), typecheck_sig.c (constants,
 * struct constructors,
 * @native calls) with typecheck_sig_inst.c (generic instantiation records) and
 * typecheck_sig_call.c (task-signature call binding, method rewrites),
 * typecheck_call.c (check_call and the special call forms) with
 * typecheck_call_tensor.c (tensor views/kernels), typecheck_call_method.c
 * (method calls) and typecheck_call_builtin.c (builtin calls),
 * typecheck_expr.c (spawn, check_expr, the expression switch) with
 * typecheck_expr_ops.c (equality, operators), typecheck_expr_literal.c
 * (literals, lambdas, joins) and typecheck_expr_errors.c (the postfix `!`,
 * await_fault_view) and typecheck_stmt.c (check_stmt, check_block)
 * with typecheck_stmt_assign.c (assignment targets), typecheck_stmt_pattern.c
 * (patterns, refinement guards) and typecheck_stmt_flow.c (loop stack,
 * divergence). The checker is
 * mutually recursive, so the helpers one file calls from another are declared
 * here; each one's doc comment is on its definition unless it is given here. */

/* How many constructor-table entries ONE declaration can mint: a refinement's
 * `.of` is one, and an invariant-carrying struct is up to three — the checked
 * constructor plus a derived pair's two conversions. */
#define VELO_TC_CTORS_PER_DECL 3

/* The most POSITIONAL arguments an `Array[…]` / `Tensor[…]` bracket can carry:
 * a storage format and a length/shape. The `device=` keyword rides beside
 * them and is not counted here. */
enum { TC_BRACKET_MAX_POS = 2 };
/* The bracket's whole argument vector, positionals and keyword together, plus
 * one slot so an over-long bracket still reaches the per-surface "too many"
 * message rather than being truncated into a legal one. */
enum { TC_BRACKET_MAX_ARGS = TC_BRACKET_MAX_POS + 2 };

/* Ask every row of the query below about the merged program's FLAT symbol
 * space rather than about one module's namespace. */
#define VELO_TC_ANY_MODULE (-1)

/* A snapshot of the symbol table at a merge point. The table only APPENDS or
 * MODIFIES-IN-PLACE inside a task (nsyms pops only for a lambda's own params),
 * so entries below the snapshot count stay index-aligned across paths. */
typedef struct {
    sym_t *syms; /* malloc'd copy (NULL when empty) */
    int nsyms;
} sym_snap_t;

/* THE JUMP EDGES OF ONE LOOP. A `break`/`continue` leaves the
 * body with whatever the symbol table holds AT THE JUMP -- a handle it moved,
 * a name it bound, a held type it rebound -- and that state reaches a real
 * program point: the loop head for a `continue`, the code after the loop for
 * a `break`. The branch merges (IF/MATCH/SELECT) leave a diverging arm out of
 * their join (correct for THEIR join), so without this fold the
 * state was dropped outright and a Socket moved into a spawn on a `continue`
 * path read as live at the top of the next iteration.
 *
 * Each jump folds its state (sym_merge, the ordinary join of two live paths)
 * into its TARGET loop's accumulator -- the loop it names, not merely
 * the innermost (flow_loop_edge_record). The loop arm then joins the continue
 * fold with the body's fall-through end to form the back edge, which drives
 * the re-check (flow_loop_back_edge), and joins the break fold into the
 * post-loop state (flow_loop_edges_finish). A `return`/`fail` reaches
 * neither and stays dropped.
 *
 * @c entry_nsyms is the table size at the loop's entry snapshot, the
 * index-aligned prefix every edge shares; @c outer_depth the block depth
 * OUTSIDE the body, so a `defer` pin armed inside the body (it has run once
 * the jump leaves) is cleared from the folded state. */
typedef struct tc_loop_edges {
    sym_snap_t cont;
    bool have_cont;
    sym_snap_t brk;
    bool have_brk;
    int entry_nsyms;
    int outer_depth;
} tc_loop_edges_t;

/* THE EXIT ACCUMULATOR OF ONE ARMED DEFER (DEC-743-2;
 * docs/checker-flow-design.md 2.3). A `defer:` body runs on EVERY exit edge
 * that leaves its block after it is armed, not only on the fall-through, so the
 * re-check for a handle moved after the defer was declared
 * (check_defer_reads_for_moved) must see the JOIN of the states at all of them:
 * a move followed by `return` / `break` / `fail` ran the body on a moved handle
 * while the fall-through state, the only one checked before, showed it live (or
 * revived).
 *
 * The accumulator starts EMPTY when the defer is armed (an exit taken before
 * that never runs it), every exit that runs the defer folds its state into
 * it (flow_exit), and at the block's end the fall-through state joins it too
 * (flow_defer_check, which runs the re-check against the result).
 * @c arm_loops is tc->n_loops at arming (a break/continue runs it only when
 * its target loop encloses the defer); @c entry_nsyms the table size at
 * arming, the index-aligned prefix every folded state shares. */
typedef struct tc_defer_acc {
    const velo_ast_node_t *defer; /* the DEFER; flag set: an errdefer */
    int arm_loops;
    int entry_nsyms;
    sym_snap_t acc;
    bool have; /* acc holds at least one folded state */
} tc_defer_acc_t;

/* One open check_block frame's armed defers, in arming order. Frames link
 * OUTWARD through @c outer (tc_t::defer_scope is the innermost). */
typedef struct tc_defer_scope {
    tc_defer_acc_t *accs;
    int n;
    int cap;
    struct tc_defer_scope *outer;
} tc_defer_scope_t;

/* Which exit edge flow_exit is folding: which armed defers it runs
 * (docs/lang/README.md, "defer: runs a block at every exit"). */
typedef enum {
    TC_EXIT_RETURN, /* a `return` (the ok exit): every armed `defer` */
    TC_EXIT_ERROR,  /* a `fail` / a propagating `!`: defers and errdefers */
    TC_EXIT_JUMP,   /* a `break` / `continue`: the defers inside its target */
    /* A CANCEL observed at a park: every armed `defer` and
     * `errdefer` (README, "A cancelled task runs its cleanup"). Whether the
     * position IS a park, and which of the armed defers its chain still runs,
     * is the shared cancel plan's answer, read after the check
     * (tc_check_cancel_moves) -- so this kind records a pending exit instead
     * of folding into the accumulator. */
    TC_EXIT_CANCEL
} tc_exit_kind_t;

/* One binding `h = spawn f()` of a fallible task's handle, whose name must be
 * read somewhere in the body @c decl (tc_check_spawn_handles). */
typedef struct tc_spawn_handle {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *stmt;
    type_t ty;
    uint16_t mod; /* the module that wrote the body (a diagnostic's file) */
} tc_spawn_handle_t;

/* One pending CANCEL exit: at the position @c at in the body
 * @c decl, the armed defer @c defer reads @c read, a name moved into a
 * spawned task at line @c moved_line. An error iff the cancel plan lists a
 * park at @c at whose chain runs @c defer (tc_check_cancel_moves). */
typedef struct tc_cancel_pending {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *at;
    const velo_ast_node_t *defer;
    const velo_ast_node_t *read;
    uint32_t moved_line;
    /* A FAULT exit instead (flow_fault_at): an error iff the fault plan's
     * row for @c at heads a chain that runs @c defer. */
    bool fault;
} tc_cancel_pending_t;

/* THE LOOP FIXPOINT (docs/checker-flow-design.md 2.4). A
 * loop body is checked under head(k), the entry met with every back edge so
 * far, until a pass weakens nothing (flow_loop_fixpoint): a fact can drop
 * one hop per iteration (`p = q; q = -5` loses p's refinement on the SECOND
 * trip), so one re-check is not enough. TC_LOOP_PASS_CAP passes in, every
 * name the loop writes loses the facts a read carries along a chain (its
 * refinement; flow_widen has the rule), so a long chain stops asking;
 * TC_LOOP_PASS_BUDGET bounds the
 * re-check passes of one loop NEST (nested loops multiply them) and refuses
 * the program past it. */
#define TC_LOOP_PASS_CAP 8
#define TC_LOOP_PASS_BUDGET 64

/* One loop for flow_loop_fixpoint. @c recheck runs ONE re-check pass under
 * the current table (the head): the loop's head (a WHILE's condition, a
 * FOR's loop variables) and then its body, pushed on the loop stack. */
typedef struct tc_loop_fix {
    const velo_ast_node_t *loop; /* the WHILE / FOR: its subtree is the
                                    write set widening reads */
    tc_loop_edges_t *edges;
    const sym_snap_t *entry;
    bool body_falls_through; /* !block_diverts(body) */
    void (*recheck)(tc_t *tc, void *ctx);
    void *ctx;
} tc_loop_fix_t;

/* What a write to an existing binding is (flow_rebind, the `rebind` column
 * of TC_FLOW_FACTS). */
typedef enum {
    TC_REBIND_DEFINE,   /* sym_define over a live name (a fresh binding) */
    TC_REBIND_FIXED,    /* `x = e` to an ANNOTATED local, validated */
    TC_REBIND_INFERRED, /* `x = e` to an unannotated local, re-typed */
    TC_REBIND_WRITE     /* any write (`=`, `+=`), before its arm */
} tc_rebind_how_t;

typedef struct {
    tc_rebind_how_t how;
    type_t ty;      /* the new type (DEFINE, INFERRED) */
    bool annotated; /* the new binding's (DEFINE) */
    bool owns;      /* the site proved it owns its handle (FIXED, INFERRED) */
    /* The `site` rule: the new value's tc_expr_frozen answer
     * (+ its origin) and whether it is a chain into a borrowed root. Zero on
     * a plain DEFINE (the binding site sets them after: sym_set_frozen). */
    bool frozen;
    const velo_ast_node_t *frozen_origin;
    bool borrowed;
    /* The same for the members (docs/mutability-design.md 1.3, 1.7) and the
     * DEC-802-9 sharing marks: tc_rebind_frozen copies them all. */
    bool interior_frozen;
    const velo_ast_node_t *interior_origin;
    const velo_ast_node_t *owned_below;
    bool shared;
    bool members_shared;
    bool key_changeable;
    tc_reach_t reach;
    const velo_ast_node_t *fn_src;
    bool present; /* the new value is not optional (tc_value_present) */
} tc_rebind_t;

/* The illegal-use kinds a STRUCT INVARIANT's predicate can commit
 * — one enum so the caller can say which, discriminatingly, instead
 * of one message that fits four different mistakes badly. */
typedef enum {
    INV_USE_OK = 0,
    INV_USE_BARE_SELF,     /* `self` not read through one of its own fields */
    INV_USE_NO_SUCH_FIELD, /* `self.nope` */
    INV_USE_BYREF_FIELD,   /* `self.xs` — a field carried by REFERENCE */
    INV_USE_NESTED,        /* `self.inner.x` — a read THROUGH a field */
    INV_USE_INDEX          /* `self[0]` / `self.xs[0]` */
} inv_use_t;

/* Defined in typecheck.c. */
tc_garg_t *tc_gargs_push(tc_t *tc);
void tc_gargs_pop(tc_t *tc);
tc_dimocc_t *tc_dimocc_push(tc_t *tc);
void tc_dimocc_pop(tc_t *tc);
velo_bind_result_t *tc_bindres_push(tc_t *tc);
void tc_bindres_pop(tc_t *tc);

/* Defined in typecheck_types.c, typecheck_types_diag.c,
 * typecheck_types_lookup.c and typecheck_types_proto.c. */
const type_t *intern(tc_t *tc, type_t t);
const tc_sig_t *intern_sig(tc_t *tc, const tc_sig_t *s);
type_t set_of(const type_t *elem);
type_t chan_req_of(const type_t *elem, const type_t *reply);
bool chan_is_request(type_t t);
type_t array_of(velo_dtype_t d, int64_t alen);
type_t tensor_of(velo_dtype_t d, const int64_t *dims, uint8_t ndim);
int64_t tensor_static_elems(type_t t);
uint8_t tensor_dynamic_axes(const type_t *t);
bool tensor_bcast_axis(int64_t la, int64_t ra, int64_t *out);
/* numpy's broadcast of two tensor types (trailing alignment, then
 * tensor_bcast_axis per axis); documented at the definition. */
bool tensor_bcast_types(type_t l, type_t r, type_t *out, uint8_t *axis);
/* Defined in typecheck_expr_ops.c: the elementwise tensor operators' rule
 * (also the one `maximum` / `minimum` apply, through `+`). */
type_t check_tensor_binary(tc_t *tc, const velo_ast_node_t *node,
                           velo_token_kind_t op, type_t l, type_t r);
bool type_has_dim_var(const type_t *t);
type_t array_elem_type(type_t a);
type_t tuple_of(const type_t *elem);
bool const_int_index(const velo_ast_node_t *e, int64_t *out);
/* Tuple positions read more than once (ordering, a call's `*t`): is @p e a
 * name, literal, field, constant-index read or tuple literal of those, and a
 * fresh copy of its position @p i (up to 16). */
bool tc_tuple_operand_pure(const velo_ast_node_t *e);
velo_ast_node_t *tc_tuple_pos(const velo_ast_node_t *x, uint32_t i);
/* Literal-only `"...".format(args)` / `"..." % args` (typecheck_format.c):
 * rewritten in place to the f-string concatenation and re-checked; str. */
type_t tc_format_method(tc_t *tc, const velo_ast_node_t *node);
type_t tc_format_percent(tc_t *tc, const velo_ast_node_t *node);
type_t future_of(const type_t *elem);
type_t struct_type(const velo_ast_node_t *decl);
type_t tvar_of(const velo_ast_node_t *param);
bool is_builtin_type_name(const char *s, uint32_t n);
bool tparam_is_value(const velo_ast_node_t *p);
bool reject_multi_arg_bracket(tc_t *tc, const velo_ast_node_t *n, type_t base);
const velo_ast_node_t *tparam_lookup(const velo_ast_node_t *scope,
                                     const char *name, uint32_t len);
type_t protocol_type(const velo_ast_node_t *decl);
type_t sum_type(const velo_ast_node_t *decl);
type_t deref_or_any(const type_t *p);
const char *kind_name(ty_kind_t k);
const char *module_path(const tc_t *tc, uint16_t mod);
const velo_ast_node_t *const_lookup_any(const tc_t *tc, const char *name,
                                        uint32_t len);
const velo_ast_node_t *module_member_const(const tc_t *tc, int mod,
                                           const char *name, uint32_t len);
/* Is @p call Python's `%`-args form of a `logging` call (`log.info("x=%s",
 * x)`): @p callee is a task or method of the stdlib `logging` module and the
 * first argument a `%` string literal followed by another positional one?
 * The surplus-argument diagnostic then names the f-string; read at the task
 * binder (typecheck_sig_call.c) and the method arity check
 * (typecheck_call_method.c). */
bool tc_logging_percent_args(const tc_t *tc, const velo_ast_node_t *call,
                             const velo_ast_node_t *callee);
const tc_sig_t *module_member_sig(const tc_t *tc, int mod, const char *name,
                                  uint32_t len);
const velo_ast_node_t *tc_pattern_struct_decl(const tc_t *tc,
                                              const velo_ast_node_t *pt);
const velo_ast_node_t *enum_member_lookup(const velo_ast_node_t *edecl,
                                          const char *name, uint32_t len);
bool struct_in_sum(const velo_ast_node_t *sum, const velo_ast_node_t *sdecl);
/* Does `.deepcopy()` take a receiver of type @p t (typecheck_call_method.c)? */
bool type_deepcopies(type_t t);
bool hashable_key_ok(tc_t *tc, type_t e, const velo_ast_node_t *at,
                     const char *what);
bool set_element_ok(tc_t *tc, type_t e, const velo_ast_node_t *at);
bool chan_elem_boundary_ok(tc_t *tc, type_t e, const velo_ast_node_t *at);
/* The checker's kind projected onto the public velo_lang_type_kind_t (the
 * one projection the recorded types use, typecheck.c) — how a checker rule
 * asks a table keyed on public kinds, e.g. the crossing table (crossing.h). */
velo_lang_type_kind_t tc_project_kind(ty_kind_t k);
/* The crossing-table row (crossing.h) of @p t. An optional crosses as its
 * payload does (docs/optional-design.md DEC-OPT-11), so a `str | None` is
 * the STRING row; every crossing-row question asks this, never
 * tc_project_kind of an optional's kind. */
velo_lang_cross_row_t tc_cross_row_of(type_t t);
bool is_number(type_t t);
bool type_is_strable(type_t t);
bool type_holds_array(type_t t);
bool type_renders_handle(type_t t);
/* Can no value of type @p t hold a Socket, a File or an `@extern` handle?
 * A word, a str, an enum; a List / Set / Dict / optional of such; a
 * non-generic struct or sum whose every field and variant is such. False
 * for anything else, a recursive or very deep type included (typecheck_sig.c).
 * Read by the spawn lend's "a call that keeps nothing" rule. */
bool tc_type_holds_no_handle(tc_t *tc, type_t t);
bool is_int_like(ty_kind_t k);
type_t join_literal_elem(tc_t *tc, type_t acc, type_t e, bool first);

/* Defined in typecheck_annot.c. */
size_t index_arity(const velo_ast_node_t *n);
const velo_ast_node_t *index_arg(const velo_ast_node_t *n, size_t k);
bool tensor_static_index_ok(tc_t *tc, type_t a, const velo_ast_node_t *at,
                            const velo_ast_node_t *sub, bool *is_view);
type_t tensor_view_drop_axes(type_t a, size_t k);
bool bracket_split_device(tc_t *tc, const velo_ast_node_t *const *args,
                          size_t nargs, const char *what,
                          const velo_ast_node_t *pos[TC_BRACKET_MAX_POS],
                          size_t *npos, uint8_t *device);
type_t tensor_from_bracket(tc_t *tc, const velo_ast_node_t *at,
                           const velo_ast_node_t *dt,
                           const velo_ast_node_t *shape, uint8_t device,
                           bool *ok);
type_t array_from_bracket(tc_t *tc, const velo_ast_node_t *at,
                          const velo_ast_node_t *dt, const velo_ast_node_t *len,
                          uint8_t device, bool *ok);
/* Defined in typecheck_annot_subst.c. */
void unify(type_t pat, type_t arg, tvar_binding_t *b, int *nb);
type_t binding_for(const velo_ast_node_t *var, const tvar_binding_t *b, int nb);
type_t iter_elem_type(tc_t *tc, type_t it, const velo_ast_node_t *at,
                      const char *what, bool allow_chan);
void record_call_kind(tc_t *tc, const velo_ast_node_t *call,
                      velo_ast_call_kind_t kind);
void record_named_decl(tc_t *tc, const velo_ast_node_t *node,
                       const velo_ast_node_t *decl);
void record_resolved_decl(tc_t *tc, const velo_ast_node_t *node,
                          const velo_ast_node_t *decl);
/* Defined in typecheck_sig_call.c. */
/* True when `decl` is the program-entry task: the top-level `main` of the
 * main module (mod_id 0). A struct method named `main`, or an imported
 * module's own `main`, is not. The one checker copy of the predicate (read
 * by the entry-signature rule in typecheck.c and by tc_reject_entry_main_use);
 * codegen's is_main_task and vm.c keep their per-layer twins. */
bool tc_decl_is_entry_main(const velo_ast_node_t *decl);
/* The entry `main` is never called,
 * spawned, or taken as a value -- it runs once, as the program's entry.
 * Fails tc at `use` and returns true when `decl` is the entry; `how` names
 * the use ("called or spawned" / "used as a value"). Read at the three sites
 * a task name resolves to its declaration: check_task_sig_call (every flat,
 * dotted and generic call, and a spawn's callee), the flat task-as-value
 * IDENT arm of check_expr, and its dotted module-member twin (an imported
 * module reaching the entry through an import cycle). */
bool tc_reject_entry_main_use(tc_t *tc, const velo_ast_node_t *use,
                              const velo_ast_node_t *decl, const char *how);
/* a body-less task (`@extern` / `@native`) read as a function
 * value (assignment, argument, container element, field, return, lambda
 * capture: every place a bare task name becomes a value) is refused -- the
 * VM's call through it returned a silent zero. Fails tc at `use` and returns
 * true for such a decl; read at the same two sites as
 * tc_reject_entry_main_use (flat IDENT arm and the dotted module member). */
bool tc_reject_bodyless_task_value(tc_t *tc, const velo_ast_node_t *use,
                                   const velo_ast_node_t *decl);
/* a GENERATOR task read as a function value is refused, at the
 * same two sites as tc_reject_bodyless_task_value. A call of it still works
 * (the call site picks lazy `for` or an eager collect). */
bool tc_reject_generator_value(tc_t *tc, const velo_ast_node_t *use,
                               const velo_ast_node_t *decl);
/* Defined in typecheck_sym.c. */
bool check_parallel_body_sync(tc_t *tc, const velo_ast_node_t *loop,
                              const velo_ast_node_t *body);
bool parallel_iterable_is_sized(type_t it);
const velo_ast_node_t *parallel_tail_check(tc_t *tc,
                                           const velo_ast_node_t *loop,
                                           const velo_ast_node_t *body);
void parallel_bind_result(tc_t *tc, const velo_ast_node_t *node,
                          const char *name, uint32_t len,
                          const velo_ast_node_t *result_type);
/* Is a parallel for body being checked (its iterations run apart from the
 * enclosing task, so nothing in it may exit to that task: `return`, `fail`,
 * a postfix `!`)? */
bool tc_in_parallel_body(const tc_t *tc);
bool reject_parallel_outer_write(tc_t *tc, const sym_t *s,
                                 const velo_ast_node_t *at, const char *name,
                                 uint32_t len);
bool reject_parallel_outer_alias(tc_t *tc, const velo_ast_node_t *init,
                                 type_t ty, const velo_ast_node_t *at);
bool reject_parallel_outer_mutator(tc_t *tc, const sym_t *s,
                                   const velo_ast_node_t *at);
void check_mutation_root(tc_t *tc, const velo_ast_node_t *target,
                         const velo_ast_node_t *at);
/* (door D4): a call of the `mut self` method (or protocol
 * slot) @p m on the receiver expression @p recv mutates that receiver, so
 * it is check_mutation_root on @p recv with a message naming @p m. */
void check_receiver_mutation(tc_t *tc, const velo_ast_node_t *recv,
                             const velo_ast_node_t *at,
                             const velo_ast_node_t *m);
void reject_const_mutation(tc_t *tc, const velo_ast_node_t *target,
                           const velo_ast_node_t *at);

bool handle_expr_owns(tc_t *tc, const velo_ast_node_t *e);
bool sym_read_blocked(tc_t *tc, const sym_t *s, const velo_ast_node_t *node);
/** DEC-1573-1 (b): tc_fail's and returns true when @p s lends a field to a
 *  task of its open Domain block (sym_flow_t.lent) and @p node, a use of
 *  @p s, is not a read of a field it does not lend. */
bool tc_lend_use_blocked(tc_t *tc, const sym_t *s, const velo_ast_node_t *node);
/** The field read @p attr (an ATTR): true after reporting when it reads a
 *  field its base name lends; otherwise marks the base as a field read the
 *  lend allows (tc_t.lend_field_read) and returns false. */
bool tc_lend_field_blocked(tc_t *tc, const velo_ast_node_t *attr);

/** record @p ty as the concrete type the local @p name holds
 *  (see sym_flow_t.has_conc). No-op when the name is not bound. */
void sym_set_concrete(tc_t *tc, const char *name, uint32_t len, type_t ty);

/** note that @p name was written after its declaration. */
void tc_conc_kill(tc_t *tc, const char *name, uint32_t len);

/** may a capture walk trust @p s's held concrete type? Not inside
 *  a loop body or a `defer` body or a `while` condition (each runs at a
 *  point other than the one the checker is at), and not for a name written
 *  since its declaration. */
bool tc_conc_usable(const tc_t *tc, const sym_t *s);
const tc_sig_t *sig_of_decl(const tc_t *tc, const velo_ast_node_t *decl);
const char *declared_kind_of_except(const tc_t *tc, const char *name,
                                    uint32_t len, const velo_ast_node_t *except,
                                    int mod);
const tc_sig_t *sig_lookup(const tc_t *tc, const char *name, uint32_t len);

/* Defined in typecheck_flow.c: every edge operation over the flow facts
 * (the rules are the columns of TC_FLOW_FACTS). */
void sym_snap(tc_t *tc, sym_snap_t *snap);
void sym_restore(tc_t *tc, const sym_snap_t *snap);
void sym_snap_free(sym_snap_t *snap);
/** Join the CURRENT table (one live path's exit) with @p other (another
 *  mutually-exclusive live path's exit), every fact by its row's `join` and
 *  `one_sided` rules. @p entry_count is the table size at the branch point:
 *  entries below it are index-aligned, the rest are matched by name. True
 *  when a fact whose row `weakens` went down (a loop body must be re-checked
 *  under the merged state). */
bool sym_merge(tc_t *tc, const sym_snap_t *other, int entry_count);
/** After a defer body: each OUTER name's flow record @p post (the body's
 *  exit) against @p entry (the body's entry), by the `defer_exit` rules. */
void flow_defer_exit(sym_flow_t *post, const sym_flow_t *entry);
/** Leaving every block at depth >= @p depth (its end, or a jump out of it):
 *  every entry of the table, by the `scope_exit` rules. */
void flow_leave_scope(tc_t *tc, int depth);
/** A write to an existing binding, by the `rebind` rules. */
void flow_rebind(sym_flow_t *f, const tc_rebind_t *r);
/** Fold the CURRENT table (the state at a `break`/`continue`) into @p e's
 *  break or continue accumulator; the table is left as it was. */
void flow_loop_edge_record(tc_t *tc, tc_loop_edges_t *e, bool is_break);
/** Make the current table the loop's BACK EDGE: the body's fall-through end
 *  (when @p body_falls_through) joined with every `continue` edge; with
 *  neither, the @p entry state stands in for it. */
void flow_loop_back_edge(tc_t *tc, bool body_falls_through,
                         const tc_loop_edges_t *e, const sym_snap_t *entry);
/** Fold the loop's `break` edges into the post-loop state (the current
 *  table) and free both accumulators. */
void flow_loop_edges_finish(tc_t *tc, tc_loop_edges_t *e);
/** Iterate a loop to its FIXPOINT. Call after pass 1 with
 *  the current table at the body's end; leaves the loop's exit state (the
 *  last pass's back edge), which the caller joins with the entry and the
 *  breaks. Widens at TC_LOOP_PASS_CAP, refuses past
 *  TC_LOOP_PASS_BUDGET. */
void flow_loop_fixpoint(tc_t *tc, const tc_loop_fix_t *fx);
/** Arm @p defer in the innermost open block (tc->defer_scope): its exit
 *  accumulator starts empty here. */
void flow_defer_arm(tc_t *tc, const velo_ast_node_t *defer);
/** An exit edge of kind @p kind leaves here, at the escaping node @p at:
 *  fold the CURRENT table into the accumulator of every armed defer it runs.
 *  @p target_loop is a TC_EXIT_JUMP's target (its tc->loops index); the
 *  table is left as it was. An escape is also where a Domain it leaves is
 *  joined, so it is a CANCEL position too (flow_park). TC_EXIT_CANCEL
 *  folds nothing: it records the pending cancel exits. */
void flow_exit(tc_t *tc, tc_exit_kind_t kind, int target_loop,
               const velo_ast_node_t *at);
/** A cancel may be observed at @p at (a position the cancel plan may key a
 *  park on), with the CURRENT table: flow_exit(TC_EXIT_CANCEL).
 *  */
void flow_park(tc_t *tc, const velo_ast_node_t *at);
/** The first IDENT under the defer body @p body that reads a handle moved
 * into a spawned task, or NULL. @p is_moved answers for a
 * SPELLING that resolves to an outer binding; a name the body binds itself (a
 * lambda parameter or a comprehension variable; a `for` target or `let`
 * in the body is NOT a shadow, see typecheck_flow.c) is a different binding
 * and is skipped. The ONE walker both the
 * ordinary-exit re-check (check_defer_reads_for_moved) and the cancel edge
 * (flow_park_in) read. */
const velo_ast_node_t *flow_defer_moved_read(const velo_ast_node_t *body,
                                             bool (*is_moved)(const void *ctx,
                                                              const char *name,
                                                              uint32_t len),
                                             const void *ctx);
/** A built-in FAULT may be raised while the statement @p at runs, with the
 *  CURRENT table: every armed defer and errdefer that reads a moved handle
 *  records a pending FAULT exit (docs/defer-on-cancel-design.md §10),
 *  resolved by tc_check_cancel_moves against the shared fault plan. */
void flow_fault_at(tc_t *tc, const velo_ast_node_t *at);
/** After the recording check: resolve every pending CANCEL
 *  exit against the shared cancel plan (cancel_plan.h) of its body, and
 *  report the first whose park's chain runs the defer on the moved name;
 *  then every pending FAULT exit against the fault plan (fault_plan.h). */
void tc_check_cancel_moves(tc_t *tc, const velo_ast_node_t *program);
/** At the end of @p d's block (its defers go LIFO, as they run): run @p check
 *  on its body under the join of its accumulator, the fall-through and
 *  @p later (when @p *have_later: the state after the later-armed defers
 *  ran), leave its end in @p later, restore the table. @p check also gets the
 *  table size when @p d was armed. */
void flow_defer_check(tc_t *tc, tc_defer_acc_t *d, sym_snap_t *later,
                      bool *have_later,
                      void (*check)(tc_t *tc, const velo_ast_node_t *body,
                                    int arm_nsyms));
/** Free every accumulator of @p ds (its block has ended). */
void flow_defer_scope_free(tc_defer_scope_t *ds);

/* Defined in typecheck_sig.c. */
type_t fold_const_ref(tc_t *tc, velo_ast_node_t *ref,
                      const velo_ast_node_t *cd);
bool require_const_expr(tc_t *tc, const velo_ast_node_t *e, const char *what);
void reject_any_literal(tc_t *tc, const velo_ast_node_t *node, type_t t,
                        const char *what);
type_t check_struct_ctor(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *sdecl);
void check_field_defaults(tc_t *tc, const velo_ast_node_t *sdecl);
type_t native_ret_type(const velo_lang_native_t *nf, bool all_int);
type_t check_native_call(tc_t *tc, const velo_ast_node_t *node,
                         const velo_lang_native_t *nf);
type_t check_func_value_call(tc_t *tc, const velo_ast_node_t *node, type_t ft);
/* Defined in typecheck_sig_inst.c. */
/* Eager recording of a monomorphized struct's instantiation + use site,
 * defined with the other instantiation records; called from the two points
 * where such a type is FORMED — an annotation and a constructor call. */
void record_struct_binding(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *sdecl, const type_t *tuple,
                           int nt, bool ctor);
const velo_ast_node_t *resolve_struct_pattern(tc_t *tc,
                                              const velo_ast_node_t *pat,
                                              const velo_ast_node_t *sdecl,
                                              const type_t *subject);
/* Defined in typecheck_sig_call.c. */
int str_method_kind(const char *name, uint32_t len);
int char_method_kind(const char *name, uint32_t len);
bool splice_method_receiver(tc_t *tc, velo_ast_node_t *node, type_t recv_type);
type_t rewrite_builtin_method(tc_t *tc, velo_ast_node_t *node, int kind,
                              type_t recv);
type_t iter_elem_via_dunder(tc_t *tc, velo_ast_node_t **slot, type_t it,
                            const velo_ast_node_t *at, const char *what,
                            bool allow_chan);
type_t rewrite_len_dunder(tc_t *tc, velo_ast_node_t *node);
/* Rewrite @p node into `recv.<dunder>(args)` and check it. @p recv_t /
 * @p arg_t, when non-NULL, are the types the caller already gave @p recv and
 * the first argument: the call reads them armed (tc_arm_checked_arg). */
type_t build_dunder_call(tc_t *tc, velo_ast_node_t *node, velo_ast_node_t *recv,
                         velo_ast_node_t **args, size_t nargs,
                         const char *dunder, uint32_t dlen,
                         const type_t *recv_t, const type_t *arg_t);
const velo_ast_node_t *refine_of_target(tc_t *tc,
                                        const velo_ast_node_t *callee);
type_t check_refine_of_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee,
                            const velo_ast_node_t *ref);
const velo_ast_node_t *enum_of_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_enum_of_call(tc_t *tc, const velo_ast_node_t *node,
                          velo_ast_node_t *callee, const velo_ast_node_t *ed);
void mint_enum_of_walk(tc_t *tc, const velo_ast_node_t *node);
/* `<Enum>.all()` (typecheck_derive_enum_of.c): the callee's enum, or NULL;
 * the call's check (a `@flags` enum's every member, as one value). */
const velo_ast_node_t *enum_all_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_enum_all_call(tc_t *tc, const velo_ast_node_t *node,
                           velo_ast_node_t *callee, const velo_ast_node_t *ed);
type_t check_generic_inst_call(tc_t *tc, const velo_ast_node_t *node,
                               const velo_ast_node_t *idx, const tc_sig_t *sig);
type_t check_generic_struct_ctor_call(tc_t *tc, const velo_ast_node_t *node,
                                      const velo_ast_node_t *sdecl);
/* `T.from_json(v, strict=False)` and `json.decode[T](text, strict=False)`
 * (typecheck_derive_json.c): the type / type expression the callee names, or
 * NULL; the call's check rewrites the callee into the minted task. */
const velo_ast_node_t *json_from_target(tc_t *tc,
                                        const velo_ast_node_t *callee);
type_t check_json_from_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee, const velo_ast_node_t *sd);
const velo_ast_node_t *json_decode_target(tc_t *tc,
                                          const velo_ast_node_t *callee);
type_t check_json_decode_call(tc_t *tc, const velo_ast_node_t *node,
                              velo_ast_node_t *callee,
                              const velo_ast_node_t *tyexpr);
/* `json.encode(v)` / `json.encode[T](v)`: whether the callee is one, and
 * the call's check (expanded into v's type's minted encoder). */
bool json_encode_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_json_encode_call(tc_t *tc, const velo_ast_node_t *node,
                              velo_ast_node_t *callee);
/* `x.to_json()` on a `@derive[json]` sum (receiver type @p recv): whether the
 * call is one, and its check (rewritten into the sum's minted encoder). */
bool json_sum_to_json_target(const velo_ast_node_t *callee, type_t recv);
type_t check_json_sum_to_json_call(tc_t *tc, const velo_ast_node_t *node,
                                   velo_ast_node_t *callee, type_t recv);
/* `T.from_toml(v, strict=True)`, `toml.decode[T](text, ...)`,
 * `toml.load[T](path, ...)`, `toml.update[T](doc, x)`,
 * `settings.load[T](app, ...)` and `settings.explain[T](app, ...)`
 * (typecheck_derive_toml.c): the type / type expression the callee names, or
 * NULL; the call's check rewrites the callee into the minted task.
 * toml_door_target sets @p *door to the TOML_DOOR_* it names. */
enum {
    TOML_DOOR_DECODE,
    TOML_DOOR_LOAD,
    TOML_DOOR_UPDATE,
    TOML_DOOR_SETTINGS_LOAD,
    TOML_DOOR_SETTINGS_EXPLAIN
};
const velo_ast_node_t *toml_from_target(tc_t *tc,
                                        const velo_ast_node_t *callee);
type_t check_toml_from_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee, const velo_ast_node_t *sd);
const velo_ast_node_t *toml_door_target(tc_t *tc, const velo_ast_node_t *callee,
                                        int *door);
type_t check_toml_door_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee,
                            const velo_ast_node_t *tyexpr, int door);
/* `toml.encode(v)` / `toml.encode[T](v)` and `x.to_toml()` on a
 * `@derive[toml]` sum: json's encode and to_json arms, for toml. */
bool toml_encode_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_toml_encode_call(tc_t *tc, const velo_ast_node_t *node,
                              velo_ast_node_t *callee);
bool toml_sum_to_toml_target(const velo_ast_node_t *callee, type_t recv);
type_t check_toml_sum_to_toml_call(tc_t *tc, const velo_ast_node_t *node,
                                   velo_ast_node_t *callee, type_t recv);
/* `T.from_csv(row, cols)`, `csv.bind[T](r, ...)`, `csv.decode[T](text, ...)`,
 * `csv.decode_rows[T](r, ...)`, `csv.header[T]()` and `csv.encode(xs)` /
 * `csv.encode[T](xs)` (typecheck_derive_csv.c): toml's arms, for csv.
 * csv_door_target sets @p *door to the CSV_DOOR_* it names. */
enum { CSV_DOOR_BIND, CSV_DOOR_DECODE, CSV_DOOR_ROWS, CSV_DOOR_HEADER };
const velo_ast_node_t *csv_from_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_csv_from_call(tc_t *tc, const velo_ast_node_t *node,
                           velo_ast_node_t *callee, const velo_ast_node_t *sd);
const velo_ast_node_t *csv_door_target(tc_t *tc, const velo_ast_node_t *callee,
                                       int *door);
type_t check_csv_door_call(tc_t *tc, const velo_ast_node_t *node,
                           velo_ast_node_t *callee,
                           const velo_ast_node_t *tyexpr, int door);
bool csv_encode_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_csv_encode_call(tc_t *tc, const velo_ast_node_t *node,
                             velo_ast_node_t *callee);

/* Defined in typecheck_call.c. */
type_t check_call(tc_t *tc, const velo_ast_node_t *node);

/* Defined in typecheck_call_tensor.c. */
type_t check_tensor_view(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *attr, type_t recv,
                         const velo_ast_node_t *brk, bool *handled);
type_t check_tensor_kernel(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *attr, type_t recv,
                           bool *handled);
bool check_block_ctor_extents(tc_t *tc, const velo_ast_node_t *at,
                              type_t shape);

/* Defined in typecheck_call_tensor_nn.c: the neural-network kernels. */
type_t check_tensor_nn(tc_t *tc, const velo_ast_node_t *node,
                       const velo_ast_node_t *attr, type_t recv, bool *handled);

/* Defined in typecheck_call_bytesconv.c: `a.to_le_bytes()`,
 * `Array[fmt].from_le_bytes(b)` and `fs.read_into(f, pos, a)`. */
type_t check_array_to_le_bytes(tc_t *tc, const velo_ast_node_t *node,
                               const velo_ast_node_t *attr, type_t recv,
                               bool *handled);
bool tc_callee_is_array_static(tc_t *tc, const velo_ast_node_t *callee);
type_t check_array_static_call(tc_t *tc, const velo_ast_node_t *node,
                               const velo_ast_node_t *callee);
type_t check_fs_read_into(tc_t *tc, const velo_ast_node_t *node,
                          const velo_ast_node_t *callee, const tc_sig_t *sig,
                          bool *handled);

/* Defined in typecheck_call.c. The genexp-born argument (ast.h COMPREHENSION
 * flag) of call @p node, or NULL; refused with GENEXP_CONSUMER_ONLY unless
 * the call resolves to a consumer that takes every element. Once admitted,
 * tc_genexp_admit clears the mark, so a re-check of the call a rewrite
 * renamed (`_min_max`, a spliced `join`) does not ask again. */
const velo_ast_node_t *tc_call_genexp_arg(const velo_ast_node_t *node);
void tc_genexp_admit(velo_ast_node_t *comp);

#define GENEXP_CONSUMER_ONLY                                                   \
    "a generator expression is an argument only of the builtin sum, min, "     \
    "max, set or str's `.join` (this call resolves elsewhere, which may "      \
    "stop early): write a list comprehension `[e for x in xs]`"

/* Defined in typecheck_expr.c. Notes, for the comprehension being checked,
 * a call of @p decl (NULL: a function value or an effectful builtin): it
 * runs user code unless it is a prelude task that takes no function, and a
 * generator's (a task or a method) marks the iterable as pulled lazily by
 * Python. */
void tc_comp_note_call(tc_t *tc, const velo_ast_node_t *decl);
/* Defined in typecheck_call.c. Whether the builtin function or method named
 * by @p callee only computes its result from its arguments (no I/O, no
 * mutation, no clock): what a comprehension over a generator may call
 * (tc_comp_note_call notes any other). */
bool tc_builtin_is_pure(const velo_ast_node_t *callee);

/* Defined in typecheck_call_method.c. */
type_t check_call_method(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *callee);

/* Defined in typecheck_call_keyed.c. */
type_t check_call_set_discard(tc_t *tc, const velo_ast_node_t *node);
type_t check_call_keyed_pop(tc_t *tc, const velo_ast_node_t *node, type_t xs);
type_t check_call_dict_popitem(tc_t *tc, const velo_ast_node_t *node);
type_t dict_popitem_type(tc_t *tc, type_t d);

/* Defined in typecheck_call_builtin.c. */
type_t check_call_builtin_retired(tc_t *tc, const velo_ast_node_t *node,
                                  const velo_ast_node_t *callee, bool shadowed,
                                  bool *handled);
type_t check_call_builtin_containers(tc_t *tc, const velo_ast_node_t *node,
                                     const velo_ast_node_t *callee,
                                     bool shadowed, bool *handled);
type_t check_tls_timed_call(tc_t *tc, const velo_ast_node_t *node,
                            const velo_ast_node_t *callee, const tc_sig_t *tsig,
                            bool *handled);
velo_ast_node_t *wrap_in_str_call(tc_t *tc, const velo_ast_node_t *arg);

/* Defined in typecheck_expr_ops.c. */
bool enum_is_flags(const velo_ast_node_t *edecl);
bool enum_match_is_total(tc_t *tc, const velo_ast_node_t *edecl,
                         const velo_ast_node_t *m);
/* Does pattern @p pat (a member literal, or an or-pattern of them) name
 * member @p mem of enum @p edecl? The coverage test of a member. */
bool tc_pattern_names_member(tc_t *tc, const velo_ast_node_t *edecl,
                             const velo_ast_node_t *pat,
                             const velo_ast_node_t *mem);
void require_bool_cond(tc_t *tc, type_t t, const velo_ast_node_t *at,
                       const char *what);
const char *setitem_dunder_hint(type_t xs, velo_token_kind_t op, char *buf,
                                size_t cap);
type_t check_binary(tc_t *tc, const velo_ast_node_t *node);
/* Can the prelude's helpers order elements of type @p t with `<` (a number,
 * str, char, bytes, a tuple of those, a struct with `__lt__(self, o: <itself>)
 * -> bool`, or a list of those)? Read by the list ordering and min/max. */
bool list_order_elem_ok(type_t t);
/* The prelude's module, read off the program's module paths; false when the
 * program was loaded without the prelude (it reaches none of it, or it was
 * not loaded through the loader). Defined in typecheck_expr.c. */
bool tc_prelude_mod(const tc_t *tc, uint16_t *out);
/* Both operands are the SAME enum and it is not `@flags`: such an enum orders
 * by value (`<` `<=` `>` `>=`, sorted, min, max); a bit set does not. */
bool enum_ordered_pair(type_t l, type_t r);
/* Is module @p mod of @p prog a standard-library one: loaded under the
 * loader's synthetic path `<name>` of an embedded module (the entry too, when
 * a census loads it by name)? A user module's path ends in `.velo`, a stdlib
 * name resolves before a file of that name, and the loader refuses a caller's
 * source under a `<name>` path. The ONE test of stdlib-ness (private fields,
 * `@native`, the effect census). */
bool tc_mod_is_stdlib(const velo_ast_node_t *prog, uint16_t mod);
/* A `_`-prefixed field of @p sdecl is private to the module declaring the
 * struct, as a top-level `_name` is (velo_ast_name_is_private): false, with
 * the error at @p at, when the code being checked may not name field
 * @p name; true when it may (the struct's module, its methods, its
 * `_test.velo` sibling, a read the checker wrote: ast.h's `derived`). A
 * field read through a type parameter is asked in the clone, in the generic
 * task's module. The ONE copy of the field rule: every way to name a field
 * asks it (a read or write, a constant index, a function-field call, a
 * keyword constructor, a struct pattern, `@field`). */
bool tc_field_reachable(tc_t *tc, const velo_ast_node_t *at,
                        const velo_ast_node_t *sdecl, const char *name,
                        uint32_t len);
/* The method twin of tc_field_reachable: a `_` method of @p sdecl (a
 * struct, enum or protocol) is private to its module, so a call from another
 * module is refused (false, the error at @p at); a dunder is never private.
 * The standard library's modules reach one another's, as they do fields.
 * Unlike tc_field_reachable it holds a checker-written call (`derived`) to
 * the rule too: a property read is rewritten into one. */
bool tc_method_reachable(tc_t *tc, const velo_ast_node_t *at,
                         const velo_ast_node_t *sdecl, const char *name,
                         uint32_t len);
/* A positional constructor writes every field in order, so it is refused
 * (false, the error at @p at) when tc_field_reachable would refuse any
 * field of @p sdecl. */
bool tc_struct_ctor_reachable(tc_t *tc, const velo_ast_node_t *at,
                              const velo_ast_node_t *sdecl);
/* A struct method's decorators (typecheck_class.c): whether @p m is a
 * `@property`; the validation of every method of @p sdecl; and a property
 * read `s.p`, the ATTR @p node (its receiver already typed @p base)
 * rewritten into the call `s.p()`. */
bool method_is_property(const velo_ast_node_t *m);
void check_struct_method_attrs(tc_t *tc, const velo_ast_node_t *sdecl);
type_t check_property_read(tc_t *tc, velo_ast_node_t *node, type_t base);
/* `@staticmethod` (typecheck_class.c): its minted task name; whether task
 * @p t is a hoisted one; the hoist of @p sdecl's static methods into program
 * tasks (before Pass 1); the task a `P.make` / `m.P.make` callee names, or
 * NULL; and the call, rewritten into a call of that task. */
const char *static_method_lex(tc_t *tc, const velo_ast_node_t *sdecl,
                              const char *name, uint32_t len);
/* `<Decl>.<name>`, the src_name a task minted for @p decl shows (a static
 * method's `P.make`, an enum's `Mode.of`); program-owned, NULL on OOM. */
const char *tc_dotted_shown(tc_t *tc, const velo_ast_node_t *decl,
                            const char *name, uint32_t len);
bool task_is_static_method(const velo_ast_node_t *t);
void hoist_static_methods(tc_t *tc, velo_ast_node_t *sdecl);
/* A static call's callee `P.f` becomes the IDENT of minted @p task. */
void tc_static_call_retarget(tc_t *tc, velo_ast_node_t *callee,
                             const velo_ast_node_t *task);
const tc_sig_t *static_method_target(tc_t *tc, const velo_ast_node_t *callee);
type_t check_static_method_call(tc_t *tc, const velo_ast_node_t *node,
                                velo_ast_node_t *callee, const tc_sig_t *sig);
/* The spelling the module being checked calls a private prelude helper by:
 * @p alias (VELO_PRELUDE_HELPER, the reserved alias the loader's implicit
 * prelude import gives every module), or, inside the prelude itself, @p own
 * (the helper's real name). NULL when the program was loaded without the
 * prelude. */
const char *prelude_helper_callee(const tc_t *tc, const char *alias,
                                  const char *own);
/* Rename the callee of the call @p node to the prelude helper @p alias /
 * @p own and check the call against the helper's signature. */
type_t call_prelude_helper(tc_t *tc, const velo_ast_node_t *node,
                           const char *alias, const char *own);
/* `s.partition(sep)`, `s.rpartition(sep)` and `s.startswith(t)` /
 * `s.endswith(t)` over a tuple of str: calls of private prelude helpers.
 * *handled is false for any other method or argument. */
type_t check_call_str_prelude(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *callee, bool *handled);
type_t check_chain(tc_t *tc, const velo_ast_node_t *node);
type_t check_chain_ref(tc_t *tc, const velo_ast_node_t *node);
type_t check_binary_spine(tc_t *tc, const velo_ast_node_t *top);
type_t check_dunder_call_chain(tc_t *tc, const velo_ast_node_t *top);
void check_expr_post(tc_t *tc, const velo_ast_node_t *node, type_t t);
bool try_neg_dunder(tc_t *tc, velo_ast_node_t *node, type_t v, type_t *out);
const char *unary_neg_dunder_hint(type_t v, char *buf, size_t cap);

/* Defined in typecheck_expr_literal.c. */
/* Fold a list literal's element types, checking each element against
 * @p expected_elem (an `any` expected type is the no-context default —
 * identical to plain synthesis). Lets a lambda element infer its params. */
type_t check_seq_literal(tc_t *tc, const velo_ast_node_t *node,
                         type_t expected_elem);
/* Does an element slot of type @p want DRIVE what fills it (a sum, a
 * protocol, an optional or a concrete struct: check_seq_literal says why)? */
bool tc_literal_elem_drives(type_t want);
/* Type a tuple literal per position against @p expected (a same-arity
 * TY_TUPLE, or anything else = no context); documented at the definition. */
type_t check_tuple_literal(tc_t *tc, const velo_ast_node_t *node,
                           type_t expected);
/* Fold a dict literal's key + value types; values are checked against
 * @p expected_val so a lambda value infers. Keys pass hashable_key_ok. */
type_t check_dict_literal(tc_t *tc, const velo_ast_node_t *node,
                          type_t expected_key, type_t expected_val);
/* Check @p node against an EXPECTED type (bidirectional). Only lambdas use it —
 * a lambda checked against a typed function type takes its params from that
 * type; everything else ignores @p expected and synthesises bottom-up. */
type_t check_expr_expected(tc_t *tc, const velo_ast_node_t *node,
                           type_t expected);
/* Type a comprehension; its element (a dict's key and value) is checked
 * against @p want_k (@p want_v), TY_ANY when the position expects nothing. */
type_t check_comprehension(tc_t *tc, const velo_ast_node_t *node, type_t want_k,
                           type_t want_v);
/* When comprehension @p node builds the container @p expected names, type it
 * against the slot's element type (key and value for a dict) into @p out and
 * record it; false (nothing checked) otherwise. Kept out of
 * check_expr_expected's frame (gate checker_frame_budget). */
bool check_comprehension_expected(tc_t *tc, const velo_ast_node_t *node,
                                  type_t expected, type_t *out);
/* A multi-`for` comprehension is `_flatten` of nested ones: when @p node is
 * that call and @p expected is a List[T], its list argument is typed against
 * List[List[T]] (so the innermost element meets the annotation), then the
 * call is checked with that argument typed once. Into @p out; false (nothing
 * checked) otherwise. Kept out of check_expr_expected's frame. */
bool check_flatten_expected(tc_t *tc, const velo_ast_node_t *node,
                            type_t expected, type_t *out);
/* Type a lambda. When @p expected (a function signature) is non-NULL and its
 * arity matches, the params take its parameter types; otherwise they are `any`.
 * The return type is inferred from the body. Result: a typed TY_FUNC. */
type_t check_lambda(tc_t *tc, const velo_ast_node_t *node,
                    const tc_sig_t *expected);
type_t cond_expr_join(tc_t *tc, const velo_ast_node_t *node, type_t then_t,
                      type_t else_t);
/* The capture rule the IDENT arm of check_expr_impl reads. */
bool lambda_capture_crosses_ok(tc_t *tc, const sym_t *s,
                               const velo_ast_node_t *at);

/* Defined in typecheck_expr.c. */
type_t check_expr_impl(tc_t *tc, const velo_ast_node_t *node);

/* Defined in typecheck_stmt_assign.c. */
bool is_empty_container_literal(const velo_ast_node_t *n);
/* Unshadowed zero-arg `set()` call -- the ONE test; sites listed
 * on the definition. */
bool is_bare_set_call(tc_t *tc, const velo_ast_node_t *n);
/* An unshadowed one-argument `set(xs)` call: check_expr_expected names an
 * empty literal operand's element from an expected `Set[T]`. */
bool is_set_from_list_call(tc_t *tc, const velo_ast_node_t *n);
/* An unshadowed builtin `Chan(...)` construction: typed with an
 * unnamed element until an expected `Chan[T]` names it. */
bool is_bare_chan_call(tc_t *tc, const velo_ast_node_t *n);

/* An empty container literal, a bare `set()` or a bare `Chan(...)`: a value
 * whose element type only its slot can name. A generic construction re-checks
 * such an argument against its parameter's FINAL binding. */
bool is_unnamed_container_value(tc_t *tc, const velo_ast_node_t *n);
/** Refuse an iterable that is an unconstrained empty literal;
 * true after raising the error. */
bool fail_unnamed_empty_iterable(tc_t *tc, const velo_ast_node_t *iterable);
/* Kind of the first container with an unnamed element inside @p t, or TY_ANY;
 * read by the new-binding sites and the inferred-return check. */
ty_kind_t unnamed_container_kind(type_t t);
/* Defined in typecheck_stmt_pattern.c. */
bool type_is_by_value(type_t t);
const velo_ast_node_t *
byref_predicate_illegal_self_use(const velo_ast_node_t *node);
inv_use_t invariant_illegal_self_use(tc_t *tc, const velo_ast_node_t *sd,
                                     const velo_ast_node_t *n,
                                     const velo_ast_node_t **at,
                                     const char **what, uint32_t *what_len);

/* Defined in typecheck_decl_task.c: does the BLOCK @p blk end every path in a
 * return, a fail, or a loop nothing leaves? */
bool tc_block_terminates(tc_t *tc, const velo_ast_node_t *decl,
                         const velo_ast_node_t *blk);

/* Defined in typecheck_decl_task.c: does `fault(...)` in @p decl mean the
 * builtin (nothing binds the name at the top level or inside @p decl)? */
bool tc_fault_is_builtin_in(tc_t *tc, const velo_ast_node_t *decl);
/* Set tc->fault_rule for @p decl, the task or method about to be checked. */
void tc_set_fault_rule(tc_t *tc, const velo_ast_node_t *decl);

/* Defined in typecheck_rewrite.c, shared by the recursion rewrites. A name
 * `<base>___I___<suffix>` owned by the program (NULL on OOM). */
const char *tc_rewrite_mint(tc_t *tc, const char *base, uint32_t base_len,
                            const char *suffix, uint32_t *out_len);

/* Does @p call bind @p task's parameters cleanly: no extra positional, no
 * unknown, repeated or positional-after-keyword argument, every parameter
 * without a default given? Anything else is left as written, so the checker
 * reports it against the call the source shows. */
bool tc_rewrite_binds_cleanly(const velo_ast_node_t *task,
                              const velo_ast_node_t *call);

/* Does the program declare, or import, something named @p name (a builtin
 * the rewrites emit or read would then name it instead)? */
bool tc_rewrite_program_declares(const velo_ast_node_t *prog, const char *name);

/* typecheck_rewrite.c: a hoisted `@staticmethod`'s own `P.f(...)` calls become
 * plain self calls, so the rewrites below see it as the task it is. */
void tc_rewrite_static_self_calls(tc_t *tc);
/* Defined in typecheck_accrec.c: move the body of every `str` task that
 * recurses as `return p + f(...)` into a worker carrying the prefix, before
 * the slice and self-tail-call rewrites. */
void tc_rewrite_accumulator_recursion(tc_t *tc);

/* Defined in typecheck_slicerec.c: move the body of every task that recurses
 * on a read-only `xs[k:]` into a worker that reads `xs` by offset, before the
 * self-tail-call rewrite. */
void tc_rewrite_slice_recursion(tc_t *tc);

/* Defined in typecheck_tailcall.c: rewrite every eligible task's self tail
 * calls into a loop, before any declaration is checked. */
void tc_rewrite_self_tail_calls(tc_t *tc);

#endif /* VELO_LANG_TYPECHECK_SEAM_EXPR_H */
