/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_builtin.c
 * @brief Free builtin calls: retired names, conversions and containers.
 *
 * The retired-builtin and free-builtin call checks (chars, bytes conversions,
 * dict/set and container builtins), the TLS timed calls and the str
 * wrapping of a call argument. Called from check_call_core
 * (typecheck_call.c). See typecheck.c's own top-of-file doc for the
 * two-pass checker this file is a satellite of.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/dtype.h" /* the dtype table (T2 checker half) */
#include "velo/lang/file.h"  /* velo_lang_file_open_mode_parse */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPER */
#include "velo/lang/string.h"
#include "velo/lang/typecheck_bulk_internal.h"
#include "velo/lang/typecheck_derive.h"          /* input_helper_lex */
#include "velo/lang/typecheck_derive_internal.h" /* derive_node */
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/utf8.h" /* chars() literal decidability */

/* Retired-name rejections + the dunder len() redirect (split
 * out of check_call so this chunk carries its own frame). Covers
 * contains/append/add/pop/remove/chars/join/split/splitlines being
 * called in their retired free forms (or, for join/split/splitlines,
 * their free-form rewrite targets) and len(x) on a struct __len__. */
type_t
check_call_builtin_retired(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *callee, bool shadowed,
                           bool *handled)
{
    *handled = false;
    if (!shadowed && name_eq(callee, "contains")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "contains() is replaced by the 'in' operator: use 'x in c'");
        *handled = true;
        return scalar(TY_ANY);
    }
    /* append/add are METHODS now: reachable only as
     * `xs.append(v)` / `s.add(x)`, not the free `append(xs, v)`. The
     * method-call path rewrites those to this free form with node->flag set, so
     * a flagged call passes on to the branch below; an unflagged (user-written)
     * free call is rejected. A user task of the same name (shadowed) keeps its
     * meaning. */
    if (!shadowed && !node->flag &&
        (name_eq(callee, "append") || name_eq(callee, "add") ||
         name_eq(callee, "pop") || name_eq(callee, "remove") ||
         name_eq(callee, "insert") || name_eq(callee, "extend") ||
         name_eq(callee, "reverse") || name_eq(callee, "clear") ||
         name_eq(callee, "sort") || name_eq(callee, "discard") ||
         name_eq(callee, "popitem") || name_eq(callee, "items") ||
         name_eq(callee, "keys") || name_eq(callee, "values") ||
         name_eq(callee, "get"))) {
        bool list_side = name_eq(callee, "append") ||
                         name_eq(callee, "insert") ||
                         name_eq(callee, "extend") ||
                         name_eq(callee, "reverse") || name_eq(callee, "sort");
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a method; call it as %s.%.*s(...)",
                (int)callee->text_len, callee->text,
                list_side                   ? "<list>"
                : name_eq(callee, "remove") ? "<list> or <set>"
                : name_eq(callee, "popitem") || name_eq(callee, "items") ||
                        name_eq(callee, "keys") || name_eq(callee, "values") ||
                        name_eq(callee, "get")
                    ? "<dict>"
                : name_eq(callee, "pop") || name_eq(callee, "clear")
                    ? "<list>, <set> or <dict>"
                    : "<set>",
                (int)callee->text_len, callee->text);
        *handled = true;
        return scalar(TY_ANY);
    }
    /* copy() is a method: an unflagged user-written free
     * copy(x) is rejected like append/pop. */
    if (!shadowed && !node->flag && name_eq(callee, "copy")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'copy' is a method; call it as <value>.copy()");
        *handled = true;
        return scalar(TY_ANY);
    }
    /* deepcopy() likewise. */
    if (!shadowed && !node->flag && name_eq(callee, "deepcopy")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'deepcopy' is a method; call it as <value>.deepcopy()");
        *handled = true;
        return scalar(TY_ANY);
    }
    /* chars() is a str method too (rewritten to this free form with
     * node->flag); an unflagged user-written free chars(s) is rejected the same
     * way. */
    if (!shadowed && !node->flag && name_eq(callee, "chars")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'chars' is a method; call it as <str>.chars()");
        *handled = true;
        return list_of(elem_ptr(tc, scalar(TY_CHAR)));
    }
    if (!shadowed && !node->flag && name_eq(callee, "join")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'join' is a method; call it as <str>.join(xs)");
        *handled = true;
        return scalar(TY_STRING);
    }
    /* The bytes conversions are methods too: an unflagged
     * user-written free encode(s)/decode(b) is rejected the same way (a free
     * hex(n) is the int radix text, below). */
    if (!shadowed && !node->flag && name_eq(callee, "encode")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'encode' is a method; call it as <str>.encode()");
        *handled = true;
        return scalar(TY_BYTES);
    }
    /* input(prompt="") -> str ! EOFError: a call of the helper task
     * mint_input_walk minted (typecheck_input.c), so neither backend learns
     * `input`. The prompt defaults to "". */
    if (!shadowed && !node->flag && name_eq(callee, "input") &&
        input_helper_minted(tc)) {
        *handled = true;
        if (node->items.count > 1 ||
            (node->items.count == 1 &&
             node->items.items[0]->kind == VELO_AST_KWARG)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "input() takes at most one positional str prompt");
            return scalar(TY_ANY);
        }
        if (node->items.count == 1) {
            type_t at = check_expr(tc, node->items.items[0]);
            if (tc->failed) {
                return scalar(TY_ANY);
            }
            if (at.kind != TY_STRING) {
                if (tc->quiet) {
                    return scalar(TY_ANY);
                }
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "input() takes a str prompt, got %s", tn(at));
                return scalar(TY_ANY);
            }
        } else {
            velo_ast_node_t *lit = derive_string(tc, node, "", 0);
            if (lit == NULL ||
                !ast_items_append(&((velo_ast_node_t *)node)->items, lit)) {
                velo_ast_free(lit);
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                return scalar(TY_ANY);
            }
        }
        const char *helper = input_helper_lex(tc);
        if (helper == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        velo_ast_node_t *ce = (velo_ast_node_t *)callee;
        ce->text = helper;
        ce->text_len = (uint32_t)strlen(helper);
        ce->flag = false; /* now an ordinary task call, not the builtin */
        return check_call(tc, node);
    }
    /* hex(n) / oct(n) / bin(n): Python's prefixed radix text of an int
     * ('0xff', '-0x1', '0o17', '0b101'). Rewritten to `format(n, "#x")`
     * (o, b) so both backends share the one renderer; the provisional pass
     * only types it. */
    if (!shadowed && !node->flag &&
        (name_eq(callee, "hex") || name_eq(callee, "oct") ||
         name_eq(callee, "bin"))) {
        *handled = true;
        if (node->items.count != 1 ||
            node->items.items[0]->kind == VELO_AST_KWARG) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes exactly one int argument",
                    (int)callee->text_len, callee->text);
            return scalar(TY_STRING);
        }
        const char *spec = name_eq(callee, "hex")   ? "#x"
                           : name_eq(callee, "oct") ? "#o"
                                                    : "#b";
        /* Typed once: the format() call below reads it armed. */
        type_t at = tc_check_arg_once(tc, node->items.items[0]);
        if (tc->failed) {
            return scalar(TY_STRING);
        }
        if (at.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes an int, got %s%s", (int)callee->text_len,
                    callee->text, tn(at),
                    at.kind == TY_BYTES ? " (a bytes uses <bytes>.hex())" : "");
            return scalar(TY_STRING);
        }
        if (tc->quiet) {
            return scalar(TY_STRING);
        }
        velo_ast_node_t *lit = derive_string(tc, node, spec, 2);
        if (lit == NULL ||
            !ast_items_append(&((velo_ast_node_t *)node)->items, lit)) {
            velo_ast_free(lit);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_STRING);
        }
        velo_ast_node_t *ce = (velo_ast_node_t *)callee;
        ce->text = "format";
        ce->text_len = 6;
        velo_ast_pin_builtin_callee(ce);
        return check_call(tc, node);
    }
    if (!shadowed && !node->flag && name_eq(callee, "decode")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'decode' is a method; call it as <bytes>.decode()");
        *handled = true;
        return scalar(TY_STRING);
    }
    if (!shadowed && !node->flag &&
        (name_eq(callee, "split") || name_eq(callee, "rsplit"))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a method; call it as <str>.%.*s(sep)",
                (int)callee->text_len, callee->text, (int)callee->text_len,
                callee->text);
        *handled = true;
        return list_of(elem_ptr(tc, scalar(TY_STRING)));
    }
    if (!shadowed && !node->flag && name_eq(callee, "splitlines")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'splitlines' is a method; call it as <str>.splitlines()");
        *handled = true;
        return list_of(elem_ptr(tc, scalar(TY_STRING)));
    }
    /* join(sep, xs) -> str: the free form of sep.join(xs) (node->flag). The
     * separator between every adjacent pair; join("", parts) concatenates
     * LINEARLY (the accumulation loop is quadratic — this is what makes a
     * pure-velo utf8.encode linear). */
    if ((!shadowed || node->flag) && name_eq(callee, "join")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "join() takes a str separator and a List[str]");
            *handled = true;
            return scalar(TY_STRING);
        }
        type_t sep = check_expr(tc, node->items.items[0]);
        if (sep.kind != TY_ANY && sep.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "join()'s separator must be a str, got %s", tn(sep));
        }
        type_t xs = check_expr(tc, node->items.items[1]);
        if (xs.kind != TY_ANY && (xs.kind != TY_LIST || xs.elem == NULL ||
                                  xs.elem->kind != TY_STRING)) {
            bool char_elem = xs.kind == TY_LIST && xs.elem != NULL &&
                             xs.elem->kind == TY_CHAR;
            bool opt_elem = xs.kind == TY_LIST && xs.elem != NULL &&
                            xs.elem->kind == TY_OPTIONAL;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    char_elem ? "join() joins a List[str], got %s — bridge "
                                "with [str(c) for c in cs]"
                    : opt_elem
                        ? "join() joins a List[str], got %s: a None element "
                          "has no text; filter the Nones out first"
                        : "join() joins a List[str], got %s",
                    tn(xs));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_JOIN);
        *handled = true;
        return scalar(TY_STRING);
    }
    /* split(s, sep) -> List[str]: the free form of s.split(sep) (node->flag).
     * `sep` must be non-empty: an empty separator is a bad-ARGUMENT-VALUE
     * mistake (like `sock_read`'s bad `max`), not untrusted external data, so
     * it is decided as a FAULT rather than a checked `!` union
     * — mirrored identically on the VM
     * (VELO_OP_SPLIT) and the C backend (velo_cg_split). A LITERAL empty
     * separator is caught here at compile time (the checker can see it,
     * exactly as a literal `xs[::0]` step is caught above); a non-literal
     * sep that turns out empty at runtime still faults on both backends. */
    if ((!shadowed || node->flag) &&
        (name_eq(callee, "split") || name_eq(callee, "rsplit"))) {
        bool rev = name_eq(callee, "rsplit");
        /* `s.split(sep, maxsplit)` / `s.rsplit(sep, maxsplit)`: the optional
         * third item is an int bound on the separators taken (negative: all);
         * rsplit takes them from the right. */
        if (node->items.count != 2 && node->items.count != 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() takes a str separator and an optional int maxsplit",
                    rev ? "rsplit" : "split");
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_STRING)));
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() requires a str receiver, got %s",
                    rev ? "rsplit" : "split", tn(s));
        }
        const velo_ast_node_t *sepn = node->items.items[1];
        type_t sep = check_expr(tc, sepn);
        if (sep.kind != TY_ANY && sep.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s()'s separator must be a str, got %s",
                    rev ? "rsplit" : "split", tn(sep));
        } else if (sepn->kind == VELO_AST_STRING && sepn->text_len == 2) {
            /* VELO_AST_STRING's text INCLUDES its surrounding quotes (ast.h),
             * so an empty literal `""` is exactly the 2-byte text `""`, not
             * 0. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s()'s separator must not be empty",
                    rev ? "rsplit" : "split");
        }
        if (node->items.count == 3) {
            type_t mx = check_expr(tc, node->items.items[2]);
            if (mx.kind != TY_ANY && mx.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%s()'s maxsplit must be an int, got %s",
                        rev ? "rsplit" : "split", tn(mx));
            }
        }
        record_call_kind(tc, node,
                         rev ? VELO_AST_CALL_BUILTIN_RSPLIT
                             : VELO_AST_CALL_BUILTIN_SPLIT);
        *handled = true;
        return list_of(elem_ptr(tc, scalar(TY_STRING)));
    }
    /* splitlines() -> List[str]: the free form of s.splitlines() (node->flag).
     * No argument, so never fallible (no VELO_AST_CALL_BUILTIN_SPLIT-style
     * fault to decide). */
    if ((!shadowed || node->flag) && name_eq(callee, "splitlines")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "splitlines() takes no arguments");
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_STRING)));
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "splitlines() requires a str receiver, got %s", tn(s));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SPLITLINES);
        *handled = true;
        return list_of(elem_ptr(tc, scalar(TY_STRING)));
    }
    /* len(x) on a struct that defines `__len__` dispatches to it (the dunder
     * protocol) — the struct backs the universal len(). The native
     * len() below handles the built-in containers; only a struct is redirected,
     * everything else falls through. */
    if (!shadowed && !node->flag && name_eq(callee, "len") &&
        node->items.count == 1) {
        /* len(E) of an enum: the count `for m in E` visits, measured on the
         * same list literal. */
        const velo_ast_node_t *led =
            enum_iterable_target(tc, node->items.items[0]);
        if (led != NULL &&
            !enum_iterable_rewrite(
                tc, &((velo_ast_node_t *)node)->items.items[0], led)) {
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t a = tc_check_arg_once(tc, node->items.items[0]);
        if (tc_shared_len(tc, node, a) || tc_served_len(tc, node, a)) {
            *handled = true;
            return scalar(TY_INT);
        }
        if (a.kind == TY_STRUCT && a.sdecl != NULL &&
            method_lookup(a.sdecl, "__len__", 7) != NULL) {
            if (tc->quiet) {
                *handled = true;
                return scalar(TY_INT);
            }
            *handled = true;
            return rewrite_len_dunder(tc, (velo_ast_node_t *)node);
        }
    }
    return scalar(TY_ANY);
}

