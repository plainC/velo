/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The read-only and borrow analysis of struct parameters: the proofs that a
 * task or method only reads (or writes through) a struct parameter, so it
 * crosses by borrow instead of by copy (struct_param_cross_mode and its
 * read-only / forwarding tiers), and the handle-field and tracked-container
 * walks they share. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_bind.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* Does @p node's subtree mention the ident @p name at all? Total, no
 * carve-outs — the helper node_uses_binding_beyond_reads inverts around. */
typedef struct {
    const char *name;
    uint32_t len;
} subtree_mentions_ident_q_t;

static velo_ast_visit_t
subtree_mentions_ident_visit(const velo_ast_node_t *node, void *ctx)
{
    const char *name = ((subtree_mentions_ident_q_t *)ctx)->name;
    uint32_t len = ((subtree_mentions_ident_q_t *)ctx)->len;
    if (node->kind == VELO_AST_IDENT && node->text_len == len &&
        memcmp(node->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_mentions_ident(const velo_ast_node_t *node, const char *name,
                       uint32_t len)
{
    subtree_mentions_ident_q_t q = {name, len};
    return velo_ast_visit(node, subtree_mentions_ident_visit, &q);
}

/* Does @p node syntactically DENOTE the container-valued expression the
 * by-ref FIELD read-only proof is currently tracking under the
 * binding @p name — either the bound name itself (a forwarded callee's own
 * container-typed PARAMETER, the forwarding carve-out one level down) or
 * `<name>.<field>` (the struct-parameter's own by-ref FIELD)?
 * ONE match function for both, because every site that
 * reasons about a container's iteration/len/index shape below
 * (node_uses_binding_beyond_reads' FOR/CALL-len/INDEX arms, and the
 * sync-forwarding loop) needs to recognise EITHER shape identically — the
 * container's actual ctype (read off @p node itself, via ctype_of) is what
 * tells the two apart at each call site, not this predicate: a struct-typed
 * `name.field` match and a struct-typed `name` match are equally uninteresting
 * to a caller that only wants a LIST/SET/DICT. */
static bool
expr_is_tracked_container(const velo_ast_node_t *node, const char *name,
                          uint32_t len)
{
    if (node == NULL) {
        return false;
    }
    if (node->kind == VELO_AST_IDENT && node->text_len == len &&
        memcmp(node->text, name, len) == 0) {
        return true;
    }
    return node->kind == VELO_AST_ATTR && node->a != NULL &&
           node->a->kind == VELO_AST_IDENT && node->a->text_len == len &&
           memcmp(node->a->text, name, len) == 0;
}

/* Is @p node a field read `<name>.<f1>. ... .<fn>` (n >= 1) whose every
 * link below the last is a concrete STRUCT field? The read-only and the
 * borrow walkers' read arms: the inner links are by-ref reads that only feed
 * the next field load (nothing aliases or escapes them), so the VALUE read
 * at the end, which each caller types, decides. A None link faults on both
 * backends alike. */
static bool
expr_is_field_read_chain(const velo_ast_node_t *node, const char *name,
                         uint32_t len)
{
    if (node == NULL || node->kind != VELO_AST_ATTR || node->a == NULL) {
        return false;
    }
    const velo_ast_node_t *base = node->a;
    if (base->kind == VELO_AST_IDENT) {
        return base->text_len == len && memcmp(base->text, name, len) == 0;
    }
    return node->aux >= 0 && base->kind == VELO_AST_ATTR && base->aux >= 0 &&
           ctype_of(base) == CT_STRUCT && expr_struct(base) != NULL &&
           expr_struct(base->a) != NULL &&
           expr_is_field_read_chain(base, name, len);
}

/* `d[k]` on a shared collection, as an assignment or `del` target: the write
 * goes through the handle, so the path to it is only read. */
static bool
target_is_shared_entry(const velo_ast_node_t *target)
{
    return target != NULL && target->kind == VELO_AST_INDEX &&
           target->a != NULL && target->a->rtype != NULL &&
           ctype_of(target->a) == CT_SHARED;
}

/* Is @p node `<name>.<field>` where the field is a HANDLE — a `Socket`, a
 * `File`, a `Chan`, or an `@extern` handle struct (a `TlsConn`,
 * a `TlsContext`)?
 * the one by-ref FIELD read the read-only sync-call-to-async walker
 * (node_uses_binding_beyond_reads) admits when
 * it is passed DIRECTLY as a positional argument of an ordinary (non-spawn)
 * call whose result cannot carry it back out (call_result_is_handle_free) —
 * `sock_write(c.sock, m)`, `close(c.sock)`, `_read_some(c.sock, c.sess, …)`.
 *
 * Why that is a READ and not an alias hazard: a handle is a pointer to an
 * object neither backend copies — the VM shares the same socket object, and
 * native hands the callee the same `velo_lang_socket_t *` (a struct holding
 * one is never boundary-COPYABLE, so a struct reaching this carve-out
 * crosses by BORROW, the caller's own pointer: struct_param_cross_mode).
 * Passing the handle on is exactly the use already admitted for a
 * bare `Socket`/`File` PARAMETER across the same boundary. A `Chan` field
 * (`len(self.ch)`, `send(self.ch, v)` in a pulled HTTP body
 * source) is the same kind of value: one pointer to a channel cell both
 * backends share (a struct holding one crosses INTO a spawn sharing the
 * cell, and a bare `Chan` argument crosses this very
 * boundary as well), so passing it on writes nothing of the struct
 * that holds it. A `recv(self.ch)` parks on the same shared cell
 * (chan_park_operand_ok), reading the field, never writing it.
 * The one shape
 * that is not sound is the handle MOVED into a further
 * spawn, which would pull it out of a pool that never held it — and the
 * checker refuses a field as a Socket/File spawn argument unless it LENDS it
 * (mark_moved_spawn_args; a lent field stays in its owner's pool); both
 * walkers refuse a moved one too (spawn_passes_handle_field), so the rule
 * does not lean on the checker alone. Laundering it into a local first — an
 * identity call, a constructor — is refused by the result check. Anything else
 * done with the field DIRECTLY — binding it to a local, returning it, storing
 * it, writing it, a method call on it — still declines.
 *
 * RESIDUE, shared with the bare Socket/File PARAMETER rule rather than added
 * by this carve-out: a velo callee handed the handle (`g(c.sock)`, or a bare
 * `g(s)`) sees a plain Socket PARAMETER, and may store it in a struct or list
 * it was also given, from which the caller's body can re-bind and spawn it.
 * That rule's own NO_FURTHER_SPAWN check (node_spawns_with_bare_name) sees
 * only a direct spawn of the bare name, so both forms share the rename hole. */
static bool
expr_is_handle_field(const velo_ast_node_t *node, const char *name,
                     uint32_t len)
{
    if (node == NULL || node->kind != VELO_AST_ATTR || node->a == NULL ||
        node->a->kind != VELO_AST_IDENT || node->a->text_len != len ||
        memcmp(node->a->text, name, len) != 0) {
        return false;
    }
    cg_ctype_t t = ctype_of(node);
    if (t == CT_SOCKET || t == CT_FILE || t == CT_CHAN || t == CT_SHARED ||
        t == CT_SERVED) {
        return true;
    }
    return t == CT_STRUCT && node->rtype != NULL &&
           struct_is_extern_handle(nominal_decl(node->rtype));
}

/* Does the SPAWN @p node MOVE `<name>.<handle field>` anywhere in its call's
 * argument list (positional or keyword)? The hazard half of
 * expr_is_handle_field's carve-out (see its doc): both walkers refuse it
 * before their CALL arm could admit the same argument. */
static bool
spawn_passes_handle_field(const velo_ast_node_t *node, const char *name,
                          uint32_t len)
{
    if (node == NULL || node->kind != VELO_AST_SPAWN || node->a == NULL ||
        node->a->kind != VELO_AST_CALL) {
        return false;
    }
    for (size_t i = 0; i < node->a->items.count; i++) {
        const velo_ast_node_t *arg = node->a->items.items[i];
        if (arg != NULL && arg->kind == VELO_AST_KWARG) {
            arg = arg->a;
        }
        /* A LENT field (spawn_borrow, DEC-1573-1 (b)) stays in its owner's
         * pool: a read, not a move. */
        if (arg != NULL && expr_is_handle_field(arg, name, len) &&
            !arg->spawn_borrow) {
            return true;
        }
    }
    return false;
}

/* A ctype that can carry no handle at any depth: scalar, enum, str, None. */
static bool
ctype_is_handle_free(cg_ctype_t ct)
{
    return ct == CT_VOID || ct_is_scalar(ct) || ct == CT_ENUM ||
           ct == CT_STRING;
}

/* Can the RESULT of CALL @p node carry no handle back out — a scalar / enum /
 * str / None, or a fallible `T ! E` whose ok half is one of those and whose
 * error is one error struct of such fields? The second condition of the
 * handle-field carve-out (expr_is_handle_field's doc): without it an identity
 * call or a constructor (`x = ident(c.sock)`, `w = W(c.sock)`) would hand the
 * borrowed handle back to a local that a further spawn then MOVES — out of a
 * pool that never held it (a measured native SIGSEGV where the VM fails
 * cleanly). `sock_write`/`sock_read`/`close` and a velo helper returning
 * `str ! ClientError` all clear it. */
static bool
call_result_is_handle_free(const cg_t *cg, const velo_ast_node_t *node)
{
    cg_ctype_t ct = ctype_of(node);
    if (ctype_is_handle_free(ct)) {
        return true;
    }
    /* A None-typed call (`send(ch, v)`) classifies CT_OTHER,
     * not CT_VOID (that tag is a user TASK's no-result), yet RETURNS
     * nothing. Sound only while no None-typed call can STORE its handle
     * argument where a later spawn reaches it: `xs.append(self.sock)` /
     * `send(ch, self.ch)` on a `List`/`Chan` of handles is refused by the
     * checker or declines natively first (review-probed). A widening of
     * handle-element container lowering must revisit this arm. */
    const struct velo_lang_type *nt =
        node->rtype != NULL ? tsubst_resolve(node->rtype) : NULL;
    if (nt != NULL && nt->kind == VELO_LT_NONE) {
        return true;
    }
    if (ct != CT_ERRUNION || node->rtype == NULL) {
        return false;
    }
    const struct velo_lang_type *r = tsubst_resolve(node->rtype);
    /* A `None ! E` ok half classifies CT_OTHER (no value member): it holds
     * no handle, as the None-typed call above. */
    if (r == NULL ||
        !(eu_ok_is_none(r) || ctype_is_handle_free(eu_ok_ctype(r)))) {
        return false;
    }
    const velo_ast_node_t *e = r->sdecl;
    if (e == NULL || e->kind != VELO_AST_STRUCT_DECL) {
        return false; /* a several-error sum: not walked, declined */
    }
    for (size_t i = 0; i < e->items.count; i++) {
        if (!ctype_is_handle_free(
                field_ctype(cg, e, NULL, e->items.items[i]))) {
            return false;
        }
    }
    return true;
}

/* Does the ordinary CALL @p node pass `<name>.<handle field>` as one of its
 * own positional arguments, AND return nothing that could carry the handle
 * back out (call_result_is_handle_free)? Selects the handle-field carve-out
 * arm in both walkers (expr_is_handle_field's doc); a call failing the
 * result check falls through to the ordinary rule, which declines the
 * field read. */
static bool
call_passes_handle_field(const cg_t *cg, const velo_ast_node_t *node,
                         const char *name, uint32_t len)
{
    if (node == NULL || node->kind != VELO_AST_CALL ||
        !call_result_is_handle_free(cg, node)) {
        return false;
    }
    for (size_t i = 0; i < node->items.count; i++) {
        if (expr_is_handle_field(node->items.items[i], name, len)) {
            return true;
        }
    }
    return false;
}

/* Is @p t a container ctype the read arms of node_uses_binding_beyond_reads
 * understand: a List, every Set, every Dict, or an Array/Tensor? A crossing
 * copies all of them in full (a Set/Dict in insertion order, cgkeyed.h; an
 * Array's elements in logical order, velo_cgarray_copy), so a read of the copy
 * answers what a read of the original would. */
static bool
ct_is_read_container(cg_ctype_t t)
{
    return t == CT_LIST_I64 || t == CT_SET_I64 || t == CT_SET_STR ||
           t == CT_SET_STRUCT || t == CT_DICT_SI || t == CT_DICT_II ||
           t == CT_DICT_STRUCT || t == CT_ARRAY;
}

/* Is @p t an ELEMENT ctype the by-ref field proof treats as immutable-
 * shareable — the same class an ordinary scalar FIELD read is admitted
 * under, generalised to a container's element: a copy and the original are
 * observably identical because there is nothing to alias through a value of
 * this type. */
static bool
ct_elem_immutable_shareable(cg_ctype_t t)
{
    return ct_is_scalar(t) || t == CT_ENUM || t == CT_STRING;
}

/* What does iterating @p iter bind? A List's or Set's element, a Dict's KEY
 * (the FOR arm owes `for k, v`'s value target its own check), a rank-1 Array's
 * scalar. CT_OTHER otherwise: a higher-rank Tensor's row is a
 * view the read arms do not follow, and a non-container has no read arm. */
static cg_ctype_t
tracked_iter_var_ctype(const velo_ast_node_t *iter)
{
    const struct velo_lang_type *rt = tsubst_resolve(iter->rtype);
    if (rt == NULL) {
        return CT_OTHER;
    }
    switch (ctype_of(iter)) {
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
        return container_elem_ctype(iter);
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
        return ctype_of_type(tsubst_resolve(rt->key));
    case CT_ARRAY:
        return rt->ndim == 1 ? CT_FLOAT : CT_OTHER;
    default:
        return CT_OTHER;
    }
}

/* Does @p e denote a tracked container or an element of one that is itself a
 * container: `<tracked>[i][j]`? A caller still owes the proof for each index
 * (path_indexes_use_binding) and for the value it reads through the path. The
 * root's ctype is the caller's question too: a tracked `rec.s` matches. */
static bool
expr_is_tracked_path(const velo_ast_node_t *e, const char *name, uint32_t len)
{
    while (e != NULL && e->kind == VELO_AST_INDEX &&
           ct_is_read_container(ctype_of(e))) {
        e = e->a;
    }
    return expr_is_tracked_container(e, name, len);
}

/* Is @p node a Tensor method whose result is a NEW value (a scalar or a NEW
 * tensor): a reduce or an elementwise kernel? The by-reference views
 * (`reshape`, `transpose`, `slice`) are absent on purpose. */
static bool
call_is_tensor_fresh_read(const velo_ast_node_t *node)
{
    if (!velo_ast_call_names_tensor_kernel(node)) {
        return false;
    }
    int32_t k = node->aux;
    return velo_ast_call_is_matmul(k) || velo_ast_call_is_tensor_unaryfn(k) ||
           velo_ast_call_is_tensor_nn(k) ||
           velo_ast_call_is_tensor_relu_or_abs(k) ||
           k == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM ||
           k == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN ||
           k == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM_AXIS ||
           k == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS;
}

/* The tracked path the builtin call @p node reads, or NULL when @p node is not
 * a read of one whose result reaches nothing of the receiver's by reference.
 * A shallow copy or a member read is admitted only for immutable-shareable
 * members. */
static const velo_ast_node_t *
call_read_receiver(const velo_ast_node_t *node, const char *name, uint32_t len)
{
    if (call_is_tensor_fresh_read(node)) {
        const velo_ast_node_t *recv =
            node->a != NULL && node->a->kind == VELO_AST_ATTR ? node->a->a
                                                              : NULL;
        return recv != NULL && expr_is_tracked_path(recv, name, len) &&
                       ctype_of(recv) == CT_ARRAY
                   ? recv
                   : NULL;
    }
    if (node->items.count == 0 ||
        !expr_is_tracked_path(node->items.items[0], name, len)) {
        return NULL;
    }
    const velo_ast_node_t *recv = node->items.items[0];
    cg_ctype_t ct = ctype_of(recv);
    if (!ct_is_read_container(ct)) {
        return NULL;
    }
    cg_ctype_t member = tracked_iter_var_ctype(recv);
    bool is_dict = ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_DICT_STRUCT;
    bool ok = false;
    if (call_is(node, VELO_AST_CALL_BUILTIN_DICT_KEYS) ||
        call_is(node, VELO_AST_CALL_BUILTIN_SET_CONTAINS)) {
        ok = ct_elem_immutable_shareable(member);
    } else if (call_is(node, VELO_AST_CALL_BUILTIN_DICT_VALUES)) {
        ok = ct_elem_immutable_shareable(container_elem_ctype(recv));
    } else if (call_is(node, VELO_AST_CALL_BUILTIN_DICT_GET)) {
        ok = ct_elem_immutable_shareable(ctype_of(node));
    } else if (call_is(node, VELO_AST_CALL_BUILTIN_COPY)) {
        ok = ct != CT_ARRAY && ct_elem_immutable_shareable(member) &&
             (!is_dict ||
              ct_elem_immutable_shareable(container_elem_ctype(recv)));
    } else {
        ok = call_is(node, VELO_AST_CALL_BUILTIN_DEEPCOPY);
    }
    return ok ? recv : NULL;
}

/* Recursion cap for the sync-forwarding read-only proof: bounds
 * a forwarding CHAIN (A calls B calls C …) to a terminating walk, and doubles
 * as the visited-set size for the cycle guard just below (one push per
 * chain link, so depth and the number of decls on the chain are the same
 * number). Small on purpose — the deepest chain this family has met in the
 * wild is two hops (`write_response_tls` -> `serialize_response`), and a
 * real forwarding chain this long would be its own design smell; hitting the
 * cap declines (the safe direction), it does not crash. */
#define CG_ROP_MAX_CHAIN 8

/* One link of the read-only proof's forwarding chain: the declaration under
 * analysis AND the parameter being proved in it. Keyed on the PAIR, not the
 * declaration alone: the coinductive re-entry rule below
 * ("assume it safe, the outer frame's own full-body scan finds any write")
 * is only an argument about the SAME binding flowing round the cycle — a
 * re-entry of the same declaration for a DIFFERENT parameter (`f(p, q)`
 * forwarding `q` into its own `p` slot, or a method's `self` chain reaching
 * the same method's `req` slot) has no outer frame scanning THAT parameter,
 * and must run its own walk. */
typedef struct cg_rop_link {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *prm;
} cg_rop_link_t;

/* Resolve @p call's callee for the sync-FORWARDING carve-out below (an ASYNC
 * callee too — see the note at the end of
 * this comment), or NULL when @p call is not eligible for it at all — in
 * which case the caller falls back to the ordinary bare-name rule, exactly as
 * before this carve-out existed. Eligible means: a PLAIN task, flat or dotted
 * (callee_task_decl already excludes a method/protocol dispatch — those
 * keep declining, per the brief, through the ordinary rule); with a REAL
 * body (an `@extern`/`@native` callee is refused even though
 * param_is_read_only treats a body-less decl as vacuously read-only — that
 * vacuous rule exists for "this decl doesn't touch the parameter", not for
 * "trust an opaque C boundary with the pointer", which is exactly the
 * hazard this whole family exists to refuse); not `main`; not generic (dead by
 * construction after monomorphization, checked defensively as
 * task_is_native does); and whose PARAMETERS are all plain (no `*args` /
 * `**kwargs`). On the CALL side the checker's own binder
 * (`velo_ast_bind_call`) places each argument into @p res: a keyword
 * argument at its parameter, an omitted default as the callee's own
 * expression (`fixed_src` -1, which cannot name the caller's binding). A
 * call that does not bind is refused.
 *
 * AN ASYNC (parking/spawning) CALLEE IS ELIGIBLE — `serve`
 * forwards its `Handler` bare into `_serve_loop`, which parks on accept and
 * spawns a handler per connection. A park or a spawn one level down does not
 * diverge the VM's shared call from the native snapshot, given what this
 * proof still
 * demands of that callee's own body: the caller of the whole chain is
 * BLOCKED for its duration and the only other tasks that ever see the
 * binding are spawned ones, which receive a DEEP COPY on both backends (the
 * spawn carve-out); a PARK changes WHEN the callee reads, never WHAT it
 * reads, since nothing can write the shared object while it is parked. And
 * natively that forwarded call is itself a sync-call-to-async crossing,
 * admitted only through this same read-only proof on the same parameter —
 * the recursion below asks exactly that question, so a callee that writes,
 * returns or stores the binding still declines, one level down. Pinned with
 * a handler that MUTATES its own copy per connection
 * (native_http_serve_plain_call_handler_copy). */
static const velo_ast_node_t *
call_forward_target(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call,
                    velo_bind_result_t *res)
{
    const velo_ast_node_t *fdecl = callee_task_decl(cg, mod, call);
    if (fdecl == NULL || fdecl->b == NULL || is_main_task(fdecl) ||
        velo_lang_meta_is_coroutine_extern(fdecl) || task_is_generic(fdecl)) {
        return NULL;
    }
    for (size_t i = 0; i < fdecl->items.count; i++) {
        if (fdecl->items.items[i]->aux != VELO_AST_PARAM_NORMAL) {
            return NULL;
        }
    }
    char errbuf[96];
    const velo_ast_node_t *at = NULL;
    if (velo_ast_bind_call(call, fdecl, 0, VELO_AST_BIND_MAX, res, errbuf,
                           sizeof errbuf, &at) != 0 ||
        (size_t)res->nfixed != fdecl->items.count) {
        return NULL;
    }
    return fdecl;
}

static bool param_is_read_only_rec(const cg_t *cg, const velo_ast_node_t *decl,
                                   const velo_ast_node_t *prm,
                                   const cg_rop_link_t *chain, size_t depth);

/* The user METHOD declarations a call can reach — ONE for a concrete struct
 * receiver (callee_method_decl), every satisfier's for a protocol receiver
 * (proto_dispatch_impls: the same set the async dispatch switch fans out
 * to, so the proof and the emitter name the same bodies) — or 0 when
 * @p call is not such a call: a task call, a builtin, a str/enum method, a
 * sum receiver, a module member. @p cap is at most VELO_CG_MAX_PROTO_IMPLS;
 * a count above it means "more than fit" (the caller declines, as
 * proto_async_dispatch_ok does). */
static size_t
call_method_targets(const cg_t *cg, const velo_ast_node_t *call,
                    const velo_ast_node_t **mds, size_t cap)
{
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->kind != VELO_AST_ATTR ||
        call->a->aux == VELO_AST_ATTR_MODULE_MEMBER || call->a->a == NULL) {
        return 0;
    }
    cg_ctype_t rt = ctype_of(call->a->a);
    if (rt == CT_PROTOCOL) {
        const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
        return proto_dispatch_impls(cg, call, sds, mds, cap);
    }
    if (rt == CT_STRUCT) {
        const velo_ast_node_t *md = callee_method_decl(cg, call);
        if (md == NULL) {
            return 0;
        }
        if (cap > 0) {
            mds[0] = md;
        }
        return 1;
    }
    return 0;
}

/* Does the expression @p e DERIVE from the tracked binding @p name: the
 * binding itself, a field of a derivation (`self.h`, `r.h`), or an element
 * of a List-of-struct derivation (`self.routes[i]`) whose index does not
 * itself mention the binding? The RECEIVER shapes the method arm of
 * node_uses_binding_beyond_reads admits. Anything else —
 * an index that mentions the binding, a set/dict element, a call result —
 * is not a derivation and stays with the ordinary rule. */
static bool
expr_derives_from_binding(const velo_ast_node_t *e, const char *name,
                          uint32_t len)
{
    while (e != NULL) {
        if (e->kind == VELO_AST_IDENT) {
            return e->text_len == len && memcmp(e->text, name, len) == 0;
        }
        if (e->kind == VELO_AST_ATTR && e->aux != VELO_AST_ATTR_MODULE_MEMBER) {
            e = e->a;
            continue;
        }
        if (e->kind == VELO_AST_INDEX && e->a != NULL &&
            ctype_of(e->a) == CT_LIST_I64 &&
            container_elem_ctype(e->a) == CT_STRUCT &&
            !subtree_mentions_ident(e->b, name, len)) {
            e = e->a;
            continue;
        }
        return false;
    }
    return false;
}

static bool node_uses_binding_beyond_reads(const cg_t *cg, uint16_t mod,
                                           const velo_ast_node_t *node,
                                           const char *name, uint32_t len,
                                           const cg_rop_link_t *chain,
                                           size_t depth);

/* A pattern of a `match <name>:` arm that only COPIES out of the subject:
 * `_`, a literal, or a struct pattern over such sub-patterns and captures of
 * an immutable-shareable field (scalar / enum / str). The struct pattern's own
 * `as v` capture (its @c b) and a bare capture alias the subject itself: each
 * lands in @p alias (at most one per arm) to be tracked as a binding of its
 * own. False when the pattern reads the subject any other way. */
static bool
match_pattern_copies_only(const velo_ast_node_t *pat,
                          const velo_ast_node_t **alias)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch ((velo_ast_pat_kind_t)pat->aux) {
    case VELO_AST_PAT_WILDCARD:
    case VELO_AST_PAT_LITERAL:
        return true;
    case VELO_AST_PAT_CAPTURE:
        *alias = pat;
        return true;
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            if (!match_pattern_copies_only(pat->items.items[i], alias)) {
                return false;
            }
        }
        return true;
    case VELO_AST_PAT_STRUCT:
        if (pat->b != NULL) {
            *alias = pat->b;
        }
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *sub = pat->items.items[i];
            if (sub == NULL || sub->kind != VELO_AST_PATTERN) {
                return false;
            }
            if (sub->aux == VELO_AST_PAT_WILDCARD ||
                sub->aux == VELO_AST_PAT_LITERAL) {
                continue;
            }
            if (sub->aux != VELO_AST_PAT_CAPTURE ||
                !ct_elem_immutable_shareable(ctype_of(sub))) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* `match <name>:` over the tracked binding: every arm's pattern copies out of
 * the subject (match_pattern_copies_only), the arm's guard and body use
 * neither @p name beyond reads nor the arm's alias of the subject beyond
 * reads. A copied-out capture is a value, so a write to it reaches nothing;
 * an alias of the subject is judged over the whole enclosing body. */
static bool
match_on_binding_uses_beyond_reads(const cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *match,
                                   const char *name, uint32_t len,
                                   const cg_rop_link_t *chain, size_t depth)
{
    for (size_t i = 0; i < match->items.count; i++) {
        const velo_ast_node_t *arm = match->items.items[i];
        const velo_ast_node_t *alias = NULL;
        if (!match_pattern_copies_only(arm->a, &alias)) {
            return true;
        }
        if (node_uses_binding_beyond_reads(cg, mod, arm->b, name, len, chain,
                                           depth) ||
            node_uses_binding_beyond_reads(cg, mod, arm->c, name, len, chain,
                                           depth)) {
            return true;
        }
        /* A capture lives in the function's flat scope past the match, so its
         * uses are judged over the whole body of the task being proved. */
        if (alias != NULL && alias->text != NULL &&
            (depth == 0 || chain[depth - 1].decl == NULL ||
             node_uses_binding_beyond_reads(cg, mod, chain[depth - 1].decl->b,
                                            alias->text, alias->text_len, chain,
                                            depth))) {
            return true;
        }
    }
    return false;
}

/* decl_binds_loop_name's walk over a body. */
static velo_ast_visit_t
binds_name_visit(const velo_ast_node_t *node, void *ctx)
{
    const subtree_mentions_ident_q_t *q = ctx;
    bool named = node->text_len == q->len && node->text != NULL &&
                 memcmp(node->text, q->name, q->len) == 0;
    if ((named &&
         (node->kind == VELO_AST_LET || node->kind == VELO_AST_PATTERN ||
          node->kind == VELO_AST_CASE || node->kind == VELO_AST_RECV_ARM)) ||
        (node->kind == VELO_AST_ASSIGN &&
         subtree_mentions_ident(node->a, q->name, q->len))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does anything but a `for` bind the name @p name in @p decl? Then a loop of
 * that name assigns the outer binding and its last member stays reachable
 * after the loop, past the body the FOR arm walks. A `for` binder alone scopes
 * to its own loop, so sibling loops sharing a name stay tracked. */
static bool
decl_binds_loop_name(const velo_ast_node_t *decl, const char *name,
                     uint32_t len)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        if (prm->text_len == len && memcmp(prm->text, name, len) == 0) {
            return true;
        }
    }
    subtree_mentions_ident_q_t q = {name, len};
    return velo_ast_visit(decl->b, binds_name_visit, &q);
}

/* Does an index of the path @p e (expr_is_tracked_path) use the binding beyond
 * reads? */
static bool
path_indexes_use_binding(const cg_t *cg, uint16_t mod, const velo_ast_node_t *e,
                         const char *name, uint32_t len,
                         const cg_rop_link_t *chain, size_t depth)
{
    for (; e != NULL && e->kind == VELO_AST_INDEX; e = e->a) {
        if (node_uses_binding_beyond_reads(cg, mod, e->b, name, len, chain,
                                           depth)) {
            return true;
        }
    }
    return false;
}

/* Is the spawn argument @p arg a struct or container read off the binding
 * through fields and indexes, `<name>.f[i].g`? The spawn deep-copies it, so
 * nothing of the caller's reaches the child. A handle read that way moves
 * rather than copies: it is not admitted here. */
static bool
spawn_arg_is_copied_read(const velo_ast_node_t *arg, const char *name,
                         uint32_t len)
{
    cg_ctype_t ct = ctype_of(arg);
    if (ct != CT_STRUCT && !ct_is_read_container(ct)) {
        return false;
    }
    const velo_ast_node_t *e = arg;
    while (e != NULL &&
           (e->kind == VELO_AST_ATTR || e->kind == VELO_AST_INDEX)) {
        e = e->a;
    }
    return e != arg && e != NULL && e->kind == VELO_AST_IDENT &&
           e->text_len == len && memcmp(e->text, name, len) == 0;
}

/* node_uses_binding_beyond_reads' parameters, for its spine loop. */
struct nub_ctx {
    const cg_t *cg;
    uint16_t mod;
    const char *name;
    uint32_t len;
    const cg_rop_link_t *chain;
    size_t depth;
};

static cg_spine_memo_t g_nub_memo;

static bool
nub_spine_step(const velo_ast_node_t *n, void *ctx)
{
    const struct nub_ctx *c = ctx;
    return node_uses_binding_beyond_reads(c->cg, c->mod, n, c->name, c->len,
                                          c->chain, c->depth);
}

static bool
nub_memo_for(const velo_ast_node_t *n, const struct nub_ctx *c)
{
    const struct nub_ctx *k = g_nub_memo.key;
    return cg_spine_hit(&g_nub_memo, n) && k->cg == c->cg && k->mod == c->mod &&
           k->name == c->name && k->len == c->len && k->chain == c->chain &&
           k->depth == c->depth;
}

/* Does @p node's subtree use the BINDING @p name other than as an immutable
 * field read? The sharing fence of the whole sync-call-to-async family: the
 * VM runs `c.tick()` / `f(b)` against the caller's own `c` / `b` IN PLACE
 * (the caller is blocked, the value is shared), while the spawn lowering
 * hands the child a deep-copied snapshot — so any use whose effect or
 * aliasing could differ between those two models must DECLINE, the exact
 * class the mutable-arg fence exists for.
 *
 * INVERTED on purpose after a review DEFEATED the first version four ways
 * (each a measured silent divergence): the walk refuses ANY mention of the
 * binding, and carves out the shapes named here. The first, unconditional:
 * `<name>.<field>` where the field's static type is immutable-shareable
 * (scalar / enum / str, the same class the arg fence admits, for the
 * same reason) and the read is not inside an assignment TARGET. The second,
 * added by a `<name>` passed BARE and POSITIONALLY to a plain
 * task callee — an ASYNC (parking/spawning) one too, see
 * call_forward_target's note — whose own corresponding parameter
 * is — recursively, through param_is_read_only_rec — itself read-only, and
 * is not declared `mut` (a `mut` parameter declines even when the body never
 * actually writes it: the declaration is itself the caller-visible promise
 * that it might, and this walk is syntactic, not a mutation prover). A sync
 * call forwards the SAME reference one level down the native call graph, so
 * nothing new is copied or shared by the forwarding call itself — the only
 * question is whether the CALLEE, transitively, ever does more than read.
 *
 * The third, a `<name>` — or a struct or container read off it through fields
 * and indexes (spawn_arg_is_copied_read), whose indexes owe their own proof —
 * passed POSITIONALLY into a `spawn` call's own argument list,
 * UNCONDITIONALLY: unlike the second shape, no proof about
 * the spawned callee's own body is needed at all. A sync forwarding call
 * passes the SAME reference one level down, so the callee's read-only-ness
 * is the only thing standing between the caller's object and a write
 * through it — but a spawn's positional struct/list/set/dict/tuple argument
 * is DEEP-COPIED into the child's own region AT THE SPAWN CALL
 * (native_spawn_ok, codegen_gate_spawn.c), before the child's body ever runs,
 * so the VM-vs-native distinction this whole predicate exists to bridge is
 * already bridged by that copy regardless of what the child does with it.
 * Measured (the premise `native_sync_call_domain_callee_struct_arg_spawn_
 * forward_declines` recorded when this shape still declined): a `mut`
 * spawn parameter writing through its struct — a scalar field or a LIST
 * field alike — leaves the spawner's own copy unchanged on the VM and on
 * native alike, and a parent mutation made AFTER the spawn (before the
 * spawned child's body ever observes the argument) is likewise invisible
 * to the child on both backends. A keyword argument anywhere in the call
 * abandons this carve-out for the WHOLE spawn (falls through to the
 * ordinary rule, same discipline as the second shape's own kwarg handling)
 * rather than reasoning about which argument it is — costless, since a
 * spawn's own gate refuses any keyword argument outright anyway
 * (native_spawn_ok: "a spawn argument must be positional").
 *
 * The container reads: a path of a tracked container (a bare container
 * parameter, `<name>.<field>`, a loop variable holding either, or an element
 * of one that is itself a container, `<path>[i]`) may be iterated, counted,
 * looked up, tested with `in`, sliced, and read through the builtin calls
 * call_read_receiver names, whenever what comes out is immutable-shareable or
 * fresh. A crossing copies the whole value, in order, and the caller is
 * suspended, so such a read answers the same from the copy.
 *
 * A `match <name>:` whose arms only copy out of the subject is a read
 * (match_on_binding_uses_beyond_reads); the alias an arm binds to the
 * subject (`as a`, a bare capture) outlives the match, so it is tracked over
 * the whole body.
 *
 * A LAMBDA that mentions the binding declines whatever it reads: its capture
 * outlives the call, so the caller's later writes show through the VM's closure
 * and not through a native snapshot.
 *
 * Everything else declines by construction: a write through any chain
 * (`x.xs[0] = e`, `x.d["k"] = e` — the ASSIGN arm refuses any target
 * subtree mentioning the binding), a by-ref field read (`x.xs`, `x.inner` —
 * aliases the snapshot: mutation through it, or mere escape of it,
 * diverges), a method or protocol-dispatched call on the binding or on one
 * of its fields (call_forward_target resolves ONLY a flat/dotted task, so a
 * method call falls straight through to the callee subtree, unchanged from
 * before this carve-out — including a SPAWNED method, `spawn obj.run(m)`:
 * the third shape above only ever inspects the spawn's own ARGUMENT list,
 * never the receiver `obj` sits behind), a call that does not bind
 * (velo_ast_bind_call), storing or returning the binding, and the bare
 * name anywhere else — INCLUDING `return x`, which is why a read-only callee
 * can never hand a caller's own object back out (and why a FORWARDED callee
 * that returns it is refused the same way, one level down, by the very same
 * rule applied to ITS own body).
 *
 * @p name is A PARAMETER'S OWN SPELLING, never the literal "self": the
 * language does not reserve it, and the first fence keyed on "self" was
 * defeated by `def bump(me)` — one rename, same divergence. The name may be
 * ANY struct parameter's, not only a method's first
 * one; param_is_read_only is the one entry point both readers use. A name
 * SHADOWED inside the body is NOT analysed: a `for <name> in ...` rebinding
 * of the parameter's own spelling is ADMITTED (measured)
 * — the rebinding severs the alias to the caller's object, so a
 * write through the loop variable cannot reach it, and every mention of the
 * ORIGINAL binding is still a mention the walk sees and refuses. Any other
 * bare mention of the name (an alias `q = r`, an argument to a callee this
 * proof does not admit) declines, which is the safe direction.
 *
 * @p chain / @p depth are the sync-forwarding proof's cycle guard and depth
 * cap (CG_ROP_MAX_CHAIN) — opaque to every caller except
 * param_is_read_only_rec, which pushes onto @p chain before recursing into a
 * forwarded-to callee's own body. The top-level entry (param_is_read_only)
 * starts the walk with an empty chain. */
static bool
node_uses_binding_beyond_reads(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *node, const char *name,
                               uint32_t len, const cg_rop_link_t *chain,
                               size_t depth)
{
    if (node == NULL) {
        return false;
    }
    struct nub_ctx c = {cg, mod, name, len, chain, depth};
    if (nub_memo_for(node, &c)) {
        return g_nub_memo.value;
    }
    if (velo_ast_is_chain(node) && !nub_memo_for(node->a, &c)) {
        return cg_spine_eval(&g_nub_memo, node, nub_spine_step, &c);
    }
    if (node->kind == VELO_AST_LAMBDA &&
        subtree_mentions_ident(node->a, name, len)) {
        /* A capture outlives the call: every other arm reasons about a read
         * made while the caller is suspended. The VM's closure keeps seeing
         * the caller's object; the native one, the child's snapshot. */
        return true;
    }
    if ((node->kind == VELO_AST_ASSIGN || node->kind == VELO_AST_DEL) &&
        !target_is_shared_entry(node->a) &&
        subtree_mentions_ident(node->a, name, len)) {
        /* The receiver anywhere in an assignment or `del` TARGET — through
         * any chain of fields, indexes or slices — is a write path. A
         * shared collection's entry is not: the write goes through the
         * handle, which the path only reads. */
        return true;
    }
    if (node->kind == VELO_AST_MATCH && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT && node->a->text_len == len &&
        memcmp(node->a->text, name, len) == 0) {
        return match_on_binding_uses_beyond_reads(cg, mod, node, name, len,
                                                  chain, depth);
    }
    if (node->kind == VELO_AST_FOR &&
        expr_is_tracked_path(node->b, name, len)) {
        /* `for v in <path>:` binds a member (tracked_iter_var_ctype). An
         * immutable-shareable member owes no further proof; a struct or
         * container member makes the loop variable a NEW tracked binding,
         * walked over the body by this same predicate. The body is walked for
         * @p name first, unconditionally: neither shape proves anything about
         * a sibling use of the ORIGINAL binding. */
        cg_ctype_t var_ct = tracked_iter_var_ctype(node->b);
        if (!ct_elem_immutable_shareable(var_ct) && var_ct != CT_STRUCT &&
            !ct_is_read_container(var_ct)) {
            return true;
        }
        if (path_indexes_use_binding(cg, mod, node->b, name, len, chain,
                                     depth) ||
            node_uses_binding_beyond_reads(cg, mod, node->c, name, len, chain,
                                           depth)) {
            return true;
        }
        if (node->items.count > 0 &&
            !ct_elem_immutable_shareable(container_elem_ctype(node->b))) {
            /* `for k, v in d`: the checker has rewritten every other
             * multi-target loop, so `items` here is a Dict's value target,
             * which this arm does not track. */
            return true;
        }
        if (ct_elem_immutable_shareable(var_ct)) {
            return false;
        }
        if (depth == 0 || decl_binds_loop_name(chain[depth - 1].decl,
                                               node->text, node->text_len)) {
            return true;
        }
        return node_uses_binding_beyond_reads(cg, mod, node->c, node->text,
                                              node->text_len, chain, depth);
    }
    if (node->kind == VELO_AST_INDEX &&
        expr_is_tracked_path(node->a, name, len)) {
        /* `<path>[<idx>]`: a List element, a Dict lookup or a Tensor element,
         * admitted only when the value READ is immutable-shareable. A struct
         * element is admitted only under an immediate `.field` read (the ATTR
         * arm below intercepts it first); a Tensor index shorter than the rank
         * is a view and declines here. */
        if (!ct_is_read_container(ctype_of(node->a)) ||
            !ct_elem_immutable_shareable(ctype_of(node))) {
            return true;
        }
        return path_indexes_use_binding(cg, mod, node->a, name, len, chain,
                                        depth) ||
               node_uses_binding_beyond_reads(cg, mod, node->b, name, len,
                                              chain, depth);
    }
    if (node->kind == VELO_AST_SLICE &&
        expr_is_tracked_path(node->a, name, len) &&
        ctype_of(node->a) == CT_LIST_I64 &&
        ct_elem_immutable_shareable(container_elem_ctype(node->a))) {
        /* A List slice is a fresh list of values with nothing to alias. A
         * Tensor slice is a view and stays with the ordinary rule. */
        if (path_indexes_use_binding(cg, mod, node->a, name, len, chain,
                                     depth) ||
            node_uses_binding_beyond_reads(cg, mod, node->b, name, len, chain,
                                           depth) ||
            node_uses_binding_beyond_reads(cg, mod, node->c, name, len, chain,
                                           depth)) {
            return true;
        }
        for (size_t i = 0; i < node->items.count; i++) {
            if (node_uses_binding_beyond_reads(cg, mod, node->items.items[i],
                                               name, len, chain, depth)) {
                return true;
            }
        }
        return false;
    }
    if (node->kind == VELO_AST_BINARY && node->op == VELO_TOK_KW_IN &&
        expr_is_tracked_path(node->b, name, len) &&
        ct_elem_immutable_shareable(tracked_iter_var_ctype(node->b))) {
        /* `<v> in <path>`: a membership test over members with no `__eq__`
         * of the program's to prove anything about. */
        return path_indexes_use_binding(cg, mod, node->b, name, len, chain,
                                        depth) ||
               node_uses_binding_beyond_reads(cg, mod, node->a, name, len,
                                              chain, depth);
    }
    if (node->kind == VELO_AST_ATTR && node->a != NULL &&
        node->a->kind == VELO_AST_INDEX &&
        expr_is_tracked_container(node->a->a, name, len) &&
        ctype_of(node->a->a) == CT_LIST_I64 &&
        container_elem_ctype(node->a->a) == CT_STRUCT) {
        /* `<container>[<idx>].<subfield>` — a STRUCT element's
         * own field, reached through an index rather than a loop variable.
         * Admitted iff the sub-field itself is immutable-shareable (the
         * ordinary scalar-field rule, one level down an index) and the
         * index expression doesn't separately mention @p name. */
        cg_ctype_t st = ctype_of(node);
        if (!ct_elem_immutable_shareable(st)) {
            return true;
        }
        return node_uses_binding_beyond_reads(cg, mod, node->a->b, name, len,
                                              chain, depth);
    }
    if (expr_is_field_read_chain(node, name, len)) {
        /* `<recv>.<field>` (or a nested `<recv>.<a>.<field>` through
         * concrete struct fields) — admissible iff the VALUE READ is itself
         * immutable-shareable. A by-ref field (list/dict/set/struct/…) is
         * refused even as a "read": the value IS an alias, and every use
         * of an alias (append, index-write, a method on it, returning it)
         * diverges between the shared receiver and the snapshot — UNLESS
         * the arms above already proved this exact field's every use is
         * itself read-only, in which case they returned first
         * and this generic arm is never reached for it. A `Chan` field is
         * the one by-ref field that IS a read: the handle
         * is the IDENTICAL pool cell on both backends — the snapshot SHARES
         * the pointer (the E1 cell, S2a) exactly as a `Chan` argument does
         * — so a send/ask/len through it reaches the same
         * queue whether the receiver was shared or copied. */
        cg_ctype_t t = ctype_of(node);
        return !(ct_is_scalar(t) || t == CT_ENUM || t == CT_STRING ||
                 t == CT_CHAN || t == CT_SHARED || t == CT_SERVED);
    }
    if (node->kind == VELO_AST_CALL) {
        if (call_is(node, VELO_AST_CALL_BUILTIN_LEN) &&
            node->items.count == 1 &&
            expr_is_tracked_path(node->items.items[0], name, len) &&
            ct_is_read_container(ctype_of(node->items.items[0]))) {
            /* `len(<path>)`: a side-effect-free count. A `len` of a str field
             * falls through to the ATTR arm, which admits it. */
            return path_indexes_use_binding(cg, mod, node->items.items[0], name,
                                            len, chain, depth);
        }
        const velo_ast_node_t *read_recv = call_read_receiver(node, name, len);
        if (read_recv != NULL) {
            /* `d.get(k, fallback)`, `d.keys()`, `t.sum()` and the rest of
             * call_read_receiver's list. */
            if (path_indexes_use_binding(cg, mod, read_recv, name, len, chain,
                                         depth)) {
                return true;
            }
            for (size_t i = 0; i < node->items.count; i++) {
                if (node->items.items[i] != read_recv &&
                    node_uses_binding_beyond_reads(cg, mod,
                                                   node->items.items[i], name,
                                                   len, chain, depth)) {
                    return true;
                }
            }
            return false;
        }
        if ((chan_call_named(node, "send", 4) || node_is_chan_ask(node)) &&
            (node->items.count == 2 || node_is_chan_ask(node)) &&
            node->items.items[1]->kind == VELO_AST_IDENT &&
            node->items.items[1]->text_len == len &&
            memcmp(node->items.items[1]->text, name, len) == 0) {
            /* `send(ch, <name>)` / `ask(ch, <name>)`: the
             * payload is DEEP-COPIED into the channel on BOTH backends (the
             * VM's chan_byref_copy at the send, the native by-ref channel
             * crossing), so handing the binding to a channel is a READ of
             * it — nothing downstream can reach the caller's object. The
             * channel expression stays under the ordinary rule (a `Chan`
             * field read is admitted by the ATTR arm). */
            return node_uses_binding_beyond_reads(cg, mod, node->items.items[0],
                                                  name, len, chain, depth);
        }
        const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
        size_t mcount =
            call_method_targets(cg, node, mds, VELO_CG_MAX_PROTO_IMPLS);
        if (mcount > 0) {
            /* A USER METHOD call — on a receiver that
             * DERIVES from the binding (`self.routes[i].h.handle(req)`,
             * `r.h.handle(req)` on a loop variable the FOR arm tracks, a
             * plain `self.helper()`), and/or forwarding the binding BARE as
             * an argument — is a read when every body the call can reach
             * (one for a concrete struct, every satisfier for a protocol
             * dispatch, exactly the set the async switch fans out to) keeps
             * the corresponding parameter read-only BY THIS SAME PROOF: a
             * non-`mut` parameter whose body passes param_is_read_only_rec
             * (chain-guarded, so a composite that dispatches through its own
             * protocol — `Router.handle` reaching `Router.handle` — closes
             * coinductively on the (decl, param) pair already under proof).
             * Why that suffices: the VM runs the method against the shared
             * object, native against the snapshot (a protocol receiver's
             * velo_cgproto is deep-copied into the hidden child the same
             * way), and a body that neither writes, stores, returns nor
             * escapes its receiver/argument cannot tell the two apart — the
             * identical argument the receiver fence makes for the OUTER
             * call. A keyword argument, a `*args` callee, a body-less
             * (`@extern`/`@native`) callee, a `mut` parameter, or more
             * satisfiers than the dispatch switch holds all decline, the
             * safe direction. Any other argument, and a receiver that does
             * NOT derive from the binding, stay under the ordinary rule. */
            if (mcount > VELO_CG_MAX_PROTO_IMPLS) {
                return true;
            }
            for (size_t i = 0; i < node->items.count; i++) {
                if (node->items.items[i]->kind == VELO_AST_KWARG) {
                    return true;
                }
            }
            bool recv_tracked =
                expr_derives_from_binding(node->a->a, name, len);
            if (!recv_tracked &&
                node_uses_binding_beyond_reads(cg, mod, node->a->a, name, len,
                                               chain, depth)) {
                return true;
            }
            for (size_t m = 0; m < mcount; m++) {
                const velo_ast_node_t *md = mds[m];
                if (md->b == NULL || md->items.count != node->items.count + 1) {
                    return true;
                }
                for (size_t i = 0; i < md->items.count; i++) {
                    if (md->items.items[i]->aux != VELO_AST_PARAM_NORMAL) {
                        return true;
                    }
                }
                const velo_ast_node_t *self_prm = md->items.items[0];
                if (recv_tracked &&
                    (self_prm->flag ||
                     !param_is_read_only_rec(cg, md, self_prm, chain, depth))) {
                    return true;
                }
            }
            for (size_t i = 0; i < node->items.count; i++) {
                const velo_ast_node_t *arg = node->items.items[i];
                bool bare_match = arg->kind == VELO_AST_IDENT &&
                                  arg->text_len == len &&
                                  memcmp(arg->text, name, len) == 0;
                if (!bare_match) {
                    if (node_uses_binding_beyond_reads(cg, mod, arg, name, len,
                                                       chain, depth)) {
                        return true;
                    }
                    continue;
                }
                for (size_t m = 0; m < mcount; m++) {
                    const velo_ast_node_t *prm2 = mds[m]->items.items[i + 1];
                    if (prm2->flag || !param_is_read_only_rec(cg, mds[m], prm2,
                                                              chain, depth)) {
                        return true;
                    }
                }
            }
            return false;
        }
        velo_bind_result_t bound;
        const velo_ast_node_t *fdecl =
            call_forward_target(cg, mod, node, &bound);
        if (fdecl != NULL) {
            /* Argument-by-argument: a bare `<name>` forwarded to a
             * provably read-only, non-`mut` parameter of @p fdecl counts as
             * a READ. This also matches
             * `<name>.<field>` when the field is a container (the callee's own
             * corresponding parameter is then checked, through the very
             * same predicate, for read-only USE OF A CONTAINER — the
             * FOR/CALL-len/INDEX arms above, applied to the callee's body
             * with the callee's parameter name in place of @p name). A
             * scalar/str/enum field forwarded this way needs no such proof
             * at all — it stays subject to the ordinary rule via plain
             * recursion below, which the ATTR arm above already admits
             * unconditionally. Every other argument (including a NON-bare
             * use of @p name, e.g. `f(x.y)`) likewise stays subject to the
             * ordinary rule via plain recursion — this carve-out proves
             * nothing about an expression it did not itself build. An
             * omitted default is the callee's own expression: skipped. */
            for (int i = 0; i < bound.nfixed; i++) {
                const velo_ast_node_t *arg = bound.fixed[i];
                if (bound.fixed_src[i] < 0 || arg == NULL) {
                    continue;
                }
                bool bare_match = arg->kind == VELO_AST_IDENT &&
                                  arg->text_len == len &&
                                  memcmp(arg->text, name, len) == 0;
                bool field_list_match =
                    !bare_match && arg->kind == VELO_AST_ATTR &&
                    expr_is_tracked_container(arg, name, len) &&
                    ct_is_read_container(ctype_of(arg));
                if (bare_match || field_list_match) {
                    const velo_ast_node_t *prm2 = fdecl->items.items[(size_t)i];
                    if (prm2->flag || !param_is_read_only_rec(cg, fdecl, prm2,
                                                              chain, depth)) {
                        return true;
                    }
                } else if (!(expr_is_handle_field(arg, name, len) &&
                             call_result_is_handle_free(cg, node)) &&
                           node_uses_binding_beyond_reads(cg, mod, arg, name,
                                                          len, chain, depth)) {
                    /* A handle field passed on to a call that cannot hand
                     * it back is a READ (expr_is_handle_field's
                     * doc). */
                    return true;
                }
            }
            /* The callee expression itself — a flat/dotted task name never
             * derives from a struct parameter, so this is defensive, not
             * load-bearing. */
            return node_uses_binding_beyond_reads(cg, mod, node->a, name, len,
                                                  chain, depth);
        }
        if (call_passes_handle_field(cg, node, name, len)) {
            /* `<name>.<handle field>` passed positionally to any
             * other ordinary call (a builtin such as sock_write/close, a
             * method, an async task) is a READ — expr_is_handle_field's doc.
             * Every other argument and the callee expression stay subject to
             * the ordinary rule. */
            for (size_t i = 0; i < node->items.count; i++) {
                const velo_ast_node_t *arg = node->items.items[i];
                if (!expr_is_handle_field(arg, name, len) &&
                    node_uses_binding_beyond_reads(cg, mod, arg, name, len,
                                                   chain, depth)) {
                    return true;
                }
            }
            return node_uses_binding_beyond_reads(cg, mod, node->a, name, len,
                                                  chain, depth);
        }
    }
    if (spawn_passes_handle_field(node, name, len)) {
        /* the hazard half of the handle-field carve-out — a
         * handle MOVED into a further spawn (expr_is_handle_field's doc). */
        return true;
    }
    if (node->kind == VELO_AST_SPAWN && node->a != NULL &&
        node->a->kind == VELO_AST_CALL) {
        /* The third carve-out this predicate's own doc names:
         * a bare `<name>` (or a spawn_arg_is_copied_read path off it)
         * forwarded POSITIONALLY into a spawn's own argument list is a
         * READ, unconditionally — see the doc comment above for why no
         * proof about the spawned callee's body is needed. A keyword
         * argument anywhere abandons the carve-out for the WHOLE call
         * (falls through to the ordinary rule below), same discipline as
         * the forwarding shape's own kwarg handling. */
        bool any_kwarg = false;
        for (size_t i = 0; i < node->a->items.count; i++) {
            if (node->a->items.items[i]->kind == VELO_AST_KWARG) {
                any_kwarg = true;
                break;
            }
        }
        if (!any_kwarg) {
            for (size_t i = 0; i < node->a->items.count; i++) {
                const velo_ast_node_t *arg = node->a->items.items[i];
                bool bare_match = arg->kind == VELO_AST_IDENT &&
                                  arg->text_len == len &&
                                  memcmp(arg->text, name, len) == 0;
                if (bare_match) {
                    continue;
                }
                if (spawn_arg_is_copied_read(arg, name, len)) {
                    for (const velo_ast_node_t *e = arg;
                         e->kind == VELO_AST_ATTR || e->kind == VELO_AST_INDEX;
                         e = e->a) {
                        if (e->kind == VELO_AST_INDEX &&
                            node_uses_binding_beyond_reads(cg, mod, e->b, name,
                                                           len, chain, depth)) {
                            return true;
                        }
                    }
                    continue;
                }
                if (node_uses_binding_beyond_reads(cg, mod, arg, name, len,
                                                   chain, depth)) {
                    return true;
                }
            }
            /* The priority-override expression and the callee expression
             * itself carry no struct-parameter concern of their own, but
             * recurse defensively — same posture as the CALL arm's own
             * callee check just above. */
            return node_uses_binding_beyond_reads(cg, mod, node->b, name, len,
                                                  chain, depth) ||
                   node_uses_binding_beyond_reads(cg, mod, node->a->a, name,
                                                  len, chain, depth);
        }
    }
    if (node->kind == VELO_AST_IDENT && node->text_len == len &&
        memcmp(node->text, name, len) == 0) {
        /* The bare receiver in any other position — returned, passed as an
         * argument, rebound, iterated: all sharing hazards. (A CALL on the
         * receiver or on one of its fields lands here too, through the
         * callee subtree, unless the ATTR arm above or the CALL arm's own
         * forwarding proof refused it first.) */
        return true;
    }
    if (node_uses_binding_beyond_reads(cg, mod, node->a, name, len, chain,
                                       depth) ||
        node_uses_binding_beyond_reads(cg, mod, node->b, name, len, chain,
                                       depth) ||
        node_uses_binding_beyond_reads(cg, mod, node->c, name, len, chain,
                                       depth)) {
        return true;
    }
    for (size_t i = 0; i < node->items.count; i++) {
        if (node_uses_binding_beyond_reads(cg, mod, node->items.items[i], name,
                                           len, chain, depth)) {
            return true;
        }
    }
    return false;
}

/* The sync-forwarding recursion this whole carve-out runs: is @p prm
 * read-only in @p decl's OWN body, chasing any further forwarding calls
 * inside it transitively? @p chain holds the decls already under analysis
 * higher up the SAME forwarding call (the top-level entry, param_is_read_only,
 * starts it empty) — used two ways: as a CYCLE GUARD (a self- or
 * mutually-recursive forwarding chain reappears here rather than recursing
 * forever; the coinductive answer is "assume it safe at the re-entry" — any
 * actual write is still found by the OUTER frame's own full-body scan,
 * already in progress, which is how @p decl got onto @p chain in the first
 * place) and, via its length, as the DEPTH CAP (CG_ROP_MAX_CHAIN): a chain
 * this long is refused rather than chased, the safe direction. */
static bool
param_is_read_only_rec(const cg_t *cg, const velo_ast_node_t *decl,
                       const velo_ast_node_t *prm, const cg_rop_link_t *chain,
                       size_t depth)
{
    if (prm == NULL) {
        return false;
    }
    if (decl->b == NULL) {
        return true; /* vacuous — see param_is_read_only's own doc */
    }
    for (size_t i = 0; i < depth; i++) {
        if (chain[i].decl == decl && chain[i].prm == prm) {
            return true;
        }
    }
    if (depth >= CG_ROP_MAX_CHAIN) {
        return false;
    }
    cg_rop_link_t next_chain[CG_ROP_MAX_CHAIN];
    for (size_t i = 0; i < depth; i++) {
        next_chain[i] = chain[i];
    }
    next_chain[depth].decl = decl;
    next_chain[depth].prm = prm;
    return !node_uses_binding_beyond_reads(cg, decl->mod_id, decl->b, prm->text,
                                           prm->text_len, next_chain,
                                           depth + 1);
}

/* Does @p decl's body use the parameter @p prm no further than an IMMUTABLE
 * FIELD READ, or a forwarding pass to another callee proven read-only THE
 * SAME WAY — i.e. is a SHARED and a COPIED @p prm
 * indistinguishable to it, transitively through any plain task callee it
 * hands the binding on to (an async one included)?
 *
 * THE NAMED PREDICATE for the sync-call-to-async family's one real semantic
 * question, and it has FOUR READERS, which is
 * why it is a function rather than separate inline walks: the RECEIVER fence
 * (a method's first parameter — the VM shares the caller's receiver, the
 * spawn snapshots it); the STRUCT ARGUMENT fence
 * (identically: the VM runs the blocked call against the caller's own
 * struct, the spawn hands the child a deep copy); the
 * SUM/PROTOCOL ARGUMENT fence (the same divergence one level of indirection
 * out — the spawn's deep copy is velo_cgproto_copy rather than a struct's
 * own velo_cguser_<T>___I___copy); and the List/Set/Dict
 * ARGUMENT fence (the same divergence again, one container-of level out —
 * the spawn's deep copy is the container's own velo_cg*_dup/_rec helper).
 * All four readers reach this predicate through cg_cross_req_ok
 * (VELO_LANG_CROSS_REQ_READ_ONLY), the one dispatcher every E2/E3
 * crossing-table cell's req check goes through — three of the four from
 * async_call_inputs_alias_free's own argument loop
 * (struct/sum-protocol/container all key the SAME req on the SAME proof), the
 * receiver's from struct_param_cross_mode (which also judges
 * every struct argument); a container parameter also reaches it through
 * container_param_cross_mode.
 *
 * The rule is node_uses_binding_beyond_reads, inverted — see its doc for the
 * four ways a laxer version was defeated, and for the forwarding
 * carve-out this predicate's recursion (param_is_read_only_rec) drives. Two
 * consequences worth stating because callers depend on them:
 *   - A parameter the body never mentions is read-only (vacuously), which is
 *     the common `def handle(self, req)` that answers without consulting the
 *     request at all.
 *   - `return <prm>` is NOT read-only. That is load-bearing for the RESULT
 *     fence: it is what stops a callee from handing the
 *     caller back the caller's own object, which the VM would share and
 *     native would have copied — and, transitively, it is exactly what
 *     stops a FORWARDED callee from doing the same one level down, since
 *     node_uses_binding_beyond_reads asks the identical question of that
 *     callee's own body.
 *
 * A body-less declaration (an `@extern`) is read-only by the same vacuous
 * rule — it has no velo body that could write — but no caller relies on it:
 * an `@extern` never reaches these fences (call_to_async_ok routes a complex
 * extern to its own arm first), and the forwarding carve-out
 * refuses to even ENTER an `@extern`/`@native` callee (call_forward_target)
 * rather than lean on this vacuous rule for one — trusting an opaque C
 * boundary with the pointer is exactly the hazard this whole family exists
 * to refuse. */
bool
param_is_read_only(const cg_t *cg, const velo_ast_node_t *decl,
                   const velo_ast_node_t *prm)
{
    return param_is_read_only_rec(cg, decl, prm, NULL, 0);
}

struct nur_walk {
    const cg_t *cg;
    const char *name;
    uint32_t len;
    bool found;
};

static void
node_uses_receiver_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                        uintptr_t tag, void *ctx)
{
    struct nur_walk *r = ctx;
    const char *name = r->name;
    uint32_t len = r->len;
    if ((node->kind == VELO_AST_DEL || node->kind == VELO_AST_ASSIGN) &&
        target_is_shared_entry(node->a)) {
        /* through the handle, which the path only reads */
        velo_ast_walk_push(w, node->a, tag);
        velo_ast_walk_push(w, node->b, tag);
        return;
    }
    if (node->kind == VELO_AST_DEL &&
        subtree_mentions_ident(node->a, name, len)) {
        r->found = true; /* `del <name>…[k]` writes the Dict it reaches */
        return;
    }
    if (node->kind == VELO_AST_ASSIGN) {
        if (node->a != NULL && node->a->kind == VELO_AST_ATTR &&
            node->a->a != NULL && node->a->a->kind == VELO_AST_IDENT &&
            node->a->a->text_len == len &&
            memcmp(node->a->a->text, name, len) == 0) {
            cg_ctype_t ft = ctype_of(node->a);
            if (ct_is_scalar(ft) || ft == CT_ENUM || ft == CT_STRING) {
                /* `<name>.<field> = <rhs>` (or `+=`/…) on an
                 * immutable-shareable field: the one new carve-out. The
                 * RHS may still mention @p name, so it walks the same
                 * rule recursively rather than being assumed clear. */
                velo_ast_walk_push(w, node->b, tag);
                return;
            }
            r->found = true; /* a by-ref field write still declines */
        } else if (subtree_mentions_ident(node->a, name, len)) {
            r->found = true; /* any other write shape: nested/indexed/tuple */
        } else {
            velo_ast_walk_push(w, node->a, tag);
            velo_ast_walk_push(w, node->b, tag);
            return;
        }
    } else if (spawn_passes_handle_field(node, name, len) ||
               (node->kind == VELO_AST_LAMBDA &&
                subtree_mentions_ident(node->a, name, len)) ||
               (node->kind == VELO_AST_IDENT && node->text_len == len &&
                memcmp(node->text, name, len) == 0)) {
        /* a handle moved into a further spawn, a capture (it outlives the
         * borrow, node_uses_binding_beyond_reads' LAMBDA arm), or the bare
         * receiver anywhere else — returned, passed as an argument, rebound,
         * iterated, or the base of a method/protocol call this narrower
         * walk does not attempt to prove anything about */
        r->found = true;
    } else if (call_passes_handle_field(r->cg, node, name, len)) {
        /* `<name>.<handle field>` passed positionally to an
         * ordinary call is a READ (expr_is_handle_field's doc) — the same
         * carve-out node_uses_binding_beyond_reads makes; everything else
         * in the call stays subject to this walk. */
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arg = node->items.items[i];
            if (!expr_is_handle_field(arg, name, len)) {
                velo_ast_walk_push(w, arg, tag);
            }
        }
        velo_ast_walk_push(w, node->a, tag);
        return;
    } else if (expr_is_field_read_chain(node, name, len)) {
        /* `<name>.<field>` read (nested links included) — admissible iff
         * the value read is itself
         * immutable-shareable, the same rule the plain read-only walk uses
         * (node_uses_binding_beyond_reads' own ATTR arm). */
        cg_ctype_t t = ctype_of(node);
        r->found = !(ct_is_scalar(t) || t == CT_ENUM || t == CT_STRING);
    } else {
        velo_ast_walk_push_children(w, node, tag);
        return;
    }
    if (r->found) {
        velo_ast_walk_stop(w);
    }
}

