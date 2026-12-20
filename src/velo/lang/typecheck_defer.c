/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_defer.c
 * @brief The checker's "a defer body cannot wait" rule (DEC-DC-1 (a);
 * docs/defer-on-cancel-design.md §9/§12).
 *
 * A `defer:` / `errdefer:` body must be STRAIGHT-LINE between joins: it may
 * not SUSPEND the task. Defer-on-cancel runs a
 * cancelled task's active defers out of line, keyed on the park the task was
 * cancelled at; a park INSIDE a defer body would be a second resume point
 * whose chain head is a half-run defer — the double-run the design rules out
 * by making this rule total. It is a CHECKER rule, so both backends accept
 * and reject the same programs (the native gate already declined such a
 * defer; the VM ran it).
 *
 * WHAT IS A WAIT — every construct that can park the running task on another
 * task, on time, on a socket or on TLS:
 *   - `sleep`, `await`, `select`, `spawn`, `with Domain()`, `cancel`;
 *   - a coop loop (`for …: coop` / `while …: coop`) — it yields to the
 *     scheduler, and a yield is a resume point a cancel is observed at;
 *   - `for v in ch` over a channel (it parks on an empty channel);
 *   - every op on a served Dict (one request and one reply);
 *   - the parking builtins `recv`, `accept`, `connect`, `sock_recv`,
 *     `sock_read`,
 *     `sock_read_bytes`, `sock_write`, `sock_write_bytes`, `sock_send`, and a
 *     `send` in a
 *     program that mints a BOUNDED channel anywhere (`Chan(N)`: a full
 *     bounded channel parks its sender, and a channel's capacity is not part
 *     of its static type — the same program-wide latch the C backend's
 *     stmt_is_bounded_send_park reads);
 *   - a TLS parking `@native` (velo_nat_park_is_tls), a runtime="complex"
 *     `@extern`, a coroutine `@extern`;
 *   - a CALL — to a task, a method (an operator dunder the checker rewrote
 *     into one included), a protocol method (that method on every struct
 *     that satisfies the protocol), a struct CONSTRUCTOR (its field
 *     defaults run), or a FUNCTION VALUE — whose callee can reach any of
 *     the above.
 *
 * WHAT IS NOT: FILE I/O (`open`/`read`/`write`/`print(…, file=f)`/`stdin`) —
 * a blocking call natively, an IO_WAIT the VM resumes in place at its own
 * pc, never at a chain head (DEC-DC-1's carve-out); the synchronous socket
 * call `listen` and every non-parking `@native`
 * (`close_conn` — what defer-on-cancel exists to run — among them) for the same
 * reason: they block, they do not suspend, so they are no resume point; and
 * the implicit dunders a sub-VM runs (`__str__`, a set's `__hash__`/`__eq__`)
 * — those can never park: the dunder rule below rejects one that could,
 * and vm.c's no_park fence stays as the belt.
 *
 * THE TRANSITIVE WALK is plain REACHABILITY over the call graph, one DFS per
 * call in a defer body with a visited set. That is exact for "can any wait be
 * reached": a callee already visited was either fully explored (no wait, or
 * the walk would have stopped) or is on the current path (its remaining
 * edges are explored by its own frame). So a RECURSIVE callee needs no
 * special case — unlike the must-not-escape discipline
 * (velo_lang_escape_callee_visit), which proves a property ALONG one path and
 * must therefore treat a revisit as unproved. A FUNCTION-VALUE call waits iff
 * the value's type carries `parks` (function effects, typecheck_effects.c:
 * every value stored into a slot fits its type); the backend modes, whose
 * leaves differ, ask every task the program takes as a value and every
 * lambda instead.
 *
 * SHARED WITH THE GENERATOR RULE: a generator body cannot
 * suspend either (an instance is a consumer-driven sub-machine nothing could
 * resume), and check_task's gen_body_reject_parks only sees its body's own
 * syntax. tc_check_generator_waits runs this same CHECK-mode walk over each
 * generator body, so a call reaching a wait is rejected on both backends
 * (`sock_write` included: every write parks).
 *
 * SHARED WITH THE DUNDER RULE: `__str__`/`__eq__`/`__hash__`
 * (method_is_nowait_dunder) cannot suspend either — a render or a keyed
 * set/dict operation runs them where nothing could resume a park (the VM's
 * no_park sub-VM faulted at run time; the C backend emitted a call to a sync
 * function a parking method never got). tc_check_dunder_waits runs the
 * generator rule's exact query over each such body.
 *
 * SHARED WITH THE CANCEL PLAN: the same walker answers
 * velo_lang_waits_call (waits.h) — "is this CALL a resume point?" — in two
 * BACKEND modes besides the checker's own, which differ only at the leaves
 * (dw_builtin, dw_enter's TLS arm, dw_walk's FOR / COMPREHENSION arms); the
 * mode doc in waits.h is the list. One walker, so the rule and the plan
 * cannot disagree about how a call reaches a callee.
 *
 * RUNS ON THE RECORDING CHECK ONLY (velo_lang_typecheck_types / _diags with
 * out_types — the check every backend, `--check` and the debugger run), after
 * every body and every monomorphized clone has been checked: it reads the
 * per-node facts that check records (`resolved_decl`, `rtype`, the operator
 * dunder rewrites), the same recording-only discipline reject_any_literal
 * follows. velo_lang_typecheck (no types) is a test-only entry.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/file_park_plan.h"
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/nopark_plan.h"
#include "velo/lang/prune.h"
#include "velo/lang/shared_lower.h" /* velo_lang_type_is_shared */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/waits.h"

/* How deep one call chain may run before the walk gives up — LOUDLY, as a
 * rejection (an unproved callee might wait). No real chain comes close. */
#define DW_MAX_DEPTH 64

/* How many hops of the chain the diagnostic names before eliding the rest —
 * tc_fail's message is VELO_LANG_EVAL_ERROR_MAX (160) bytes. */
#define DW_MSG_HOPS 3

/* The function-value find's label buffer: "calls '<callee>', a function
 * value that parks", the callee cut to fit. */
#define DW_LABEL_MAX_FV 96

/* One hop of a call chain: the callee entered, its owner (a method's struct
 * or enum; NULL for a task or a lambda), and whether the hop was through a
 * function value. */
typedef struct {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner;
    bool via_value;
} dw_hop_t;