/* append/pop/remove/chars free-forms, dict keys/values/get, set()
 * constructor, and set add() free-form (split out of
 * check_call so this chunk carries its own frame). */
/* chars() free-form, dict keys/values/get, set() constructor, and set
 * add() free-form (split out of
 * check_call_builtin_containers, which was itself still over budget). */
/* chars(s) free-form (split out of
 * check_call_builtin_dict_set, which was itself still over budget). */
static type_t
check_call_free_chars(tc_t *tc, const velo_ast_node_t *node,
                      const velo_ast_node_t *callee, bool shadowed,
                      bool *handled)
{
    *handled = false;
    if ((!shadowed || node->flag) && name_eq(callee, "chars")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "chars() takes a str");
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_CHAR)));
        }
        type_t s = check_expr(tc, node->items.items[0]);
        if (s.kind != TY_ANY && s.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "chars() requires a str, got %s", tn(s));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_CHARS);
        /* LITERAL DECIDABILITY, the int("42") discipline: a STRING-literal
         * receiver is decoded at compile time with the SAME codec the
         * runtimes use (velo_lang_string_unescape + velo_utf8_count) — a
         * valid literal stays a plain INFALLIBLE List[char] (every
         * existing "…".chars() call is untouched), an invalid one is a
         * CHECKER error, and only a RUNTIME str carries the
         * `List[char] ! ValueError` union (malformed UTF-8 is the
         * int("x") class: expected bad input, not a fault). */
        const velo_ast_node_t *a0 = node->items.items[0];
        if (a0->kind == VELO_AST_STRING) {
            char *lit = NULL;
            size_t llen = 0;
            if (!velo_lang_string_unescape(a0->text, a0->text_len, &lit,
                                           &llen)) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                *handled = true;
                return scalar(TY_ANY);
            }
            bool ok = velo_utf8_count(lit, llen) >= 0;
            free(lit);
            if (!ok) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "chars() on this literal can never decode — the "
                        "literal is not valid UTF-8, checkable at compile "
                        "time");
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_CHAR)));
        }
        const velo_ast_node_t *ve =
            ambient_error_decl(tc, node, "ValueError", "text");
        if (ve == NULL) {
            *handled = true;
            return scalar(TY_ANY); /* tc->failed set */
        }
        const type_t *okl = intern(tc, list_of(elem_ptr(tc, scalar(TY_CHAR))));
        if (okl == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            *handled = true;
            return scalar(TY_ANY);
        }
        *handled = true;
        return (type_t){.kind = TY_ERRUNION, .elem = okl, .sdecl = ve};
    }
    return scalar(TY_ANY);
}

/* The `bytes` conversions' free forms (docs/bytes-design.md
 * §5): encode(s) / decode(b) / hex(b), each reached only through the method
 * rewrite (node->flag — the bare user calls are rejected above), and the
 * constructor bytes(xs) / bytes(a). Each records its own call kind so both
 * backends dispatch off the recorded kind, never the name. */
static type_t
check_call_free_bytes_conv(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *callee, bool shadowed,
                           bool *handled)
{
    *handled = false;
    /* s.encode() -> bytes: the identity at the representation level (DEC-B-5;
     * a velo str IS UTF-8 bytes), so neither backend emits a call. */
    if ((!shadowed || node->flag) && name_eq(callee, "encode")) {
        *handled = true;
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "encode() takes a str");
            return scalar(TY_BYTES);
        }
        type_t a = check_expr(tc, node->items.items[0]);
        if (a.kind != TY_ANY && a.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "encode() requires a str, got %s", tn(a));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_ENCODE);
        return scalar(TY_BYTES);
    }
    /* b.hex() -> str: two lowercase hex digits per byte; never fails. */
    if ((!shadowed || node->flag) && name_eq(callee, "hex")) {
        *handled = true;
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "hex() takes a bytes");
            return scalar(TY_STRING);
        }
        type_t a = check_expr(tc, node->items.items[0]);
        if (a.kind != TY_ANY && a.kind != TY_BYTES) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "hex() requires a bytes, got %s", tn(a));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_BYTES_HEX);
        return scalar(TY_STRING);
    }
    /* b.decode() -> str, UTF-8 only (DEC-B-5/6). LITERAL DECIDABILITY, the
     * chars() discipline: a b"…" literal receiver is validated at compile
     * time with the SAME validator the runtimes use (velo_lang_bytes_unescape
     * + velo_utf8_validate) — a valid literal is a plain INFALLIBLE str, an
     * invalid one a CHECKER error, and only a RUNTIME bytes carries
     * `str ! ValueError` (malformed input is expected data, never a fault). */
    if ((!shadowed || node->flag) && name_eq(callee, "decode")) {
        *handled = true;
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "decode() takes a bytes");
            return scalar(TY_STRING);
        }
        type_t a = check_expr(tc, node->items.items[0]);
        if (a.kind != TY_ANY && a.kind != TY_BYTES) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "decode() requires a bytes, got %s", tn(a));
            return scalar(TY_STRING);
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DECODE);
        const velo_ast_node_t *a0 = node->items.items[0];
        if (a0->kind == VELO_AST_BYTES) {
            char *lit = NULL;
            size_t llen = 0;
            const char *why = NULL;
            if (!velo_lang_bytes_unescape(a0->text, a0->text_len, &lit, &llen,
                                          &why)) {
                /* The parser already validated this lexeme; only an OOM is
                 * left for the decoder to report here. */
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                return scalar(TY_ANY);
            }
            size_t bad = 0;
            bool ok = velo_utf8_validate(lit, llen, &bad) != 0;
            free(lit);
            if (!ok) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "decode() on this literal can never decode — the "
                        "literal is not valid UTF-8 at byte %zu, checkable "
                        "at compile time",
                        bad);
                return scalar(TY_ANY);
            }
            return scalar(TY_STRING);
        }
        const velo_ast_node_t *ve =
            ambient_error_decl(tc, node, "ValueError", "text");
        if (ve == NULL) {
            return scalar(TY_ANY); /* tc->failed set */
        }
        const type_t *oks = intern(tc, scalar(TY_STRING));
        if (oks == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        return (type_t){.kind = TY_ERRUNION, .elem = oks, .sdecl = ve};
    }
    /* bytes(...) — the constructor's CALL SITE (DEC-B-14): resolved here like
     * chars(), AFTER the `shadowed` test, so a LOCAL named `bytes` stays a
     * usable value (the name is reserved in TYPE positions only, via
     * is_builtin_type_name — unlike `str`, whose call wins over a local).
     * Two forms, told apart by the argument's type (the str() constructor's
     * own Array arm): `bytes(xs: List[int])` copies the elements, each
     * checked 0..255 at run time (out of range FAULTS, DEC-B-12 — chr()'s
     * posture; a LITERAL list is checked here), and `bytes(a: Array[U8])` is
     * the byte copy str(Array[U8]) makes (DEC-B-9, rank 1 and U8 only, the
     * same reading and the same refusals). The str arm is permanent:
     * `bytes(s)` never converts a str implicitly — `s.encode()` is the
     * bridge. */
    if (!shadowed && name_eq(callee, "bytes")) {
        *handled = true;
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "bytes() takes one argument: a List[int] or an "
                    "Array[U8]; a byte string literal is b\"…\"");
            return scalar(TY_BYTES);
        }
        const velo_ast_node_t *a0 = node->items.items[0];
        /* An EMPTY list literal takes its element from bytes()'s own
         * parameter: `bytes([])` is a List[int], never a list
         * whose element type is left unresolved in its stamp. */
        type_t a = a0->kind == VELO_AST_LIST && a0->items.count == 0
                       ? check_expr_expected(
                             tc, a0, list_of(elem_ptr(tc, scalar(TY_INT))))
                       : check_expr(tc, a0);
        if (tc->failed) {
            return scalar(TY_BYTES);
        }
        if (a.kind == TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "bytes() cannot take str — use s.encode()");
            return scalar(TY_BYTES);
        }
        bool list_ok =
            a.kind == TY_LIST && (deref_or_any(a.elem).kind == TY_INT ||
                                  deref_or_any(a.elem).kind == TY_ANY);
        bool array_ok =
            a.kind == TY_ARRAY && a.ndim == 1 && a.dtype == VELO_DTYPE_U8;
        if (a.kind != TY_ANY && !list_ok && !array_ok) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "bytes() takes a List[int] or an Array[U8], got %s%s",
                    tn(a),
                    a.kind == TY_ARRAY ? " — only a rank-1 Array[U8] is a "
                                         "byte buffer"
                                       : "");
            return scalar(TY_BYTES);
        }
        if (a0->kind == VELO_AST_LIST) {
            /* A LITERAL list whose element is a constant outside 0..255 is a
             * mistake the checker can see, so the checker reports it (the
             * int("42") / chars("…") literal-decidability discipline); a
             * non-constant element stays the run-time fault. */
            for (size_t i = 0; i < a0->items.count; i++) {
                int64_t v = 0;
                if (const_int_index(a0->items.items[i], &v) &&
                    (v < 0 || v > 255)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, a0->items.items[i],
                            "bytes() needs byte values 0..255, got %lld in "
                            "this literal list",
                            (long long)v);
                    return scalar(TY_BYTES);
                }
            }
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_BYTES);
        return scalar(TY_BYTES);
    }
    return scalar(TY_ANY);
}

