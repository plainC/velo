/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call.c
 * @brief The special call forms and check_call.
 *
 * Split out of typecheck.c (mechanical move, no logic changes): the special
 * call forms, and check_call itself, which routes a CALL node to one of
 * those, to the tensor / method / builtin arms (typecheck_call_tensor.c,
 * typecheck_call_method.c, typecheck_call_builtin.c) or to a task signature.
 * See typecheck.c's own top-of-file doc for the two-pass checker this file is
 * a satellite of.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/dtype.h"      /* the dtype table (T2 checker half) */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER, the flatten join */
#include "velo/lang/string.h"  /* velo_lang_parse_int_literal */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_mock.h" /* Mock[P]() */
#include "velo/lang/typecheck_shared.h"

/* Is @p attr a DOTTED MODULE MEMBER (`m.rep`) rather than an attribute of a
 * value?
 *
 * The tensor-view arm has to ask, because it types the ATTR's base as an
 * EXPRESSION to decide whether the receiver is an array — and a module name is
 * not an expression. Without this, `velo_ldr_util.rep[int, 5](1)` reported
 * "unknown name 'velo_ldr_util'" instead of the dotted-instantiation refusal
 * that arm below owns (MEASURED: test_lang_loader's
 * dotted_const_generic_instantiation case, 1303 for 1305). `sym_find == NULL`
 * is part of the test for the same reason it is part of that arm's: a LOCAL of
 * the module's name shadows it. */
static bool
attr_base_is_module(tc_t *tc, const velo_ast_node_t *attr)
{
    return tc_module_base(tc, attr->a) >= 0;
}

static type_t check_divmod(tc_t *tc, velo_ast_node_t *call);

/* The (host, port) form of listen/listen_shared (@p what): a str local
 * address ("" = every interface) and an int port, both positional. */
static void
check_listen_host_port(tc_t *tc, const velo_ast_node_t *node, const char *what)
{
    if (node->items.items[1]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[1],
                "%s() takes no keyword arguments; the host form is "
                "%s(host, port)",
                what, what);
        return;
    }
    type_t h = check_expr(tc, node->items.items[0]);
    type_t p = check_expr(tc, node->items.items[1]);
    if (tc->failed) {
        return;
    }
    if (h.kind != TY_ANY && h.kind != TY_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s(host, port) host must be a str, got %s", what, tn(h));
    } else if (p.kind != TY_ANY && p.kind != TY_INT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s(host, port) port must be an int, got %s", what, tn(p));
    }
}

/* Chan()/send()/close()/recv(), set_priority(), print(), File/Socket I/O
 * (read/readline/lines/write/connect/listen/accept/sock_recv/sock_send/
 * sock_read/sock_write), range(), and the set contains() special case
 * (split out of check_call so this chunk carries its own
 * frame). */

/* The rest of a timed `recv(ch, timeout=d)` once the channel @p ch (element
 * @p et) checked: the timeout (a duration, an `int | None` or None, the
 * socket family's rule), and the `T ! TimeoutError` result. A request
 * channel's or a channel of channels' timed recv is refused: neither the call
 * bookkeeping nor the received channel's hold has a timed form yet. */
static type_t
timed_recv_type(tc_t *tc, const velo_ast_node_t *node, type_t ch, type_t et)
{
    tc_check_timeout(tc, node->items.items[1], node->a);
    if (!tc->failed && ch.key != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a request channel's recv() takes no 'timeout' yet");
    }
    if (!tc->failed && et.kind == TY_CHAN) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a channel of channels' recv() takes no 'timeout' yet");
    }
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    return native_ret_eu_of(tc, node, et, "TimeoutError", "waited");
}