/* Does @p node use @p name beyond reads of immutable-shareable fields and
 * DIRECT `<name>.<field> = <rhs>` writes of scalar/enum/str fields (a handle
 * field passed straight to an ordinary call counts as a read)? The narrow
 * direct-write proof: a parameter it clears shares nothing observable through
 * a copy, so param_rw_borrow_ok and decl_rw_borrows_direct skip the overlap
 * tests for it. */
static bool
node_uses_receiver_beyond_rw(const cg_t *cg, const velo_ast_node_t *node,
                             const char *name, uint32_t len)
{
    struct nur_walk r = {cg, name, len, false};
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, node_uses_receiver_step, &r);
    }
    return r.found;
}

/* Does @p decl's body move `<name>.<handle field>` into a further spawn
 * (spawn_passes_handle_field)? The one shape the frame borrow keeps
 * refusing in the body: the spawned task would own a handle the caller's
 * struct still names. */
typedef struct {
    const char *name;
    uint32_t len;
    bool found;
} spawn_handle_q_t;

static velo_ast_visit_t
spawn_handle_visit(const velo_ast_node_t *node, void *ctx)
{
    spawn_handle_q_t *q = ctx;
    if (spawn_passes_handle_field(node, q->name, q->len)) {
        q->found = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Can a value of type @p t hold, at any depth, an immutable value that
 * crosses by POINTER (a str, bytes, or a tuple: a copy shares nothing with
 * a borrow in cg_types_may_alias, yet points into the region the copy was
 * built in)? A shape the walk cannot bound answers true. @p seen / @p nseen
 * guard struct cycles. */
static bool
type_holds_shared_immutable(const cg_t *cg, const struct velo_lang_type *t,
                            const velo_ast_node_t **seen, size_t *nseen,
                            int depth)
{
    t = tsubst_resolve(t);
    if (t == NULL || depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_TUPLE:
    case VELO_LT_FUNC:
    case VELO_LT_PROTOCOL:
    case VELO_LT_FUTURE:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return true;
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_RANGE:
    case VELO_LT_CHAR:
    case VELO_LT_HANDLE:
    case VELO_LT_ARRAY:
    case VELO_LT_CHAN:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        return false;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_OPTIONAL:
        return type_holds_shared_immutable(cg, t->elem, seen, nseen, depth + 1);
    case VELO_LT_DICT:
        return type_holds_shared_immutable(cg, t->key, seen, nseen,
                                           depth + 1) ||
               type_holds_shared_immutable(cg, t->elem, seen, nseen, depth + 1);
    case VELO_LT_ERRUNION:
    case VELO_LT_SUM:
    case VELO_LT_STRUCT:
        break;
    }
    /* A struct (its fields), a sum or a fallible error half (its structs):
     * conservatively true for anything this walk does not open. */
    if (t->kind == VELO_LT_ERRUNION &&
        type_holds_shared_immutable(cg, t->elem, seen, nseen, depth + 1)) {
        return true;
    }
    const velo_ast_node_t *sd = t->sdecl;
    if (sd == NULL) {
        return t->kind != VELO_LT_ERRUNION;
    }
    if (sd->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < sd->items.count; i++) {
            const velo_ast_node_t *v = sd->items.items[i];
            const velo_ast_node_t *vd =
                find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
            if (vd == NULL) {
                return true;
            }
            struct velo_lang_type vt = {.kind = VELO_LT_STRUCT, .sdecl = vd};
            if (type_holds_shared_immutable(cg, &vt, seen, nseen, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    for (size_t i = 0; i < *nseen; i++) {
        if (seen[i] == sd) {
            return false;
        }
    }
    if (*nseen == CG_REACH_MAX) {
        return true;
    }
    seen[(*nseen)++] = sd;
    const struct velo_lang_type *inst =
        t->kind == VELO_LT_STRUCT && sd->c != NULL ? t : NULL;
    for (size_t i = 0; i < sd->items.count; i++) {
        if (type_holds_shared_immutable(
                cg, field_type(sd, inst, sd->items.items[i]), seen, nseen,
                depth + 1)) {
            return true;
        }
    }
    return false;
}

/* @ref arg_region_joins_frame (codegen_internal.h). */
bool
arg_region_joins_frame(const cg_t *cg, const velo_ast_node_t *task,
                       const velo_ast_node_t *prm)
{
    if (!param_needs_arg_region(cg, prm) ||
        !task_borrows_caller_frame(cg, task)) {
        return false;
    }
    const velo_ast_node_t *seen[CG_REACH_MAX];
    size_t nseen = 0;
    return type_holds_shared_immutable(cg, prm->rtype, seen, &nseen, 0);
}

/* @ref param_rw_borrow_ok (codegen_internal.h). */
bool
param_rw_borrow_ok(const cg_t *cg, const velo_ast_node_t *decl,
                   const velo_ast_node_t *prm)
{
    if (prm == NULL || decl->b == NULL) {
        return false;
    }
    if (!node_uses_receiver_beyond_rw(cg, decl->b, prm->text, prm->text_len)) {
        return true; /* the narrow direct-write proof: nothing to overlap */
    }
    spawn_handle_q_t q = {prm->text, prm->text_len, false};
    (void)velo_ast_visit(decl->b, spawn_handle_visit, &q);
    if (q.found) {
        return false;
    }
    return !param_result_may_alias(cg, decl, prm);
}

/* The proof tiers behind struct_param_cross_mode — internal, because the
 * one thing a reader outside this block needs (COPY / BORROW / DECLINE) is
 * what struct_param_cross_mode answers; the RW-vs-RO distinction matters only
 * to the two rules below that read it (decl_has_rw_borrow). */
typedef enum {
    CG_SPT_DECLINE,
    CG_SPT_COPY,      /* read-only + boundary-copyable (or an @extern handle) */
    CG_SPT_BORROW_RO, /* read-only, shape not copyable (holds a handle) */
    CG_SPT_BORROW_RW, /* a direct scalar/enum/str field write */
} cg_struct_param_tier_t;

static cg_struct_param_tier_t
struct_param_tier(const cg_t *cg, const velo_ast_node_t *decl,
                  const velo_ast_node_t *prm)
{
    if (prm == NULL) {
        return CG_SPT_DECLINE;
    }
    /* The READ-ONLY tier: E2's STRUCT cell — COPY when the shape is
     * boundary-copyable, BORROW when it is not (a struct holding
     * a Socket/File/@extern handle), SHARE for an @extern handle itself —
     * each gated on VELO_LANG_CROSS_REQ_READ_ONLY (NONE for the handle). */
    cg_cross_ctx_t ctx = {.ct = CT_STRUCT, .t = prm->rtype};
    cg_crossing_t cr =
        cg_crossing(cg, VELO_LANG_CROSS_SYNC_ASYNC_ARG, CG_CROSS_STRUCT, &ctx);
    if (cr.mode != CG_CROSS_MODE_DECLINE &&
        cg_cross_req_ok(cg, cr.req, decl, prm)) {
        return cr.mode == CG_CROSS_MODE_BORROW ? CG_SPT_BORROW_RO : CG_SPT_COPY;
    }
    if (decl->b == NULL) {
        return CG_SPT_DECLINE; /* unreachable in practice: a body-less decl
                                  is vacuously read-only above */
    }
    /* The RW tier: E3's fixed cell (BORROW, VELO_LANG_CROSS_REQ_RW_DIRECT ->
     * param_rw_borrow_ok), for ANY struct parameter, not only the receiver:
     * the child works on the caller's own object in the caller's frame, so
     * what it writes needs no proof, only what would break that equivalence
     * (docs/struct-borrow-crossing-design.md §4 d). */
    cr =
        cg_crossing(cg, VELO_LANG_CROSS_METHOD_RECEIVER, CG_CROSS_STRUCT, &ctx);
    return cg_cross_req_ok(cg, cr.req, decl, prm) ? CG_SPT_BORROW_RW
                                                  : CG_SPT_DECLINE;
}

/* Is @p prm a STRUCT parameter struct_param_cross_mode judges — a plain
 * struct, not an `@extern` handle (that crosses as its own pointer and is
 * never borrowed) — and, for a method, possibly its receiver? */
bool
param_is_borrowable_struct(const cg_t *cg, const velo_ast_node_t *prm)
{
    return prm != NULL && param_ctype(cg, prm) == CT_STRUCT &&
           prm->rtype != NULL &&
           !struct_is_extern_handle(nominal_decl(prm->rtype));
}

static bool container_param_written(const cg_t *cg, const velo_ast_node_t *decl,
                                    const velo_ast_node_t *prm);

/* Does @p decl WRITE through any struct or List/Set/Dict parameter it
 * borrows (the RW tier, receiver or not)? Two rules read it:
 *   - struct_param_cross_mode / container_param_cross_mode: when one
 *     parameter is written through a borrow, EVERY struct parameter, and a
 *     read-only container, borrows, so `f(a, a)` (a read-only `p` beside a
 *     written `q`, the same object on the VM) sees the write through both
 *     names natively too — a COPY of `p` would be a stale snapshot;
 *   - task_borrows_caller_frame: only a written borrow needs the caller's
 *     frame handed down. */
bool
decl_has_rw_borrow(const cg_t *cg, const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        if (param_is_borrowable_struct(cg, prm) &&
            struct_param_tier(cg, decl, prm) == CG_SPT_BORROW_RW) {
            return true;
        }
        if (container_param_written(cg, decl, prm)) {
            return true;
        }
    }
    return false;
}

/* @ref decl_rw_borrows_direct (codegen_internal.h). */
bool
decl_rw_borrows_direct(const cg_t *cg, const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        if (param_is_borrowable_struct(cg, prm) &&
            struct_param_tier(cg, decl, prm) == CG_SPT_BORROW_RW &&
            node_uses_receiver_beyond_rw(cg, decl->b, prm->text,
                                         prm->text_len)) {
            return false;
        }
        if (container_param_written(cg, decl, prm)) {
            return false; /* a written container is never the narrow case */
        }
    }
    return true;
}

/* @ref param_is_borrowable_container (codegen_internal.h). */
bool
param_is_borrowable_container(const cg_t *cg, const velo_ast_node_t *prm)
{
    return prm != NULL && prm->rtype != NULL &&
           cg_cross_classify(param_ctype(cg, prm), prm->rtype) ==
               CG_CROSS_CONTAINER;
}

/* A List/Set/Dict parameter the body uses beyond reads (the read-only proof
 * fails) and that may still borrow (param_rw_borrow_ok): the container
 * twin of the struct RW tier. */
static bool
container_param_written(const cg_t *cg, const velo_ast_node_t *decl,
                        const velo_ast_node_t *prm)
{
    return param_is_borrowable_container(cg, prm) && decl->b != NULL &&
           !param_is_read_only(cg, decl, prm) &&
           param_rw_borrow_ok(cg, decl, prm);
}

/* @ref container_param_cross_mode (codegen_internal.h). */
cg_receiver_mode_t
container_param_cross_mode(const cg_t *cg, const velo_ast_node_t *decl,
                           const velo_ast_node_t *prm)
{
    if (!param_is_borrowable_container(cg, prm)) {
        return CG_RECV_COPY;
    }
    if (param_is_read_only(cg, decl, prm)) {
        /* Beside a written borrow a read-only container borrows too, so
         * `two(xs, xs)` reads the write through both names, as on the VM;
         * one whose result may share it stays a copy for H2 to judge. */
        return decl_has_rw_borrow(cg, decl) && param_rw_borrow_ok(cg, decl, prm)
                   ? CG_RECV_BORROW
                   : CG_RECV_COPY;
    }
    /* The read-only proof failed: container_param_written's own first test,
     * without walking the body again. */
    return decl->b != NULL && param_rw_borrow_ok(cg, decl, prm)
               ? CG_RECV_BORROW
               : CG_RECV_DECLINE;
}

/* A container element / key ctype that can hold no struct at any depth: a
 * scalar, an enum, a str, or absent (CT_VOID). Anything else — a struct, a
 * sum/protocol, a nested container — is assumed to reach one. */
static bool
elem_ctype_reaches_no_struct(cg_ctype_t ct)
{
    return ct == CT_VOID || ct_is_scalar(ct) || ct == CT_ENUM ||
           ct == CT_STRING;
}

/* Could a value of class @p cls / type @p t that crosses by COPY reach a
 * STRUCT object — so that, beside a written-through borrow
 * (decl_has_rw_borrow), the copy might be a stale snapshot of the very
 * object the callee writes? A sum/protocol always might (its `obj` is a
 * struct); a container might unless its element / dict value and dict key
 * are scalars, enums or strs (elem_ctype_reaches_no_struct). Every other
 * class reaches none. */
bool
copied_arg_reaches_struct(cg_cross_class_t cls, const struct velo_lang_type *t)
{
    if (cls == CG_CROSS_SUM_PROTOCOL || cls == CG_CROSS_DICT_CGPROTO) {
        return true;
    }
    if (cls != CG_CROSS_CONTAINER || t == NULL) {
        return false;
    }
    const struct velo_lang_type *rt = tsubst_resolve(t);
    if (rt == NULL) {
        return true; /* unresolvable: assume it might (the safe direction) */
    }
    cg_ctype_t et =
        rt->elem != NULL ? ctype_of_type(tsubst_resolve(rt->elem)) : CT_VOID;
    cg_ctype_t kt =
        rt->key != NULL ? ctype_of_type(tsubst_resolve(rt->key)) : CT_VOID;
    return !elem_ctype_reaches_no_struct(et) ||
           !elem_ctype_reaches_no_struct(kt);
}

/* Beside a written-through borrow (decl_has_rw_borrow), could argument class
 * @p cls / type @p t, which crosses by COPY, share a by-reference part with
 * a struct parameter of @p decl (cg_types_may_alias)? Then the copy is stale
 * against the callee's writes through the borrow (the VM shares one object).
 * H2 of docs/struct-borrow-crossing-design.md. (A copy STORED through the
 * borrow outlives the child because a frame borrower hands its argument
 * regions to the caller's pool, not because of this test: a str shares
 * nothing here.) A class that is shared, borrowed
 * or immutable on this edge copies nothing and answers false. */
bool
copied_arg_aliases_borrow(const cg_t *cg, const velo_ast_node_t *decl,
                          cg_cross_class_t cls, const struct velo_lang_type *t)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
    case CG_CROSS_STRUCT:
    case CG_CROSS_OTHER:
        return false;
    case CG_CROSS_SUM_PROTOCOL:
    case CG_CROSS_TUPLE:
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ARRAY:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_FUNC:
        break;
    }
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *prm = decl->items.items[i];
        bool borrowed =
            param_is_borrowable_struct(cg, prm) ||
            (param_is_borrowable_container(cg, prm) &&
             container_param_cross_mode(cg, decl, prm) == CG_RECV_BORROW);
        if (borrowed && cg_types_may_alias(cg, t, prm->rtype)) {
            return true;
        }
    }
    return false;
}