struct velo_lang_waits {
    /* Pointer- and size-sized members first, the narrow ones last (the
     * order clang-analyzer's padding check asks for). */
    tc_t *tc; /* the checker reporting through dw_report; NULL for a
                 velo_lang_waits_call query (the cancel plan) */
    const velo_ast_node_t *program;
    /* Every possible target of a function-value call (a lambda, or the
     * value READ of a task: its rtype is the value's type, resolved_decl the
     * task), built once on first use (fv_built). */
    const velo_ast_node_t **fv;
    size_t nfv;
    size_t fv_cap;
    /* The current query's visited set (decls and lambdas). */
    const velo_ast_node_t **seen;
    size_t nseen;
    size_t seen_cap;
    /* The top-level call site in the checked body; the answer's label and
     * wait node (label_len, the path snapshot `chain`, below). */
    const velo_ast_node_t *site;
    const char *label;
    const velo_ast_node_t *wait_node;
    /* velo_lang_waits_call's memo, per mode: every decl a FAILED query
     * explored reaches no wait, so a later query may stop at it. Only a
     * failed query fills it — a found one stopped early. Unused by the
     * checker's rule (its message needs the full chain of every find). */
    const velo_ast_node_t **nowait[VELO_LANG_WAIT_MODE_COUNT];
    size_t nnowait[VELO_LANG_WAIT_MODE_COUNT];
    size_t nowait_cap[VELO_LANG_WAIT_MODE_COUNT];
    /* The current DFS path, and the path snapshot at the find. */
    dw_hop_t path[DW_MAX_DEPTH];
    dw_hop_t chain[DW_MAX_DEPTH];
    /* Which notion of "wait" the walk answers (velo_lang_wait_mode_t): the
     * checker's rule is always MODE_CHECK; the cancel plan asks the two
     * backend modes, which differ from it only at the leaves (dw_builtin,
     * dw_enter's TLS arm, dw_walk's FOR / COMPREHENSION arms). */
    velo_lang_wait_mode_t mode;
    int depth;
    uint32_t label_len;
    int nchain;
    /* The program-wide bounded-channel latch, computed once on first use. */
    bool latch_known;
    bool has_bounded;
    /* The program-wide pipe latch (velo_lang_program_pipe_latched): a latched
     * program parks at every print and File operation, natively too
     * (cg->native_has_pipe). */
    bool pipe_known;
    bool has_pipe;
    /* The no-park write plan (nopark_plan.h), built on first use. */
    bool nopark_known;
    velo_lang_nopark_plan_t *nopark;
    /* The context the FILE PARK SITES are stamped with: it counts none. */
    bool no_sites;
    bool fv_built;
    bool found;
    bool too_deep;
    bool oom;
    /* The generator rule: a `reply()` is a leaf too -- the owed reply
     * belongs to the task that took the call, and a generator frame (or a
     * helper it calls) acts for no task. Not a suspend; the only other
     * count is the NATIVE mode's inside a callee
     * (dw_native_position_in_callee). */
    bool gen_reply;
    /* The TXN-PURE query (tc_txn_body_impure): CHECK mode, plus the side
     * effects a transaction body's re-run would repeat (dw_txn_leaf). */
    bool txn_rule;
    /* The TXN-PURE query's enclosing declaration (whose `self` a block in
     * its `__str__` reads without rendering it again) and the structs whose
     * implicit dunders the query has already entered. */
    const velo_ast_node_t *txn_decl;
    const velo_ast_node_t **txn_structs;
    size_t ntxn_structs;
    size_t txn_structs_cap;
    /* The label of a function-value find, which names its callee. */
    char fv_label[DW_LABEL_MAX_FV];
};
typedef struct velo_lang_waits dw_t;

static bool dw_walk(dw_t *w, const velo_ast_node_t *n);

static bool
ptr_push(const velo_ast_node_t ***arr, size_t *n, size_t *cap,
         const velo_ast_node_t *p)
{
    if (*n == *cap) {
        size_t nc = *cap == 0 ? 32 : *cap * 2;
        const velo_ast_node_t **na =
            (const velo_ast_node_t **)realloc((void *)*arr, nc * sizeof *na);
        if (na == NULL) {
            return false;
        }
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*n)++] = p;
    return true;
}

/* Record the wait at @p n (label @p label, @p len bytes) and snapshot the
 * path that reached it. Always returns true (the walk stops). */
static bool
dw_found(dw_t *w, const velo_ast_node_t *n, const char *label, uint32_t len)
{
    w->found = true;
    w->wait_node = n;
    w->label = label;
    w->label_len = len;
    w->nchain = w->depth;
    for (int i = 0; i < w->depth; i++) {
        w->chain[i] = w->path[i];
    }
    return true;
}

static bool
dw_found_lit(dw_t *w, const velo_ast_node_t *n, const char *label)
{
    return dw_found(w, n, label, (uint32_t)strlen(label));
}

static bool
dw_name_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

static velo_lang_type_kind_t
dw_kind(const velo_ast_node_t *n)
{
    return n != NULL && n->rtype != NULL ? n->rtype->kind : VELO_LT_ANY;
}

/* A `Chan(N)` / `Chan(cap=N)` mint anywhere under @p n. */
static velo_ast_visit_t
dw_has_bounded_mint_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_CALL && n->resolved_decl == NULL && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT && dw_name_is(n->a, "Chan") &&
        n->items.count == 1) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
dw_has_bounded_mint(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, dw_has_bounded_mint_visit, NULL);
}

/* A call of the builtin @p name: no declared task, no local function value. */
static bool
dw_builtin_call(const velo_ast_node_t *n, const char *name)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->resolved_decl == NULL &&
           n->a != NULL && n->a->kind == VELO_AST_IDENT &&
           n->a->rtype == NULL && dw_name_is(n->a, name);
}

/* What the pipe latch reads off a tree: a `pipe()` mint, a `spawn`, and a
 * read of standard input. A read is `read`, `readline` or `lines` of S, or a
 * `for` over S, where S is `stdin()` or a name the same declaration binds to
 * `stdin()` (`input()`'s helper is `f = stdin()` then `for line in f`). Not
 * followed: a File that reaches a callee as an argument, a `with ... as f`
 * binding, a comprehension over S. */
typedef struct {
    bool pipe;
    bool spawns;
    bool names_stdin;
    bool reads_stdin;
    const velo_ast_node_t **alias; /* LET/ASSIGN nodes binding stdin() */
    size_t nalias;
    size_t alias_cap;
} dw_latch_t;