/* `d.get(k)` / `get(d, k)` -> `V | None`: the value at k, or None when k is
 * absent (docs/optional-design.md DEC-OPT-12). A V that already takes None
 * (an optional, a struct, a sum, a protocol) is the result as is, so a
 * stored None and a missing key read the same (`k in d` tells them apart). */
static type_t
check_dict_get_optional(tc_t *tc, const velo_ast_node_t *node)
{
    type_t d = check_expr(tc, node->items.items[0]);
    type_t k = check_expr(tc, node->items.items[1]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (d.kind != TY_DICT || d.elem == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "get() requires a dict, got %s",
                tn(d));
        return scalar(TY_ANY);
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_GET);
    if (d.key != NULL && !assignable(k, deref_or_any(d.key))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "get() key expects %s, got %s",
                tn(deref_or_any(d.key)), tn(k));
        return scalar(TY_ANY);
    }
    type_t v = *d.elem;
    switch (v.kind) {
    case TY_OPTIONAL:
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
        return v;
    default:
        break;
    }
    char why[256];
    if (tc_optional_payload_refused(v, why, sizeof why)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "get() without a default answers an optional: %s; pass a "
                "default (`d.get(k, default)`)",
                why);
        return scalar(TY_ANY);
    }
    const type_t *elem = elem_ptr(tc, v);
    if (elem == NULL) {
        return scalar(TY_ANY);
    }
    return (type_t){.kind = TY_OPTIONAL, .elem = elem};
}

static type_t
check_call_builtin_dict_set(tc_t *tc, const velo_ast_node_t *node,
                            const velo_ast_node_t *callee, bool shadowed,
                            bool *handled)
{
    *handled = false;
    /* chars(s) -> List[char]: the free form of s.chars(), reached only via the
     * method rewrite (node->flag; the guard above rejects a raw user call).
     * Decodes the str into its Unicode code points; the backends materialise
     * the list (VELO_OP_CHARS / velo_cg_chars). A LITERAL receiver is
     * compile-validated (infallible); a RUNTIME receiver returns
     * `List[char] ! ValueError` — see the decidability block below. */
    {
        bool arm_handled = false;
        type_t arm_r =
            check_call_free_chars(tc, node, callee, shadowed, &arm_handled);
        if (arm_handled) {
            *handled = true;
            return arm_r;
        }
    }
    /* The bytes conversions + constructor: encode/decode/hex
     * free forms and bytes(...), each with its own branch. */
    {
        bool arm_handled = false;
        type_t arm_r = check_call_free_bytes_conv(tc, node, callee, shadowed,
                                                  &arm_handled);
        if (arm_handled) {
            *handled = true;
            return arm_r;
        }
    }
    /* d.keys() / d.values() -> List[K] / List[V] (insertion order); d.get(k,
     * default) -> V. Only the dict-method rewrite (node->flag) reaches here: a
     * free keys(d) is refused above. Like chars(), a built list / the value
     * type is not a native RET kind, so these are dedicated forms. */
    if ((!shadowed || node->flag) &&
        (name_eq(callee, "keys") || name_eq(callee, "values"))) {
        bool is_keys = name_eq(callee, "keys");
        const char *nm = is_keys ? "keys" : "values";
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() takes a dict", nm);
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_ANY)));
        }
        type_t d = check_expr(tc, node->items.items[0]);
        if (d.kind != TY_ANY && d.kind != TY_DICT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() requires a dict, got %s", nm, tn(d));
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_ANY)));
        }
        record_call_kind(tc, node,
                         is_keys ? VELO_AST_CALL_BUILTIN_DICT_KEYS
                                 : VELO_AST_CALL_BUILTIN_DICT_VALUES);
        if (d.kind != TY_DICT) {
            *handled = true;
            return list_of(elem_ptr(tc, scalar(TY_ANY)));
        }
        if (is_keys) {
            tc_key_readout(tc, node, d, 1, false);
        }
        *handled = true;
        return list_of(elem_ptr(tc, deref_or_any(is_keys ? d.key : d.elem)));
    }
    if ((!shadowed || node->flag) && name_eq(callee, "get")) {
        /* get(d, k, default) -> V — the value at k, or `default` when absent.
         * get(d, k) -> V | None (docs/optional-design.md DEC-OPT-12). */
        if (node->items.count == 2) {
            *handled = true;
            return check_dict_get_optional(tc, node);
        }
        if (node->items.count != 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "get() takes a dict, a key, and an optional default "
                    "value");
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t d = check_expr(tc, node->items.items[0]);
        type_t k = check_expr(tc, node->items.items[1]);
        /* The value column is the default's expected type, so `d.get(k, [])`
         * types its empty literal from it, as an annotated binding would. */
        type_t dv = d.kind == TY_DICT && d.elem != NULL
                        ? check_expr_expected(tc, node->items.items[2], *d.elem)
                        : check_expr(tc, node->items.items[2]);
        if (d.kind != TY_ANY && d.kind != TY_DICT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "get() requires a dict, got %s", tn(d));
            *handled = true;
            return scalar(TY_ANY);
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_GET);
        if (d.kind != TY_DICT) {
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t v = deref_or_any(d.elem);
        if (d.key != NULL && !assignable(k, deref_or_any(d.key))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "get() key expects %s, got %s", tn(deref_or_any(d.key)),
                    tn(k));
        }
        if (!assignable(dv, v)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "get() default expects %s, got %s", tn(v), tn(dv));
        }
        /* The default IS the result on the missing-key path (the VM hands
         * it back as pushed; native coerces): an int default for a float
         * value column is widened like every other float-slot store (gitea
         * the kind walker's DICT_GET rule found the VM returning
         * the int's bits where native returned 2.0 + 0.5 = 2.5). */
        mark_widen(node->items.items[2], dv, v);
        *handled = true;
        return v;
    }
    if (node->flag && name_eq(callee, "setdefault")) {
        /* setdefault(d, k, v) -> V: the value at k, after storing v there
         * when k is absent (a write, so the Dict must be mutable). Only the
         * method spelling reaches here (node->flag). */
        *handled = true;
        if (node->items.count != 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "setdefault() takes a key and a default value");
            return scalar(TY_ANY);
        }
        type_t d = check_expr(tc, node->items.items[0]);
        type_t k = check_expr(tc, node->items.items[1]);
        if (d.kind != TY_DICT || d.key == NULL || d.elem == NULL) {
            (void)check_expr(tc, node->items.items[2]);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "setdefault() requires a dict, got %s", tn(d));
            return scalar(TY_ANY);
        }
        type_t v = deref_or_any(d.elem);
        type_t dv = check_expr_expected(tc, node->items.items[2], v);
        if (tc->failed) {
            return v;
        }
        if (!assignable(k, deref_or_any(d.key))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "setdefault() key expects %s, got %s",
                    tn(deref_or_any(d.key)), tn(k));
            return v;
        }
        if (!assignable(dv, v)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "setdefault() default expects %s, got %s", tn(v), tn(dv));
            return v;
        }
        if (tc_none_key_refused(tc, node->items.items[1], d.key, false, node)) {
            return v;
        }
        check_mutation_root(tc, node->items.items[0], node); /* mut dict */
        tc_check_key_insert(tc, node->items.items[1], k, 0, false, node);
        tc_check_store_frozen(tc, node->items.items[0], node->items.items[2], v,
                              &dv, node);
        mark_widen(node->items.items[2], dv, v);
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT);
        return v;
    }
    /* set() -> an empty set; set(xs) -> a set of a list's elements. A
     * constructor (allocates), so it is a special form, not a native. */
    if (!shadowed && name_eq(callee, "set")) {
        if (is_bare_set_call(tc, node)) {
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_EMPTY);
            *handled = true;
            return set_of(NULL);
        }
        if (node->items.count == 1) {
            type_t xs = check_expr(tc, node->items.items[0]);
            if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "set() takes a list, got %s", tn(xs));
                *handled = true;
                return set_of(NULL);
            }
            /* The element must be a valid set element (a hashable scalar, or a
             * struct with __eq__ and __hash__), same as the `Set[T]`
             * annotation, literal, and `add()` paths. */
            const type_t *elem = xs.kind == TY_LIST ? xs.elem : NULL;
            if (elem != NULL && !set_element_ok(tc, *elem, node)) {
                *handled = true;
                return set_of(NULL);
            }
            if (elem != NULL) {
                tc_check_key_insert(tc, node->items.items[0], *elem, 1, true,
                                    node);
            }
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_FROM_LIST);
            *handled = true;
            return set_of(elem);
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "set() takes no argument or a single list");
        *handled = true;
        return set_of(NULL);
    }
    /* add(s, x): mutating builtin — s is a set, x must fit its element type. */
    if ((!shadowed || node->flag) && name_eq(callee, "add")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "add() takes a set and a value");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t s = check_expr(tc, node->items.items[0]);
        type_t v = check_expr(tc, node->items.items[1]);
        if (s.kind != TY_ANY && s.kind != TY_SET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "add() requires a set, got %s", tn(s));
        } else if (s.kind == TY_SET && s.elem != NULL &&
                   !assignable(v, deref_or_any(s.elem))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot add %s to a set of %s", tn(v),
                    tn(deref_or_any(s.elem)));
        } else if (s.kind == TY_SET && s.elem != NULL &&
                   tc_none_key_refused(tc, node->items.items[1], s.elem, true,
                                       node)) {
            /* diagnosed */
        } else {
            check_mutation_root(tc, node->items.items[0], node); /* mut set */
            tc_check_key_store(tc, node->items.items[0], node->items.items[1],
                               v, NULL, node);
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_ADD);
        *handled = true;
        return scalar(TY_NONE);
    }
    return scalar(TY_ANY);
}