/* How the struct parameter @p prm — a method's receiver or any struct
 * parameter — crosses the sync-call-to-async spawn boundary
 * in @p decl's body. THE NAMED PREDICATE for the crossing MODE, read by both
 * the admission (async_call_inputs_alias_free, and call_to_async_ok_ex's
 * receiver-shape check) and the emitter (lower_native_async_spawn_call,
 * codegen_async_spawn.c: the receiver AND the ordinary-argument loop), so the
 * two cannot drift on which mode a given parameter takes.
 *
 * CG_RECV_COPY: a read-only, boundary-copyable struct whose callee's
 * result may share a value with it (H1, param_result_may_alias): a deep
 * copy into the child's own region. An `@extern` handle argument also
 * answers COPY (its copy kind is the bare pointer).
 *
 * CG_RECV_BORROW, four ways — the caller's own pointer, no region, no
 * copy, sound because the caller is blocked on the child for the whole call
 * (the child keeps the memory's owner alive and reports a give-up to it,
 * task_borrows_caller_memory):
 *   - read-only and boundary-copyable, H1 not holding (no per-call copy);
 *   - read-only, but the struct is NOT boundary-copyable (it
 *     holds a Socket/File — the `Client` struct shape; a struct with an
 *     @extern handle field copies); the
 *     read-only walk admits passing such a handle field straight to an
 *     ordinary call (expr_is_handle_field);
 *   - the RW tier (every struct parameter, not only the receiver): the body
 *     may write through it in any shape (param_rw_borrow_ok asks only that
 *     nothing it shares escapes through the copied result); the child then
 *     allocates, adopts and opens in the caller's frame
 *     (task_borrows_caller_frame);
 *   - a read-only COPY-able parameter of a decl that writes through ANOTHER
 *     struct or container parameter (decl_has_rw_borrow's doc: aliasing).
 *
 * CG_RECV_DECLINE: neither proof holds; the whole sync-call-to-async
 * admission declines. */
