/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_place.c
 * @brief The spawn-site PLACEMENT pass (the rule is spelled
 *        out in placement.h, the reader of what this writes).
 *
 * Runs at the back of the RECORDING check only (velo_lang_typecheck_types /
 * _diags with out_types — the check every backend, `--check` and the
 * debugger run), after every body and every monomorphized clone has been
 * checked and the generics are gone: it reads the per-node facts that check
 * records (`resolved_decl`, `rtype`) and stamps each VELO_AST_SPAWN node's
 * `placement_checked` + `pin_reason` (ast.h), which the ONE predicate
 * velo_lang_spawn_placement turns into the verdict both backends read.
 * velo_lang_typecheck (no types) is a test-only entry and leaves every site
 * unstamped — PINNED, the conservative answer.
 *
 * TWO WALKS PER SITE. The TYPE walk (place_type) decides whether a value of
 * a type may cross the spawn edge: words, immutable strings, moved handles,
 * a borrowed `Chan` (since the ring is spinlocked, chan.h —
 * unless the values it carries hold a handle, type_carries_handle)
 * and COPIED compounds whose parts cross in turn are fine; a function
 * value, a `Future`, an `@extern` handle and anything unrecorded pin (each with
 * its own reason). It runs over the callee's parameter types and its result
 * type. The BODY walk is the shared reach walk (velo/lang/reach.h: a
 * protocol dispatch to every satisfying struct's method, a call through a
 * function value to every task-as-value and lambda, a constructor to its
 * field defaults, a seen-set so a cycle is walked once), looking for a RECEIVE
 * from a channel (`recv(ch)`, `for x in ch` — DEC-447-5 (a): every receiver
 * of a channel shares one home, so a receiving body pins; a send, `len`,
 * `close` or a mint does not) or a reach into an `@extern` with an
 * `Emit[T]` slot / a coroutine extern. The first find pins the site; the
 * walks are per site and unmemoized (a spawn site is rare and the reachable
 * set small), which also keeps the answer independent of the order sites
 * are visited in.
 *
 * Every node kind without an arm is walked structurally (a, b, c, items):
 * the property is "contains a receive", and a node's children carry it or
 * not; the default for a CALLEE the walk cannot resolve is the pin, never
 * the admission.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/chan.h"       /* velo_lang_chan_type_is_request */
#include "velo/lang/extern_ffi.h" /* velo_lang_extern_emit_type */
#include "velo/lang/meta.h"
#include "velo/lang/placement.h"
#include "velo/lang/reach.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"

typedef struct {
    const velo_ast_node_t *program;
    /* The shared body walk (reach.h), one per program. */
    velo_lang_reach_t *reach;
    /* The current site's visited struct decls of the TYPE walk (a struct
     * holding a List of itself is walked once). */
    const velo_ast_node_t **tseen;
    size_t ntseen;
    size_t tseen_cap;
    /* The visited struct decls of type_carries_handle, reset
     * per channel it asks about. */
    const velo_ast_node_t **hseen;
    size_t nhseen;
    size_t hseen_cap;
    /* Per program item, whether it is REACHABLE from the main module
     * (prune.h's set), or NULL on OOM: a protocol fans out only to
     * the satisfiers a program can actually construct (an
     * imported module's unused channel-holding Handler, `http.Router`,
     * pinned every Handler spawn of every program importing it). */
    const bool *reached;
    /* The site scan's context: the task/method whose body is
     * being scanned and the `with Domain` blocks enclosing the current node,
     * innermost last -- a TlsContext argument's admission reads both. */
    const velo_ast_node_t *owner;
    const velo_ast_node_t **withs;
    size_t nwiths;
    size_t withs_cap;
    velo_lang_pin_reason_t reason; /* NONE until a find */
    bool oom;
} pw_t;

static bool
ptr_push(const velo_ast_node_t ***arr, size_t *n, size_t *cap,
         const velo_ast_node_t *p)
{
    if (*n == *cap) {
        size_t ncap = *cap == 0 ? 16 : *cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)*arr, ncap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        *arr = grown;
        *cap = ncap;
    }
    (*arr)[(*n)++] = p;
    return true;
}