/* A literal zero of @p kind (TY_INT or TY_FLOAT) at @p at's position, for
 * the start sum() was not given. NULL on OOM. */
static velo_ast_node_t *
sum_zero_literal(tc_t *tc, const velo_ast_node_t *at, ty_kind_t kind)
{
    bool fl = kind == TY_FLOAT;
    const char *lex = velo_ast_own_text((velo_ast_node_t *)tc->program,
                                        fl ? "0.0" : "0", fl ? 3 : 1);
    velo_ast_node_t *lit =
        lex != NULL ? derive_node(fl ? VELO_AST_FLOAT : VELO_AST_INT, at)
                    : NULL;
    if (lit == NULL) {
        return NULL;
    }
    lit->text = lex;
    lit->text_len = fl ? 3 : 1;
    return lit;
}

/* sum(it[, start]) -> int or float: a List, a Set[int] or a range, folded
 * left to right from start (0 / 0.0 when absent). The result is float when
 * the elements or the start are (an int start widens into a float list; a
 * float start over int elements converts each element), else int. The
 * missing start is APPENDED here, typed, so both backends read two
 * arguments and neither decides the zero's type. `start=` is the same
 * argument, rewritten to its value so the backends see one shape. The result
 * is the plain scalar, not a refinement the elements carry (a sum of them
 * may break it). */
static type_t
check_call_sum(tc_t *tc, velo_ast_node_t *node)
{
    size_t argc = node->items.count;
    for (size_t i = 0; i < argc; i++) {
        velo_ast_node_t *kw = node->items.items[i];
        if (kw->kind != VELO_AST_KWARG) {
            continue;
        }
        if (i != 1 || argc != 2 || kw->text_len != 5 ||
            memcmp(kw->text, "start", 5) != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "sum() takes an iterable and an optional start (or "
                    "start=)");
            return scalar(TY_ANY);
        }
        /* Nothing has recorded the KWARG node yet (this is the call's first
         * check), so freeing the emptied wrapper directly is safe. */
        node->items.items[i] = kw->a;
        kw->a = NULL;
        velo_ast_free(kw);
    }
    if (argc < 1 || argc > 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "sum() takes an iterable and an optional start");
        return scalar(TY_ANY);
    }
    type_t it = check_expr(tc, node->items.items[0]);
    type_t elem;
    if (it.kind == TY_RANGE) {
        elem = scalar(TY_INT);
    } else if ((it.kind == TY_LIST || it.kind == TY_SET) && it.elem != NULL) {
        elem = deref_or_any(it.elem);
    } else if (it.kind == TY_ANY) {
        return scalar(TY_ANY);
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "sum() takes a List, a Set or a range, got %s (build a List "
                "with a comprehension: [v for v in ...])",
                tn(it));
        return scalar(TY_ANY);
    }
    if (elem.kind == TY_ANY || elem.kind == TY_VAR) {
        for (size_t i = 1; i < argc; i++) {
            check_expr(tc, node->items.items[i]);
        }
        return elem;
    }
    if (elem.kind == TY_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "sum() cannot add str elements: use ''.join(xs)");
        return scalar(TY_ANY);
    }
    if (elem.kind != TY_INT && elem.kind != TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                elem.kind == TY_OPTIONAL
                    ? "sum() adds int or float elements, got %s: a None "
                      "element has no sum; filter the Nones out first"
                    : "sum() adds int or float elements, got %s",
                tn(elem));
        return scalar(TY_ANY);
    }
    type_t res = scalar(elem.kind);
    if (argc == 2) {
        type_t st = check_expr_expected(tc, node->items.items[1], res);
        if (st.kind != TY_ANY && st.kind != TY_INT && st.kind != TY_FLOAT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[1],
                    "sum()'s start must be an int or a float, got %s", tn(st));
            return scalar(TY_ANY);
        }
        if (st.kind == TY_FLOAT) {
            res = scalar(TY_FLOAT);
        }
        mark_widen(node->items.items[1], st, res);
    } else if (!tc->quiet) {
        velo_ast_node_t *lit = sum_zero_literal(tc, node, res.kind);
        if (lit == NULL || !ast_items_append(&node->items, lit)) {
            free(lit);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        check_expr(tc, lit);
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SUM);
    return res;
}

/* The element types sort() orders with a built-in `<`. */
static bool
list_sort_elem_ok(type_t e)
{
    return e.kind == TY_INT || e.kind == TY_FLOAT || e.kind == TY_STRING ||
           e.kind == TY_CHAR || e.kind == TY_BOOL;
}

/* The element types index / count / remove compare with a built-in `==`:
 * the scalars and str (an enum is its integer). */
static bool
list_eq_elem_ok(type_t e)
{
    return e.kind == TY_INT || e.kind == TY_FLOAT || e.kind == TY_STRING ||
           e.kind == TY_CHAR || e.kind == TY_BOOL || e.kind == TY_ENUM;
}

/* index(xs, x) / count(xs, x) -> int and remove(xs, x) -> None over a LIST,
 * the free forms of the methods (xs and x already checked). A struct element
 * has no built-in `==` here: it is refused by name. A helper of its own, so
 * check_call_builtin_containers stays within the checker's frame budget. */
static type_t
check_call_list_search(tc_t *tc, const velo_ast_node_t *node,
                       const velo_ast_node_t *callee, type_t xs, type_t v)
{
    bool is_remove = name_eq(callee, "remove");
    bool is_count = name_eq(callee, "count");
    if (xs.kind == TY_LIST && xs.elem != NULL &&
        !list_eq_elem_ok(deref_or_any(xs.elem))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() cannot compare a List[%s]: only int, float, str, char, "
                "bool and enum elements have an == yet (a struct with __eq__ "
                "comes with the sort(key=) step)",
                (int)callee->text_len, callee->text, tn(deref_or_any(xs.elem)));
    } else if (xs.kind == TY_LIST && xs.elem != NULL &&
               !assignable(v, deref_or_any(xs.elem))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() looks for %s in a list of %s", (int)callee->text_len,
                callee->text, tn(v), tn(deref_or_any(xs.elem)));
    } else if (is_remove) {
        check_mutation_root(tc, node->items.items[0], node); /* mut list */
    }
    if (xs.kind == TY_LIST && xs.elem != NULL) {
        mark_widen(node->items.items[1], v, deref_or_any(xs.elem));
    }
    record_call_kind(tc, node,
                     is_remove  ? VELO_AST_CALL_BUILTIN_LIST_REMOVE
                     : is_count ? VELO_AST_CALL_BUILTIN_LIST_COUNT
                                : VELO_AST_CALL_BUILTIN_LIST_INDEX);
    return is_remove ? scalar(TY_NONE) : scalar(TY_INT);
}

/* The refusal of sort() / sorted() (@p what) over elements of type @p et that
 * have no `<`, without a key=. */
static void
fail_cannot_order(tc_t *tc, const velo_ast_node_t *node, const char *what,
                  type_t et)
{
    tc_fail(
        tc, VELO_ERROR_LANG_TYPE, node,
        "%s() cannot order a List[%s]: its elements must order (a number, "
        "str, char, bytes or a tuple of those, an enum that is not @flags, a "
        "struct with __lt__, or a list of those), or pass key=",
        what, tn(et));
}

static bool sort_has_key(const velo_ast_node_t *node);
static type_t check_call_list_sort_key(tc_t *tc, const velo_ast_node_t *node,
                                       bool copy);

/* reverse(xs) / clear(xs) / sort(xs) / sort(xs, reverse) -> None. The scalar
 * element types sort natively; any other element that orders by `<` (a struct
 * with `__lt__`, a tuple, a list) and every `key=` go to the prelude's
 * `_sort_lt` / `_sort_key`. A helper of its own, so
 * check_call_builtin_containers stays within the checker's frame budget. */
static type_t
check_call_list_inplace(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee)
{
    bool is_sort = name_eq(callee, "sort");
    if (is_sort && sort_has_key(node)) {
        return check_call_list_sort_key(tc, node, false);
    }
    size_t max_args = is_sort ? 2 : 1;
    if (node->items.count < 1 || node->items.count > max_args) {
        if (is_sort) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sort() takes no argument but reverse=<bool>");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%.*s() takes no arguments",
                    (int)callee->text_len, callee->text);
        }
        return scalar(TY_NONE);
    }
    if (is_sort && node->items.count == 2 &&
        node->items.items[1]->kind == VELO_AST_KWARG) {
        /* the method form's `reverse=<bool>` becomes the second operand;
         * nothing has recorded the KWARG node yet, so freeing the emptied
         * wrapper is safe */
        velo_ast_node_t *kw = node->items.items[1];
        ((velo_ast_node_t *)node)->items.items[1] = kw->a;
        kw->a = NULL;
        velo_ast_free(kw);
    }
    type_t xs = check_expr(tc, node->items.items[0]);
    if (node->items.count == 2) {
        type_t rv = check_expr(tc, node->items.items[1]);
        if (rv.kind != TY_ANY && rv.kind != TY_BOOL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sort()'s reverse must be a bool, got %s", tn(rv));
        }
    }
    bool keyed_clear = !is_sort && (xs.kind == TY_SET || xs.kind == TY_DICT) &&
                       name_eq(callee, "clear");
    if (!keyed_clear && xs.kind != TY_ANY && xs.kind != TY_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s() requires a list%s, got %s", (int)callee->text_len,
                callee->text, name_eq(callee, "clear") ? ", set or dict" : "",
                tn(xs));
    } else if (is_sort && xs.kind == TY_LIST && xs.elem != NULL &&
               !list_sort_elem_ok(deref_or_any(xs.elem))) {
        type_t et = deref_or_any(xs.elem);
        if (!list_order_elem_ok(et)) {
            fail_cannot_order(tc, node, "sort", et);
            return scalar(TY_NONE);
        }
        check_mutation_root(tc, node->items.items[0], node);
        tc_arm_checked_arg(tc, node->items.items[0], xs);
        return call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(sort_lt),
                                   "_sort_lt");
    } else {
        /* a mut list, set or dict */
        check_mutation_root(tc, node->items.items[0], node);
    }
    record_call_kind(tc, node,
                     is_sort ? VELO_AST_CALL_BUILTIN_LIST_SORT
                     : name_eq(callee, "clear")
                         ? VELO_AST_CALL_BUILTIN_CLEAR
                         : VELO_AST_CALL_BUILTIN_LIST_REVERSE);
    return scalar(TY_NONE);
}