static type_t
check_call_special_forms(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *callee, bool shadowed,
                         bool *handled)
{
    *handled = false;
    if (!shadowed && name_eq(callee, "Chan")) {
        /* Chan() = unbounded (the standing default — changing it silently
         * would be a semantics break); Chan(cap=N) / Chan(N) = bounded at N
         * queued values, N an int: a literal is judged here, and any other
         * value when the channel is minted (FAULT_CHAN_CAPACITY). A full
         * bounded send PARKS until a recv
         * frees a slot. */
        if (node->items.count > 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "Chan() takes at most a capacity: Chan() or Chan(cap=N)");
            *handled = true;
            return chan_of(NULL);
        }
        if (node->items.count == 1) {
            const velo_ast_node_t *arg = node->items.items[0];
            if (arg->kind == VELO_AST_KWARG) {
                if (arg->text == NULL || arg->text_len != 3 ||
                    memcmp(arg->text, "cap", 3) != 0) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "Chan()'s only keyword is cap (Chan(cap=N))");
                    *handled = true;
                    return chan_of(NULL);
                }
                arg = arg->a;
            }
            /* A const folds to a literal in the check, so the literal test
             * follows it. Any other value is an int judged at the mint; a
             * signed literal is a literal still, never positive when negated.
             */
            type_t cap_ty = check_expr(tc, arg);
            bool computed = arg != NULL && arg->kind != VELO_AST_INT &&
                            !(arg->kind == VELO_AST_UNARY && arg->a != NULL &&
                              arg->a->kind == VELO_AST_INT);
            if (computed) {
                if (!tc->failed && cap_ty.kind != TY_INT) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "Chan's capacity must be an int, got %s",
                            tn(cap_ty));
                }
                *handled = true;
                return chan_of(NULL);
            }
            /* No sign (a unary minus wraps the literal in a node the INT
             * test rejects). Decoded by the one int-literal seam (a size
             * literal included) and CEILINGED at INT32_MAX: the VM opcode
             * arg is int32_t, and the emitted C takes it as a constant. */
            int64_t cap = 0;
            bool ok_cap =
                arg != NULL && arg->kind == VELO_AST_INT && arg->text != NULL &&
                velo_lang_parse_int_literal(arg->text, arg->text_len, &cap) &&
                cap <= 2147483647;
            if (!ok_cap || cap <= 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "Chan's capacity must be positive, and a literal "
                        "at most 2147483647");
            }
        }
        *handled = true;
        return chan_of(NULL);
    }
    /* send(ch, v): enqueue v (assignable to the element type) onto a channel.
     */
    if (!shadowed && name_eq(callee, "send")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "send() takes a channel and a value");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t ch = check_expr(tc, node->items.items[0]);
        /* The element type is the value's expected type (`send(ch, [])`). */
        type_t v = ch.kind == TY_CHAN && ch.elem != NULL && !chan_is_request(ch)
                       ? check_expr_expected(tc, node->items.items[1], *ch.elem)
                       : check_expr(tc, node->items.items[1]);
        if (ch.kind != TY_ANY && ch.kind != TY_CHAN) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "send() requires a channel, got %s", tn(ch));
        } else if (chan_is_request(ch)) {
            /* Every call on a request channel expects an answer, so a
             * one-way send has no reply slot to carry. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "send() on a request channel %s — a call that expects a "
                    "reply is ask(ch, v)",
                    tn(ch));
        } else if (ch.kind == TY_ANY) {
            /* An `any`-typed channel EXPRESSION (a TY_ANY inference residue).
             * There is no element type here, and a BY-REFERENCE element is
             * encoded off the CHANNEL's element type — an untyped channel has
             * none, so the compiler would fall back to the scalar packing and
             * put a bare pointer in the slot with no envelope and no copy. A
             * typed recv elsewhere on that same channel would then read that
             * pointer AS an envelope. So only a scalar (or None) may be sent
             * here; this stays as unconditional as the check it replaced, which
             * existed for exactly this reason. */
            if (v.kind != TY_NONE && v.kind != TY_INT && v.kind != TY_FLOAT &&
                v.kind != TY_BOOL && v.kind != TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "cannot send %s on a channel of unknown element type — "
                        "annotate the channel (Chan[%s])",
                        tn(v), tn(v));
            }
        } else {
            /* A channel is homogeneous and stored untagged (one raw 64-bit slot
             * per element), so its element type must be concrete — an
             * unannotated `Chan()` (element `any`) is a type error, like a bare
             * `list`. Annotate it: Chan[int], Chan[str], Chan[Point], … */
            type_t et = deref_or_any(ch.elem);
            if (et.kind == TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a channel needs a concrete element type — annotate it "
                        "(Chan[int], Chan[str], Chan[Point], …)");
            } else if (chan_elem_boundary_ok(tc, et, node)) {
                if (!assignable(v, et)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "cannot send %s on a channel of %s", tn(v), tn(et));
                } else {
                    /* Widen an int value sent on a Chan[float] to a float tag,
                     * so the value the VM packs matches the channel's static
                     * element kind (a scalar send/recv encodes the raw bits by
                     * that kind, not the runtime tag). */
                    mark_widen(node->items.items[1], v, et);
                }
            }
        }
        *handled = true;
        return scalar(TY_NONE);
    }
    /* ask(ch, v) / reply(ch, v) on a REQUEST channel `Chan[Req, Resp]`
     * (docs/http-resources-design.md §3.2): `ask` sends a Req
     * and PARKS until the receiver's `reply` answers with a Resp; `reply`
     * answers the one call the receiving task's last `recv` took. Both
     * values cross a task boundary, so both were admitted by
     * chan_elem_boundary_ok at the annotation; here they are only checked
     * against it (and widened, int -> float, exactly as send() does). */
    if (!shadowed && (name_eq(callee, "ask") || name_eq(callee, "reply"))) {
        bool is_ask = name_eq(callee, "ask");
        const char *what = is_ask ? "ask" : "reply";
        /* ask(ch, v, timeout=d): the reply or `TimeoutError`, as a timed
         * recv (the same timeout rule). */
        const bool timed = is_ask && node->items.count == 3;
        if (node->items.count != 2 && !timed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    is_ask ? "ask() takes a request channel and a value, plus "
                             "an optional 'timeout' keyword argument"
                           : "reply() takes a request channel and a value");
            *handled = true;
            return scalar(is_ask ? TY_ANY : TY_NONE);
        }
        if (timed) {
            const velo_ast_node_t *kw = node->items.items[2];
            if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                memcmp(kw->text, "timeout", 7) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                        "ask() only accepts the 'timeout' keyword argument");
                *handled = true;
                return scalar(TY_ANY);
            }
        }
        for (size_t i = 0; i < 2; i++) {
            if (node->items.items[i]->kind == VELO_AST_KWARG) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                        "%s() takes its channel and value positionally", what);
                *handled = true;
                return scalar(is_ask ? TY_ANY : TY_NONE);
            }
        }
        type_t ch = check_expr(tc, node->items.items[0]);
        const type_t *slot = !chan_is_request(ch) ? NULL
                             : is_ask             ? ch.elem
                                                  : ch.key;
        type_t v = slot != NULL
                       ? check_expr_expected(tc, node->items.items[1], *slot)
                       : check_expr(tc, node->items.items[1]);
        if (!chan_is_request(ch) || ch.elem == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() requires a request channel (Chan[Req, Resp]), got "
                    "%s",
                    what, tn(ch));
            *handled = true;
            return scalar(is_ask ? TY_ANY : TY_NONE);
        }
        type_t want = deref_or_any(is_ask ? ch.elem : ch.key);
        if (!assignable(v, want)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    is_ask ? "cannot ask %s on a request channel of %s"
                           : "cannot reply %s on a request channel answering "
                             "%s",
                    tn(v), tn(want));
        } else {
            mark_widen(node->items.items[1], v, want);
        }
        *handled = true;
        if (timed && !tc->failed) {
            tc_check_timeout(tc, node->items.items[2], callee);
            if (tc->failed) {
                return scalar(TY_ANY);
            }
            return native_ret_eu_of(tc, node, deref_or_any(ch.key),
                                    "TimeoutError", "waited");
        }
        return is_ask ? deref_or_any(ch.key) : scalar(TY_NONE);
    }
    /* close(ch) on a CHANNEL: drop the minting scope's endpoint — the
     * channel is then CLOSED (send faults; recv drains what is queued, then
     * faults on empty; a second close faults). A statement: returns None.
     * TYPE-DISPATCHED — `close` is ALSO the native-table File/Socket close
     * (VELO_NAT_ARG_CLOSE, reached by falling through for a non-chan arg;
     * claiming the NAME here broke close(Socket) in echo_server.velo on the
     * first cut). The peek's double check_expr is safe two ways: an error is
     * sticky, so a broken arg reports once and stops; and the recorders the
     * non-chan fall-through re-runs are idempotent-in-effect
     * (record_call_site appends but repoints identically; the inst recorders
     * dedupe) — measured harmless, incl. a generic arg. */
    if (!shadowed && name_eq(callee, "close") && node->items.count == 1) {
        type_t ch = check_expr(tc, node->items.items[0]);
        if (ch.kind == TY_CHAN) {
            *handled = true;
            return scalar(TY_NONE);
        }
    }
    /* recv(ch): pop (blocking) the oldest value; its type is the element type.
     * recv(ch, timeout=d): the same, giving up after d ms (0 polls); the
     * result is then `T ! TimeoutError`, an expected value, not a fault. */
    if (!shadowed && name_eq(callee, "recv")) {
        const bool timed = node->items.count == 2;
        if (node->items.count != 1 && !timed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "recv() takes a channel, plus an optional 'timeout' "
                    "keyword argument");
            *handled = true;
            return scalar(TY_ANY);
        }
        if (timed) {
            const velo_ast_node_t *kw = node->items.items[1];
            if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                memcmp(kw->text, "timeout", 7) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                        "recv() only accepts the 'timeout' keyword argument");
                *handled = true;
                return scalar(TY_ANY);
            }
        }
        type_t ch = check_expr(tc, node->items.items[0]);
        if (ch.kind != TY_ANY && ch.kind != TY_CHAN) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "recv() requires a channel, got %s", tn(ch));
            *handled = true;
            return scalar(TY_ANY);
        }
        if (ch.kind == TY_CHAN) {
            /* Mirror send(): a channel's element type must be concrete; an
             * unannotated channel is a type error rather than an `any`-typed
             * recv. */
            type_t et = deref_or_any(ch.elem);
            if (et.kind == TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a channel needs a concrete element type — annotate it "
                        "(Chan[int], Chan[str], Chan[Point], …)");
                *handled = true;
                return scalar(TY_ANY);
            }
            if (!chan_elem_boundary_ok(tc, et, node)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            if (timed) {
                return timed_recv_type(tc, node, ch, et);
            }
            return et;
        }
        *handled = true;
        return scalar(TY_ANY); /* an `any`-typed channel expression */
    }
    /* set_priority(band): the RUNNING task's scheduling band, taking effect at
     * its next yield or wake (a band is read when a task is queued). A special
     * form rather than a native, because it acts on the task rather than on
     * values — velo_lang_native_ctx_t carries pools and argument kinds, never a
     * task header. -> None.
     *
     * A task may only re-band ITSELF: setting another live task's band is a
     * cross-thread read-modify-write on the word its scheduler state shares,
     * which is why there is no `h.set_priority(...)` on a spawn handle. The
     * band a CHILD starts in is the spawn site's business (`priority <expr>`)
     * or the callee's `@priority`. */
    if (!shadowed && name_eq(callee, "set_priority")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "set_priority() takes exactly one argument: the band");
            *handled = true;
            return scalar(TY_NONE);
        }
        /* Where there is no task to re-band. A GENERATOR body and a DUNDER run
         * in a nested VM with no task identity of their own, and both lower
         * natively as plain C functions with no task header — so this is a
         * compile error on BOTH backends rather than a VM-only capability. */
        if (tc->in_generator) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "set_priority() cannot be called in a generator body: a "
                    "generator runs inside its consumer's task, and has no "
                    "band of its own");
            *handled = true;
            return scalar(TY_NONE);
        }
        if (tc->cur_dunder != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "set_priority() cannot be called in a '%.*s' dunder: it "
                    "runs as part of whatever task used the "
                    "value",
                    (int)tc->cur_dunder->text_len, tc->cur_dunder->text);
            *handled = true;
            return scalar(TY_NONE);
        }
        check_spawn_priority(tc, node->items.items[0]);
        *handled = true;
        return scalar(TY_NONE);
    }
    /* divmod(a, b) is the tuple (a // b, a % b): Python's floor division and
     * modulo together, a call of the prelude's `_divmod` (so each operand is
     * evaluated once, in order). */
    if (!shadowed && name_eq(callee, "divmod")) {
        *handled = true;
        return check_divmod(tc, (velo_ast_node_t *)node);
    }
    /* print(…, sep=s, end=e, file=f, flush=b): any number of positional
     * values plus the optional keywords `sep` and `end` (a str each), `file`
     * (a File) and `flush` (a bool), each at most once, after the
     * positionals. A special form (VELO_OP_PRINT), not a native, because
     * natives take positional arguments only. -> None. */
    if (!shadowed && name_eq(callee, "print")) {
        bool seen_kw = false;
        bool seen_file = false;
        bool seen_sep = false;
        bool seen_end = false;
        bool seen_flush = false;
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arg = node->items.items[i];
            if (arg->kind == VELO_AST_KWARG) {
                bool is_file =
                    arg->text_len == 4 && memcmp(arg->text, "file", 4) == 0;
                bool is_sep =
                    arg->text_len == 3 && memcmp(arg->text, "sep", 3) == 0;
                bool is_end =
                    arg->text_len == 3 && memcmp(arg->text, "end", 3) == 0;
                bool is_flush =
                    arg->text_len == 5 && memcmp(arg->text, "flush", 5) == 0;
                if (!is_file && !is_sep && !is_end && !is_flush) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print() only accepts the 'sep', 'end', 'file' "
                            "and 'flush' keyword arguments");
                    continue;
                }
                bool *seen = is_file  ? &seen_file
                             : is_sep ? &seen_sep
                             : is_end ? &seen_end
                                      : &seen_flush;
                if (*seen) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print() got the '%.*s' keyword twice",
                            (int)arg->text_len, arg->text);
                    continue;
                }
                *seen = true;
                seen_kw = true;
                type_t ft = check_expr(tc, arg->a);
                if (is_file && ft.kind != TY_ANY && ft.kind != TY_FILE) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print(file=) requires a File, got %s", tn(ft));
                } else if (is_flush && ft.kind != TY_ANY &&
                           ft.kind != TY_BOOL) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print(flush=) requires a bool, got %s", tn(ft));
                } else if ((is_sep || is_end) && ft.kind != TY_ANY &&
                           ft.kind != TY_STRING) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print(%.*s=) requires a str, got %s",
                            (int)arg->text_len, arg->text, tn(ft));
                }
            } else if (seen_kw) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                        "print() argument after a keyword argument");
            } else {
                type_t at = check_expr(tc, arg); /* any value is printable... */
                enum_mark_rendered(at);
                if (at.kind == TY_ENUM && at.sdecl != NULL && !tc->quiet &&
                    velo_lang_enum_str_form(at.sdecl) != VELO_ENUM_STR_NONE) {
                    /* ...an enum prints its text (`Color.GREEN`, or the
                     * form @derive[name] / @derive[str] / a hand-written
                     * `__str__` declares), exactly as an f-string hole does:
                     * the argument becomes `str(arg)`. */
                    velo_ast_node_t *wrapped = wrap_in_str_call(tc, arg);
                    if (wrapped == NULL) {
                        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, arg,
                                "out of memory");
                        continue;
                    }
                    ((velo_ast_node_t *)node)->items.items[i] = wrapped;
                    (void)check_expr(tc, wrapped);
                    continue;
                }
                if (type_renders_errunion(at)) {
                    /* str() refuses the same type (type_is_strable): a
                     * fallible value is its result OR its error, and has no
                     * one text; so does a container holding one. */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "print() cannot take %s; handle the error first "
                            "(`x!` in a fallible task, or a match on it)",
                            tn(at));
                    continue;
                }
                if (tc_kind_is_shared(at.kind) || at.kind == TY_SERVED_DICT) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "printing %s is not supported yet; print what "
                            "it holds, e.g. `print(d[k])`",
                            tn(at));
                }
                if (type_renders_handle(at)) {
                    /* ...except an opaque `@extern` handle: a bare foreign
                     * pointer with no string form (the native renderer would
                     * spell the wrong C type) -- bare, or as the element of
                     * a container (the render walker read a
                     * list's two-slot handle cell as a struct pointer and
                     * segfaulted). Refused at any container depth, the one
                     * rule `type_renders_handle` states. */
                    tc_fail(
                        tc, VELO_ERROR_LANG_TYPE, arg,
                        "cannot print an opaque '@extern' handle (it has no "
                        "string form)");
                }
                if (at.kind != TY_ARRAY && type_holds_array(at)) {
                    /* a container holding one: the same rule as a bare Array
                     * (type_holds_array) */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "cannot print %s: it holds an Array; print the "
                            "elements one at a time",
                            tn(at));
                }
                if (at.kind == TY_ARRAY) {
                    /* ...and except an Array. A render would
                     * have to agree ELEMENT FOR ELEMENT across two independent
                     * float formatters, over a block that may hold 2^28 of
                     * them — a cross-backend output diff no test would enjoy
                     * failing. Refused in the CHECKER rather than left to the
                     * native render gate, because the alternative is not a
                     * decline of `print` but a decline of the whole PROGRAM:
                     * a boxed fallback for one statement boxes everything. */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                            "cannot print %s %s directly — print its elements "
                            "(`for i in range(len(a)): print(a[i])`)",
                            at.ndim > 1 ? "a" : "an", tn(at));
                }
            }
        }
        *handled = true;
        return scalar(TY_NONE);
    }
    /* File input: read(f)/readline(f) -> str, lines(f) -> List[str]. The
     * argument must be a File; these are cooperative reads (IO_READ opcode). */
    if (!shadowed && (name_eq(callee, "read") || name_eq(callee, "readline") ||
                      name_eq(callee, "lines"))) {
        bool is_lines = name_eq(callee, "lines");
        type_t ret = is_lines ? list_of(elem_ptr(tc, scalar(TY_STRING)))
                              : scalar(TY_STRING);
        if (name_eq(callee, "read") && node->items.count == 2) {
            /* read(f, n): a bounded chunk, at most n bytes, "" at EOF. */
            type_t f = check_expr(tc, node->items.items[0]);
            if (f.kind != TY_ANY && f.kind != TY_FILE) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "read() requires a File, got %s", tn(f));
            }
            type_t cnt = check_expr(tc, node->items.items[1]);
            if (cnt.kind != TY_ANY && cnt.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "read() size must be an int, got %s", tn(cnt));
            }
            *handled = true;
            return ret;
        }
        if (node->items.count != 1) {
            if (name_eq(callee, "read")) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "read() takes a File and an optional size");
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%.*s() takes a single File", (int)callee->text_len,
                        callee->text);
            }
            *handled = true;
            return ret;
        }
        type_t f = check_expr(tc, node->items.items[0]);
        if (f.kind != TY_ANY && f.kind != TY_FILE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() requires a File, got %s", (int)callee->text_len,
                    callee->text, tn(f));
        }
        *handled = true;
        return ret;
    }
    /* File output: write(f, s) writes a str or bytes to a write-mode File
     * verbatim, returning the byte count (the raw counterpart to read()). */
    if (!shadowed && name_eq(callee, "write")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "write() takes a File and a str or bytes");
            *handled = true;
            return scalar(TY_INT);
        }
        type_t f = check_expr(tc, node->items.items[0]);
        if (f.kind != TY_ANY && f.kind != TY_FILE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "write() requires a File, got %s", tn(f));
        }
        type_t s = check_expr(tc, node->items.items[1]);
        if (s.kind != TY_ANY && s.kind != TY_STRING && s.kind != TY_BYTES) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "write() requires a str or bytes, got %s", tn(s));
        }
        *handled = true;
        return scalar(TY_INT);
    }
    /* connect(path) / connect(host, port), AF_UNIX by a str path and TCP by a
     * host and a port, each with an OPTIONAL `timeout=<duration>` bounding the
     * whole call, the name lookup included -> Socket ! IoError, parking. A
     * deadline passing is the EXPECTED half
     * (VELO_ERROR_SOCKET_CONNECT_TIMEOUT).
     */
    if (!shadowed && name_eq(callee, "connect")) {
        size_t n = node->items.count;
        const velo_ast_node_t *kw = n > 1 ? node->items.items[n - 1] : NULL;
        bool timed = kw != NULL && kw->kind == VELO_AST_KWARG;
        size_t positional = timed ? n - 1 : n;
        if (positional != 1 && positional != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "connect() takes 1 or 2 arguments, plus an optional "
                    "timeout=<duration>");
        } else {
            type_t a = check_expr(tc, node->items.items[0]);
            if (positional == 2) {
                type_t p = check_expr(tc, node->items.items[1]);
                if (a.kind != TY_ANY && a.kind != TY_STRING) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "connect(host, port) host must be a str, got %s",
                            tn(a));
                }
                if (!is_int_like(p.kind) && p.kind != TY_ANY) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "connect(host, port) port must be an int, got %s",
                            tn(p));
                }
            } else if (a.kind != TY_ANY && a.kind != TY_STRING) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "connect() takes a path (str)");
            }
            if (timed &&
                (kw->text_len != 7 || memcmp(kw->text, "timeout", 7) != 0)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                        "connect() only accepts the 'timeout' keyword "
                        "argument");
            } else if (timed) {
                tc_check_timeout(tc, kw, callee);
            }
        }
        /* Fallible (the open template): an absent peer is the EXPECTED error;
         * a bad arg type stays a checker error above and pool exhaustion a
         * fault. */
        *handled = true;
        return native_ret_eu(tc, node, TY_SOCKET, "IoError", "path");
    }
    /* listen(path) / listen(port) / listen(host, port) are overloaded
     * (AF_UNIX by a str path, TCP by a port int, optionally bound to one
     * local address) -> Socket. */
    if (!shadowed && name_eq(callee, "listen")) {
        if (node->items.count == 1) {
            type_t x = check_expr(tc, node->items.items[0]);
            if (x.kind != TY_ANY && x.kind != TY_STRING &&
                !is_int_like(x.kind)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "listen() takes a path (str) or port (int)");
            }
        } else if (node->items.count == 2) {
            check_listen_host_port(tc, node, "listen");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "listen() takes 1 or 2 arguments");
        }
        /* Fallible (the open template): an unusable bind
         * address is the EXPECTED error; a bad arg type stays a checker
         * error above and pool exhaustion a fault. */
        *handled = true;
        return native_ret_eu(tc, node, TY_SOCKET, "IoError", "path");
    }
    /* listen_shared(port) / listen_shared(host, port) -> Socket: TCP only,
     * so no path overload. */
    if (!shadowed && name_eq(callee, "listen_shared")) {
        if (node->items.count == 2) {
            check_listen_host_port(tc, node, "listen_shared");
        } else if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "listen_shared() takes 1 or 2 arguments");
        } else {
            type_t x = check_expr(tc, node->items.items[0]);
            if (x.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "listen_shared() takes a port (int)");
            }
        }
        *handled = true;
        return native_ret_eu(tc, node, TY_SOCKET, "IoError", "path");
    }
    /* subprocess_socket(id, slot) -> Socket: `subprocess` takes a descriptor
     * of a started child out of the spawn table. */
    if (!shadowed && name_eq(callee, "subprocess_socket")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "subprocess_socket() takes 2 arguments");
        } else {
            type_t id = check_expr(tc, node->items.items[0]);
            type_t slot = check_expr(tc, node->items.items[1]);
            if (id.kind != TY_INT || slot.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "subprocess_socket() takes two ints");
            }
        }
        *handled = true;
        return native_ret_eu(tc, node, TY_SOCKET, "IoError", "path");
    }
    /* Sockets: accept(s) -> Socket ! IoError, sock_recv(s) -> str,
     * sock_send(s, msg) -> None. The first argument must be a Socket.
     *
     * sock_send(s, msg, timeout=<duration>): sock_send parks on writability
     * like sock_write, under VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS when the
     * keyword is absent (`timeout=None` is none, 0 polls); it stays infallible,
     * so expiry faults like any other send failure.
     *
     * accept(s[, timeout=<duration>]) returns `Socket ! IoError`, with or
     * without the keyword (an absent one waits with no deadline): running out
     * of descriptors or buffers is the IoError VELO_ERROR_SOCKET_ACCEPT, and
     * with the keyword a passed deadline is VELO_ERROR_SOCKET_ACCEPT_TIMEOUT.
     * sock_recv never takes the keyword and its failures still fault. */
    if (!shadowed &&
        (name_eq(callee, "accept") || name_eq(callee, "sock_recv") ||
         name_eq(callee, "sock_send"))) {
        bool is_accept = name_eq(callee, "accept");
        bool is_send = name_eq(callee, "sock_send");
        bool has_timeout = is_accept && node->items.count == 2;
        bool send_timeout = is_send && node->items.count == 3;
        type_t ret = is_accept ? scalar(TY_SOCKET)
                     : is_send ? scalar(TY_NONE)
                               : scalar(TY_STRING);
        size_t want = is_send ? 2u : 1u;
        size_t nmax = is_accept || is_send ? want + 1u : want;
        if (node->items.count < want || node->items.count > nmax) {
            if (is_accept) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "accept() takes 1 argument, plus an optional "
                        "'timeout' keyword argument");
            } else if (is_send) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "sock_send() takes 2 arguments, plus an optional "
                        "'timeout' keyword argument");
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%.*s() takes %d argument(s)", (int)callee->text_len,
                        callee->text, (int)want);
            }
            *handled = true;
            return is_accept
                       ? native_ret_eu(tc, node, TY_SOCKET, "IoError", "path")
                       : ret;
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_SOCKET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() requires a Socket, got %s", (int)callee->text_len,
                    callee->text, tn(s));
        }
        if (is_send) {
            type_t m = check_expr(tc, node->items.items[1]);
            if (m.kind != TY_ANY && m.kind != TY_STRING) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "sock_send() message must be a str, got %s", tn(m));
            }
        }
        if (has_timeout || send_timeout) {
            const velo_ast_node_t *kw = node->items.items[is_send ? 2 : 1];
            if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                memcmp(kw->text, "timeout", 7) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                        "%.*s() only accepts the 'timeout' keyword "
                        "argument",
                        (int)callee->text_len, callee->text);
            } else {
                tc_check_timeout(tc, kw, callee);
            }
        }
        *handled = true;
        return is_accept ? native_ret_eu(tc, node, TY_SOCKET, "IoError", "path")
                         : ret;
    }
    /* sock_port(s) -> int: the local TCP port of a Socket --
     * the read-back for an ephemeral `listen(0)`. Infallible (a closed
     * Socket faults, like sock_write's own closed-Socket posture). */
    if (!shadowed && name_eq(callee, "sock_port")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_port() takes 1 argument");
            *handled = true;
            return scalar(TY_INT);
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_SOCKET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_port() requires a Socket, got %s", tn(s));
        }
        *handled = true;
        return scalar(TY_INT);
    }
    /* sock_peer(s) -> str: the connected peer's numeric IP address text, ""
     * for no IP peer. Infallible (a closed Socket faults, like sock_port). */
    if (!shadowed && name_eq(callee, "sock_peer")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_peer() takes 1 argument");
            *handled = true;
            return scalar(TY_STRING);
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_SOCKET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_peer() requires a Socket, got %s", tn(s));
        }
        *handled = true;
        return scalar(TY_STRING);
    }
    /* sock_shutdown_write(s) -> int: shuts down the WRITE side
     * of a connected TCP socket -- the error-then-close fix's first half
     * (drain + close are ordinary sock_read + close). Infallible, like
     * sock_port above. */
    if (!shadowed && name_eq(callee, "sock_shutdown_write")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_shutdown_write() takes 1 argument");
            *handled = true;
            return scalar(TY_INT);
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_SOCKET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sock_shutdown_write() requires a Socket, got %s", tn(s));
        }
        *handled = true;
        return scalar(TY_INT);
    }
    /* Raw-stream socket I/O: sock_read(s, max) -> str !
     * IoError parks on the fd exactly like accept/sock_recv above (VM: a
     * dedicated opcode; C backend: an emitted poll-then-park state machine),
     * but a real read failure is the EXPECTED half of the union, not a
     * fault -- unlike accept/sock_recv/sock_send, whose failures still fault
     * (docs/lang/error-model.md). sock_write(s, data) -> int ! IoError
     * parks on writability, under VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS
     * when no timeout is given (0 = none). A bad `max` (<= 0) is a
     * FAULT, the same "bad argument" posture sock_send's oversized-message
     * check uses.
     *
     * sock_read(s, max, timeout=<duration>) (naming.md R52) and
     * sock_write(s, data, timeout=<duration>) (the write twin):
     * an OPTIONAL third `timeout=` keyword argument on EITHER call, checked
     * the same way sleep/Domain/select's own duration arguments are
     * (`d.kind != TY_INT`) -- a duration LITERAL folds to a plain int (whole
     * ms) at parse time, so a bare int expression is accepted too, exactly
     * as those three sites accept one. WITH the keyword, sock_write now
     * parks too (a client that stops reading fills the kernel send buffer,
     * and a plain blocking write(2) would otherwise block the whole OS
     * thread, not just this task) -- the C backend and the VM each gain a
     * dedicated opcode for the 3-argument form only; the 2-argument form is
     * unaffected. On expiry each returns the SAME `IoError` shape a peer/fd
     * failure does, carrying VELO_ERROR_SOCKET_READ_TIMEOUT /
     * VELO_ERROR_SOCKET_WRITE_TIMEOUT instead of VELO_ERROR_SOCKET_READ /
     * _WRITE -- a slow/stalled peer is an ordinary event a server handles,
     * not a fault.
     *
     * sock_read_bytes / sock_write_bytes: the
     * byte-typed twins, the SAME arm parameterised on the name -- a read
     * cannot be overloaded on its RESULT type, so a `bytes` result is a new
     * name, and the write twin follows for symmetry (a reader of
     * `sock_write_bytes(s, x)` can tell x's type from the call). Everything
     * else is identical: the same optional `timeout=`, the same `IoError`
     * family and codes, the same opcodes/wrappers/park kinds on both
     * backends (the minted object IS the str one); only the
     * recorded RESULT type (read) or the required DATA type (write) is
     * `bytes` instead of `str`. `str` and `bytes` never convert implicitly
     * (design §3), so `sock_write(s, b)` and `sock_write_bytes(s, "x")` are
     * both refused, each naming the type the call it was spelled as
     * requires. */
    if (!shadowed &&
        (name_eq(callee, "sock_read") || name_eq(callee, "sock_write") ||
         name_eq(callee, "sock_read_bytes") ||
         name_eq(callee, "sock_write_bytes"))) {
        bool is_write = name_eq(callee, "sock_write") ||
                        name_eq(callee, "sock_write_bytes");
        bool is_bytes = name_eq(callee, "sock_read_bytes") ||
                        name_eq(callee, "sock_write_bytes");
        ty_kind_t data_kind = is_bytes ? TY_BYTES : TY_STRING;
        if (node->items.count < 2 || node->items.count > 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes 2 arguments, plus an optional 'timeout' "
                    "keyword argument",
                    (int)callee->text_len, callee->text);
            *handled = true;
            return native_ret_eu(tc, node, is_write ? TY_INT : data_kind,
                                 "IoError", "path");
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_SOCKET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() requires a Socket, got %s", (int)callee->text_len,
                    callee->text, tn(s));
        }
        type_t second = check_expr(tc, node->items.items[1]);
        if (is_write) {
            if (second.kind != TY_ANY && second.kind != data_kind) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%.*s() requires %s, got %s", (int)callee->text_len,
                        callee->text, tc_a(tn(scalar(data_kind))), tn(second));
            }
        } else if (!is_int_like(second.kind) && second.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() max must be an int, got %s", (int)callee->text_len,
                    callee->text, tn(second));
        }
        if (node->items.count == 3) {
            const velo_ast_node_t *kw = node->items.items[2];
            if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
                memcmp(kw->text, "timeout", 7) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                        "%.*s() only accepts the 'timeout' keyword argument",
                        (int)callee->text_len, callee->text);
            } else {
                tc_check_timeout(tc, kw, callee);
            }
        }
        *handled = true;
        return native_ret_eu(tc, node, is_write ? TY_INT : data_kind, "IoError",
                             "path");
    }
    /* `read_tls(c, max, timeout=<duration>)` / `write_tls(c, data,
     * timeout=<duration>)` -- UNLIKE sock_read/sock_write
     * just above, read_tls/write_tls are ORDINARY DECLARED `@native` tasks
     * (tls.velo), not ambient compiler builtins with no declaration of their
     * own: the untimed 2-argument form already type-checks through the
     * generic declared-call path (check_task_sig_call) with no help from
     * this function, and this arm leaves it alone. `timeout` cannot be a
     * REAL parameter name (it is a hard-reserved token),
     * so a 3rd `timeout=<duration>` argument needs the identical bespoke-
     * keyword treatment sock_read/sock_write get above -- intercepted HERE,
     * before the generic path ever sees a keyword argument its declaration
     * has no parameter for.
     *
     * GENUINE, not `shadowed`: that flag means something different for this
     * pair than it does for an ambient-only builtin like sock_read. EVERY
     * `read_tls`/`write_tls` bare name resolves to SOME declaration -- the
     * real stdlib one when imported, a user's own shadow otherwise -- so
     * `shadowed` is true in both cases and cannot tell them apart. Resolved
     * via sig_lookup (the same in-scope name resolution record_resolved_decl
     * elsewhere relies on) and the native registry's park kind -- the
     * checker's own twin of codegen's tls_park_kind_of, since typecheck runs
     * before any cg_t exists for that function to use. A call that is NOT
     * this exact shape (not the kind's base operand count plus one, or
     * genuinely a user's shadow) falls straight through to the ordinary
     * path below: an untimed call is unaffected either way, and a shadow's
     * own call gets that declaration's own (correct) arity error rather
     * than this one.
     *
     * `read_tls_bytes`/`write_tls_bytes` are two
     * more declared rows in tls.velo bound to the SAME two registry park
     * kinds (`name="read_tls"`/`name="write_tls"`), so they take this arm by
     * park kind exactly as their str twins do; the park kind, not the name, is
     * what makes a call genuine, and the declaration's own signature
     * (`bytes ! TlsError` / `data: bytes`) supplies the types.
     *
     * `handshake_tls(c, timeout=<duration>)` takes the same arm
     * with its own one-operand base, hence the 2-item test as well. */
    if (callee->kind == VELO_AST_IDENT &&
        (node->items.count == 2 || node->items.count == 3)) {
        type_t tr = check_tls_timed_call(
            tc, node, callee, sig_lookup(tc, callee->text, callee->text_len),
            handled);
        if (*handled) {
            return tr;
        }
    }
    /* `read_into(f, pos, a)` imported from fs, by the row it resolves to. */
    if (callee->kind == VELO_AST_IDENT) {
        type_t tr = check_fs_read_into(
            tc, node, callee, sig_lookup(tc, callee->text, callee->text_len),
            handled);
        if (*handled) {
            return tr;
        }
    }
    /* range(stop) / range(start, stop) / range(start, stop, step): a lazy
     * integer sequence. 1..3 int arguments. */
    if (!shadowed && name_eq(callee, "range")) {
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_RANGE);
        if (node->items.count < 1 || node->items.count > 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "range() takes 1 to 3 integer arguments");
            *handled = true;
            return scalar(TY_RANGE);
        }
        for (size_t i = 0; i < node->items.count; i++) {
            type_t a = check_expr(tc, node->items.items[i]);
            if (!is_int_like(a.kind) && a.kind != TY_ANY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "range() arguments must be integers, got %s", tn(a));
            }
        }
        *handled = true;
        return scalar(TY_RANGE);
    }
    /* contains(s, x): set membership (a bool). A string substring test is the
     * native form, handled below when the first arg is a string. */
    if (!shadowed && name_eq(callee, "contains") && node->items.count == 2 &&
        check_expr(tc, node->items.items[0]).kind == TY_SET) {
        /* set membership (a bool). The string-substring form falls through to
         * the native below; arg0's type was already checked in the guard, so
         * only arg1 needs it here. */
        (void)check_expr(tc, node->items.items[1]);
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_CONTAINS);
        *handled = true;
        return scalar(TY_BOOL);
    }
    return scalar(TY_ANY);
}