static velo_ast_visit_t
dw_latch_scan_visit(const velo_ast_node_t *n, void *ctx)
{
    dw_latch_t *l = ctx;
    if (n->kind == VELO_AST_SPAWN) {
        l->spawns = true;
    } else if (dw_builtin_call(n, "pipe")) {
        l->pipe = true;
    } else if (dw_builtin_call(n, "stdin")) {
        l->names_stdin = true;
    }
    return l->pipe ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
dw_stdin_alias_visit(const velo_ast_node_t *n, void *ctx)
{
    dw_latch_t *l = ctx;
    const velo_ast_node_t *name = n->kind == VELO_AST_LET      ? n
                                  : n->kind == VELO_AST_ASSIGN ? n->a
                                                               : NULL;
    if (name != NULL && name->kind != VELO_AST_LET &&
        name->kind != VELO_AST_IDENT) {
        name = NULL;
    }
    if (name != NULL && name->text != NULL && dw_builtin_call(n->b, "stdin") &&
        !ptr_push(&l->alias, &l->nalias, &l->alias_cap, name)) {
        l->reads_stdin = true; /* out of memory: latch rather than guess */
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does @p s name the task's standard input (see dw_latch_t)? */
static bool
dw_is_stdin(const dw_latch_t *l, const velo_ast_node_t *s)
{
    if (dw_builtin_call(s, "stdin")) {
        return true;
    }
    if (s == NULL || s->kind != VELO_AST_IDENT || s->text == NULL) {
        return false;
    }
    for (size_t i = 0; i < l->nalias; i++) {
        const velo_ast_node_t *a = l->alias[i];
        if (a->text_len == s->text_len &&
            memcmp(a->text, s->text, s->text_len) == 0) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
dw_stdin_read_visit(const velo_ast_node_t *n, void *ctx)
{
    dw_latch_t *l = ctx;
    bool read_call = dw_builtin_call(n, "read") ||
                     dw_builtin_call(n, "readline") ||
                     dw_builtin_call(n, "lines");
    if ((read_call && n->items.count > 0 &&
         dw_is_stdin(l, n->items.items[0])) ||
        (n->kind == VELO_AST_FOR && dw_is_stdin(l, n->b))) {
        l->reads_stdin = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Scan one declaration @p n into @p l. */
static void
dw_latch_scan(dw_latch_t *l, const velo_ast_node_t *n)
{
    l->names_stdin = false;
    (void)velo_ast_visit(n, dw_latch_scan_visit, l);
    if (l->names_stdin && !l->reads_stdin) {
        l->nalias = 0; /* an alias is a name of this declaration */
        (void)velo_ast_visit(n, dw_stdin_alias_visit, l);
        if (!l->reads_stdin) {
            (void)velo_ast_visit(n, dw_stdin_read_visit, l);
        }
    }
}

/* The latch: a `pipe()`, or a read of standard input beside a `spawn`: a read
 * that waits in place would stall every other task on its scheduler. */
static bool
dw_latched(const dw_latch_t *l)
{
    return l->pipe || (l->reads_stdin && l->spawns);
}

bool
velo_lang_waits_has_pipe(velo_lang_waits_t *w)
{
    if (!w->pipe_known) {
        w->pipe_known = true;
        w->has_pipe = velo_lang_program_pipe_latched(w->program);
    }
    return w->has_pipe;
}

/* Is @p n a FILE PARK SITE (file_park_plan.h)? */
static bool
dw_file_site(dw_t *w, const velo_ast_node_t *n)
{
    return !w->no_sites && velo_lang_file_park_site(n);
}

bool
velo_lang_waits_file_site(velo_lang_waits_t *w, const velo_ast_node_t *n)
{
    return w != NULL && dw_file_site(w, n);
}

bool
velo_lang_program_pipe_latched(const velo_ast_node_t *program)
{
    /* Reachable declarations are a subset of all of them, so a program that
     * could not latch anywhere answers without computing the reachable set
     * (the common case, asked once per plan). */
    dw_latch_t any = {0};
    (void)velo_ast_visit(program, dw_latch_scan_visit, &any);
    if (!any.pipe && !(any.names_stdin && any.spawns)) {
        return false;
    }
    dw_latch_t l = {0};
    size_t n = program->items.count;
    bool *reached = malloc((n > 0 ? n : 1) * sizeof *reached);
    bool all = reached == NULL ||
               velo_lang_prune_reachable(program, reached) != VELO_SUCCESS;
    for (size_t i = 0; i < n && !dw_latched(&l); i++) {
        if (all || reached[i]) {
            dw_latch_scan(&l, program->items.items[i]);
        }
    }
    free(reached);
    free((void *)l.alias);
    return dw_latched(&l);
}

/* Collect every possible function-value target under @p n: a task named in a
 * VALUE position (an IDENT / module-member ATTR the checker stamped with its
 * TASK_DECL — never a call's callee, which is not stamped that way; the READ
 * is kept, once per task, for its type) and every lambda. */
static velo_ast_visit_t
dw_collect_fv_visit(const velo_ast_node_t *n, void *ctx)
{
    dw_t *w = ctx;
    if ((n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) &&
        n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        bool dup = false;
        for (size_t i = 0; i < w->nfv && !dup; i++) {
            dup = w->fv[i]->resolved_decl == n->resolved_decl &&
                  w->fv[i]->kind != VELO_AST_LAMBDA;
        }
        if (!dup && !ptr_push(&w->fv, &w->nfv, &w->fv_cap, n)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    if (n->kind == VELO_AST_LAMBDA &&
        !ptr_push(&w->fv, &w->nfv, &w->fv_cap, n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* false on OOM. */
static bool
dw_collect_fv(dw_t *w, const velo_ast_node_t *n)
{
    return !velo_ast_visit(n, dw_collect_fv_visit, w);
}

/* The TXN-PURE query's builtin leaves (§4.2 rule 3): a call that does
 * I/O or talks to another task, which a re-run of the body would repeat.
 * The parks among them are leaves of every mode already. A new builtin or
 * `@native` with a side effect is added HERE (the list is the rule). */
static bool
dw_txn_effect_name(const velo_ast_node_t *name)
{
    static const char *const effects[] = {
        "print",
        "open",
        "close",
        "read",
        "readline",
        "lines",
        "write",
        "pipe",
        "pipe_writer",
        "set_stdin",
        "set_stdout",
        "set_stderr",
        "listen",
        "listen_shared",
        "subprocess_socket",
        "connect_blocking",
        "sock_send",
        "sock_shutdown_write",
        "close_conn",
        "handshake_tls",
        "read_tls",
        "write_tls",
        "send",
        "reply",
        "cwd_set",
    };
    for (size_t i = 0; i < sizeof effects / sizeof effects[0]; i++) {
        if (dw_name_is(name, effects[i])) {
            return true;
        }
    }
    return false;
}

/* Is @p n a shared-collection operation (a TRANSACTION included)? Reached
 * through a call it would act outside the calling block (§4.2 rule 3). */
static bool
dw_txn_shared_op(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_TRANSACTION:
        return true;
    case VELO_AST_INDEX:
        return velo_lang_type_is_shared(n->a != NULL ? n->a->rtype : NULL);
    case VELO_AST_BINARY:
        return n->op == VELO_TOK_KW_IN &&
               velo_lang_type_is_shared(n->b != NULL ? n->b->rtype : NULL);
    case VELO_AST_CALL:
        return velo_ast_call_kind_applies(n) &&
               velo_ast_call_kind_is_shared_op(n->aux);
    default:
        return false;
    }
}

/* Does the NATIVE mode count a park POSITION that never waits -- an
 * `accept_tls` / `connect_tls` or a `reply` -- reached NOW? Only inside a
 * callee body (depth > 0): the position itself stores no resume state, but it
 * makes the body holding it a state-machine task natively
 * (codegen_classify.c's node_has_async_impl counts every TLS kind,
 * tls_park_kind_of != NONE, and node_is_chan_reply -- the twins this must
 * track), so the QUERIED call into that body is an implicit spawn + await:
 * the caller parks there. On the VM that callee runs as frames that never
 * suspend -- no park, so the VM mode is unchanged (the checker's mode bans the
 * TLS positions and does not count a reply). Read by dw_enter's TLS arm and
 * dw_builtin's `reply` arm. */
static bool
dw_native_position_in_callee(const dw_t *w)
{
    return w->mode == VELO_LANG_WAIT_MODE_NATIVE && w->depth > 0;
}

/* Enter callee @p d (a TASK_DECL, a method, or a LAMBDA) reached by the call
 * @p call: true if it can wait. */
static bool
dw_enter(dw_t *w, const velo_ast_node_t *call, const velo_ast_node_t *d,
         const velo_ast_node_t *owner, bool via_value)
{
    if (d == NULL) {
        return false;
    }
    if (w->depth == 0) {
        w->site = call; /* the call in the checked body a chain starts at */
    }
    if (d->kind == VELO_AST_TASK_DECL && d->b == NULL) {
        /* A body-less task: C code. It waits only by declaration. */
        int nat = velo_lang_meta_native_index(d);
        if (nat >= 0 && velo_nat_park_is_tls(velo_lang_native_at(nat)->park)) {
            /* `accept_tls` / `connect_tls` are park POSITIONS that never
             * wait (velo_nat_park_is_tls_wait): the checker's rule bans all
             * five, and neither backend ever suspends AT those two, so a
             * backend mode does not count the call itself — except the
             * NATIVE mode inside a callee body (*
             * dw_native_position_in_callee). */
            if (w->mode != VELO_LANG_WAIT_MODE_CHECK &&
                !velo_nat_park_is_tls_wait(velo_lang_native_at(nat)->park) &&
                !dw_native_position_in_callee(w)) {
                return false;
            }
            return dw_found(w, call, d->text, d->text_len);
        }
        if (velo_lang_meta_extern_runtime(d) == VELO_LANG_EXTERN_RT_COMPLEX ||
            velo_lang_meta_is_coroutine_extern(d)) {
            return dw_found(w, call, d->text, d->text_len);
        }
        if (w->txn_rule && (nat < 0 || dw_txn_effect_name(d))) {
            /* An `@extern` is C the checker cannot see into; an I/O
             * `@native` is a side effect. */
            return dw_found(w, call, d->text, d->text_len);
        }
        return false;
    }
    if (w->mode != VELO_LANG_WAIT_MODE_CHECK && d->kind == VELO_AST_TASK_DECL &&
        d->is_generator) {
        /* A GENERATOR body never suspends its consumer on either backend —
         * a parking pull faults (DEC-DC-8) — so in a backend mode a call
         * into one is no resume point, however its body reads. The
         * checker's rule still walks it. */
        return false;
    }
    for (size_t i = 0; i < w->nseen; i++) {
        if (w->seen[i] == d) {
            return false; /* explored, or on the path (see the file doc) */
        }
    }
    int mode = (int)w->mode;
    for (size_t i = 0; i < w->nnowait[mode]; i++) {
        if (w->nowait[mode][i] == d) {
            return false; /* a failed earlier query explored it */
        }
    }
    if (!ptr_push(&w->seen, &w->nseen, &w->seen_cap, d)) {
        w->oom = true;
        return true;
    }
    if (w->depth >= DW_MAX_DEPTH) {
        w->too_deep = true;
        return dw_found_lit(w, call, "a call chain too deep to prove");
    }
    w->path[w->depth++] = (dw_hop_t){d, owner, via_value};
    bool r;
    if (d->kind == VELO_AST_LAMBDA) {
        r = dw_walk(w, d->a);
    } else if (d->kind == VELO_AST_STRUCT_DECL) {
        /* A CONSTRUCTOR call runs the struct's FIELD DEFAULTS (its `b` is
         * the methods container, not code a ctor runs). Invariants and
         * refinement predicates are constant expressions — no call. */
        r = false;
        for (size_t i = 0; !r && i < d->items.count; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            r = f->kind == VELO_AST_FIELD && dw_walk(w, f->b);
        }
    } else {
        /* A parameter DEFAULT runs on a call that omits it. */
        r = false;
        for (size_t i = 0; !r && i < d->items.count; i++) {
            r = dw_walk(w, d->items.items[i]);
        }
        r = r || dw_walk(w, d->b);
    }
    w->depth--;
    return r;
}

/* The callee of a call through a function value as written: `f`,
 * `self.f`, or NULL for any other shape. */
static int
dw_fv_callee_name(const velo_ast_node_t *callee, char *out, size_t cap)
{
    if (callee->kind == VELO_AST_IDENT) {
        return snprintf(out, cap, "%.*s",
                        (int)(callee->text_len > 24 ? 24 : callee->text_len),
                        callee->text);
    }
    if (callee->kind == VELO_AST_ATTR && callee->a != NULL &&
        callee->a->kind == VELO_AST_IDENT) {
        return snprintf(
            out, cap, "%.*s.%.*s",
            (int)(callee->a->text_len > 16 ? 16 : callee->a->text_len),
            callee->a->text,
            (int)(callee->text_len > 16 ? 16 : callee->text_len), callee->text);
    }
    return -1;
}

/* A call through a function value whose TYPE carries `parks`
 * (docs/function-effects-design.md): the value's own effect set says it
 * waits, whatever the program's other lambdas do. */
static bool
dw_fv_typed_parks(dw_t *w, const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call->a;
    char name[48];
    if (w->depth == 0 && dw_fv_callee_name(callee, name, sizeof name) > 0) {
        (void)snprintf(w->fv_label, sizeof w->fv_label,
                       "calls '%s', a function value that parks", name);
        return dw_found(w, call, w->fv_label, (uint32_t)strlen(w->fv_label));
    }
    return dw_found_lit(w, call, "a function value that parks");
}

/* Does @p t mention a type variable (a generic template's signature)? */
static bool
dw_type_has_var(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 32) {
        return t != NULL;
    }
    if (t->kind == VELO_LT_VAR || t->kind == VELO_LT_ANY) {
        return true;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (dw_type_has_var(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return dw_type_has_var(t->elem, depth + 1) ||
           dw_type_has_var(t->key, depth + 1);
}

/* Can a value of function type @p vt sit in a slot of function type @p st?
 * Positions are invariant and a value's effects are a subset of its slot's
 * (docs/function-effects-design.md section 4), so a target of another
 * signature, or one that parks behind a slot that does not, is never the
 * callee. Unsure (no recorded type, a type variable): it can. */
static bool
dw_fv_fits(const velo_lang_type_t *st, const velo_lang_type_t *vt)
{
    if (st == NULL || vt == NULL || st->kind != VELO_LT_FUNC ||
        vt->kind != VELO_LT_FUNC || st->elem == NULL || vt->elem == NULL ||
        dw_type_has_var(st, 0) || dw_type_has_var(vt, 0)) {
        return true;
    }
    return velo_lang_type_eq(st, vt) && (vt->effects & ~st->effects) == 0;
}

/* A call through a function value. In the checker's mode its TYPE answers:
 * it waits iff the type says `parks` (every value stored into it fits it,
 * docs/function-effects-design.md). A backend mode, whose leaves differ from
 * the checker's (file I/O parks under the pipe latch), asks every possible
 * target that fits the slot (dw_fv_fits). */
static bool
dw_func_value(dw_t *w, const velo_ast_node_t *call)
{
    const velo_lang_type_t *ft = call->a != NULL ? call->a->rtype : NULL;
    if (w->txn_rule && ft != NULL && ft->kind == VELO_LT_FUNC &&
        (ft->effects & VELO_LANG_FX_MUTATES) != 0) {
        return dw_found_lit(w, call, "a function value that mutates");
    }
    /* A transaction asks every possible target: no effect names print. */
    if (w->mode == VELO_LANG_WAIT_MODE_CHECK && !w->txn_rule && ft != NULL &&
        ft->kind == VELO_LT_FUNC && ft->elem != NULL) {
        return (ft->effects & VELO_LANG_FX_PARKS) != 0 &&
               dw_fv_typed_parks(w, call);
    }
    if (!w->fv_built) {
        w->fv_built = true;
        if (!dw_collect_fv(w, w->program)) {
            w->oom = true;
            return true;
        }
    }
    for (size_t i = 0; i < w->nfv; i++) {
        const velo_ast_node_t *t = w->fv[i];
        if (!dw_fv_fits(ft, t->rtype)) {
            continue;
        }
        if (dw_enter(w, call, t->kind == VELO_AST_LAMBDA ? t : t->resolved_decl,
                     NULL, true)) {
            return true;
        }
    }
    return false;
}

/* A method call on a PROTOCOL receiver dispatches at run time: it waits iff
 * the method of that name on some struct that SATISFIES the protocol can (an
 * unrelated struct with a same-named method is no candidate). */
static bool
dw_dispatch(dw_t *w, const velo_ast_node_t *call, const velo_ast_node_t *attr,
            const velo_ast_node_t *proto)
{
    for (size_t i = 0; i < w->program->items.count; i++) {
        const velo_ast_node_t *d = w->program->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL ||
            !struct_satisfies_protocol(d, proto)) {
            continue;
        }
        const velo_ast_node_t *m = method_lookup(d, attr->text, attr->text_len);
        if (m != NULL && dw_enter(w, call, m, d, false)) {
            return true;
        }
    }
    return false;
}

/* A FILE I/O builtin call (@p name its callee IDENT): the forms the VM
 * compiles to a parking IO opcode — `readline`/`read`/`lines` (IO_READ),
 * `write(f, s)` (IO_WRITE) and `print(…, file=f)` (PRINT onto a File) —
 * mirroring compiler.c's own arity tests for each. They park only under the
 * pipe latch (velo_lang_waits_has_pipe); without it both backends wait in
 * place. */
static bool
dw_is_file_io_call(const velo_ast_node_t *call, const velo_ast_node_t *name)
{
    if (call->items.count == 1 &&
        (dw_name_is(name, "readline") || dw_name_is(name, "read") ||
         dw_name_is(name, "lines"))) {
        return true;
    }
    if (call->items.count == 2 && dw_name_is(name, "read")) {
        return true; /* read(f, n) */
    }
    if (call->items.count == 2 && dw_name_is(name, "write")) {
        return true;
    }
    if (dw_name_is(name, "print")) {
        for (size_t i = 0; i < call->items.count; i++) {
            const velo_ast_node_t *a = call->items.items[i];
            if (a->kind == VELO_AST_KWARG && dw_name_is(a, "file")) {
                /* Only a File target parks; `file=None` is the print
                 * stream. */
                return dw_kind(a->a) == VELO_LT_FILE;
            }
        }
    }
    return false;
}

/* NATIVE mode only: a print or write the VM runs without parking is no park
 * natively either (nopark_plan.h). */
static bool
dw_no_park_write(dw_t *w, const velo_ast_node_t *call)
{
    if (w->mode != VELO_LANG_WAIT_MODE_NATIVE ||
        velo_lang_nopark_plan_building()) {
        return false;
    }
    if (!w->nopark_known) {
        w->nopark_known = true;
        if (velo_lang_nopark_plan_create(w->program, true, &w->nopark) !=
            VELO_SUCCESS) {
            w->nopark = NULL;
        }
    }
    return velo_lang_nopark_plan_has(w->nopark, call);
}

/* A builtin (unresolved, non-function-value) call named @p name. */
static bool
dw_builtin(dw_t *w, const velo_ast_node_t *call, const velo_ast_node_t *name)
{
    static const char *const parks[] = {
        "recv",
        "ask",
        "accept",
        "connect",
        "sock_recv",
        "sock_read",
        "sock_read_bytes",
        "sock_write",
        "sock_write_bytes",
        "sock_send",
    };
    for (size_t i = 0; i < sizeof parks / sizeof parks[0]; i++) {
        if (dw_name_is(name, parks[i])) {
            return dw_found(w, call, name->text, name->text_len);
        }
    }
    if (w->txn_rule && dw_txn_effect_name(name)) {
        return dw_found(w, call, name->text, name->text_len);
    }
    if (dw_name_is(name, "reply") &&
        (w->gen_reply || dw_native_position_in_callee(w))) {
        return dw_found(w, call, name->text, name->text_len);
    }
    if (dw_name_is(name, "send")) {
        if (!w->latch_known) {
            w->latch_known = true;
            w->has_bounded = dw_has_bounded_mint(w->program);
        }
        if (w->has_bounded) {
            return dw_found_lit(w, call, "send on a bounded channel");
        }
    }
    if (w->mode != VELO_LANG_WAIT_MODE_CHECK &&
        (((dw_name_is(name, "print") || dw_is_file_io_call(call, name)) &&
          velo_lang_waits_has_pipe(w) && !dw_no_park_write(w, call)) ||
         dw_file_site(w, call))) {
        return dw_found(w, call, name->text, name->text_len);
    }
    return false;
}

static bool
dw_call(dw_t *w, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (w->mode != VELO_LANG_WAIT_MODE_CHECK && dw_file_site(w, n) &&
        callee != NULL) {
        /* A call at a FILE PARK SITE parks itself: a File builtin's or an
         * offload row's. */
        return dw_found(w, n, callee->text, callee->text_len);
    }
    if (velo_ast_call_kind_applies(n) &&
        velo_ast_call_kind_is_served_op(n->aux)) {
        /* One request and one reply: the caller parks on the owner. */
        return dw_found_lit(w, n, "a served Dict operation");
    }
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_TASK_DECL) {
        return dw_enter(w, n, n->resolved_decl, NULL, false);
    }
    if (velo_ast_call_kind_applies(n) && n->aux == VELO_AST_CALL_STRUCT_CTOR &&
        dw_kind(n) == VELO_LT_STRUCT && n->rtype->sdecl != NULL) {
        if (dw_enter(w, n, n->rtype->sdecl, NULL, false)) {
            return true;
        }
    }
    if (callee == NULL) {
        return false;
    }
    if (callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        const velo_ast_node_t *recv = callee->a;
        switch (dw_kind(recv)) {
        case VELO_LT_STRUCT:
        case VELO_LT_ENUM: {
            const velo_ast_node_t *owner = recv->rtype->sdecl;
            const velo_ast_node_t *m =
                method_lookup(owner, callee->text, callee->text_len);
            if (m != NULL) {
                return dw_enter(w, n, m, owner, false);
            }
            break;
        }
        case VELO_LT_PROTOCOL:
            /* (A method call on a SUM receiver is a checker error — "method
             * call requires a struct, enum or protocol" — so no SUM arm.) */
            return dw_dispatch(w, n, callee, recv->rtype->sdecl);
        default:
            break;
        }
    }
    if (dw_kind(callee) == VELO_LT_FUNC) {
        return dw_func_value(w, n);
    }
    if (callee->kind == VELO_AST_IDENT) {
        return dw_builtin(w, n, callee);
    }
    return false;
}

static velo_ast_visit_t
dw_verdict(bool found)
{
    return found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
}

/* The dunders the language runs IMPLICITLY on a value of recorded type @p t
 * (`__str__` under str / print / an f-string, `__hash__` / `__eq__` under a
 * keyed container): the TXN-PURE query enters every one a value of the type
 * could reach, at any node of the type (conservative: whether the node is
 * rendered or keyed is not asked), elements, fields and a protocol's
 * structs included. True when one reaches a leaf. */
static bool dw_txn_type_dunders(dw_t *w, const velo_ast_node_t *at,
                                const velo_lang_type_t *t, int depth);

static bool
dw_txn_struct_dunders(dw_t *w, const velo_ast_node_t *at,
                      const velo_ast_node_t *sd, int depth)
{
    /* The one exemption: the enclosing method's own `self`, read in its
     * body, is not rendered or keyed again by being read. It is not
     * memoised, so another value of the struct still enters every dunder. */
    const velo_ast_node_t *decl = w->txn_decl;
    bool own_self = w->depth == 0 && at->kind == VELO_AST_IDENT &&
                    decl != NULL && dw_name_is(at, "self") &&
                    method_lookup(sd, decl->text, decl->text_len) == decl;
    if (!own_self) {
        for (size_t i = 0; i < w->ntxn_structs; i++) {
            if (w->txn_structs[i] == sd) {
                return false; /* entered by this query already */
            }
        }
        if (!ptr_push(&w->txn_structs, &w->ntxn_structs, &w->txn_structs_cap,
                      sd)) {
            w->oom = true;
            return true;
        }
    }
    static const char *const names[] = {"__str__", "__hash__", "__eq__"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const velo_ast_node_t *m =
            method_lookup(sd, names[i], (uint32_t)strlen(names[i]));
        if (m != NULL && !(own_self && m == decl) &&
            dw_enter(w, at, m, sd, false)) {
            return true;
        }
    }
    /* A derived rendering or key reads every field. */
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f->kind == VELO_AST_FIELD &&
            dw_txn_type_dunders(w, at, f->rtype, depth + 1)) {
            return true;
        }
    }
    return false;
}

static bool
dw_txn_type_dunders(dw_t *w, const velo_ast_node_t *at,
                    const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 8 || w->found) {
        return w->found;
    }
    if (t->kind == VELO_LT_STRUCT && t->sdecl != NULL &&
        dw_txn_struct_dunders(w, at, t->sdecl, depth)) {
        return true;
    }
    if (t->kind == VELO_LT_PROTOCOL && t->sdecl != NULL) {
        for (size_t i = 0; i < w->program->items.count; i++) {
            const velo_ast_node_t *d = w->program->items.items[i];
            if (d->kind == VELO_AST_STRUCT_DECL &&
                struct_satisfies_protocol(d, t->sdecl) &&
                dw_txn_struct_dunders(w, at, d, depth)) {
                return true;
            }
        }
    }
    for (uint32_t i = 0; i < t->nelems && t->elems != NULL; i++) {
        if (dw_txn_type_dunders(w, at, t->elems[i], depth + 1)) {
            return true;
        }
    }
    return dw_txn_type_dunders(w, at, t->elem, depth + 1) ||
           dw_txn_type_dunders(w, at, t->key, depth + 1);
}

static velo_ast_visit_t
dw_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    dw_t *w = ctx;
    if (w->txn_rule && n->rtype != NULL &&
        dw_txn_type_dunders(w, n, n->rtype, 0)) {
        return VELO_AST_VISIT_STOP;
    }
    if (w->txn_rule && w->depth > 0 && dw_txn_shared_op(n)) {
        return dw_verdict(dw_found_lit(w, n, "a shared-collection operation"));
    }
    switch (n->kind) {
    case VELO_AST_SLEEP:
        return dw_verdict(dw_found_lit(w, n, "sleep"));
    case VELO_AST_AWAIT:
        return dw_verdict(dw_found_lit(w, n, "await"));
    case VELO_AST_SELECT:
        return dw_verdict(dw_found_lit(w, n, "select"));
    case VELO_AST_SPAWN:
        return dw_verdict(dw_found_lit(w, n, "spawn"));
    case VELO_AST_WITH:
        /* Only ever `with Domain()`: a file `with` desugars to a BLOCK. */
        return dw_verdict(dw_found_lit(w, n, "with Domain"));
    case VELO_AST_CANCEL:
        return dw_verdict(dw_found_lit(w, n, "cancel"));
    case VELO_AST_FOR:
        if (n->flag) {
            return dw_verdict(dw_found_lit(w, n, "a coop loop"));
        }
        if (dw_kind(n->b) == VELO_LT_CHAN) {
            return dw_verdict(dw_found_lit(w, n, "for over a channel"));
        }
        if (dw_kind(n->b) == VELO_LT_FILE &&
            w->mode != VELO_LANG_WAIT_MODE_CHECK &&
            (velo_lang_waits_has_pipe(w) || dw_file_site(w, n))) {
            return dw_verdict(dw_found_lit(w, n, "for over a file"));
        }
        break;
    case VELO_AST_COMPREHENSION:
        if (w->mode == VELO_LANG_WAIT_MODE_VM &&
            dw_kind(n->c) == VELO_LT_FILE && velo_lang_waits_has_pipe(w)) {
            return dw_verdict(
                dw_found_lit(w, n, "a comprehension over a file"));
        }
        break;
    case VELO_AST_WHILE:
        if (n->flag) {
            return dw_verdict(dw_found_lit(w, n, "a coop loop"));
        }
        break;
    case VELO_AST_LAMBDA:
        /* Making a function value runs nothing; CALLING one is a call. */
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_CALL:
        if (dw_call(w, n)) {
            return VELO_AST_VISIT_STOP;
        }
        break;
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Walk @p n for the first wait — direct, or through a call. A call into a
 * body walks that body here again, at most DW_MAX_DEPTH calls deep. */
static bool
dw_walk(dw_t *w, const velo_ast_node_t *n)
{
    return velo_ast_visit(n, dw_walk_visit, w);
}

/* The longest call-chain text either diagnostic carries; the actual budget
 * is narrower when the fixed text around the chain is longer (dw_report). */
#define DW_VIA_MAX 70

/* tc_fail's message size (VELO_LANG_EVAL_ERROR_MAX, incl. the NUL), and the
 * longest wait label a message quotes. */
#define DW_MSG_MAX 160
#define DW_LABEL_MAX 32

/* Append @p name (@p len bytes) to @p out, cut to @p max bytes with a "..."
 * marker when longer. */
static int
dw_put_name(char *out, size_t cap, const char *name, uint32_t len, int max)
{
    if ((int)len <= max) {
        return snprintf(out, cap, "%.*s", (int)len, name);
    }
    return snprintf(out, cap, "%.*s...", max - 3, name);
}

/* One hop of the chain, as the user wrote its names (decl_name: a clone shows
 * its generic's source name, never the mangled one). */
static void
dw_format_hop(const dw_hop_t *h, char *out, size_t cap)
{
    size_t at = 0;
    int k;
    if (h->decl->kind == VELO_AST_LAMBDA) {
        (void)snprintf(out, cap, "a lambda");
        return;
    }
    if (h->via_value) {
        k = snprintf(out, cap, "function value ");
        at += k > 0 ? (size_t)k : 0;
    }
    k = snprintf(out + at, cap - at, "'");
    at += k > 0 ? (size_t)k : 0;
    uint32_t len = 0;
    const char *name;
    if (h->owner != NULL) {
        name = decl_name(h->owner, &len);
        k = dw_put_name(out + at, cap - at, name, len, 16);
        at += k > 0 ? (size_t)k : 0;
        k = snprintf(out + at, cap - at, ".");
        at += k > 0 ? (size_t)k : 0;
    }
    name = decl_name(h->decl, &len);
    k = dw_put_name(out + at, cap - at, name, len, 20);
    at += k > 0 ? (size_t)k : 0;
    (void)snprintf(out + at, cap - at, "'");
}

/* Is hop @p h a prelude-internal helper (a `_`-named prelude task a
 * checker rewrite calls)? The user never wrote that call, so the chain
 * leaves it out, as a fault's frames do. */
static bool
dw_hop_is_prelude_internal(const tc_t *tc, const dw_hop_t *h)
{
    uint16_t pmod = 0;
    if (h->decl->kind != VELO_AST_TASK_DECL || h->owner != NULL ||
        !tc_prelude_mod(tc, &pmod) || h->decl->mod_id != pmod) {
        return false;
    }
    uint32_t len = 0;
    const char *name = decl_name(h->decl, &len);
    return len > 0 && name[0] == '_';
}

/* Report the wait @p w found, as "<head> (<label>[ via <chain>])<tail>":
 * @p head says which body may not wait ("a defer body cannot wait"), @p tail
 * why. The chain gets whatever of the message the fixed text leaves (at most
 * DW_VIA_MAX), so the tail always survives. */
static void
dw_report(dw_t *w, const char *head, const char *tail)
{
    tc_t *tc = w->tc;
    if (w->oom) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, w->site, "out of memory");
        return;
    }
    int label_len =
        (int)(w->label_len > DW_LABEL_MAX ? DW_LABEL_MAX : w->label_len);
    if (w->nchain == 0) {
        /* No chain to make room for: the whole label (a function-value
         * find's names its callee). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, w->wait_node, "%s (%.*s)%s", head,
                (int)(w->label_len > DW_LABEL_MAX_FV ? DW_LABEL_MAX_FV
                                                     : w->label_len),
                w->label, tail);
        return;
    }
    /* " (" + label + " via " + ")" around the chain, and the NUL. */
    size_t fixed = strlen(head) + 2 + DW_LABEL_MAX + 5 + 1 + strlen(tail) + 1;
    size_t via_max = fixed < DW_MSG_MAX ? DW_MSG_MAX - fixed : 0;
    if (via_max > DW_VIA_MAX) {
        via_max = DW_VIA_MAX;
    }
    /* The call chain from the call in the body down to the wait. A hop that
     * would not leave room for the " -> ..." elision is dropped, and the
     * elision says so. */
    static const char elide[] = " -> ...";
    char via[DW_VIA_MAX + 1];
    size_t at = 0;
    via[0] = '\0';
    int shown = 0;
    for (int i = 0; i < w->nchain; i++) {
        if (dw_hop_is_prelude_internal(tc, &w->chain[i])) {
            continue;
        }
        char hop[64];
        dw_format_hop(&w->chain[i], hop, sizeof hop);
        size_t need = strlen(hop) + (shown > 0 ? 4 : 0);
        bool last = i == w->nchain - 1;
        size_t reserve = last ? 0 : sizeof elide - 1;
        size_t room = at + reserve < via_max ? via_max - at - reserve : 0;
        if (shown == DW_MSG_HOPS || need > room) {
            (void)snprintf(via + at, sizeof via - at, "%s", elide);
            break;
        }
        int k = snprintf(via + at, sizeof via - at, "%s%s",
                         shown > 0 ? " -> " : "", hop);
        if (k < 0) {
            break;
        }
        at += (size_t)k;
        shown++;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, w->site, "%s (%.*s via %s)%s", head,
            label_len, w->label, via, tail);
}

/* Reset @p w for one checker query rooted at @p site. */
static void
dw_begin(dw_t *w, const velo_ast_node_t *site)
{
    w->nseen = 0;
    w->depth = 0;
    w->found = false;
    w->nchain = 0;
    w->site = site;
}

/* Check one defer body. Each defer is one query with an empty visited set:
 * the walk stops at the first wait, and a transitive one is reported on the
 * CALL in the defer body that starts its chain. */
static void
dw_check_defer(dw_t *w, const velo_ast_node_t *defer)
{
    dw_begin(w, defer);
    if (dw_walk(w, defer->b)) {
        dw_report(w, "a defer body cannot wait", "; defers must not suspend");
    }
}

/* Find every DEFER under @p n (a body: any block depth, a nested defer's own
 * — a parse error today — included for totality) and check it. A lambda's
 * body is an expression and holds none. */
static void
dw_find_defers(dw_t *w, const velo_ast_node_t *n)
{
    if (n == NULL || w->tc->failed) {
        return;
    }
    if (n->kind == VELO_AST_DEFER) {
        dw_check_defer(w, n);
        if (w->tc->failed) {
            return;
        }
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            tc_fail(w->tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return;
        }
        for (size_t i = 0; i < nk && !w->tc->failed; i++) {
            dw_find_defers(w, kids[i]);
        }
        free((void *)kids);
        return;
    }
    dw_find_defers(w, n->a);
    dw_find_defers(w, n->b);
    dw_find_defers(w, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        dw_find_defers(w, n->items.items[i]);
    }
}

/* Check every defer body in @p decl (a task or a method) — in its declaring
 * module's scope, so a diagnostic lands in that module's file. */
static void
dw_check_decl(dw_t *w, const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->b == NULL) {
        return;
    }
    uint16_t saved = w->tc->cur_mod;
    w->tc->cur_mod = decl->mod_id;
    dw_find_defers(w, decl->b);
    w->tc->cur_mod = saved;
}

void
tc_check_defer_waits(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    dw_t w = {.tc = tc, .program = program};
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            dw_check_decl(&w, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                dw_check_decl(&w, d->b->items.items[m]);
            }
        }
    }
    free((void *)w.fv);
    free((void *)w.seen);
}

/* Whether the wait just found is the leaf spelled @p s. */
static bool
dw_name_is_label(const dw_t *w, const char *s)
{
    return w->label_len == strlen(s) && memcmp(w->label, s, w->label_len) == 0;
}

/* Check one generator @p gen (a task or a method) — in its declaring
 * module's scope. The whole body is one query: a generator body cannot
 * suspend at all, so the first wait anywhere in it (a call that reaches one
 * included) is the error. */
static void
dw_check_generator(dw_t *w, const velo_ast_node_t *gen)
{
    if (gen == NULL || !gen->is_generator || gen->b == NULL) {
        return;
    }
    uint16_t saved = w->tc->cur_mod;
    w->tc->cur_mod = gen->mod_id;
    dw_begin(w, gen);
    if (dw_walk(w, gen->b)) {
        if (dw_name_is_label(w, "reply")) {
            dw_report(w, "a generator body cannot reply()",
                      " — answer the call in the task that recv()'d it");
        } else {
            dw_report(w, "a generator body cannot suspend",
                      " — it is driven by its consumer");
        }
    }
    w->tc->cur_mod = saved;
}

void
tc_check_generator_waits(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    dw_t w = {.tc = tc, .program = program, .gen_reply = true};
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            dw_check_generator(&w, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                dw_check_generator(&w, d->b->items.items[m]);
            }
        }
    }
    free((void *)w.fv);
    free((void *)w.seen);
}

/* Check one no-wait body @p m -- a no-wait dunder or, when
 * @p enum_method, any method of an enum -- in its declaring
 * module's scope. The whole body is one query, exactly the generator rule's:
 * the language runs such a body where nothing could resume a park (an enum's
 * self is a bare ordinal with no owning task). */
static void
dw_check_nowait_body(dw_t *w, const velo_ast_node_t *m, bool enum_method)
{
    if (m == NULL || m->kind != VELO_AST_TASK_DECL || m->b == NULL ||
        !(enum_method || method_is_nowait_dunder(m))) {
        return;
    }
    uint16_t saved = w->tc->cur_mod;
    w->tc->cur_mod = m->mod_id;
    dw_begin(w, m);
    if (dw_walk(w, m->b)) {
        char head[64];
        (void)snprintf(head, sizeof head, "%s'%.*s' cannot suspend",
                       enum_method ? "enum method " : "",
                       (int)(m->text_len > 16 ? 16 : m->text_len), m->text);
        /* A short tail: dw_report gives the call chain what the fixed
         * text leaves of the 160-byte message. */
        dw_report(w, head, " — it runs where nothing can resume it");
    }
    w->tc->cur_mod = saved;
}

void
tc_check_dunder_waits(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    dw_t w = {.tc = tc, .program = program};
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                dw_check_nowait_body(&w, d->b->items.items[m],
                                     d->kind == VELO_AST_ENUM_DECL);
            }
        }
    }
    free((void *)w.fv);
    free((void *)w.seen);
}