cg_receiver_mode_t
struct_param_cross_mode(const cg_t *cg, const velo_ast_node_t *decl,
                        const velo_ast_node_t *prm)
{
    switch (struct_param_tier(cg, decl, prm)) {
    case CG_SPT_DECLINE:
        return CG_RECV_DECLINE;
    case CG_SPT_COPY:
        /* A read-only struct borrows too (no per-call deep copy): the
         * caller is blocked for the whole call, so a read through its own
         * pointer is the VM's shared read. It stays a COPY only when the
         * result may share a value with it (H1, param_result_may_alias): a
         * borrowed value the result carries out would be the VM's one
         * object and a copy natively. An `@extern` handle keeps its own
         * pointer COPY. */
        if (param_is_borrowable_struct(cg, prm) &&
            !param_result_may_alias(cg, decl, prm)) {
            return CG_RECV_BORROW;
        }
        if (param_is_borrowable_struct(cg, prm) &&
            decl_has_rw_borrow(cg, decl)) {
            return CG_RECV_BORROW;
        }
        return CG_RECV_COPY;
    case CG_SPT_BORROW_RO:
    case CG_SPT_BORROW_RW:
        return CG_RECV_BORROW;
    }
    return CG_RECV_DECLINE;
}

/* Does a hidden (sync-call-to-async) spawn of @p task hand the child a
 * BORROWED struct or container (the caller's own object) that the child may
 * WRITE?
 * Then the child works in the CALLER's frame, not its own: everything it
 * allocates (the arena), adopts (an await / select / recv region), mints (a
 * Chan) or opens (a File, a Socket) may be stored through the borrow and so
 * must outlive the child, which frees its own frame at terminate. Each
 * lands where a SYNC call from the caller would have put it, and is
 * reclaimed when the caller's own frame is. Sound for the same reason the
 * borrow is: the caller is blocked for the whole call, and the hidden child
 * is pinned to the caller's scheduler (velo__nursery_spawn_sync_call), so no
 * two tasks touch one pool at once. An ordinary `spawn` of the same task
 * leaves every borrow pointer NULL (calloc) and keeps its own frame.
 *
 * THE NAMED PREDICATE for the sites that must agree: the task-struct members
 * (`velo__borrow_arena` and the per-pool `velo__borrow_*`;
 * emit_native_async_struct, codegen_async.c), the run_fn's aliases of
 * `velo__arena` and each pool pointer (emit_native_async_run), the hidden
 * spawn's stores (lower_native_async_spawn_call), and, asked of the CALLER,
 * the give-up chain: where a child's report lands and whom its keepalive
 * holds (the memory's owner is the caller's own caller only when the caller
 * works in that caller's frame). The caller side reads
 * program_has_frame_borrow (its region pool and the Domain-join Chan free).
 * A read-only borrow writes nothing, so only the RW tier needs it
 * (decl_has_rw_borrow). */