static type_t check_call_core(tc_t *tc, const velo_ast_node_t *node);

/* Python's camelCase @p name (`getLogger`) as velo's snake_case
 * (`get_logger`) into @p out; false when @p name has no inner capital or does
 * not fit. */
static bool
camel_to_snake(const char *name, uint32_t len, char *out, size_t cap)
{
    size_t n = 0;
    bool camel = false;
    for (uint32_t i = 0; i < len; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z' && i > 0) {
            if (n + 1 >= cap) {
                return false;
            }
            out[n++] = '_';
            camel = true;
        }
        if (n + 1 >= cap) {
            return false;
        }
        static const char k_lower[] = "abcdefghijklmnopqrstuvwxyz";
        if (c >= 'A' && c <= 'Z') {
            out[n++] = k_lower[c - 'A'];
        } else {
            out[n++] = c;
        }
    }
    out[n] = '\0';
    return camel;
}

bool
tc_logging_percent_args(const tc_t *tc, const velo_ast_node_t *call,
                        const velo_ast_node_t *callee)
{
    if (callee == NULL || call->items.count < 2) {
        return false;
    }
    const char *path = module_path(tc, callee->mod_id);
    if (path == NULL || strcmp(path, "<logging>") != 0) {
        return false;
    }
    const velo_ast_node_t *first = call->items.items[0];
    return first->kind == VELO_AST_STRING &&
           memchr(first->text, '%', first->text_len) != NULL &&
           call->items.items[1]->kind != VELO_AST_KWARG;
}