static bool
ptr_seen(const velo_ast_node_t *const *arr, size_t n, const velo_ast_node_t *p)
{
    for (size_t i = 0; i < n; i++) {
        if (arr[i] == p) {
            return true;
        }
    }
    return false;
}

/* Record the first find; true so the caller unwinds. */
static bool
pw_pin(pw_t *w, velo_lang_pin_reason_t reason)
{
    if (w->reason == VELO_LANG_PIN_NONE) {
        w->reason = reason;
    }
    return true;
}

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

/* The struct decl a SUM variant IDENT names: by name AND module, which
 * identify one declaration. NULL when not found. */
static const velo_ast_node_t *
variant_struct_decl(const pw_t *w, const velo_ast_node_t *v)
{
    for (size_t i = 0; i < w->program->items.count; i++) {
        const velo_ast_node_t *d = w->program->items.items[i];
        if (d != NULL && d->kind == VELO_AST_STRUCT_DECL &&
            d->text_len == v->text_len && d->mod_id == v->mod_id &&
            memcmp(d->text, v->text, v->text_len) == 0) {
            return d;
        }
    }
    return NULL;
}

/* ---------------------------------------------------------- the TYPE walk */

static bool place_type(pw_t *w, const velo_lang_type_t *t,
                       velo_lang_pin_reason_t unknown_as, bool top_level);

/* The fields of struct @p sdecl (and, for a protocol, of every struct that
 * satisfies it; for a sum, of every variant). */
/* Whether program item @p i is a struct a PROTOCOL value of @p proto can hold:
 * it satisfies @p proto and the program can reach it (w->reached — the one
 * fan-out rule every protocol walk here shares). */
static bool
pw_satisfier(const pw_t *w, size_t i, const velo_ast_node_t *proto)
{
    const velo_ast_node_t *d = w->program->items.items[i];
    return d != NULL && d->kind == VELO_AST_STRUCT_DECL &&
           (w->reached == NULL || w->reached[i]) &&
           struct_satisfies_protocol(d, proto);
}

static bool
place_decl_fields(pw_t *w, const velo_ast_node_t *sdecl,
                  velo_lang_pin_reason_t unknown_as)
{
    if (sdecl == NULL) {
        return pw_pin(w, unknown_as);
    }
    if (ptr_seen(w->tseen, w->ntseen, sdecl)) {
        return false; /* a recursive type: already walked */
    }
    if (!ptr_push(&w->tseen, &w->ntseen, &w->tseen_cap, sdecl)) {
        w->oom = true;
        return pw_pin(w, unknown_as);
    }
    switch (sdecl->kind) {
    case VELO_AST_STRUCT_DECL:
        if (has_extern_attr(sdecl)) {
            /* An `@extern` handle (or a handle VIEW): a raw C pointer. */
            return pw_pin(w, VELO_LANG_PIN_ARG_EXTERN_HANDLE);
        }
        if (velo_ast_decl_is_generic(sdecl)) {
            return pw_pin(w, unknown_as);
        }
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            if (f == NULL || f->kind != VELO_AST_FIELD) {
                continue;
            }
            const velo_lang_type_t *ft = tc_field_rtype(f);
            if (place_type(w, ft, unknown_as, false)) {
                return true;
            }
        }
        return false;
    case VELO_AST_PROTOCOL_DECL:
        /* A protocol value is one of the structs that satisfy it: every one
         * is a possible crossing (an unrelated struct with a same-named
         * method is no candidate — struct_satisfies_protocol's rule). */
        for (size_t i = 0; i < w->program->items.count; i++) {
            const velo_ast_node_t *d = w->program->items.items[i];
            if (pw_satisfier(w, i, sdecl) && !velo_ast_decl_is_generic(d) &&
                place_decl_fields(w, d, unknown_as)) {
                return true;
            }
        }
        return false;
    case VELO_AST_SUM_DECL:
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *v = sdecl->items.items[i];
            if (v == NULL) {
                continue;
            }
            if (place_decl_fields(w, variant_struct_decl(w, v), unknown_as)) {
                return true;
            }
        }
        return false;
    case VELO_AST_ENUM_DECL:
        return false; /* an int ordinal */
    default:
        return pw_pin(w, unknown_as);
    }
}

