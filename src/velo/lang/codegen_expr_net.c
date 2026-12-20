/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, the socket builtins and the channel calls. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/string.h" /* velo_lang_parse_int_literal */

/* listen(host, port) / listen_shared(host, port) through @p wrapper, the
 * host and the port SEQUENCED (cg_seq_call_default). */
static cx_node_t *
lower_call_listen_host(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       const char *wrapper)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *nodes[2] = {n->items.items[0], n->items.items[1]};
    cx_node_t *vals[2];
    cx_node_t *pre = NULL;
    if (!cg_seq_call_default(cg, mod, n, nodes, 2, vals, &pre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, wrapper));
    cx_push(cg, seq, cx_text(cg, "(velo__sockets, velo__arena, "));
    cx_push(cg, seq, vals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, vals[1]);
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* Socket ops: listen / connect are FALLIBLE (`Socket ! IoError`) —
 * they lower to the per-program eu wrappers, which wrap the ipc
 * failure as an IoError value. accept / sock_recv / sock_send are emitted
 * as a LET-rhs park. */
static cx_node_t *
lower_call_listen(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->items.count == 2) {
        return lower_call_listen_host(cg, mod, n, "velo_cglisten_host_eu");
    }
    cx_node_t *seq = cx_seq(cg);
    bool tcp = ctype_of(n->items.items[0]) == CT_INT;
    cx_push(cg, seq,
            cx_text(cg, tcp ? "velo_cglisten_tcp_eu(velo__sockets, "
                              "velo__arena, "
                            : "velo_cglisten_unix_eu(velo__sockets, "
                              "velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

static cx_node_t *
lower_call_listen_shared(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->items.count == 2) {
        return lower_call_listen_host(cg, mod, n,
                                      "velo_cglisten_shared_host_eu");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "velo_cglisten_shared_eu(velo__sockets, "
                        "velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

static cx_node_t *
lower_call_subprocess_socket(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "velo_cgsubprocess_socket_eu(velo__sockets, "
                        "velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[1]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* sock_port: infallible int, inline cgsock.h call;
 * the fault latch is the only error channel. */
static cx_node_t *
lower_call_sock_port(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_sock_port("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* sock_peer: infallible str, inline cgsock.h call into the arena; the fault
 * latch is the only error channel. */
static cx_node_t *
lower_call_sock_peer(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_sock_peer(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* sock_shutdown_write: same shape as sock_port above --
 * infallible int, inline cgsock.h call, the fault latch the only
 * error channel (a failed shutdown() itself is a plain -1, not a
 * fault -- see velo_cg_sock_shutdown_write's own doc comment). */
static cx_node_t *
lower_call_sock_shutdown_write(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_sock_shutdown_write("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* The socket builtins. */
cx_node_t *
lower_call_sockets(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is_builtin_eu(n, "listen")) {
        return lower_call_listen(cg, mod, n);
    }
    if (call_is_builtin_eu(n, "listen_shared")) {
        return lower_call_listen_shared(cg, mod, n);
    }
    if (call_is_builtin_eu(n, "subprocess_socket")) {
        return lower_call_subprocess_socket(cg, mod, n);
    }
    if (call_is_unshadowed(n, "sock_port", 9)) {
        return lower_call_sock_port(cg, mod, n);
    }
    if (call_is_unshadowed(n, "sock_peer", 9)) {
        return lower_call_sock_peer(cg, mod, n);
    }
    if (call_is_unshadowed(n, "sock_shutdown_write", 19)) {
        return lower_call_sock_shutdown_write(cg, mod, n);
    }
    return NULL;
}

/* Channel ops: Chan() mints a pool-owned channel; send enqueues the
 * scalar as a raw 64-bit slot (never blocks, no boxing). recv is a
 * while-loop park (see the run_fn). */
static cx_node_t *
lower_call_chan_new(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    if (n->items.count == 1) {
        /* Chan(N) / Chan(cap=N): mint bounded — the checker pinned a
         * literal N to a positive int <= INT32_MAX; the kwarg spelling
         * carries it on the VALUE node. It is re-rendered
         * through cx_int64_literal like every other int literal,
         * never spliced as the velo lexeme: `0b11` /
         * `0o7` are not C11, and `010` is decimal 10 in velo but
         * octal 8 in C. */
        const velo_ast_node_t *a = n->items.items[0];
        if (a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        if (a->kind != VELO_AST_INT) {
            if (n->rx_hold) {
                cx_push(cg, seq, cx_text(cg, "velo_cgchan_rx_owner("));
            }
            cx_push(cg, seq,
                    cx_text(cg, "velo_cgchan_new_computed(velo__chans, "));
            cx_push(cg, seq, lower_native_expr(cg, mod, a));
            cx_push(cg, seq,
                    cx_text(cg, n->rx_hold ? ", velo__err))" : ", velo__err)"));
            return seq;
        }
        int64_t cap = 0;
        if (!velo_lang_parse_int_literal(a->text, a->text_len, &cap)) {
            cg_fail(cg, a, VELO_CG_UNSUPPORTED, "bad channel capacity literal");
            return cx_text(cg, "");
        }
        if (n->rx_hold) {
            cx_push(cg, seq, cx_text(cg, "velo_cgchan_rx_owner("));
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgchan_new_cap(velo__chans, "));
        cx_push(cg, seq, cx_int64_literal(cg, cap));
        cx_push(cg, seq, cx_text(cg, n->rx_hold ? "))" : ")"));
        return seq;
    }
    return cx_text(cg, n->rx_hold ? "velo_cgchan_rx_owner("
                                    "velo_chan_new(velo__chans))"
                                  : "velo_chan_new(velo__chans)");
}

static cx_node_t *
lower_call_chan_send(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* A close-CONTAINING program sends through the checked form
     * (fault, VM-exact code, instead of enqueueing on a closed
     * channel — single evaluation of the channel). A close-free one
     * keeps the bare send and its byte-identical emission: no close
     * means never closed.
     *
     * SEQUENCED: the channel and the value must not lower
     * as two independent C call arguments against the VM's fixed
     * left-to-right source order (compiler.c's dedicated `send` arm:
     * `compile_expr(channel); compile_expr(value)`). The value's
     * item is the ENCODED int64 slot (lower_chan_encode's own
     * return), matching the slot-packed CT_INT/no-sdecl/no-ltype
     * shape the list/set/dict literal elements already use.
     *
     * NOT migrated onto cg_seq_call_default: same
     * reason as d.get above -- the ORDER is that function's rule,
     * only the value's FORM (lower_chan_encode, not a plain
     * lower_native_expr) is bespoke. */
    const velo_ast_node_t *v = n->items.items[1];
    bool counted = chan_payload_is_counted(ctype_of(v));
    cg_seq_item_t sendops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        counted ? cg_seq_plain(cg, mod, v)
                : (cg_seq_item_t){v, lower_chan_encode(cg, mod, ctype_of(v), v),
                                  CT_INT, NULL, NULL},
    };
    cx_node_t *sendpre = NULL;
    if (!cg_seq_group(cg, n, sendops, 2, &sendpre)) {
        return cx_text(cg, "");
    }
    /* A FALLIBLE program sends LATCH-FIRST: either
     * operand may have faulted by the time the call runs, and the
     * value would then be the fault edge's zero — published to a live
     * receiver the VM never reaches. */
    bool latched = cg->native_has_chan_close || cg->native_has_fallible;
    if (counted) {
        cx_push(cg, seq, cx_text(cg, "velo_cgchan_send_chan("));
        cx_push(cg, seq, sendops[0].value);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, sendops[1].value);
        cx_push(cg, seq,
                cx_textf(cg, ", %s, %s, %s)",
                         cg->chan_send_reserved ? "true" : "false",
                         cg->native_has_chan_close ? "true" : "false",
                         latched ? "velo__err" : "NULL"));
        return cg_seq_finish(cg, sendpre, seq);
    }
    /* A RESERVED send (the bounded-send park took
     * the slot) consumes the reservation through the `_reserved`
     * twins (cgrt.h), which give it back on a closed/latched arm. */
    const char *fn_name;
    if (cg->chan_send_reserved) {
        fn_name = cg->native_has_chan_close
                      ? "velo_cgchan_send_checked_reserved("
                  : latched ? "velo_cgchan_send_latched_reserved("
                            : "velo_chan_send_reserved_raw(";
    } else {
        fn_name = cg->native_has_chan_close ? "velo_cgchan_send_checked("
                  : latched                 ? "velo_cgchan_send_latched("
                                            : "velo_chan_send_raw(";
    }
    cx_push(cg, seq, cx_text(cg, fn_name));
    cx_push(cg, seq, sendops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, sendops[1].value);
    if (latched) {
        cx_push(cg, seq, cx_text(cg, ", velo__err"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, sendpre, seq);
}

/* Chan(...) and a channel's send. */
cx_node_t *
lower_call_channels(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (chan_call_named(n, "Chan", 4)) {
        return lower_call_chan_new(cg, mod, n);
    }
    if (chan_call_named(n, "send", 4)) {
        return lower_call_chan_send(cg, mod, n);
    }
    return NULL;
}