/* Every CALL is checked here, so every call is a CANCEL position:
 * flow_park records it, with the state after its arguments, and the
 * cancel plan says later whether the call parks (waits.h) at all. */
type_t
check_call(tc_t *tc, const velo_ast_node_t *node)
{
    tc_mock_rewrite_call(tc, node);
    const size_t armed_mark = tc->narmed;
    type_t t = check_call_core(tc, node);
    tc->narmed = armed_mark; /* what this call armed dies with it */
    flow_park(tc, node);
    return t;
}

/* `f(*t)`: each `*t` argument (a VELO_AST_UNARY with op STAR) is replaced by
 * the positions of the tuple `t`, as positional arguments, so the binder and
 * both backends see an ordinary call. `t` must be a tuple (its arity is its
 * type) of at most 16 positions, and pure, since each position is read once
 * from a copy of it. A spread follows the positional arguments and precedes
 * any keyword. False after reporting. */
static bool
expand_call_spreads(tc_t *tc, velo_ast_node_t *call)
{
    size_t count = call->items.count;
    size_t total = 0;
    bool any = false;
    bool seen_kw = false;
    uint32_t *lens = (uint32_t *)calloc(count > 0 ? count : 1, sizeof(*lens));
    if (lens == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return false;
    }
    /* Pass 1: judge every spread before anything is rewritten. */
    for (size_t i = 0; i < count; i++) {
        velo_ast_node_t *a = call->items.items[i];
        seen_kw = seen_kw || a->kind == VELO_AST_KWARG;
        if (a->kind != VELO_AST_UNARY || a->op != VELO_TOK_STAR) {
            total++;
            continue;
        }
        any = true;
        type_t t = check_expr(tc, a->a);
        const char *why = NULL;
        if (seen_kw) {
            why = "a `*` spread must come before the keyword arguments";
        } else if (t.kind != TY_TUPLE || t.nelems == 0 || t.nelems > 16) {
            why = "`*` at a call spreads a tuple (its length is its type, "
                  "up to 16 positions)";
        } else if (!tc_tuple_operand_pure(a->a)) {
            why = "`*` at a call needs a name, field, constant-index read or "
                  "tuple literal: bind the value to a name first";
        }
        if (why != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a, "%s", why);
            free(lens);
            return false;
        }
        lens[i] = t.nelems;
        total += t.nelems;
    }
    if (!any) {
        free(lens);
        return true;
    }
    /* Pass 2: build the new list beside the old one; swap only on success. */
    velo_ast_node_t **out =
        (velo_ast_node_t **)calloc(total, sizeof(velo_ast_node_t *));
    bool ok = out != NULL;
    size_t n = 0;
    for (size_t i = 0; ok && i < count; i++) {
        velo_ast_node_t *a = call->items.items[i];
        if (lens[i] == 0) {
            out[n++] = a;
            continue;
        }
        for (uint32_t k = 0; ok && k < lens[i]; k++) {
            out[n] = tc_tuple_pos(a->a, k);
            ok = out[n] != NULL;
            n += ok ? 1 : 0;
        }
    }
    if (!ok) {
        /* Drop the copies made so far; the call is untouched. */
        for (size_t j = 0; out != NULL && j < n; j++) {
            bool original = false;
            for (size_t i = 0; i < count; i++) {
                original = original || out[j] == call->items.items[i];
            }
            if (!original) {
                velo_ast_free(out[j]);
            }
        }
        free((void *)out);
        free(lens);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (lens[i] != 0) {
            velo_ast_free(call->items.items[i]);
        }
    }
    free((void *)call->items.items);
    call->items.items = out;
    call->items.count = n;
    call->items.cap = total;
    free(lens);
    return true;
}