/* THE "CARRIES A HANDLE" PREDICATE: may a value of type @p t
 * hold an `@extern` opaque handle (a raw C pointer — a TlsConn, a
 * TlsContext), a Socket or a File, anywhere inside it — the element, key,
 * tuple positions, a struct's fields, every satisfier of a protocol (the
 * reachable ones, pw_satisfier), every variant of a sum, an error union's
 * halves, a nested channel's request and reply types? A function value may
 * capture one and an unrecorded / generic / unknown type may be one, so
 * both answer YES (the conservative side: a wrong yes pins a child, a wrong
 * no shares a handle between cores). Uses its own seen-set (hseen) so it
 * can run from inside place_type's walk without reading that walk's
 * visited structs as "walked".
 *
 * READERS (keep exact): place_type's VELO_LT_CHAN arm, for a parameter (or
 * a field/element of one) — a channel crossing the spawn edge whose values
 * carry a handle would let a placed child keep using what it sent to a
 * receiver on another core, so it pins `arg-chan-handle`. A RESULT channel
 * pins regardless (result-shared). */
static bool type_carries_handle(pw_t *w, const velo_lang_type_t *t);

static bool
decl_carries_handle(pw_t *w, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL) {
        return true; /* unresolved: conservatively a handle */
    }
    if (ptr_seen(w->hseen, w->nhseen, sdecl)) {
        return false; /* a recursive type: already walked */
    }
    if (!ptr_push(&w->hseen, &w->nhseen, &w->hseen_cap, sdecl)) {
        w->oom = true;
        return true;
    }
    switch (sdecl->kind) {
    case VELO_AST_STRUCT_DECL:
        if (has_extern_attr(sdecl) || velo_ast_decl_is_generic(sdecl)) {
            return true;
        }
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            if (f != NULL && f->kind == VELO_AST_FIELD &&
                type_carries_handle(w, tc_field_rtype(f))) {
                return true;
            }
        }
        return false;
    case VELO_AST_PROTOCOL_DECL:
        for (size_t i = 0; i < w->program->items.count; i++) {
            const velo_ast_node_t *d = w->program->items.items[i];
            if (pw_satisfier(w, i, sdecl) && !velo_ast_decl_is_generic(d) &&
                decl_carries_handle(w, d)) {
                return true;
            }
        }
        return false;
    case VELO_AST_SUM_DECL:
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *v = sdecl->items.items[i];
            if (v != NULL &&
                decl_carries_handle(w, variant_struct_decl(w, v))) {
                return true;
            }
        }
        return false;
    case VELO_AST_ENUM_DECL:
        return false; /* an int ordinal */
    default:
        return true;
    }
}

static bool
type_carries_handle(pw_t *w, const velo_lang_type_t *t)
{
    if (t == NULL) {
        return true; /* unrecorded */
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_ARRAY:
    case VELO_LT_RANGE:
        return false;
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        return true;
    case VELO_LT_SHARED_DICT: /* scalar keys and values: no handle inside */
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        return false;
    /* An optional is a by-value payload in a cell: copied. */
    case VELO_LT_OPTIONAL:
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_carries_handle(w, t->elem);
    case VELO_LT_DICT:
        return type_carries_handle(w, t->key) ||
               type_carries_handle(w, t->elem);
    case VELO_LT_CHAN:
        /* The request element rides `elem`, a request channel's REPLY
         * `key` (velo_lang_chan_type_is_request; a plain channel has no
         * reply, nothing carried). An unannotated `Chan()`'s NULL element
         * is unrecorded: a handle. */
        return type_carries_handle(w, t->elem) ||
               (velo_lang_chan_type_is_request(t) &&
                type_carries_handle(w, t->key));
    case VELO_LT_TUPLE:
        if (t->elems == NULL || t->nelems == 0) {
            return type_carries_handle(w, t->elem);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_carries_handle(w, t->elems[i])) {
                return true;
            }
        }
        return false;
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
        return decl_carries_handle(w, t->sdecl);
    case VELO_LT_ERRUNION:
        return type_carries_handle(w, t->elem) ||
               decl_carries_handle(w, t->sdecl);
    case VELO_LT_FUNC:   /* may capture one */
    case VELO_LT_FUTURE: /* may resolve to one */
    case VELO_LT_VAR:
    case VELO_LT_ANY:
    default:
        return true;
    }
}