/* ---- builtins the prelude implements -------------------------------------
 * `zip` of two or three lists, `min`/`max` over one list (with `key=` and
 * `default=`) and `d.items()` are calls of private prelude helpers
 * (velo/lang/prelude.h): the checker renames the callee to the helper's
 * reserved alias and checks the call as an ordinary task call, so neither
 * backend learns the builtin. A re-check sees the helper and never re-enters
 * these arms. */

/* Rename the callee of @p node to the prelude helper @p alias / @p own and
 * check the call against the helper's signature. */
type_t
call_prelude_helper(tc_t *tc, const velo_ast_node_t *node, const char *alias,
                    const char *own)
{
    velo_ast_node_t *callee = node->a;
    const char *name = prelude_helper_callee(tc, alias, own);
    const tc_sig_t *sig =
        name != NULL ? sig_lookup(tc, name, (uint32_t)strlen(name)) : NULL;
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: %.*s() needs the prelude; load the program through "
                "the loader",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    callee->text = name;
    callee->text_len = (uint32_t)strlen(name);
    /* Now an ordinary task call: a method rewrite's builtin pin must not ride
     * onto a name that is no builtin (the helper's name resolves only to the
     * helper, and the AST reflect/reify round-trip refuses a pin on it). */
    callee->flag = false;
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

/* zip(a, b) / zip(a, b, c): the tuples of the lists' elements, up to the
 * shortest list, onto `_zip2` / `_zip3`. */
static type_t
check_call_zip(tc_t *tc, const velo_ast_node_t *node)
{
    size_t argc = node->items.count;
    for (size_t i = 0; i < argc; i++) {
        if (node->items.items[i]->kind == VELO_AST_KWARG) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "zip() takes no keyword arguments");
            return scalar(TY_ANY);
        }
    }
    if (argc != 2 && argc != 3) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "zip() takes two or three lists, got %zu arguments", argc);
        return scalar(TY_ANY);
    }
    /* Typed once, here: the helper's call reads each argument armed. */
    for (size_t i = 0; i < argc; i++) {
        type_t t = tc_check_arg_once(tc, node->items.items[i]);
        if (t.kind != TY_LIST && t.kind != TY_ANY) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                    "zip() argument %zu must be a list, got %s", i + 1, tn(t));
            return scalar(TY_ANY);
        }
    }
    return argc == 2 ? call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(zip2),
                                           "_zip2")
                     : call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(zip3),
                                           "_zip3");
}

/* Whether @p t is the prelude's ListIter[T] (an instantiation, or the generic
 * itself before monomorphization names the clone). */
static bool
is_prelude_list_iter(const tc_t *tc, type_t t)
{
    static const char name[] = "ListIter";
    const size_t n = sizeof name - 1;
    const velo_ast_node_t *d = t.sdecl;
    uint16_t pmod = 0;
    if (t.kind != TY_STRUCT || d == NULL || !tc_prelude_mod(tc, &pmod) ||
        d->mod_id != pmod) {
        return false;
    }
    const char *s =
        d->mono_clone && d->src_name != NULL ? d->src_name : d->text;
    size_t len =
        d->mono_clone && d->src_name != NULL ? d->src_name_len : d->text_len;
    return len >= n && memcmp(s, name, n) == 0 && (len == n || s[n] == '[');
}

/* next(it) on the ListIter of `iter(xs)`: rewritten in place to the method
 * call `it.next()` (`T ! StopIteration`), so neither backend learns `next`.
 * The callee IDENT becomes the ATTR, its receiver the argument. */
static type_t
check_call_next(tc_t *tc, const velo_ast_node_t *node)
{
    size_t argc = node->items.count;
    if (argc == 2 && node->items.items[1]->kind != VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "next(it, default) is not supported: match next(it) against "
                "StopIteration instead");
        return scalar(TY_ANY);
    }
    if (argc != 1 || node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "next() takes one iterator, the ListIter of iter(xs)");
        return scalar(TY_ANY);
    }
    /* Checked once, notes and all: the method call reads it armed. */
    type_t t = check_expr(tc, node->items.items[0]);
    if (tc->failed || t.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    if (!is_prelude_list_iter(tc, t)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "next() takes the ListIter of iter(xs) (a list's iterator), "
                "got %s",
                tn(t));
        return scalar(TY_ANY);
    }
    /* Safe under tc->quiet: a provisional type is only less resolved (TY_ANY
     * returned above), never another struct, so the rewrite is the final
     * one. */
    velo_ast_node_t *call = (velo_ast_node_t *)node;
    velo_ast_node_t *callee = call->a;
    callee->kind = VELO_AST_ATTR;
    callee->a = call->items.items[0];
    call->items.count = 0;
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, callee->a, t); /* the receiver, typed above */
    type_t r = check_call(tc, call);
    tc->narmed = mark;
    return r;
}

/* The prelude's iter(xs) takes a List only: name what else was passed in
 * iter's words rather than as a generic parameter mismatch. True when it
 * refused (tc->failed set); an accepted call is checked as a task call. */
static bool
refuse_iter_of_non_list(tc_t *tc, const velo_ast_node_t *node,
                        const velo_ast_node_t *callee)
{
    const tc_sig_t *sig = sig_lookup(tc, callee->text, callee->text_len);
    uint16_t pmod = 0;
    if (sig == NULL || sig->decl == NULL || !tc_prelude_mod(tc, &pmod) ||
        sig->decl->mod_id != pmod || node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        return false;
    }
    /* Typed once: the task call reads the armed type (tc_arm_checked_arg), so a
     * nested iter(...) argument is not checked again per level. */
    type_t t = check_expr(tc, node->items.items[0]);
    if (tc->failed || t.kind == TY_LIST || t.kind == TY_ANY) {
        tc_arm_checked_arg(tc, node->items.items[0], t);
        return tc->failed;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
            "iter() takes a List, got %s (iter of a str, dict or set is not "
            "supported: loop over it with `for`)",
            tn(t));
    return true;
}

/* d.items() -> List[Tuple[K, V]] in insertion order, onto `_dict_items` (the
 * method rewrite only, node->flag). */
static type_t
check_call_dict_items(tc_t *tc, const velo_ast_node_t *node)
{
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "items() takes no arguments");
        return scalar(TY_ANY);
    }
    type_t d = check_expr(tc, node->items.items[0]);
    if (d.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    if (d.kind != TY_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "items() requires a dict, got %s", tn(d));
        return scalar(TY_ANY);
    }
    tc_arm_checked_arg(tc, node->items.items[0], d);
    return call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(dict_items),
                               "_dict_items");
}

/* any(xs) / all(xs) over a List[bool], onto `_any` / `_all`. */
static type_t
check_call_any_all(tc_t *tc, const velo_ast_node_t *node, bool is_all)
{
    const char *what = is_all ? "all" : "any";
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() takes one List[bool]",
                what);
        return scalar(TY_ANY);
    }
    type_t xs = check_expr(tc, node->items.items[0]);
    if (xs.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    if (xs.kind != TY_LIST || xs.elem == NULL || xs.elem->kind != TY_BOOL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "%s() takes a List[bool], got %s", what, tn(xs));
        return scalar(TY_ANY);
    }
    tc_arm_checked_arg(tc, node->items.items[0], xs);
    return is_all
               ? call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(all), "_all")
               : call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(any),
                                     "_any");
}

/* Refuse a `key=` whose result does not order, here rather than inside the
 * helper's body: type @p kv against `(elem) -> any` first, notes off (the
 * helper's call checks it again, for real). */
static bool
min_max_key_orders(tc_t *tc, const velo_ast_node_t *kv, type_t elem,
                   const char *what)
{
    tc_sig_t *fs = tc_sig_push(tc);
    if (fs == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, kv, "out of memory");
        return false;
    }
    memset(fs, 0, sizeof *fs); /* not a compound literal: frame budget */
    fs->nparams = 1;
    fs->params[0] = elem;
    fs->ret = scalar(TY_ANY);
    type_t want = {.kind = TY_FUNC, .sig = intern_sig(tc, fs)};
    tc_sig_pop(tc);
    bool notes = tc->suppress_notes;
    tc->suppress_notes = true;
    type_t kt = check_expr_expected(tc, kv, want);
    tc->suppress_notes = notes;
    if (kt.kind == TY_FUNC && kt.sig != NULL &&
        (kt.sig->nparams != 1 || !assignable(elem, kt.sig->params[0]))) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, kv,
                "%s()'s key must take one %s, got %s", what, tn(elem), tn(kt));
        return false;
    }
    if (kt.kind == TY_FUNC && kt.sig != NULL && kt.sig->ret.kind != TY_ANY &&
        !list_order_elem_ok(kt.sig->ret)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, kv,
                "%s()'s key must return a value that orders (a number, str, "
                "char, bytes, a tuple of those, a struct with __lt__ or a "
                "list of those), got %s",
                what, tn(kt.sig->ret));
        return false;
    }
    return !tc->failed;
}

/* Refuse a `default=` that is not an element, in the builtin's words (typed
 * against the element first, notes off: the helper's call checks it again). */
static bool
min_max_default_fits(tc_t *tc, const velo_ast_node_t *dv, type_t elem,
                     const char *what)
{
    bool notes = tc->suppress_notes;
    tc->suppress_notes = true;
    type_t dt = check_expr_expected(tc, dv, elem);
    tc->suppress_notes = notes;
    if (dt.kind != TY_ANY && !assignable(dt, elem)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, dv,
                "%s()'s default must be %s, got %s", what, tn(elem), tn(dt));
        return false;
    }
    return !tc->failed;
}

/* Does the sort call carry a `key=` keyword? */
static bool
sort_has_key(const velo_ast_node_t *node)
{
    for (size_t i = 1; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind == VELO_AST_KWARG && name_eq(a, "key")) {
            return true;
        }
    }
    return false;
}

/* xs.sort(key=f, reverse=r) onto `_sort_key`: stable, f called once per
 * element. With @p copy, sorted(xs, key=f, reverse=r): the same rules onto
 * `_sorted` / `_sorted_lt` / `_sorted_key`, which leave xs alone. @p node is
 * the free form (xs, then the keywords). */