static type_t
check_divmod(tc_t *tc, velo_ast_node_t *call)
{
    if (call->items.count != 2 ||
        call->items.items[0]->kind == VELO_AST_KWARG ||
        call->items.items[1]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "divmod() takes two positional arguments");
        return scalar(TY_ANY);
    }
    /* Typed once, here: the helper's call reads each argument armed (a
     * conversion wrapped around one below reads it as its own argument). */
    type_t ta = tc_check_arg_once(tc, call->items.items[0]);
    type_t tb = tc_check_arg_once(tc, call->items.items[1]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (!is_number(ta) || !is_number(tb)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "divmod() takes two numbers, got %s and %s", tn(ta), tn(tb));
        return scalar(TY_ANY);
    }
    /* One generic helper over two operands of one type: a bool reads as an
     * int, and an int beside a float becomes a float. */
    for (size_t i = 0; i < 2; i++) {
        type_t *t = i == 0 ? &ta : &tb;
        if (t->kind == TY_BOOL) {
            velo_ast_node_t *arg = call->items.items[i];
            call->items.items[i] = NULL; /* a failed derive frees @c arg */
            velo_ast_node_t *conv = derive_builtin_call(arg, "int", 3, arg);
            if (conv == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
                return scalar(TY_ANY);
            }
            call->items.items[i] = conv;
            *t = scalar(TY_INT);
        }
    }
    if (ta.kind != tb.kind) {
        size_t k = ta.kind == TY_INT ? 0 : 1;
        velo_ast_node_t *arg = call->items.items[k];
        call->items.items[k] = NULL; /* a failed derive frees @c arg */
        velo_ast_node_t *conv = derive_builtin_call(arg, "float", 5, arg);
        if (conv == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return scalar(TY_ANY);
        }
        call->items.items[k] = conv;
    }
    return call_prelude_helper(tc, call, VELO_PRELUDE_HELPER(divmod),
                               "_divmod");
}

void
tc_genexp_admit(velo_ast_node_t *comp)
{
    comp->flag = false;
}

bool
tc_builtin_is_pure(const velo_ast_node_t *callee)
{
    static const char *const pure[] = {
        "len",          "str",        "format",
        "int",          "float",      "bool",
        "abs",          "min",        "max",
        "round",        "sum",        "ord",
        "chr",          "char",       "hash",
        "repr",         "hex",        "oct",
        "bin",          "range",      "divmod",
        "sorted",       "set",        "zip",
        "enumerate",    "reversed",   "any",
        "all",          "contains",   "get",
        "keys",         "values",     "items",
        "copy",         "deepcopy",   "count",
        "index",        "join",       "split",
        "chars",        "encode",     "decode",
        "rsplit",       "splitlines", "partition",
        "rpartition",   "popcount",   "clz",
        "ctz",          "ffs",        "parity",
        "bit_reverse",  "bswap32",    "bswap64",
        "rotl",         "rotr",       "issubset",
        "issuperset",   "isdisjoint", "union",
        "intersection", "difference", "symmetric_difference"};
    if (str_method_kind(callee->text, callee->text_len) >= 0) {
        return true;
    }
    for (size_t i = 0; i < sizeof pure / sizeof pure[0]; i++) {
        if (name_eq(callee, pure[i])) {
            return true;
        }
    }
    return false;
}

const velo_ast_node_t *
tc_call_genexp_arg(const velo_ast_node_t *node)
{
    if (velo_prelude_call_is_flatten(node)) {
        return NULL; /* a multi-`for`'s: its consumer asks */
    }
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        while (velo_prelude_call_is_flatten(a)) {
            a = a->items.items[0];
        }
        if (a->kind == VELO_AST_COMPREHENSION && a->flag) {
            return a;
        }
    }
    return NULL;
}

/* A genexp-born argument is the eager list only for a consumer that takes
 * every element: the builtin sum/min/max/set (pinned, or bound by nothing of
 * the user's) or a `.join` on a non-module receiver, which check_call_method
 * holds to str. The parser admitted only these names; this asks what the
 * name RESOLVES to, since a user `task sum` or a struct's `join` may stop
 * early. */
static bool
genexp_consumer_ok(tc_t *tc, const velo_ast_node_t *node, bool pinned)
{
    const velo_ast_node_t *callee = node->a;
    if (callee->kind == VELO_AST_ATTR) {
        return name_eq(callee, "join") && !attr_base_is_module(tc, callee);
    }
    if (callee->kind != VELO_AST_IDENT) {
        return false;
    }
    if (!name_eq(callee, "sum") && !name_eq(callee, "min") &&
        !name_eq(callee, "max") && !name_eq(callee, "set")) {
        return false;
    }
    return pinned || !tc_name_user_bound(tc, callee->text, callee->text_len);
}