/* May a value of type @p t cross the spawn edge? Words, immutable strings,
 * moved handles and a borrowed channel do; a copied compound does iff its
 * parts do; a shared mutable object (function value / Future), an `@extern`
 * handle and anything the walk does not classify pin — @p unknown_as names
 * the pin for the last group (ARG_UNKNOWN for a parameter, RESULT_SHARED
 * for the result). @p top_level: a Socket/File is MOVED only as a whole
 * parameter (mark_moved_spawn_args); one nested in a container or a field is
 * not a shape either backend crosses today (the VM's spawn faults, the
 * native gate declines), so it is reported unclassified rather than
 * admitted. */
static bool
place_type(pw_t *w, const velo_lang_type_t *t,
           velo_lang_pin_reason_t unknown_as, bool top_level)
{
    if (t == NULL) {
        return pw_pin(w, unknown_as); /* unrecorded: tkind's ANY arm */
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR: /* a word, copied */
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return false; /* immutable, shared; the spawner outlives the child */
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        /* MOVED into the child's own pool — as a whole parameter only. */
        return top_level ? false : pw_pin(w, unknown_as);
    case VELO_LT_ARRAY:
        return false; /* snapshotted; a pfor shares, by marker */
    /* An optional is a by-value payload in a cell: copied. */
    case VELO_LT_OPTIONAL:
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return place_type(w, t->elem, unknown_as, false);
    case VELO_LT_DICT:
        return place_type(w, t->key, unknown_as, false) ||
               place_type(w, t->elem, unknown_as, false);
    case VELO_LT_TUPLE:
        if (t->elems == NULL || t->nelems == 0) {
            return place_type(w, t->elem, unknown_as, false);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (place_type(w, t->elems[i], unknown_as, false)) {
                return true;
            }
        }
        return false;
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
        return place_decl_fields(w, t->sdecl, unknown_as);
    case VELO_LT_ERRUNION:
        return place_type(w, t->elem, unknown_as, false) ||
               place_decl_fields(w, t->sdecl, unknown_as);
    case VELO_LT_CHAN:
        /* A PARAMETER (or a field/element of one) crosses: the cell is a
         * spinlocked ring the minting scope outlives (chan.h) and the child
         * borrows its pointer exactly as it does on one core; what the child
         * DOES with it is the body walk's business (a receive pins). A RESULT
         * still pins: a cell owned by the ending child's pool must not be
         * adopted (the copy path rejects a conduit for the same reason). */
        if (unknown_as == VELO_LANG_PIN_RESULT_SHARED) {
            return pw_pin(w, VELO_LANG_PIN_RESULT_SHARED);
        }
        /* unless a value it carries holds an `@extern` handle
         * or a Socket/File — a placed child that sends one to a receiver
         * (pinned home) could keep using it after the send. */
        w->nhseen = 0;
        if (type_carries_handle(w, t)) {
            return pw_pin(w, VELO_LANG_PIN_ARG_CHAN_HANDLE);
        }
        return false;
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT: /* a request posts from any scheduler */
        /* REMOTE-SAFE (shared-collections §5.3): reads and commits work
         * from any scheduler, and the minting scope outlives the child, as
         * a Chan's; a result pins as a Chan's does. */
        if (unknown_as == VELO_LANG_PIN_RESULT_SHARED) {
            return pw_pin(w, VELO_LANG_PIN_RESULT_SHARED);
        }
        return false;
    case VELO_LT_FUNC:
        return pw_pin(w, unknown_as == VELO_LANG_PIN_RESULT_SHARED
                             ? VELO_LANG_PIN_RESULT_SHARED
                             : VELO_LANG_PIN_ARG_FUNC);
    case VELO_LT_FUTURE:
        return pw_pin(w, unknown_as == VELO_LANG_PIN_RESULT_SHARED
                             ? VELO_LANG_PIN_RESULT_SHARED
                             : VELO_LANG_PIN_ARG_FUTURE);
    case VELO_LT_RANGE:
    case VELO_LT_VAR:
    case VELO_LT_ANY:
    default:
        return pw_pin(w, unknown_as);
    }
}