static type_t
check_call_list_sort_key(tc_t *tc, const velo_ast_node_t *node, bool copy)
{
    const char *what = copy ? "sorted" : "sort";
    bool seen_key = false;
    bool seen_rev = false;
    for (size_t i = 1; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        bool *seen = a->kind != VELO_AST_KWARG ? NULL
                     : name_eq(a, "key")       ? &seen_key
                     : name_eq(a, "reverse")   ? &seen_rev
                                               : NULL;
        if (seen == NULL || *seen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "%s() takes only the keyword arguments key= and "
                    "reverse=, each once",
                    what);
            return scalar(TY_NONE);
        }
        *seen = true;
    }
    type_t xs = check_expr(tc, node->items.items[0]);
    if (xs.kind == TY_ANY) {
        return copy ? scalar(TY_ANY) : scalar(TY_NONE);
    }
    if (xs.kind != TY_LIST || xs.elem == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() requires a list, got %s",
                what, tn(xs));
        return scalar(TY_NONE);
    }
    type_t et = deref_or_any(xs.elem);
    if (!seen_key && !list_sort_elem_ok(et) && !list_order_elem_ok(et)) {
        fail_cannot_order(tc, node, what, et);
        return scalar(TY_NONE);
    }
    for (size_t i = 1; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (name_eq(a, "key") && !min_max_key_orders(tc, a->a, et, what)) {
            return scalar(TY_NONE);
        }
        if (name_eq(a, "reverse")) {
            bool notes = tc->suppress_notes;
            tc->suppress_notes = true;
            type_t rv = check_expr(tc, a->a);
            tc->suppress_notes = notes;
            if (rv.kind != TY_ANY && rv.kind != TY_BOOL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "%s()'s reverse must be a bool, got %s", what, tn(rv));
                return scalar(TY_NONE);
            }
        }
    }
    if (!copy) {
        check_mutation_root(tc, node->items.items[0], node);
    }
    tc_arm_checked_arg(tc, node->items.items[0], xs);
    if (!copy) {
        return call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(sort_key),
                                   "_sort_key");
    }
    if (seen_key) {
        return call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(sorted_key),
                                   "_sorted_key");
    }
    return list_sort_elem_ok(et)
               ? call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(sorted),
                                     "_sorted")
               : call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(sorted_lt),
                                     "_sorted_lt");
}

/* sorted(xs, ...): one list, then sort()'s keywords. */
static type_t
check_call_sorted(tc_t *tc, const velo_ast_node_t *node)
{
    if (node->items.count < 1 || node->items.items[0]->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "sorted() takes a list, then only the keyword arguments key= "
                "and reverse=");
        return scalar(TY_NONE);
    }
    return check_call_list_sort_key(tc, node, true);
}

/* The tuple type (str, str, str) of `s.partition(sep)`. */
static type_t
partition_type(tc_t *tc)
{
    const type_t *s = intern(tc, scalar(TY_STRING));
    const type_t *parts[3] = {s, s, s};
    return s == NULL ? scalar(TY_ANY) : tuple_of_n(tc, parts, 3);
}

/* Is @p t a tuple whose members are all str (the argument `startswith` and
 * `endswith` take beside a plain str)? */
static bool
str_tuple_type(type_t t)
{
    if (t.kind != TY_TUPLE || t.nelems < 1 || t.elems == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < t.nelems; i++) {
        if (t.elems[i] == NULL || t.elems[i]->kind != TY_STRING) {
            return false;
        }
    }
    return true;
}

/* The str methods the prelude implements: `s.partition(sep)` /
 * `s.rpartition(sep)` -> Tuple[str, str, str], and `s.startswith(t)` /
 * `s.endswith(t)` when t is ANY tuple of str (a literal, a name or a call:
 * the helper takes it as an argument, so it is evaluated once and its arity
 * is static). A startswith with a plain str stays a native: *handled false. */
type_t
check_call_str_prelude(tc_t *tc, const velo_ast_node_t *node,
                       const velo_ast_node_t *callee, bool *handled)
{
    *handled = false;
    bool part = name_eq(callee, "partition") || name_eq(callee, "rpartition");
    bool starts = name_eq(callee, "startswith");
    if (!part && !starts && !name_eq(callee, "endswith")) {
        return scalar(TY_ANY);
    }
    const char *what = (const char *)callee->text;
    if (node->items.count != 1 ||
        node->items.items[0]->kind == VELO_AST_KWARG) {
        if (part) {
            *handled = true;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes one str separator", (int)callee->text_len,
                    what);
            return partition_type(tc);
        }
        return scalar(TY_ANY);
    }
    velo_ast_node_t *arg = node->items.items[0];
    bool notes = tc->suppress_notes;
    tc->suppress_notes = true;
    type_t at = check_expr(tc, arg);
    tc->suppress_notes = notes;
    if (!part && !str_tuple_type(at)) {
        if (at.kind != TY_TUPLE) {
            return scalar(TY_ANY);
        }
        *handled = true;
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "%.*s() takes a str or a tuple of str, got %s",
                (int)callee->text_len, what, tn(at));
        return scalar(TY_BOOL);
    }
    *handled = true;
    if (part && at.kind != TY_STRING && at.kind != TY_ANY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "%.*s() takes a str separator, got %s", (int)callee->text_len,
                what, tn(at));
        return partition_type(tc);
    }
    if (part && arg->kind == VELO_AST_STRING && arg->text_len == 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%.*s()'s separator must not be empty", (int)callee->text_len,
                what);
        return partition_type(tc);
    }
    if (tc->quiet) { /* the provisional pass must not splice */
        return part ? partition_type(tc) : scalar(TY_BOOL);
    }
    if (!splice_method_receiver(tc, (velo_ast_node_t *)node,
                                scalar(TY_STRING))) {
        return scalar(TY_ANY);
    }
    const char *alias =
        name_eq(callee, "partition")    ? VELO_PRELUDE_HELPER(partition)
        : name_eq(callee, "rpartition") ? VELO_PRELUDE_HELPER(rpartition)
        : starts                        ? VELO_PRELUDE_HELPER(starts_any)
                                        : VELO_PRELUDE_HELPER(ends_any);
    const char *own = name_eq(callee, "partition")    ? "_partition"
                      : name_eq(callee, "rpartition") ? "_rpartition"
                      : starts                        ? "_starts_any"
                                                      : "_ends_any";
    return call_prelude_helper(tc, node, alias, own);
}

/* `min(a, b, ...)` / `max(...)` over values of one ordered enum (not
 * `@flags`): the arguments become the one list `[a, b, ...]`, so the call
 * takes the list path (the enum orders by value). Every argument is checked
 * ONCE: a first argument that is no such enum is handed, typed, to the
 * numeric builtin (tc_arm_checked_arg), and the list is handed, typed, to the
 * list path, so a nested min/max stays linear. Returns 0 (not an enum call),
 * 1 (rewritten), or -1: failed, or a quiet check answered @p *quiet_ty. */
static int
min_max_enum_args(tc_t *tc, velo_ast_node_t *node, bool is_max,
                  type_t *quiet_ty)
{
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind == VELO_AST_UNARY && a->op == VELO_TOK_STAR) {
            return 0; /* a `*` spread: the builtin's own business */
        }
    }
    const velo_ast_node_t *a0 = node->items.items[0];
    type_t t0 = check_expr(tc, a0);
    if (tc->failed) {
        return -1;
    }
    if (t0.kind == TY_ANY) {
        /* An untyped first argument (a provisional pass's self call): the
         * others decide, each checked once here. An ordered enum among them
         * makes the call that enum's (nothing rewritten: the real pass
         * does); else a provisional pass answers ANY, and a real one meets
         * the numeric builtin, where an untyped argument is an error. */
        const velo_ast_node_t *ed = NULL;
        bool mixed = false;
        for (size_t i = 1; i < node->items.count && !tc->failed; i++) {
            type_t t = check_expr(tc, node->items.items[i]);
            if (t.kind == TY_ANY) {
                continue;
            }
            if (!enum_ordered_pair(t, t) || (ed != NULL && t.sdecl != ed)) {
                mixed = true;
            } else {
                ed = t.sdecl;
            }
        }
        ed = mixed ? NULL : ed;
        if (tc->failed) {
            return -1;
        }
        if (ed != NULL) {
            *quiet_ty = enum_type(ed);
            return -1;
        }
        return tc->quiet ? -1 : 0;
    }
    if (!enum_ordered_pair(t0, t0)) {
        tc_arm_checked_arg(tc, a0, t0);
        return 0;
    }
    for (size_t i = 1; i < node->items.count; i++) {
        type_t t = check_expr(tc, node->items.items[i]);
        if (tc->failed) {
            return -1;
        }
        if (t.kind != TY_ENUM || t.sdecl != t0.sdecl) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[i],
                    "%s() over %s needs every argument %s, got %s",
                    is_max ? "max" : "min", tn(t0), tc_a(tn(t0)), tn(t));
            return -1;
        }
    }
    if (tc->quiet) {
        *quiet_ty = t0;
        return -1;
    }
    velo_ast_node_t *lst = derive_node(VELO_AST_LIST, node);
    const type_t *elem = elem_ptr(tc, t0);
    if (lst == NULL || elem == NULL) {
        velo_ast_free(lst);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return -1;
    }
    lst->items = node->items;
    node->items = (velo_ast_list_t){0};
    if (!ast_items_append(&node->items, lst)) {
        node->items = lst->items;
        lst->items = (velo_ast_list_t){0};
        velo_ast_free(lst);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return -1;
    }
    const type_t lt = {.kind = TY_LIST, .elem = elem};
    record_node_type(tc, lst, lt);
    tc_arm_checked_arg(tc, lst, lt);
    return 1;
}

/* min(xs) / max(xs) over a list, optionally with `key=f` and `default=d`,
 * onto `_min_max`, `_min_max_key`, `_min_max_or` or `_min_max_key_or` with a
 * trailing `is_max=` keyword. The numeric forms (`min(a, b)`, `min(n)`) are
 * left to the native builtin: *handled stays false, with the one argument
 * already typed (tc_arm_checked_arg). */
static type_t
check_call_min_max(tc_t *tc, velo_ast_node_t *node, bool is_max, bool *handled)
{
    const char *what = is_max ? "max" : "min";
    size_t npos = 0;
    bool has_key = false;
    bool has_default = false;
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind != VELO_AST_KWARG) {
            npos++;
            continue;
        }
        bool *seen = name_eq(a, "key")       ? &has_key
                     : name_eq(a, "default") ? &has_default
                                             : NULL;
        *handled = true;
        if (seen == NULL || *seen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    seen == NULL ? "%s() got an unexpected keyword argument "
                                   "'%.*s'"
                                 : "%s() got keyword argument '%.*s' twice",
                    what, (int)a->text_len, a->text);
            return scalar(TY_ANY);
        }
        *seen = true;
    }
    bool kw = has_key || has_default;
    type_t quiet_ty = scalar(TY_ANY);
    if (npos >= 2 && !kw) {
        int r = min_max_enum_args(tc, node, is_max, &quiet_ty);
        if (r < 0) {
            *handled = true;
            return quiet_ty;
        }
        if (r == 0) {
            return scalar(TY_ANY); /* the numeric builtin, arg 0 typed */
        }
        npos = 1;
    }
    if (npos != 1) {
        if (kw) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s() with key= or default= takes one list", what);
        }
        return scalar(TY_ANY);
    }
    type_t xs = check_expr(tc, node->items.items[0]);
    if (!kw && xs.kind != TY_LIST) {
        tc_arm_checked_arg(tc, node->items.items[0], xs);
        return scalar(TY_ANY);
    }
    *handled = true;
    if (xs.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    if (xs.kind != TY_LIST || xs.elem == NULL ||
        (!has_key && !list_order_elem_ok(*xs.elem))) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
            "%s() needs a list whose elements order (a number, str, "
            "char, bytes or a tuple of those, an enum that is not @flags, a "
            "struct with __lt__, or a list of those), got %s",
            what, tn(xs));
        return scalar(TY_ANY);
    }
    for (size_t i = 1; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (name_eq(a, "key") &&
            !min_max_key_orders(tc, a->a, *xs.elem, what)) {
            return scalar(TY_ANY);
        }
        if (name_eq(a, "default") &&
            !min_max_default_fits(tc, a->a, *xs.elem, what)) {
            return scalar(TY_ANY);
        }
    }
    /* Safe under tc->quiet: reached only after every refusal returned, and
     * the rewrite does not depend on a provisional type. */
    velo_ast_node_t *flag = derive_named(VELO_AST_KWARG, node, "is_max", 6);
    velo_ast_node_t *lit = derive_node(VELO_AST_BOOL, node);
    if (flag == NULL || lit == NULL || !ast_items_append(&node->items, flag)) {
        velo_ast_free(flag);
        velo_ast_free(lit);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    lit->flag = is_max;
    flag->a = lit;
    tc_arm_checked_arg(tc, node->items.items[0], xs);
    if (has_key) {
        return has_default
                   ? call_prelude_helper(tc, node,
                                         VELO_PRELUDE_HELPER(min_max_key_or),
                                         "_min_max_key_or")
                   : call_prelude_helper(tc, node,
                                         VELO_PRELUDE_HELPER(min_max_key),
                                         "_min_max_key");
    }
    return has_default
               ? call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(min_max_or),
                                     "_min_max_or")
               : call_prelude_helper(tc, node, VELO_PRELUDE_HELPER(min_max),
                                     "_min_max");
}