/* Check the TRANSACTION @p txn's body: one query, the generator rule's
 * shape, with the TXN-PURE leaves (§4.2 rules 1 and 3). */
bool
tc_txn_body_impure(tc_t *tc, const velo_ast_node_t *program,
                   const velo_ast_node_t *decl, const velo_ast_node_t *txn)
{
    dw_t w = {.tc = tc, .program = program, .txn_rule = true, .txn_decl = decl};
    dw_begin(&w, txn);
    bool found = dw_walk(&w, txn->b);
    if (found) {
        dw_report(&w, "a transaction body may run more than once",
                  " — it cannot wait or have a side effect");
    }
    free((void *)w.fv);
    free((void *)w.txn_structs);
    free((void *)w.seen);
    return found;
}

/* ------------------------------------------------- the shared query --- */

velo_lang_waits_t *
velo_lang_waits_create(const velo_ast_node_t *program)
{
    if (program == NULL) {
        return NULL;
    }
    velo_lang_waits_t *w = (velo_lang_waits_t *)calloc(1, sizeof *w);
    if (w != NULL) {
        w->program = program;
    }
    return w;
}

velo_lang_waits_t *
velo_lang_waits_create_without_sites(const velo_ast_node_t *program)
{
    velo_lang_waits_t *w = velo_lang_waits_create(program);
    if (w != NULL) {
        w->no_sites = true;
    }
    return w;
}