/* ---------------------------------------------------------- the BODY walk */

/* The body walk is the shared reach walk (reach.h); these hooks are the
 * finds that pin. */

/* ITER-CHAN: each pull of `for x in ch` is a receive. */
static velo_ast_visit_t
place_node(void *ctx, const velo_ast_node_t *n)
{
    pw_t *w = ctx;
    if (n->kind == VELO_AST_FOR && n->b != NULL &&
        tkind(n->b->rtype) == VELO_LT_CHAN) {
        return pw_pin(w, VELO_LANG_PIN_BODY_CHAN_RECV) ? VELO_AST_VISIT_STOP
                                                       : VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_RECV_ARM) {
        /* a select's `case v = recv(ch):` receives as recv(ch) does */
        return pw_pin(w, VELO_LANG_PIN_BODY_CHAN_RECV) ? VELO_AST_VISIT_STOP
                                                       : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* A body-less task: C code. A builtin (`@native`) is the runtime's own and
 * multi-core clean; a coroutine extern or one with an `Emit[T]` slot reaches
 * the Emit host; any other extern is the user's C (the complex tier admits a
 * remote producer). */
static bool
place_bodyless(void *ctx, const velo_ast_node_t *d, const velo_ast_node_t *call)
{
    (void)call;
    pw_t *w = ctx;
    if (velo_lang_meta_is_native(d)) {
        return false;
    }
    if (velo_lang_meta_is_coroutine_extern(d)) {
        return pw_pin(w, VELO_LANG_PIN_BODY_EMIT);
    }
    for (size_t p = 0; p < d->items.count; p++) {
        const velo_ast_node_t *prm = d->items.items[p];
        if (prm != NULL && velo_lang_extern_emit_type(prm->a, NULL)) {
            return pw_pin(w, VELO_LANG_PIN_BODY_EMIT);
        }
    }
    return false;
}

/* A builtin call: the runtime's own. The one that pins is `recv(ch)`, the
 * RECEIVE a channel's single-home rule is about (DEC-447-5 (a));
 * `send`/`len`/`close`/`Chan()` cross cores. A user task NAMED recv has a
 * resolved_decl and was entered instead. */
static bool
place_builtin_call(void *ctx, const velo_ast_node_t *n)
{
    pw_t *w = ctx;
    const velo_ast_node_t *callee = n->a;
    if (callee->kind == VELO_AST_IDENT && callee->text_len == 4 &&
        memcmp(callee->text, "recv", 4) == 0 &&
        (n->items.count == 1 || n->items.count == 2) &&
        tkind(n->items.items[0]->rtype) == VELO_LT_CHAN) {
        return pw_pin(w, VELO_LANG_PIN_BODY_CHAN_RECV);
    }
    return false;
}

/* A callee the walk cannot enter pins, never admits. */
static bool
place_miss(void *ctx, velo_lang_reach_miss_t why, const velo_ast_node_t *decl,
           const velo_ast_node_t *call)
{
    (void)decl;
    (void)call;
    return pw_pin(ctx, why == VELO_LANG_REACH_MISS_DEPTH
                           ? VELO_LANG_PIN_BODY_DEPTH
                           : VELO_LANG_PIN_BODY_UNRESOLVED);
}

static const velo_lang_reach_ops_t g_place_reach = {
    .node = place_node,
    .bodyless = place_bodyless,
    .builtin_call = place_builtin_call,
    .miss = place_miss,
};

/* ------------------------------------------------------------ the sites */

/* (DEC-460-1 (b)): is parameter @p k (of type @p pt) a
 * `tls.TlsContext` the child only BORROWS from a spawner that keeps it alive
 * until the `with Domain` block the spawn is `inside` has joined the child
 * (tc_tls_ctx_spawn_borrow_ok)? Then it crosses: the SSL_CTX is immutable
 * after setup and mints sessions on any thread; only its FREE could race,
 * and that cannot happen before the join. */
static bool
place_ctx_borrowed(const pw_t *w, const velo_ast_node_t *spawn,
                   const velo_lang_type_t *pt, size_t k)
{
    if (!tc_rtype_is_tls_ctx(pt) || spawn->text == NULL ||
        spawn->text_len == 0) {
        return false;
    }
    for (size_t i = w->nwiths; i-- > 0;) {
        const velo_ast_node_t *wn = w->withs[i];
        if (wn->text_len == spawn->text_len &&
            memcmp(wn->text, spawn->text, spawn->text_len) == 0) {
            return tc_tls_ctx_spawn_borrow_ok(w->program, w->owner, wn->b,
                                              spawn, k);
        }
    }
    return false; /* not `inside` an enclosing block of this task */
}

/* Classify one spawn site. */
static velo_lang_pin_reason_t
place_site(pw_t *w, const velo_ast_node_t *spawn)
{
    w->ntseen = 0;
    w->reason = VELO_LANG_PIN_NONE;
    const velo_ast_node_t *call = spawn->a;
    if (call == NULL || call->kind != VELO_AST_CALL) {
        return VELO_LANG_PIN_UNRESOLVED_CALLEE;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *arg = call->items.items[i];
        if (arg != NULL && arg->kind == VELO_AST_KWARG) {
            arg = arg->a;
        }
        if (arg != NULL && arg->spawn_borrow) {
            return VELO_LANG_PIN_ARG_BORROW;
        }
    }
    const velo_ast_node_t *callee = call->a;
    if (callee != NULL && callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        return VELO_LANG_PIN_METHOD_SPAWN;
    }
    const velo_ast_node_t *d = call->resolved_decl;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL) {
        return VELO_LANG_PIN_UNRESOLVED_CALLEE;
    }
    if (velo_lang_meta_is_coroutine_extern(d)) {
        return VELO_LANG_PIN_COROUTINE_EXTERN;
    }
    if (d->b == NULL || velo_ast_decl_is_generic(d)) {
        return VELO_LANG_PIN_UNRESOLVED_CALLEE;
    }
    size_t pi = 0; /* the PARAM's position (its positional argument) */
    /* (a) every parameter's declared type crosses safely (a `*args` /
     * `**kwargs` annotation is its ELEMENT type: the packed list / dict is
     * minted per call and crosses as a copy whose elements must). */
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM) {
            continue;
        }
        const velo_lang_type_t *pt = p->a != NULL ? p->a->rtype : NULL;
        if (place_ctx_borrowed(w, spawn, pt, pi)) {
            pi++;
            continue; /* a BORROWED TlsContext crosses */
        }
        pi++;
        if (place_type(w, pt, VELO_LANG_PIN_ARG_UNKNOWN, true)) {
            return w->reason;
        }
    }
    /* (b) the result crosses the future to the awaiter's core. */
    const velo_lang_type_t *rt = d->a != NULL ? d->a->rtype : d->rtype;
    w->ntseen = 0;
    if (place_type(w, rt, VELO_LANG_PIN_RESULT_SHARED, false)) {
        return w->reason;
    }
    /* (c) the reachable body. */
    if (w->reach == NULL ||
        velo_lang_reach_walk(w->reach, d, &g_place_reach, w)) {
        if (w->reach == NULL) {
            (void)pw_pin(w, VELO_LANG_PIN_BODY_UNRESOLVED);
        }
        return w->reason;
    }
    return w->oom ? VELO_LANG_PIN_BODY_UNRESOLVED : VELO_LANG_PIN_NONE;
}