/* open(path[, mode][, perm=n]) -> File ! IoError. A mode that is a literal
 * is read here (velo_lang_file_open_mode_parse, the runtime's own reading),
 * so a bad one, and `perm=` beside "r", are compile errors; a computed mode
 * or perm is the runtime's to fault on. `perm=` is rewritten to the third
 * positional operand (the `sum(start=)` precedent) and the call stamped
 * VELO_AST_CALL_BUILTIN_OPEN_PERM, which is how a later check of the same
 * tree tells the rewrite from a third positional written in the source (or
 * built by a macro), refused so a Python reader's `open(p, "w", 1)`
 * (buffering) never means a permission. */
static type_t
check_call_open(tc_t *tc, velo_ast_node_t *node)
{
    size_t argc = node->items.count;
    for (size_t i = 0; i < argc; i++) {
        velo_ast_node_t *kw = node->items.items[i];
        if (kw->kind != VELO_AST_KWARG) {
            continue;
        }
        if (kw->text_len != 4 || memcmp(kw->text, "perm", 4) != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "open() only accepts the 'perm' keyword argument");
            return scalar(TY_ANY);
        }
        if (i != 2 || argc != 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "open(perm=) follows a path and a mode that creates: "
                    "open(p, \"x\", perm=0o600)");
            return scalar(TY_ANY);
        }
        /* Nothing has recorded the KWARG node yet (this is the call's first
         * check), so freeing the emptied wrapper directly is safe. */
        node->items.items[i] = kw->a;
        kw->a = NULL;
        velo_ast_free(kw);
        /* Stamped directly, not through record_call_kind: the rewrite may
         * happen in a quiet check, and every later check must see it. */
        node->aux = (int32_t)VELO_AST_CALL_BUILTIN_OPEN_PERM;
    }
    if (argc < 1 || argc > 3) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "open() takes a path, an optional mode and perm=, got %zu "
                "argument(s)",
                argc);
        return scalar(TY_ANY);
    }
    if (argc == 3 && node->aux != (int32_t)VELO_AST_CALL_BUILTIN_OPEN_PERM) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[2],
                "open()'s permission is the perm= keyword: "
                "open(p, \"x\", perm=0o600)");
        return scalar(TY_ANY);
    }
    type_t pt = check_expr(tc, node->items.items[0]);
    if (!tc->failed && pt.kind != TY_ANY && pt.kind != TY_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "open() requires a str path, "
                "got %s",
                tn(pt));
    }
    velo_lang_open_mode_t mode = VELO_LANG_OPEN_READ;
    bool mode_known = true;
    if (argc >= 2 && !tc->failed) {
        const velo_ast_node_t *mn = node->items.items[1];
        type_t mt = check_expr(tc, mn);
        if (!tc->failed && mt.kind != TY_ANY && mt.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, mn,
                    "open()'s mode must be a str, got %s", tn(mt));
        }
        mode_known = mn->kind == VELO_AST_STRING;
        if (mode_known && !tc->failed) {
            char *lit = NULL;
            size_t llen = 0;
            if (!velo_lang_string_unescape(mn->text, mn->text_len, &lit,
                                           &llen)) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, mn, "out of memory");
                return scalar(TY_ANY);
            }
            mode = velo_lang_file_open_mode_parse(lit, llen);
            if (mode == VELO_LANG_OPEN_BAD) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, mn,
                        "open() mode must be \"r\", \"w\", \"a\", \"x\", "
                        "\"r+\", \"w+\", \"a+\" or \"x+\", got \"%.*s\"",
                        (int)llen, lit);
            }
            free(lit);
        }
    }
    if (argc == 3 && !tc->failed) {
        const velo_ast_node_t *pn = node->items.items[2];
        type_t permt = check_expr(tc, pn);
        int64_t perm = 0;
        if (!tc->failed && permt.kind != TY_ANY && permt.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pn,
                    "open(perm=) requires an int, got %s", tn(permt));
        } else if (!tc->failed && mode_known &&
                   !velo_lang_open_mode_creates(mode)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pn,
                    "open(perm=) is the permission of a file the open "
                    "creates; mode \"%s\" creates none",
                    mode == VELO_LANG_OPEN_READ_PLUS ? "r+" : "r");
        } else if (!tc->failed && pn->kind == VELO_AST_INT &&
                   (!velo_lang_parse_int_literal(pn->text, pn->text_len,
                                                 &perm) ||
                    perm < 0 || perm > VELO_LANG_OPEN_PERM_MAX)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pn,
                    "open(perm=) must be within 0o0..0o777, got %.*s",
                    (int)pn->text_len, pn->text);
        }
    }
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    return native_ret_eu(tc, node, TY_FILE, "IoError", "path");
}