bool
task_borrows_caller_frame(const cg_t *cg, const velo_ast_node_t *task)
{
    return task != NULL && decl_has_rw_borrow(cg, task);
}

/* @ref task_borrows_caller_chans (codegen_internal.h). */
bool
task_borrows_caller_chans(const cg_t *cg, const velo_ast_node_t *task)
{
    return task != NULL &&
           (task_borrows_caller_frame(cg, task) ||
            cg_type_may_hold_pool_handle(cg, task_ret_type(task)));
}

/* The walk of task_borrows_caller_owed: the declarations entered (each
 * once, so a recursive call graph ends), and whether an obligation op was
 * reached. A graph larger than the set answers true: a needless borrow costs
 * a pointer and a keepalive, a missing one a fault the VM does not raise. */
#define CG_OWED_WALK_MAX 256
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t **seen;
    size_t nseen;
    bool found;
} owed_walk_t;

static bool owed_walk_decl(owed_walk_t *q, const velo_ast_node_t *d);

static velo_ast_visit_t
owed_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    owed_walk_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its body runs at a call through it */
    }
    if (node_is_reqchan_obligation_op(n)) {
        q->found = true;
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        n->a->kind == VELO_AST_CALL) {
        /* A spawned child keeps its own owed table; only the arguments (and
         * a method form's receiver) run in this task. */
        const velo_ast_node_t *call = n->a;
        if (call->a != NULL && call->a->kind == VELO_AST_ATTR &&
            call->a->a != NULL) {
            (void)velo_ast_visit(call->a->a, owed_walk_visit, q);
        }
        for (size_t i = 0; !q->found && i < call->items.count; i++) {
            (void)velo_ast_visit(call->items.items[i], owed_walk_visit, q);
        }
        return q->found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
        const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
        size_t count =
            proto_dispatch_impls(q->cg, n, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
        if (count > VELO_CG_MAX_PROTO_IMPLS) {
            q->found = true; /* the dispatch declines; answer safe */
            return VELO_AST_VISIT_STOP;
        }
        for (size_t i = 0; i < count; i++) {
            if (owed_walk_decl(q, mds[i])) {
                return VELO_AST_VISIT_STOP;
            }
        }
        if (count == 0 &&
            owed_walk_decl(q, callee_async_target_decl(q->cg, q->mod, n))) {
            return VELO_AST_VISIT_STOP;
        }
        /* A call through a function value runs the task of each arm that
         * waits in this task's frame (lower_native_fnval_dispatch_spawn). */
        cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
        size_t fk = fnval_call_arms(q->cg, n, arms, VELO_CG_MAX_FNVAL_ARMS,
                                    /*candidates=*/false);
        if (fk > VELO_CG_MAX_FNVAL_ARMS) {
            q->found = true; /* the dispatch declines; answer safe */
            return VELO_AST_VISIT_STOP;
        }
        for (size_t i = 0; i < fk; i++) {
            if (owed_walk_decl(q, arms[i].child)) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Walk @p d's body unless already entered; true once an op is found. */
static bool
owed_walk_decl(owed_walk_t *q, const velo_ast_node_t *d)
{
    if (q->found) {
        return true;
    }
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator) {
        return false;
    }
    for (size_t i = 0; i < q->nseen; i++) {
        if (q->seen[i] == d) {
            return false;
        }
    }
    if (q->nseen == CG_OWED_WALK_MAX) {
        q->found = true;
        return true;
    }
    q->seen[q->nseen++] = d;
    uint16_t saved = q->mod;
    q->mod = d->mod_id;
    (void)velo_ast_visit(d->b, owed_walk_visit, q);
    q->mod = saved;
    return q->found;
}

/* @ref task_borrows_caller_owed (codegen_internal.h). */
bool
task_borrows_caller_owed(const cg_t *cg, const velo_ast_node_t *task)
{
    if (task == NULL || !cg->native_has_reqchan) {
        return false;
    }
    const velo_ast_node_t *seen[CG_OWED_WALK_MAX];
    owed_walk_t q = {cg, task->mod_id, seen, 0, false};
    return owed_walk_decl(&q, task);
}

/* @ref task_borrows_caller_memory (codegen_internal.h). */
bool
task_borrows_caller_memory(const cg_t *cg, const velo_ast_node_t *task)
{
    if (task == NULL) {
        return false;
    }
    if (task_borrows_caller_chans(cg, task) ||
        task_borrows_caller_owed(cg, task)) {
        return true; /* the frame borrowers included */
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *prm = task->items.items[i];
        if ((param_is_borrowable_struct(cg, prm) &&
             struct_param_cross_mode(cg, task, prm) == CG_RECV_BORROW) ||
            container_param_cross_mode(cg, task, prm) == CG_RECV_BORROW) {
            return true;
        }
    }
    return false;
}

/* Does some async-run task or method of the program answer @p borrows? */
static bool
program_has_borrower(const cg_t *cg,
                     bool (*borrows)(const cg_t *, const velo_ast_node_t *))
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && task_emits_async_run(cg, d) &&
            borrows(cg, d)) {
            return true;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md->kind == VELO_AST_TASK_DECL &&
                    task_emits_async_run(cg, md) && borrows(cg, md)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* @ref program_has_frame_borrow (codegen_internal.h). */
bool
program_has_frame_borrow(const cg_t *cg)
{
    return program_has_borrower(cg, task_borrows_caller_frame);
}

/* @ref program_has_memory_borrow (codegen_internal.h). */
bool
program_has_memory_borrow(const cg_t *cg)
{
    return program_has_borrower(cg, task_borrows_caller_memory);
}

typedef struct {
    const cg_t *cg;
    uint16_t mod;
    bool found;
} frame_call_q_t;

/* Does protocol-dispatched CALL @p node reach a frame borrower? Every
 * implementation is spawned with the caller's pools
 * (lower_native_proto_dispatch_spawn); a list past the cap answers true. */
static bool
proto_dispatch_borrows_frame(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *node)
{
    if (!node_is_proto_async_dispatch(cg, mod, node)) {
        return false;
    }
    const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
    const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
    size_t n =
        proto_dispatch_impls(cg, node, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
    if (n > VELO_CG_MAX_PROTO_IMPLS) {
        return true;
    }
    for (size_t i = 0; i < n; i++) {
        if (task_borrows_caller_frame(cg, mds[i])) {
            return true;
        }
    }
    return false;
}

/* Does a call through a function value reach a frame borrower? Each arm
 * that waits is spawned with the caller's pools; over the cap answers true. */
static bool
fnval_dispatch_borrows_frame(const cg_t *cg, const velo_ast_node_t *node)
{
    cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
    size_t n = fnval_call_arms(cg, node, arms, VELO_CG_MAX_FNVAL_ARMS,
                               /*candidates=*/false);
    if (n > VELO_CG_MAX_FNVAL_ARMS) {
        return true;
    }
    for (size_t i = 0; i < n; i++) {
        if (task_borrows_caller_frame(cg, arms[i].child)) {
            return true;
        }
    }
    return false;
}

static velo_ast_visit_t
frame_call_visit(const velo_ast_node_t *node, void *ctx)
{
    frame_call_q_t *q = ctx;
    if (node->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its body runs at a call through it */
    }
    if (node->kind == VELO_AST_CALL &&
        (task_borrows_caller_frame(
             q->cg, callee_async_target_decl(q->cg, q->mod, node)) ||
         proto_dispatch_borrows_frame(q->cg, q->mod, node) ||
         fnval_dispatch_borrows_frame(q->cg, node))) {
        q->found = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref node_calls_frame_borrower (codegen_internal.h). */
bool
node_calls_frame_borrower(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *node)
{
    frame_call_q_t q = {cg, mod, false};
    if (node != NULL && cg->native_has_frame_borrow) {
        (void)velo_ast_visit(node, frame_call_visit, &q);
    }
    return q.found;
}