/* Can a value of type @p t hold a Chan (an element, key or tuple position
 * included)? A captured value is a local's type, never recursive, so the
 * walk ends without a guard; a type it cannot see into answers true. */
static bool
type_reaches_chan(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_CHAN:
        return true;
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_reaches_chan(t->elem);
    case VELO_LT_DICT:
        return type_reaches_chan(t->key) || type_reaches_chan(t->elem);
    case VELO_LT_TUPLE:
        if (t->elems == NULL || t->nelems == 0) {
            return type_reaches_chan(t->elem);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_reaches_chan(t->elems[i])) {
                return true;
            }
        }
        return false;
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
    case VELO_LT_ERRUNION:
    case VELO_LT_FUNC:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return true;
    default:
        return false;
    }
}

/* Does a `parallel for` child take a captured Chan? Then the S1 marker does
 * not settle its placement: a body that receives on the channel must share
 * the receivers' home (DEC-447-5 (a)), and a channel carrying a handle pins,
 * so the site takes the S2/S3 walk like any spawn. */
static bool
pfor_child_takes_chan(const velo_ast_node_t *spawn)
{
    const velo_ast_node_t *call = spawn->a;
    const velo_ast_node_t *d = call != NULL && call->kind == VELO_AST_CALL
                                   ? call->resolved_decl
                                   : NULL;
    if (d == NULL) {
        return false;
    }
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p != NULL && p->kind == VELO_AST_PARAM &&
            type_reaches_chan(p->a != NULL ? p->a->rtype : NULL)) {
            return true;
        }
    }
    return false;
}