type_t
check_call_builtin_containers(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *callee, bool shadowed,
                              bool *handled)
{
    *handled = false;
    {
        type_t bulk = tc_set_bulk_call(tc, node, callee, shadowed, handled);
        if (*handled) {
            return bulk;
        }
    }
    if (!shadowed && name_eq(callee, "sum")) {
        *handled = true;
        return check_call_sum(tc, (velo_ast_node_t *)node);
    }
    if (!shadowed && name_eq(callee, "open")) {
        *handled = true;
        return check_call_open(tc, (velo_ast_node_t *)node);
    }
    if (node->flag && name_eq(callee, "items")) {
        *handled = true;
        return check_call_dict_items(tc, node);
    }
    if (!shadowed && (name_eq(callee, "any") || name_eq(callee, "all"))) {
        *handled = true;
        return check_call_any_all(tc, node, name_eq(callee, "all"));
    }
    if (!shadowed && !node->flag && name_eq(callee, "sorted")) {
        *handled = true;
        return check_call_sorted(tc, node);
    }
    if (!shadowed && name_eq(callee, "zip")) {
        *handled = true;
        return check_call_zip(tc, node);
    }
    if (shadowed && !node->flag && name_eq(callee, "iter") &&
        refuse_iter_of_non_list(tc, node, callee)) {
        *handled = true;
        return scalar(TY_ANY);
    }
    if (!shadowed && !node->flag && name_eq(callee, "next")) {
        *handled = true;
        return check_call_next(tc, node);
    }
    if (!shadowed && (name_eq(callee, "min") || name_eq(callee, "max"))) {
        type_t r = check_call_min_max(tc, (velo_ast_node_t *)node,
                                      name_eq(callee, "max"), handled);
        if (*handled) {
            return r;
        }
    }
    if ((!shadowed || node->flag) && callee->text_len == 6 &&
        memcmp(callee->text, "append", 6) == 0) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "append() takes a list and a value");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        /* The list's element type is the value's EXPECTED type:
         * `fs.append(lambda n: n + 1)` on a `List[(int) -> int]` infers the
         * lambda's parameter from it, and `ss.append(Circle(1) if c else
         * Square(2))` on a `List[Shape]` types its conditional against the
         * sum -- exactly as `fs: List[(int) -> int] = [lambda n: …]` and
         * `xs[i] = v` already flow theirs. */
        type_t v = xs.kind == TY_LIST && xs.elem != NULL
                       ? check_expr_expected(tc, node->items.items[1],
                                             deref_or_any(xs.elem))
                       : check_expr(tc, node->items.items[1]);
        if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "append() requires a list, got %s", tn(xs));
        } else if (xs.kind == TY_LIST && xs.elem != NULL &&
                   !assignable(v, deref_or_any(xs.elem))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot append %s to a list of %s", tn(v),
                    tn(deref_or_any(xs.elem)));
        } else {
            check_mutation_root(tc, node->items.items[0], node); /* mut list */
            tc_check_store_frozen(tc, node->items.items[0],
                                  node->items.items[1], v, NULL, node); /* D7 */
        }
        /* Widen an int appended to a List[float] so the stored slot holds a
         * float tag (Phase 2 of the de-box). */
        if (xs.kind == TY_LIST && xs.elem != NULL) {
            mark_widen(node->items.items[1], v, deref_or_any(xs.elem));
        }
        /* Tag for the C backend (recording check only): append has its own
         * check branch, so it never reaches the generic native-builtin tagger.
         */
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_APPEND);
        *handled = true;
        return scalar(TY_NONE);
    }
    /* insert(xs, i, v) -> None: the free form of xs.insert(i, v) (method
     * rewrite only). Python's rule: i clamps into [0, len] and a negative i
     * counts from the end, so the call never faults. */
    if ((!shadowed || node->flag) && name_eq(callee, "insert")) {
        if (node->items.count != 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "insert() takes an index and a value");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        type_t at = check_expr(tc, node->items.items[1]);
        type_t v = xs.kind == TY_LIST && xs.elem != NULL
                       ? check_expr_expected(tc, node->items.items[2],
                                             deref_or_any(xs.elem))
                       : check_expr(tc, node->items.items[2]);
        if (at.kind != TY_ANY && at.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "insert()'s index must be an int, got %s", tn(at));
        } else if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "insert() requires a list, got %s", tn(xs));
        } else if (xs.kind == TY_LIST && xs.elem != NULL &&
                   !assignable(v, deref_or_any(xs.elem))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot insert %s into a list of %s", tn(v),
                    tn(deref_or_any(xs.elem)));
        } else {
            check_mutation_root(tc, node->items.items[0], node); /* mut list */
            tc_check_store_frozen(tc, node->items.items[0],
                                  node->items.items[2], v, NULL, node);
        }
        if (xs.kind == TY_LIST && xs.elem != NULL) {
            mark_widen(node->items.items[2], v, deref_or_any(xs.elem));
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_LIST_INSERT);
        *handled = true;
        return scalar(TY_NONE);
    }
    /* extend(xs, ys) -> None: the free form of xs.extend(ys) (method
     * rewrite only). ys is a List of xs's own element type; a list of any
     * other iterable is spelled with a comprehension, `[v for v in it]`. */
    if ((!shadowed || node->flag) && name_eq(callee, "extend")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "extend() takes one list");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        type_t ys = xs.kind == TY_LIST && xs.elem != NULL
                        ? check_expr_expected(tc, node->items.items[1], xs)
                        : check_expr(tc, node->items.items[1]);
        if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "extend() requires a list, got %s", tn(xs));
        } else if (ys.kind != TY_ANY && ys.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "extend() takes a List, got %s (build one with a "
                    "comprehension: [v for v in ...])",
                    tn(ys));
        } else if (xs.kind == TY_LIST && !assignable(ys, xs)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "cannot extend %s with %s",
                    tn(xs), tn(ys));
        } else {
            check_mutation_root(tc, node->items.items[0], node); /* mut list */
            if (ys.kind == TY_LIST && ys.elem != NULL) {
                /* D6: each element lands in the list, as an append of it. */
                tc_check_store_frozen(tc, node->items.items[0],
                                      node->items.items[1],
                                      deref_or_any(ys.elem), &ys, node);
            }
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_LIST_EXTEND);
        *handled = true;
        return scalar(TY_NONE);
    }
    /* pop(xs) / pop(xs, i) -> the list's last element / the element at i,
     * shrinking it (the free form of xs.pop() / xs.pop(i), reached only via
     * the method rewrite — node->flag; the guard above rejects a raw user
     * call). Faults on an empty list, and on an i that misses, at runtime. */
    if ((!shadowed || node->flag) && name_eq(callee, "pop")) {
        if (node->items.count < 1 || node->items.count > 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "pop() takes no argument, an index, or a key and a "
                    "default");
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        if (xs.kind == TY_SET || xs.kind == TY_DICT) {
            *handled = true;
            return check_call_keyed_pop(tc, node, xs);
        }
        if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "pop() requires a list, set or dict, got %s", tn(xs));
            *handled = true;
            return scalar(TY_ANY);
        }
        if (node->items.count == 3) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a list's pop() takes no argument or an index");
            *handled = true;
            return scalar(TY_ANY);
        }
        if (node->items.count == 2) {
            type_t at = check_expr(tc, node->items.items[1]);
            if (at.kind != TY_ANY && at.kind != TY_INT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "pop()'s index must be an int, got %s", tn(at));
                *handled = true;
                return scalar(TY_ANY);
            }
        }
        check_mutation_root(tc, node->items.items[0], node); /* mut list */
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_POP);
        *handled = true;
        return deref_or_any(xs.elem);
    }
    if (node->flag && node->items.count == 2) {
        type_t lt = tc_list_ops_call(tc, node, callee, handled);
        if (*handled) {
            return lt;
        }
    }
    /* discard(s, x) -> None and popitem(d) -> Tuple[K, V]: the free forms of
     * the Set and Dict methods (method rewrite only, node->flag). */
    if (node->flag && name_eq(callee, "discard")) {
        *handled = true;
        return check_call_set_discard(tc, node);
    }
    if (node->flag && name_eq(callee, "popitem")) {
        *handled = true;
        return check_call_dict_popitem(tc, node);
    }
    /* reverse(xs) / clear(x) / sort(xs) / sort(xs, reverse) -> None: the
     * free forms of the in-place methods (method rewrite only); clear also
     * takes a Set or a Dict. */
    if ((!shadowed || node->flag) &&
        (name_eq(callee, "reverse") || name_eq(callee, "clear") ||
         name_eq(callee, "sort"))) {
        *handled = true;
        return check_call_list_inplace(tc, node, callee);
    }
    /* index(xs, x) / count(xs, x) -> int: the free forms of the list methods
     * (method rewrite only, which tags the call first; a str's index / count
     * are natives and never reach here). */
    if (node->flag && (node->aux == VELO_AST_CALL_BUILTIN_LIST_INDEX ||
                       node->aux == VELO_AST_CALL_BUILTIN_LIST_COUNT)) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() takes the element to look for",
                    (int)callee->text_len, callee->text);
            *handled = true;
            return scalar(TY_INT);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        type_t v = check_expr(tc, node->items.items[1]);
        *handled = true;
        if (xs.kind != TY_ANY && xs.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() requires a list, got %s", (int)callee->text_len,
                    callee->text, tn(xs));
            return scalar(TY_INT);
        }
        return check_call_list_search(tc, node, callee, xs, v);
    }
    /* remove(s, x) -> None: the free form of s.remove(x) (method rewrite
     * only). Faults at runtime when x is not in the set — Python's
     * set.remove contract. */
    if ((!shadowed || node->flag) && name_eq(callee, "remove")) {
        if (node->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "remove() takes the element to remove");
            *handled = true;
            return scalar(TY_NONE);
        }
        type_t st = check_expr(tc, node->items.items[0]);
        type_t v = check_expr(tc, node->items.items[1]);
        if (st.kind == TY_LIST) {
            *handled = true;
            return check_call_list_search(tc, node, callee, st, v);
        }
        if (st.kind != TY_ANY && st.kind != TY_SET) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "remove() requires a set or a list, got %s", tn(st));
        } else if (st.kind == TY_SET && st.elem != NULL &&
                   !assignable(v, deref_or_any(st.elem))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "cannot remove %s from a set of %s", tn(v),
                    tn(deref_or_any(st.elem)));
        } else {
            check_mutation_root(tc, node->items.items[0], node); /* mut set */
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SET_REMOVE);
        *handled = true;
        return scalar(TY_NONE);
    }
    /* copy(x) -> the type of x: the free form of x.copy() (the
     * method rewrite only -- node->flag, the arm above rejects a raw user
     * call). check_call_method_copy already vetted the receiver KIND; this is
     * the one place the call is TAGGED, which both backends read back. */
    if (node->flag && name_eq(callee, "copy")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "copy() takes no arguments");
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_COPY);
        *handled = true;
        return xs;
    }
    /* deepcopy(x) -> the type of x: the free form of x.deepcopy():
     * the method rewrite only (node->flag). check_call_method_deepcopy
     * vetted the receiver kind and its members; this TAGS the call. */
    if (node->flag && name_eq(callee, "deepcopy")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "deepcopy() takes no arguments");
            *handled = true;
            return scalar(TY_ANY);
        }
        type_t xs = check_expr(tc, node->items.items[0]);
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_DEEPCOPY);
        *handled = true;
        return xs;
    }
    {
        bool arm_handled = false;
        type_t arm_r = check_call_builtin_dict_set(tc, node, callee, shadowed,
                                                   &arm_handled);
        if (arm_handled) {
            *handled = true;
            return arm_r;
        }
    }
    return scalar(TY_ANY);
}

/* The bespoke `timeout=<duration>` arm of a `read_tls`/`write_tls` call --
 * and of a `handshake_tls(c, timeout=...)` call (see
 * the long comment at its flat-call site in check_call_special_forms),
 * factored so EVERY spelling of the operation takes it: the canonical bare
 * name, an alias (`from tls import read_tls_bytes as rb`) and a dotted module
 * call (`tls.read_tls_bytes(...)`) alike (the OPERATION decides,
 * never the spelling). @p tsig is the callee already resolved by the caller
 * (NULL = unresolved -> not handled). GENUINE means the declaration is a
 * body-less `@native` bound to the TLS read/write park kind (a user's own
 * shadow or an unrelated task is left to the ordinary path). Sets *handled. */
type_t
check_tls_timed_call(tc_t *tc, const velo_ast_node_t *node,
                     const velo_ast_node_t *callee, const tc_sig_t *tsig,
                     bool *handled)
{
    *handled = false;
    int tnat = tsig != NULL && tsig->decl != NULL && tsig->decl->b == NULL
                   ? velo_lang_meta_native_index(tsig->decl)
                   : -1;
    velo_nat_park_t tpk =
        tnat >= 0 ? velo_lang_native_at(tnat)->park : VELO_NAT_PARK_NONE;
    /* The operation's own operand count: 2 for read/write (session +
     * max/data), 1 for handshake (the session alone). A timed
     * call is exactly that many operands plus the one `timeout=` keyword. */
    size_t base = velo_nat_park_timed_operands(tpk);
    if (base == 0 || node->items.count != base + 1 ||
        tsig->nparams != (int)base) {
        return scalar(TY_ANY);
    }
    /* Diagnostics name the callee as WRITTEN (`rb() ...`); runtime faults name
     * the operation (VM and native alike). The split is deliberate. */
    {
        for (size_t i = 0; i < base; i++) {
            type_t ci = check_expr(tc, node->items.items[i]);
            if (!assignable(ci, tsig->params[i])) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%.*s() requires %s, got %s", (int)callee->text_len,
                        callee->text, tc_a(tn(tsig->params[i])), tn(ci));
            }
        }
        const velo_ast_node_t *kw = node->items.items[base];
        if (kw->kind != VELO_AST_KWARG || kw->text_len != 7 ||
            memcmp(kw->text, "timeout", 7) != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                    "%.*s() only accepts the 'timeout' keyword argument",
                    (int)callee->text_len, callee->text);
        } else {
            tc_check_timeout(tc, kw, callee);
        }
        record_call_kind(tc, node, VELO_AST_CALL_USER_TASK);
        record_resolved_decl(tc, node, tsig->decl);
        *handled = true;
        return tsig->ret;
    }
}

/* A fresh CALL node `str(<arg>)` at @p arg's position that BORROWS @p arg as
 * its sole item (the caller overwrites the slot that owned it). NULL on OOM. */
velo_ast_node_t *
wrap_in_str_call(tc_t *tc, const velo_ast_node_t *arg)
{
    const char *lex =
        velo_ast_own_text((velo_ast_node_t *)tc->program, "str", 3);
    velo_ast_node_t *call = calloc(1, sizeof(*call));
    velo_ast_node_t *callee = calloc(1, sizeof(*callee));
    if (lex == NULL || call == NULL || callee == NULL ||
        !ast_items_append(&call->items, (velo_ast_node_t *)arg)) {
        free(call);
        free(callee);
        return NULL;
    }
    call->kind = VELO_AST_CALL;
    callee->kind = VELO_AST_IDENT;
    callee->text = lex;
    callee->text_len = 3;
    call->a = callee;
    velo_ast_pin_builtin_callee(callee);
    call->aux = -1;
    callee->aux = -1;
    call->line = callee->line = arg->line;
    call->col = callee->col = arg->col;
    call->mod_id = callee->mod_id = arg->mod_id;
    return call;
}