bool
velo_lang_waits_body(velo_lang_waits_t *w, const velo_ast_node_t *decl,
                     velo_lang_wait_mode_t mode)
{
    if (w == NULL || decl == NULL ||
        (unsigned)mode >= VELO_LANG_WAIT_MODE_COUNT) {
        return true;
    }
    w->mode = mode;
    w->nseen = 0;
    w->depth = 0;
    w->found = false;
    w->too_deep = false;
    w->nchain = 0;
    w->site = decl;
    bool found = dw_enter(w, decl, decl, NULL, false);
    if (w->oom) {
        return true;
    }
    if (!found) {
        for (size_t i = 0; i < w->nseen; i++) {
            if (!ptr_push(&w->nowait[mode], &w->nnowait[mode],
                          &w->nowait_cap[mode], w->seen[i])) {
                break;
            }
        }
    }
    return found;
}

void
velo_lang_waits_destroy(velo_lang_waits_t *w)
{
    if (w == NULL) {
        return;
    }
    velo_lang_nopark_plan_destroy(w->nopark);
    free((void *)w->fv);
    free((void *)w->seen);
    for (int m = 0; m < VELO_LANG_WAIT_MODE_COUNT; m++) {
        free((void *)w->nowait[m]);
    }
    free(w);
}

velo_lang_wait_reach_t
velo_lang_waits_call(velo_lang_waits_t *w, const velo_ast_node_t *call,
                     velo_lang_wait_mode_t mode)
{
    if (w == NULL || call == NULL || call->kind != VELO_AST_CALL ||
        (unsigned)mode >= VELO_LANG_WAIT_MODE_COUNT) {
        return VELO_LANG_WAIT_NONE;
    }
    w->mode = mode;
    w->nseen = 0;
    w->depth = 0;
    w->found = false;
    w->too_deep = false;
    w->nchain = 0;
    w->site = call;
    bool found = dw_call(w, call);
    if (w->oom) {
        /* An unproved callee might wait: the conservative answer. The flag
         * is sticky, so every later query answers the same. */
        return VELO_LANG_WAIT_CALLEE;
    }
    if (!found) {
        /* Nothing this query explored reaches a wait in this mode (plain
         * reachability: the explored set is closed under the call edges),
         * so remember it. A failed push only loses the memo. */
        for (size_t i = 0; i < w->nseen; i++) {
            if (!ptr_push(&w->nowait[mode], &w->nnowait[mode],
                          &w->nowait_cap[mode], w->seen[i])) {
                break;
            }
        }
        return VELO_LANG_WAIT_NONE;
    }
    /* A find with no hop recorded is the call itself (a parking builtin, a
     * TLS `@native`, a complex / coroutine `@extern`); any hop means a callee
     * body (or the depth cap, which is a callee too). */
    return w->nchain == 0 ? VELO_LANG_WAIT_DIRECT : VELO_LANG_WAIT_CALLEE;
}