/* Find and stamp every spawn site under @p n. */
static void
place_sites(pw_t *w, velo_ast_node_t *n)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_SPAWN) {
        velo_lang_pin_reason_t r = n->pfor_spawn && !pfor_child_takes_chan(n)
                                       ? VELO_LANG_PIN_NONE
                                       : place_site(w, n);
        n->pin_reason = (uint8_t)r;
        n->placement_checked = true;
    }
    bool pushed = false;
    if (n->kind == VELO_AST_WITH) {
        /* OOM: the block is simply not known, so a TlsContext argument
         * inside it pins (place_ctx_borrowed finds no block). */
        pushed = ptr_push(&w->withs, &w->nwiths, &w->withs_cap, n);
    }
    /* A flat operator chain: the spine in a loop. Each site is
     * stamped on its own, so the visit order does not matter. */
    while (velo_ast_is_chain(n)) {
        place_sites(w, n->b);
        place_sites(w, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            place_sites(w, n->items.items[i]);
        }
        n = n->a;
    }
    place_sites(w, n->a);
    place_sites(w, n->b);
    place_sites(w, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        place_sites(w, n->items.items[i]);
    }
    if (pushed) {
        w->nwiths--;
    }
}

void
tc_mark_spawn_placement(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL) {
        return;
    }
    pw_t w;
    memset(&w, 0, sizeof w);
    w.program = program;
    /* The reachable set (prune.h's, through the walker) is read on the
     * fully checked tree, without narrowing the program. OOM leaves it NULL:
     * every satisfier counts, the conservative answer; no walker at all pins
     * every site's body (place_site's miss). */
    w.reach = velo_lang_reach_create(program);
    w.reached = w.reach != NULL ? velo_lang_reach_reached(w.reach) : NULL;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d == NULL || velo_ast_decl_is_generic(d)) {
            continue; /* a template's body was never recorded */
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            w.owner = d;
            w.nwiths = 0;
            place_sites(&w, d->b);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                velo_ast_node_t *md = d->b->items.items[m];
                if (md != NULL && !velo_ast_decl_is_generic(md)) {
                    w.owner = md;
                    w.nwiths = 0;
                    place_sites(&w, md->b);
                }
            }
        }
    }
    free((void *)w.tseen);
    free((void *)w.hseen);
    free((void *)w.withs);
    velo_lang_reach_destroy(w.reach);
}