static type_t
check_call_core(tc_t *tc, const velo_ast_node_t *node)
{
    if (!expand_call_spreads(tc, (velo_ast_node_t *)node)) {
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *callee = node->a;
    /* `str(e)` where e is an enum deriving `name` (@derive[name]) rewrites
     * to the synthesized <Enum>___I___name task, so str/f-strings render
     * the MEMBER NAME. Decided pre-resolution: an unshadowed bare `str`
     * with one argument, whose type is read here and handed to whichever arm
     * then handles the call (tc_arm_checked_arg). The quiet pass types without
     * rewriting; a re-check sees the minted callee (an ordinary user task)
     * and never re-enters this arm. */
    const bool pinned = velo_ast_callee_is_pinned_builtin(callee);
    /* A const in scope names its value here as in a read, so it shadows a
     * builtin of its spelling the way a local does (a local, nearer, shadows
     * it). A const never holds a function (the const check refuses one), so
     * the call is refused with the local's diagnostic. */
    if (callee->kind == VELO_AST_IDENT && !pinned && !node->flag &&
        sym_find(tc, callee->text, callee->text_len) == NULL &&
        const_lookup(tc, callee->text, callee->text_len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "'%.*s' is not a function",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    /* A builtin that may have effects; a call of a prelude helper (a
     * rewrite's, re-checked) is noted by its decl in check_task_sig_call. */
    if (callee->kind == VELO_AST_IDENT && !tc_builtin_is_pure(callee) &&
        sig_lookup(tc, callee->text, callee->text_len) == NULL &&
        (pinned ||
         (sym_find(tc, callee->text, callee->text_len) == NULL &&
          struct_lookup(tc, callee->text, callee->text_len) == NULL))) {
        tc_comp_note_call(tc, NULL);
    }
    const velo_ast_node_t *genexp = tc_call_genexp_arg(node);
    if (genexp != NULL) {
        if (!genexp_consumer_ok(tc, node, pinned)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, genexp, GENEXP_CONSUMER_ONLY);
            return scalar(TY_ANY);
        }
        /* By name alone, so even the provisional pass may admit it (the
         * min/max rewrite runs there too); a `.join` at its receiver. */
        if (callee->kind == VELO_AST_IDENT) {
            tc_genexp_admit((velo_ast_node_t *)genexp);
        }
    }
    type_t shared_t;
    if (tc_shared_call(tc, node, &shared_t)) {
        return shared_t;
    }
    if (callee->kind == VELO_AST_IDENT && name_eq(callee, "str") &&
        node->items.count == 1 &&
        (pinned || (sig_lookup(tc, callee->text, callee->text_len) == NULL &&
                    sym_find(tc, callee->text, callee->text_len) == NULL))) {
        /* sym_find: a LOCAL named `str` shadows the builtin exactly as it
         * does on the normal path below — without it this arm fired first
         * and silently discarded the binding (caught in review). */
        type_t at = tc_check_arg_once(tc, node->items.items[0]);
        enum_mark_rendered(at);
        if (at.kind == TY_ENUM && at.sdecl != NULL) {
            if (velo_lang_enum_str_form(at.sdecl) == VELO_ENUM_STR_NAME_TASK) {
                if (tc->quiet) {
                    return scalar(TY_STRING);
                }
                const char *minted = enum_name_task_lex(tc, at.sdecl);
                if (minted == NULL) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                            "out of memory");
                    return scalar(TY_ANY);
                }
                if (sig_lookup_any(tc, minted, (uint32_t)strlen(minted)) ==
                    NULL) {
                    /* Not minted: another type of the enum's module
                     * spells the same name (enum_name_shared). */
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "enum '%.*s' has no text here: another type of "
                            "the same name is in scope; rename one",
                            (int)at.sdecl->text_len, at.sdecl->text);
                    return scalar(TY_ANY);
                }
                velo_ast_node_t *ce = (velo_ast_node_t *)callee;
                /* The minted task is DERIVED, so velo_ast_reachable_as
                 * resolves the flat name from any module (checker and both
                 * backends alike) — no dotted form needed even for a
                 * foreign enum under a from-import. */
                ce->text = minted;
                ce->text_len = (uint32_t)strlen(minted);
                ce->flag =
                    false; /* now an ordinary user task, not the builtin */
                return check_call(tc, node);
            }
            /* A HAND-WRITTEN `__str__` in the enum body claims the same
             * `str(v)` slot (docs/enum-methods-design.md DEC-68-3: the
             * derive and a hand-written one are mutually exclusive, so at
             * most one of the two arms fires). `str(e)` becomes the method
             * call `e.__str__()`, in place: the callee IDENT turns into the
             * ATTR, the lone argument becomes its base. */
            if (method_lookup(at.sdecl, "__str__", 7) != NULL) {
                if (tc->quiet) {
                    return scalar(TY_STRING);
                }
                const char *lex = velo_ast_own_text(
                    (velo_ast_node_t *)tc->program, "__str__", 7);
                if (lex == NULL) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                            "out of memory");
                    return scalar(TY_ANY);
                }
                velo_ast_node_t *ce = (velo_ast_node_t *)callee;
                velo_ast_node_t *call = (velo_ast_node_t *)node;
                ce->kind = VELO_AST_ATTR;
                ce->text = lex;
                ce->text_len = 7;
                ce->a = call->items.items[0];
                call->items.count = 0;
                return check_call(tc, node);
            }
        }
    }
    if (callee->kind == VELO_AST_IDENT && name_eq(callee, "format") &&
        node->items.count == 2 &&
        (pinned || (sig_lookup(tc, callee->text, callee->text_len) == NULL &&
                    sym_find(tc, callee->text, callee->text_len) == NULL))) {
        /* `format(e, spec)` (an f-string's `{e:>12}`) formats an enum's
         * TEXT, as print and a bare hole do: the value becomes `str(e)`. */
        type_t at = tc_check_arg_once(tc, node->items.items[0]);
        enum_mark_rendered(at);
        if (at.kind == TY_ENUM && at.sdecl != NULL &&
            velo_lang_enum_str_form(at.sdecl) != VELO_ENUM_STR_NONE) {
            if (tc->quiet) {
                return scalar(TY_STRING);
            }
            velo_ast_node_t *wrapped =
                wrap_in_str_call(tc, node->items.items[0]);
            if (wrapped == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                return scalar(TY_ANY);
            }
            ((velo_ast_node_t *)node)->items.items[0] = wrapped;
            return check_call(tc, node);
        }
    }
    /* `json.encode(v)` / `json.encode[T](v)`: expanded into v's type's
     * minted encoder (typecheck_derive_json.c). */
    if (json_encode_target(tc, callee)) {
        return check_json_encode_call(tc, node, (velo_ast_node_t *)callee);
    }
    if (toml_encode_target(tc, callee)) {
        return check_toml_encode_call(tc, node, (velo_ast_node_t *)callee);
    }
    if (csv_encode_target(tc, callee)) {
        return check_csv_encode_call(tc, node, (velo_ast_node_t *)callee);
    }
    /* Dotted module call `math.sqrt(x)`: the base names an `import`ed module
     * (not a local), so this is a plain call to that module's task, NOT a
     * method call — resolve it before the method-call case below, which would
     * evaluate `math` as a value and fail. The ATTR's `text` is the task name;
     * tag the ATTR so the backend emits the module-qualified symbol. Same
     * argument-checking as a flat call (check_task_sig_call). */
    if (callee->kind == VELO_AST_ATTR) {
        int mmod = tc_module_base(tc, callee->a);
        if (mmod >= 0) {
            /* A derived body may call a module's private support tasks
             * (json's `_dj_*`, typecheck_derive_json.c): the compiler wrote
             * the call, not the user. */
            if (velo_ast_name_is_private(callee->text, callee->text_len) &&
                !velo_ast_private_reaches(tc->program, (uint16_t)mmod,
                                          tc->cur_mod) &&
                !(tc->cur_body != NULL && tc->cur_body->derived &&
                  !task_is_static_method(tc->cur_body))) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "'%.*s' is private to module '%.*s'",
                        (int)callee->text_len, callee->text,
                        (int)callee->a->text_len, callee->a->text);
                return scalar(TY_ANY);
            }
            const tc_sig_t *msig =
                module_member_sig(tc, mmod, callee->text, callee->text_len);
            if (msig != NULL) {
                if (tc->types != NULL) {
                    ((velo_ast_node_t *)callee)->aux =
                        VELO_AST_ATTR_MODULE_MEMBER;
                }
                {
                    /* a timed `tls.read_tls(c, n, timeout=...)`
                     * takes the same bespoke arm as the flat spelling. */
                    bool th = false;
                    type_t tr =
                        check_tls_timed_call(tc, node, callee, msig, &th);
                    if (th) {
                        return tr;
                    }
                    tr = check_fs_read_into(tc, node, callee, msig, &th);
                    if (th) {
                        return tr;
                    }
                }
                /* check_task_sig_call records the USER_TASK call kind. */
                return check_task_sig_call(tc, node, callee, msig, NULL, 0);
            }
            /* A dotted struct constructor `shapes.Point(3, 4)`:
             * the same check_struct_ctor a flat `Point(3, 4)` gets, on the
             * module's decl. Tag the callee so the backend emits the
             * module-qualified constructor. */
            const velo_ast_node_t *sd =
                module_member_struct(tc, mmod, callee->text, callee->text_len);
            if (sd != NULL) {
                if (tc->types != NULL) {
                    ((velo_ast_node_t *)callee)->aux =
                        VELO_AST_ATTR_MODULE_MEMBER;
                }
                record_call_kind(tc, node, VELO_AST_CALL_STRUCT_CTOR);
                record_resolved_decl(tc, node, sd);
                return check_struct_ctor(tc, node, sd);
            }
            /* The dotted twin of the flat `Pos(5)` guidance below: a
             * refinement in another module is not callable either, and
             * "has no task or struct" is true and unhelpful. */
            if (module_member_refine(tc, mmod, callee->text,
                                     callee->text_len) != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%.*s.%.*s' is a refinement type, not a function — "
                        "construct one with '%.*s.%.*s.of(v)'",
                        (int)callee->a->text_len, callee->a->text,
                        (int)callee->text_len, callee->text,
                        (int)callee->a->text_len, callee->a->text,
                        (int)callee->text_len, callee->text);
                return scalar(TY_ANY);
            }
            char snake[64];
            if (camel_to_snake(callee->text, callee->text_len, snake,
                               sizeof snake) &&
                module_member_sig(tc, mmod, snake, (uint32_t)strlen(snake)) !=
                    NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "module '%.*s' has no task or struct '%.*s'; velo "
                        "spells '%.*s' as '%s' (snake_case)",
                        (int)callee->a->text_len, callee->a->text,
                        (int)callee->text_len, callee->text,
                        (int)callee->text_len, callee->text, snake);
                return scalar(TY_ANY);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "module '%.*s' has no task or struct '%.*s'",
                    (int)callee->a->text_len, callee->a->text,
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
    }
    /* `Pos.of(v)` / `m.Pos.of(v)` — the refinement constructor.
     * BEFORE the method arm below, which would evaluate `Pos` as a
     * value and report an unbound name: a type name is not addressable in
     * expression position, so a dotted call over one can only be this. */
    if (callee->kind == VELO_AST_ATTR) {
        const velo_ast_node_t *ref = refine_of_target(tc, callee);
        if (ref != NULL) {
            return check_refine_of_call(tc, node, (velo_ast_node_t *)callee,
                                        ref);
        }
    }
    if (callee->kind == VELO_AST_ATTR) {
        /* `P.make(...)` / `m.P.make(...)` — a struct's `@staticmethod`. */
        const tc_sig_t *ssig = static_method_target(tc, callee);
        if (ssig != NULL) {
            return check_static_method_call(tc, node, (velo_ast_node_t *)callee,
                                            ssig);
        }
    }
    /* `Array[F32].from_le_bytes(b)`: BEFORE the method arm below, which
     * would type the bracket as a value. */
    if (tc_callee_is_array_static(tc, callee)) {
        return check_array_static_call(tc, node, callee);
    }
    if (callee->kind == VELO_AST_ATTR) {
        /* `Mode.of(n)` / `m.Mode.of(n)` — an enum from an int. */
        const velo_ast_node_t *ed = enum_of_target(tc, callee);
        if (ed != NULL) {
            return check_enum_of_call(tc, node, (velo_ast_node_t *)callee, ed);
        }
        /* `Mode.all()` -- a `@flags` enum's every member. */
        ed = enum_all_target(tc, callee);
        if (ed != NULL) {
            return check_enum_all_call(tc, node, (velo_ast_node_t *)callee, ed);
        }
        /* `T.from_json(v)` -- a `@derive[json]` struct's decoder. */
        const velo_ast_node_t *jsd = json_from_target(tc, callee);
        if (jsd != NULL) {
            return check_json_from_call(tc, node, (velo_ast_node_t *)callee,
                                        jsd);
        }
        /* `T.from_toml(v)` -- a `@derive[toml]` type's decoder. */
        const velo_ast_node_t *tsd = toml_from_target(tc, callee);
        if (tsd != NULL) {
            return check_toml_from_call(tc, node, (velo_ast_node_t *)callee,
                                        tsd);
        }
        /* `T.from_csv(row, cols)` -- a `@derive[csv]` struct's decoder. */
        const velo_ast_node_t *csd = csv_from_target(tc, callee);
        if (csd != NULL) {
            return check_csv_from_call(tc, node, (velo_ast_node_t *)callee,
                                       csd);
        }
        return check_call_method(tc, node, callee);
    }
    /* `json.decode[T](text)`: expanded at the call site into T's minted
     * decoder (typecheck_derive_json.c). */
    if (callee->kind == VELO_AST_INDEX) {
        const velo_ast_node_t *jty = json_decode_target(tc, callee);
        if (jty != NULL) {
            return check_json_decode_call(tc, node, (velo_ast_node_t *)callee,
                                          jty);
        }
        /* `toml.decode[T](text)` / `toml.load[T](path)` /
         * `toml.update[T](doc, x)` (typecheck_derive_toml.c). */
        int door = TOML_DOOR_DECODE;
        const velo_ast_node_t *tty = toml_door_target(tc, callee, &door);
        if (tty != NULL) {
            return check_toml_door_call(tc, node, (velo_ast_node_t *)callee,
                                        tty, door);
        }
        /* `csv.bind[T](r)` / `csv.decode[T](text)` /
         * `csv.decode_rows[T](r)` / `csv.header[T]()`
         * (typecheck_derive_csv.c). */
        int cdoor = CSV_DOOR_BIND;
        const velo_ast_node_t *cty = csv_door_target(tc, callee, &cdoor);
        if (cty != NULL) {
            return check_csv_door_call(tc, node, (velo_ast_node_t *)callee, cty,
                                       cdoor);
        }
    }
    /* `t.reshape[2, 3]()` / `t.slice[1, 3]()` — the BRACKETED views.
     * The callee is an INDEX over an ATTR, a shape no other arm reads:
     * the const-generic instantiation arm below and the Array/Tensor
     * constructors above all require the INDEX's base to be an IDENT. Placed
     * ahead of them anyway, so that the narrower test runs first.
     *
     * KEYED ON THE RECEIVER'S TYPE, NEVER ON THE METHOD NAME, and the first
     * version got that wrong in a way a green ladder could not see. Testing
     * the name first and then failing captured `reshape` / `transpose` /
     * `slice` as GLOBAL names in this position: a struct with a field named
     * `slice` holding a list of function values compiled at master
     * (`r.slice[0](3)` -> 6) and stopped compiling here (review, MEASURED
     * against a master build). A method is namespaced by its receiver's type
     * ONLY while the receiver's type is what selects it — which is also the
     * claim docs/lang/naming.md makes for these three names, so this arm is
     * where that claim is true or false.
     *
     * The receiver is therefore typed BEFORE the decision, and a non-array one
     * FALLS THROUGH to the ordinary arms, which take its type from
     * armed (tc_arm_checked_arg) rather than walking it again. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_ATTR &&
        callee->a->a != NULL && !attr_base_is_module(tc, callee->a)) {
        type_t recv = tc_check_arg_once(tc, callee->a->a);
        if (recv.kind == TY_ARRAY) {
            bool handled = false;
            type_t vt =
                check_tensor_view(tc, node, callee->a, recv, callee, &handled);
            if (handled) {
                return vt;
            }
            /* An array receiver with some other method name written WITH a
             * bracket. The three kernels take their operands in the call and
             * never a bracket, so they are deliberately not offered a second
             * entry point here — `t.relu[2]()` is a wrong spelling, and the
             * message naming the whole namespace says so. (`transpose` reaches
             * HERE rather than the ATTR path when it is written with a
             * bracket, which is why check_tensor_view answers for it too.) */
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, callee->a,
                "%s has no method '%.*s'; its views are `reshape[…]()`, "
                "`transpose()`, `flatten()` and `slice[…]()`, and its kernels "
                "are " TC_TENSOR_KERNEL_NAMES " (no bracket)",
                tn(recv), (int)callee->a->text_len, callee->a->text);
            return scalar(TY_ANY);
        }
    }
    /* `Array[F32](n)` / `Array[F32, 8]()` — a zero-filled storage block.
     * Told apart from a subscript-then-call by exactly the T1
     * rule and for exactly the T1 reason: to the GRAMMAR the bracket is a
     * subscript, only the checker can decide, and a LOCAL named `Array`
     * shadows — except that `Array` is a reserved builtin type name
     * (is_builtin_type_name), so no declaration can take it and only a local
     * ever could. Placed ahead of the generic-instantiation arm because both
     * read the same node shape and this one is the narrower test. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_IDENT &&
        callee->a->text_len == 5 && memcmp(callee->a->text, "Array", 5) == 0 &&
        (velo_ast_callee_is_pinned_builtin(callee->a) ||
         sym_find(tc, callee->a->text, callee->a->text_len) == NULL)) {
        /* The bracket's arguments, position 0 (`callee->b`) and the rest, as
         * ONE vector — the shape bracket_split_device takes, so the
         * constructor spelling and the annotation spelling ask about a
         * `device=` keyword through the same code. */
        if (callee->items.count + 1 > TC_BRACKET_MAX_ARGS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "an Array takes a storage format and an optional length "
                    "(Array[F32](n) or Array[F32, 8]())");
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        const velo_ast_node_t *args[TC_BRACKET_MAX_ARGS] = {NULL};
        size_t nargs = 0;
        args[nargs++] = callee->b;
        for (size_t i = 0; i < callee->items.count; i++) {
            args[nargs++] = callee->items.items[i];
        }
        const velo_ast_node_t *pos[TC_BRACKET_MAX_POS] = {NULL, NULL};
        size_t npos = 0;
        uint8_t dev = 0;
        if (!bracket_split_device(tc, args, nargs, "Array", pos, &npos, &dev)) {
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        if (npos > TC_BRACKET_MAX_POS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "an Array takes a storage format and an optional length "
                    "(Array[F32](n) or Array[F32, 8]())");
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        const velo_ast_node_t *lenarg = pos[1];
        bool aok = false;
        type_t at = array_from_bracket(tc, node, pos[0], lenarg, dev, &aok);
        if (!aok) {
            return at;
        }
        /* The LENGTH argument and the bracket's length are alternatives, never
         * both: a fixed Array already knows how long it is, and a dynamic one
         * has no other way to be told. That is check_block_ctor_extents' rank-1
         * case — the ONE constructor-arity rule, shared with the Tensor arm
         * below, so the two spellings cannot come to disagree
         * about how a run-time extent is supplied. */
        if (lenarg == NULL && node->items.count != 1) {
            /* THE RANK-1 MESSAGE IS KEPT VERBATIM, ahead of the shared rule:
             * an Array's one dynamic axis is its LENGTH, and naming the fixing
             * spelling is what makes this message useful. The shared rule's
             * `_`-axis wording is right for a Tensor and wrong here. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a dynamic %s needs its length: `%s(n)` (or fix the "
                    "length in the type: `Array[%s, 8]()`)",
                    tn(at), tn(at), velo_dtype_name(at.dtype));
            return at;
        }
        if (!check_block_ctor_extents(tc, node, at)) {
            return at;
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_ARRAY_NEW);
        return at;
    }
    /* `Tensor[F32, [2, 3]]()` — the same zero-filled block, shaped.
     * Told apart exactly as the Array arm above is, and it SHARES that
     * arm's call kind: a tensor's shape is entirely in its recorded type, so
     * the two backends need one construction site, not two. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_IDENT &&
        callee->a->text_len == 6 && memcmp(callee->a->text, "Tensor", 6) == 0 &&
        (velo_ast_callee_is_pinned_builtin(callee->a) ||
         sym_find(tc, callee->a->text, callee->a->text_len) == NULL)) {
        /* One bracket vector, exactly as the Array constructor above builds
         * one, so the `device=` keyword is found by the same splitter. */
        if (callee->items.count + 1 > TC_BRACKET_MAX_ARGS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "a Tensor takes a storage format and a shape list "
                    "(Tensor[F32, [2, 3]]())");
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        const velo_ast_node_t *targs[TC_BRACKET_MAX_ARGS] = {NULL};
        size_t ntargs = 0;
        targs[ntargs++] = callee->b;
        for (size_t i = 0; i < callee->items.count; i++) {
            targs[ntargs++] = callee->items.items[i];
        }
        const velo_ast_node_t *tpos[TC_BRACKET_MAX_POS] = {NULL, NULL};
        size_t ntpos = 0;
        uint8_t tdev = 0;
        if (!bracket_split_device(tc, targs, ntargs, "Tensor", tpos, &ntpos,
                                  &tdev)) {
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        /* ONE positional (the format) is the SHORTHAND `Tensor[F32](r, c)`
         * — tensor_from_bracket answers it with the rank-2
         * all-dynamic shape, and the call then supplies both extents through
         * the shared rule below. Two is the shaped spelling. Anything else is
         * neither. */
        if (ntpos != TC_BRACKET_MAX_POS && ntpos != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "a Tensor takes a storage format and a shape list "
                    "(Tensor[F32, [2, 3]]()), or just the format for a "
                    "run-time shape (Tensor[F32](rows, cols))");
            return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
        }
        bool tok = false;
        type_t tt = tensor_from_bracket(
            tc, node, tpos[0], ntpos == 1 ? NULL : tpos[1], tdev, &tok);
        if (!tok) {
            return tt;
        }
        /* THE ONE CONSTRUCTOR-ARITY RULE: one run-time extent per
         * `_` axis, in axis order — which is "the constructor takes nothing"
         * for the fully shaped `Tensor[F32, [2, 3]]()`,
         * and two extents for `Tensor[F32](r, c)`. The Array arm
         * above reads the same function. */
        if (!check_block_ctor_extents(tc, node, tt)) {
            return tt;
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_ARRAY_NEW);
        return tt;
    }
    /* A bare `Array(...)`, with no bracket. It resolves to nothing (the name
     * is reserved, so it can be neither a task nor a struct), and the
     * fall-through message would be `unknown function 'Array'` — which reads
     * as a typo for a name the language does have. */
    if (callee->kind == VELO_AST_IDENT && callee->text_len == 5 &&
        memcmp(callee->text, "Array", 5) == 0 &&
        sym_find(tc, callee->text, callee->text_len) == NULL) {
        bool aok = false;
        return array_from_bracket(tc, node, NULL, NULL,
                                  (uint8_t)VELO_LANG_DEVICE_HOST, &aok);
    }
    /* A bare `Tensor(...)` — same reasoning as the bare `Array(...)` above. */
    if (callee->kind == VELO_AST_IDENT && callee->text_len == 6 &&
        memcmp(callee->text, "Tensor", 6) == 0 &&
        sym_find(tc, callee->text, callee->text_len) == NULL) {
        bool tok = false;
        return tensor_from_bracket(tc, node, NULL, NULL,
                                   (uint8_t)VELO_LANG_DEVICE_HOST, &tok);
    }
    /* `Box[int](3)` — a generic STRUCT with its type arguments spelled, the
     * twin of the annotated `b: Box[int] = Box(3)`. A local of the name
     * shadows, as for the task arm below. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_IDENT &&
        sym_find(tc, callee->a->text, callee->a->text_len) == NULL) {
        const velo_ast_node_t *gsd =
            struct_lookup(tc, callee->a->text, callee->a->text_len);
        if (gsd != NULL && velo_ast_decl_is_generic(gsd) && gsd->c != NULL) {
            return check_generic_struct_ctor_call(tc, node, gsd);
        }
    }
    /* `f[8](x)` — an EXPLICIT generic instantiation. To the
     * GRAMMAR the bracket is a subscript; only the checker can tell the two
     * apart, and it is told apart HERE, at the last moment before the
     * function-value arm below:
     *   - a LOCAL of the same name shadows, so `fs[0](3)` — a call through a
     *     list of function values — keeps exactly the meaning it has today;
     *   - the base must name a GENERIC TASK, and that spelling is a hard error
     *     in every program that compiles today ("generic task 'f' cannot be
     *     used as a value", measured at 7fc2c9d1).
     * So no program that compiles changes meaning. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_IDENT &&
        sym_find(tc, callee->a->text, callee->a->text_len) == NULL) {
        const tc_sig_t *gsig =
            sig_lookup(tc, callee->a->text, callee->a->text_len);
        if (gsig != NULL && gsig->decl != NULL &&
            velo_ast_decl_is_generic(gsig->decl)) {
            return check_generic_inst_call(tc, node, callee, gsig);
        }
    }
    /* THE DOTTED FORM IS NOT SUPPORTED IN T1, and it has to say so HERE.
     * `m.rep[int, 5](1)` falls through to the function-value arm below, whose
     * message ("generic task 'rep' cannot be used as a value; call it") tells
     * the programmer to write what they already wrote. Naming the real
     * restriction, and the one-line way round it, is the whole content of this
     * arm; full ATTR support can ride a later slice. */
    if (callee->kind == VELO_AST_INDEX && callee->a != NULL &&
        callee->b != NULL && callee->a->kind == VELO_AST_ATTR &&
        callee->a->a != NULL && tc_module_base(tc, callee->a->a) >= 0) {
        const velo_ast_node_t *mattr = callee->a;
        const tc_sig_t *msig = module_member_sig(
            tc, module_lookup(tc, mattr->a->text, mattr->a->text_len),
            mattr->text, mattr->text_len);
        if (msig != NULL && msig->decl != NULL &&
            velo_ast_decl_is_generic(msig->decl)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "an explicit generic instantiation must name the task "
                    "directly: write 'from %.*s import %.*s'",
                    (int)mattr->a->text_len, mattr->a->text,
                    (int)mattr->text_len, mattr->text);
            return scalar(TY_ANY);
        }
    }
    /* Dynamic call: the callee is a function VALUE — a non-name expression
     * (e.g.
     * `(lambda x: x)(1)`) or a local variable holding a Func (a local shadows a
     * task of the same name). The args are untyped; the result is opaque (any).
     * Keyword args aren't supported (the callee's parameters aren't known). */
    if (callee->kind != VELO_AST_IDENT) {
        type_t ct = check_expr(tc, callee);
        if (ct.kind == TY_FUNC || ct.kind == TY_ANY) {
            return check_func_value_call(tc, node, ct);
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "this expression is not callable (got %s)", tn(ct));
        return scalar(TY_ANY);
    }
    /* A PINNED builtin callee (a front-end synthesised call) skips
     * every user-name lookup: a local, task or struct named like the builtin
     * must not capture it. */
    const sym_t *csym =
        pinned ? NULL : sym_find(tc, callee->text, callee->text_len);
    if (csym != NULL) {
        /* this is a NAME READ exactly like the
         * VELO_AST_IDENT arm's (`h(1)` reads `h`'s stored function value to
         * call through it), but it resolves via sym_find directly rather
         * than through check_expr — so it must ask sym_read_blocked itself,
         * or a moved/poisoned/maybe-unassigned local callable slips past
         * every one of those three guards. Measured: `if flag: h = g` (no
         * `else`), then `h(1)`, type-checked clean and SIGSEGV'd the VM (a
         * call through the emitted C's zero-initialized NULL function
         * pointer) before this. */
        if (sym_read_blocked(tc, csym, callee) ||
            reject_parallel_outer_mutator(tc, csym, callee)) {
            return scalar(TY_ANY);
        }
        if (csym->flow.ty.kind != TY_FUNC && csym->flow.ty.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "'%.*s' is not a function",
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        /* Persist the callee's function type on its IDENT node so the C backend
         * recognises a function-value call (f(x)) without re-deriving it. */
        record_node_type(tc, callee, csym->flow.ty);
        return check_func_value_call(tc, node, csym->flow.ty);
    }
    const velo_ast_node_t *sdecl =
        pinned ? NULL : struct_lookup(tc, callee->text, callee->text_len);
    if (sdecl != NULL) {
        record_call_kind(tc, node, VELO_AST_CALL_STRUCT_CTOR);
        /* The constructed STRUCT_DECL rides the CALL, so the VM
         * reads it rather than re-resolving the callee's name. A rewrite
         * inside (an invariant / derived-pair constructor) restamps the
         * call as the minted USER_TASK; a monomorphized clone is restamped
         * by retarget_struct_uses. */
        record_resolved_decl(tc, node, sdecl);
        if (node->spelled_args.count > 0 && velo_ast_decl_is_generic(sdecl) &&
            sdecl->c != NULL) {
            /* a `Box[int](3)` already checked once: its type arguments */
            return check_generic_struct_ctor_call(tc, node, sdecl);
        }
        return check_struct_ctor(tc, node, sdecl);
    }
    /* A user-defined task shadows a builtin of the same name (append/add/set/
     * contains/len/…): resolve it as a normal call below. */
    bool shadowed =
        !pinned && sig_lookup(tc, callee->text, callee->text_len) != NULL;
    /* contains(c, x) is retired in favour of the `in` operator:
     * `x in c` is a substring/element/key test on a str/list/set/dict, a
     * superset of what contains ever did (it never worked on a dict). Reject
     * the free spelling, unless a user task shadows the name. */
    {
        bool arm_handled = false;
        type_t arm_r = check_call_builtin_retired(tc, node, callee, shadowed,
                                                  &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* append(xs, v): mutating builtin with a type rule the generic native check
     * can't express — the first arg is a list and v must fit its element type
     * (an int widens into a float slot; a float into an int list is rejected).
     */
    {
        bool arm_handled = false;
        type_t arm_r = check_call_builtin_containers(tc, node, callee, shadowed,
                                                     &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* Chan() -> a fresh channel; the annotation pins the element type (like
     * set()/{}). A constructor, so a special form. */
    {
        bool arm_handled = false;
        type_t arm_r =
            check_call_special_forms(tc, node, callee, shadowed, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* str_method_kind is the ONE place the 7 method kinds live (the ternary
     * below never lists them). Two cases, and node->flag tells them apart:
     *
     *  - A rewritten method call the method path produced (`s.upper()` →
     *    `upper(s)`, flag set), re-checked when a backend re-reads the shared
     *    AST. It is DEFINITIVELY the str method — resolve it to the native
     *    BEFORE the shadow gate, since a method is not shadowed by a same-named
     *    free function (the method path already ignored the shadow). Gating
     * this on `shadowed` would let a user `task upper` hijack `s.upper()` on
     * the re-check — a silent wrong answer, and a front/back divergence when
     * the task's signature differs.
     *  - A genuine free `upper(s)` (no flag): the free spelling was retired
     * when these became methods, so reject it — UNLESS a user
     * task shadows the name, in which case that task keeps its own meaning. */
    int sm_raw = str_method_kind(callee->text, callee->text_len);
    if (sm_raw >= 0 && node->flag) {
        int mnat = velo_lang_native_find(callee->text, callee->text_len);
        record_call_kind(tc, node, (velo_ast_call_kind_t)sm_raw);
        return check_native_call(tc, node, velo_lang_native_at(mnat));
    }
    if (sm_raw >= 0 && !shadowed) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a string method%s; call it as <str>.%.*s(...)",
                (int)callee->text_len, callee->text,
                name_eq(callee, "index") || name_eq(callee, "count")
                    ? " (a list has it too)"
                    : "",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    /* Native builtin (len/str/int/float/math): validate each argument against
     * the registry row's constraint and take its declared return type. */
    int nat =
        shadowed ? -1 : velo_lang_native_find(callee->text, callee->text_len);
    if (nat >= 0) {
        /* Tag the builtins the C backend lowers natively so codegen dispatches
         * off the recorded kind, never re-matching the name. The rest stay
         * untagged (aux == -1) and the backend reports them unsupported. The
         * string METHODS (upper/lower/strip/find/replace/startswith/endswith)
         * are handled above off str_method_kind, so they are absent here. The
         * `contains` set form returned above, so this `contains` is the string
         * substring test. */
        /* `abs(t)` of an Array/Tensor is the method `t.abs()`: one rule, one
         * recorded kind, and the backends see the method form only. */
        if (name_eq(callee, "abs") && node->items.count == 1 &&
            node->items.items[0]->kind != VELO_AST_KWARG) {
            type_t at = tc_check_arg_once(tc, node->items.items[0]);
            if (!tc->failed && at.kind == TY_ARRAY) {
                return rewrite_call_as_method(tc, (velo_ast_node_t *)node,
                                              "abs");
            }
        }
        velo_ast_call_kind_t k =
            name_eq(callee, "len")        ? VELO_AST_CALL_BUILTIN_LEN
            : name_eq(callee, "contains") ? VELO_AST_CALL_BUILTIN_CONTAINS
            : name_eq(callee, "id")       ? VELO_AST_CALL_BUILTIN_ID
            : name_eq(callee, VELO_LANG_NATIVE_IDENTITY)
                ? VELO_AST_CALL_BUILTIN_ID
            : name_eq(callee, "hash")   ? VELO_AST_CALL_BUILTIN_HASH
            : name_eq(callee, "ord")    ? VELO_AST_CALL_BUILTIN_ORD
            : name_eq(callee, "chr")    ? VELO_AST_CALL_BUILTIN_CHR
            : name_eq(callee, "char")   ? VELO_AST_CALL_BUILTIN_CHAR
            : name_eq(callee, "str")    ? VELO_AST_CALL_BUILTIN_STR
            : name_eq(callee, "int")    ? VELO_AST_CALL_BUILTIN_INT
            : name_eq(callee, "float")  ? VELO_AST_CALL_BUILTIN_FLOAT
            : name_eq(callee, "format") ? VELO_AST_CALL_BUILTIN_FORMAT
            : name_eq(callee, "round")  ? VELO_AST_CALL_BUILTIN_ROUND
            : name_eq(callee, "abs")    ? VELO_AST_CALL_BUILTIN_ABS
            : name_eq(callee, "min")    ? VELO_AST_CALL_BUILTIN_MIN
            : name_eq(callee, "max")    ? VELO_AST_CALL_BUILTIN_MAX
            : name_eq(callee, "append") ? VELO_AST_CALL_BUILTIN_APPEND
            : name_eq(callee, VELO_LANG_NATIVE_INVARIANT_FAULT)
                ? VELO_AST_CALL_BUILTIN_INVARIANT_FAULT
            : name_eq(callee, "fault") ? VELO_AST_CALL_BUILTIN_FAULT
            : name_eq(callee, "exit")  ? VELO_AST_CALL_BUILTIN_EXIT
                                       : VELO_AST_CALL_USER_TASK;
        if (k != VELO_AST_CALL_USER_TASK) {
            record_call_kind(tc, node, k);
        }
        return check_native_call(tc, node, velo_lang_native_at(nat));
    }
    const tc_sig_t *sig = sig_lookup(tc, callee->text, callee->text_len);
    if (sig == NULL) {
        /* The name may exist and simply be out of scope — another module
         * declares it and this one never imported it. Saying "unknown" there
         * sends the reader looking for a typo in a name that is spelled right;
         * say what is actually wrong, and what to do about it. */
        if (sig_lookup_any(tc, callee->text, callee->text_len) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                    "'%.*s' is not imported (it is declared in another "
                    "module; name it in that module's `from … import`)",
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        /* A REFINEMENT IS NOT CALLABLE, and `Pos(5)` is the first thing a
         * reader reaches for once they know `Pos` is a type — so say what the
         * constructor is instead of "unknown function", the same guidance the
         * attribute path gives for `Pos.of` unapplied. */
        if (refine_lookup(tc, callee->text, callee->text_len) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is a refinement type, not a function — construct "
                    "one with '%.*s.of(v)'",
                    (int)callee->text_len, callee->text, (int)callee->text_len,
                    callee->text);
            return scalar(TY_ANY);
        }
        if (callee->text_len == 5 && memcmp(callee->text, "sleep", 5) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                    "unknown function 'sleep': `import time`, then "
                    "`time.sleep(<duration>)`");
            return scalar(TY_ANY);
        }
        tc_fail(tc, VELO_ERROR_LANG_NAME, node, "unknown function '%.*s'",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }

    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}