bool
velo_lang_call_hides_spawn(velo_lang_waits_t *w, const velo_ast_node_t *call)
{
    return w == NULL ||
           velo_lang_waits_call(w, call, VELO_LANG_WAIT_MODE_NATIVE) ==
               VELO_LANG_WAIT_CALLEE;
}

/* ------------------------------------------------ the effect query --- */

bool
tc_fx_body_parks(velo_lang_waits_t *w, const velo_ast_node_t *d, bool *oom)
{
    w->mode = VELO_LANG_WAIT_MODE_CHECK;
    w->nseen = 0;
    w->depth = 0;
    w->found = false;
    w->too_deep = false;
    w->nchain = 0;
    w->site = d;
    bool found = dw_enter(w, d, d, NULL, false);
    *oom = w->oom;
    if (!found && !w->oom) {
        /* The explored set reaches no park: memoised as
         * velo_lang_waits_call does (this context only ever answers the
         * effect query, so the CHECK-mode memo means the typed one). */
        for (size_t i = 0; i < w->nseen; i++) {
            if (!ptr_push(&w->nowait[VELO_LANG_WAIT_MODE_CHECK],
                          &w->nnowait[VELO_LANG_WAIT_MODE_CHECK],
                          &w->nowait_cap[VELO_LANG_WAIT_MODE_CHECK],
                          w->seen[i])) {
                break;
            }
        }
    }
    return found;
}
