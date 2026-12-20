/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_mock.c
 * @brief Checker: `testing.Mock[P]`, a recording fake synthesized per
 *        protocol (docs/testing-dream.md L2, DEC-TEST-6, -31, -32).
 *
 * `Mock` is a plain marker struct in the `testing` module. Where an
 * annotation or a construction names `Mock[P]` for a protocol `P`, the
 * checker mints three ordinary structs in P's module, written as velo source
 * and parsed: `Mock[P].calls` (a List per slot of its arguments, a bare type
 * for one, a Tuple for several, a count for none), `Mock[P].returns` (a List
 * per slot of its result, a fallible slot's `T ! E` included; a None slot has
 * none) and `Mock[P]` itself (`calls`, `returns`, `order`, and one method per
 * slot that records the call and answers the next scripted return, faulting
 * past the script). The use is then retargeted at the minted name, so
 * neither backend learns that Mock exists: a mock is one more satisfier of P.
 */

#include "velo/lang/typecheck_mock.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_frozen.h" /* tc_type_freezable */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* item_macro_set_mod_ids */

/* The placeholder type names the template writes: `__MkA<slot>_<param>` a
 * slot's parameter, `__MkR<slot>` its return; `__MkC` / `__MkS` / `__MkM` the
 * three minted structs. */
#define MK_PH "__Mk"
#define MK_PH_LEN 4

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    bool oom;
} mk_buf_t;

static void
mk_put(mk_buf_t *b, const char *fmt, ...)
{
    if (b->oom) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        b->oom = true;
        va_end(ap2);
        return;
    }
    if (b->len + (size_t)n + 1 > b->cap) {
        size_t ncap = (b->cap == 0 ? 1024 : b->cap * 2) + (size_t)n;
        char *g = realloc(b->buf, ncap);
        if (g == NULL) {
            b->oom = true;
            va_end(ap2);
            return;
        }
        b->buf = g;
        b->cap = ncap;
    }
    (void)vsnprintf(b->buf + b->len, b->cap - b->len, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
}

/* Is @p sd testing's `Mock` marker: a field-less, method-less struct named
 * `Mock` in a module imported as `testing`? */
static bool
mock_is_marker(const tc_t *tc, const velo_ast_node_t *sd)
{
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->text_len != 4 ||
        memcmp(sd->text, "Mock", 4) != 0 || sd->items.count != 0 ||
        (sd->b != NULL && sd->b->items.count != 0)) {
        return false;
    }
    const char *mod = NULL;
    uint32_t mlen = 0;
    return mod_qualifier(tc, sd->mod_id, &mod, &mlen) && mlen == 7 &&
           memcmp(mod, "testing", 7) == 0;
}

/* The module a qualified reference's base names: an expression's IDENT
 * (`svc.Up`) or a dotted annotation's TYPE qualifier, as
 * ty_from_annotation_impl resolves it. -1 when none. */
static int
mock_module_of(tc_t *tc, const velo_ast_node_t *base)
{
    if (base != NULL && base->kind == VELO_AST_TYPE) {
        return base->mono_clone ? (int)base->import_from
                                : module_lookup(tc, base->text, base->text_len);
    }
    return tc_module_base(tc, base);
}

/* The marker a `Mock` / `testing.Mock` reference names, or NULL. */
static const velo_ast_node_t *
mock_marker_of(tc_t *tc, const velo_ast_node_t *name)
{
    const velo_ast_node_t *sd = NULL;
    if (name->kind == VELO_AST_IDENT ||
        (name->kind == VELO_AST_TYPE && name->a == NULL)) {
        sd = struct_lookup(tc, name->text, name->text_len);
    } else if (name->kind == VELO_AST_ATTR ||
               (name->kind == VELO_AST_TYPE && name->a != NULL)) {
        int mmod = mock_module_of(tc, name->a);
        if (mmod >= 0) {
            sd = module_member_struct(tc, mmod, name->text, name->text_len);
        }
    }
    return mock_is_marker(tc, sd) ? sd : NULL;
}

/* The protocol @p arg (a type annotation or an expression naming one)
 * resolves to, or NULL. */
static const velo_ast_node_t *
mock_protocol_of(tc_t *tc, const velo_ast_node_t *arg)
{
    if (arg == NULL) {
        return NULL;
    }
    if (arg->kind == VELO_AST_TYPE && arg->a == NULL && arg->items.count == 0) {
        return protocol_lookup(tc, arg->text, arg->text_len);
    }
    if (arg->kind == VELO_AST_IDENT) {
        return protocol_lookup(tc, arg->text, arg->text_len);
    }
    if (arg->kind == VELO_AST_ATTR ||
        (arg->kind == VELO_AST_TYPE && arg->a != NULL)) {
        const velo_ast_node_t *base = arg->a;
        int mmod = mock_module_of(tc, base);
        if (mmod < 0) {
            if (base->kind == VELO_AST_TYPE || base->kind == VELO_AST_IDENT) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, arg,
                        "unknown module '%.*s' — did you `import` it?",
                        (int)base->text_len, base->text);
            }
            return NULL;
        }
        /* A dotted private name reaches only where the annotation's own
         * resolver lets it (ty_from_annotation_impl). */
        if (!base->mono_clone &&
            velo_ast_name_is_private(arg->text, arg->text_len) &&
            !velo_ast_private_reaches(tc->program, (uint16_t)mmod,
                                      tc->cur_mod)) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, arg,
                    "'%.*s' is private to module '%.*s'", (int)arg->text_len,
                    arg->text, (int)base->text_len, base->text);
            return NULL;
        }
        return module_member_protocol(tc, mmod, arg->text, arg->text_len);
    }
    return NULL;
}

/* The C-safe minted name of @p proto's mock (@p part "" for the mock,
 * "calls" / "returns" for its members) into @p out. */
static bool
mock_name(const tc_t *tc, const velo_ast_node_t *proto, const char *part,
          char *out, size_t cap)
{
    const char *mod = NULL;
    uint32_t mlen = 0;
    bool q = mod_qualifier_c(tc, proto->mod_id, &mod, &mlen);
    int n = snprintf(out, cap, "Mock%s%.*s%s%.*s%s%s",
                     VELO_MANGLE_JOINT_GENERIC, q ? (int)mlen : 0, q ? mod : "",
                     q ? VELO_MANGLE_JOINT_MODULE : "", (int)proto->text_len,
                     proto->text,
                     part[0] != '\0' ? VELO_MANGLE_JOINT_GENERIC : "", part);
    return n > 0 && (size_t)n < cap;
}

/* Does slot @p sig return nothing (`-> None`, not fallible)? */
static bool
slot_returns_none(const velo_ast_node_t *sig)
{
    const velo_ast_node_t *r = sig->a;
    return r != NULL && r->kind == VELO_AST_TYPE && r->a == NULL &&
           r->items.count == 0 && r->text_len == 4 &&
           memcmp(r->text, "None", 4) == 0;
}

typedef enum {
    MK_PARAM_STORE, /* recorded as passed */
    MK_PARAM_COPY,  /* recorded as `<p>.deepcopy()` */
    MK_PARAM_NONE,  /* cannot be recorded */
} mk_param_t;

/* How a mock records slot parameter @p pn (resolved in the current module).
 * An immutable parameter of a freezable type may not be stored into `self`,
 * so it is recorded as its deep copy (nothing the caller later mutates is
 * seen); a type `.deepcopy()` refuses (an optional) cannot be recorded. */
static mk_param_t
mock_param_kind(tc_t *tc, const velo_ast_node_t *pn)
{
    if (pn->flag || pn->a == NULL) {
        return MK_PARAM_STORE;
    }
    type_t t = ty_from_annotation(tc, pn->a);
    if (!tc_type_freezable(t)) {
        return MK_PARAM_STORE;
    }
    return type_deepcopies(t) ? MK_PARAM_COPY : MK_PARAM_NONE;
}

/* The template for @p proto's three structs, resolving the slots' parameter
 * types in P's module (the caller sets it). Text only: the snippet's program
 * node is freed after its structs move out, so the template must use no
 * construct whose parser-owned temporaries ride that node. */
static void
mock_write(tc_t *tc, mk_buf_t *b, const velo_ast_node_t *proto,
           const char *shown)
{
    const velo_ast_list_t *slots = &proto->b->items;
    mk_put(b, "struct " MK_PH "C:\n");
    for (size_t s = 0; s < slots->count; s++) {
        const velo_ast_node_t *sig = slots->items[s];
        const int sl = (int)sig->text_len;
        size_t np = sig->items.count - 1;
        if (np == 0) {
            mk_put(b, "    %.*s: int = 0\n", sl, sig->text); /* the count */
        } else if (np == 1) {
            mk_put(b, "    %.*s: List[" MK_PH "A%zu_1] = []\n", sl, sig->text,
                   s);
        } else {
            mk_put(b, "    %.*s: List[Tuple[", sl, sig->text);
            for (size_t p = 1; p <= np; p++) {
                mk_put(b, "%s" MK_PH "A%zu_%zu", p > 1 ? ", " : "", s, p);
            }
            mk_put(b, "]] = []\n");
        }
    }
    mk_put(b, "\nstruct " MK_PH "S:\n");
    bool any_script = false;
    for (size_t s = 0; s < slots->count; s++) {
        const velo_ast_node_t *sig = slots->items[s];
        if (!slot_returns_none(sig)) {
            mk_put(b, "    %.*s: List[" MK_PH "R%zu] = []\n",
                   (int)sig->text_len, sig->text, s);
            any_script = true;
        }
    }
    if (!any_script) {
        mk_put(b, "    \"\"\"No slot answers a value.\"\"\"\n");
    }
    mk_put(b, "\nstruct " MK_PH "M:\n");
    mk_put(b, "    calls: " MK_PH "C = " MK_PH "C()\n");
    mk_put(b, "    returns: " MK_PH "S = " MK_PH "S()\n");
    mk_put(b, "    order: List[str] = []\n");
    for (size_t s = 0; s < slots->count; s++) {
        const velo_ast_node_t *sig = slots->items[s];
        const int sl = (int)sig->text_len;
        size_t np = sig->items.count - 1;
        mk_put(b, "\n    def %.*s(%sself", sl, sig->text,
               sig->items.items[0]->flag ? "mut " : "");
        for (size_t p = 1; p <= np; p++) {
            const velo_ast_node_t *pn = sig->items.items[p];
            mk_put(b, ", %s%.*s: " MK_PH "A%zu_%zu", pn->flag ? "mut " : "",
                   (int)pn->text_len, pn->text, s, p);
        }
        mk_put(b, ") -> " MK_PH "R%zu:\n", s);
        mk_put(b, "        \"\"\"Records the call and answers the next "
                  "scripted return.\"\"\"\n");
        if (np == 0) {
            mk_put(b, "        self.calls.%.*s += 1\n", sl, sig->text);
        } else {
            mk_put(b, "        self.calls.%.*s.append(%s", sl, sig->text,
                   np > 1 ? "(" : "");
            for (size_t p = 1; p <= np; p++) {
                const velo_ast_node_t *pn = sig->items.items[p];
                mk_put(b, "%s%.*s%s", p > 1 ? ", " : "", (int)pn->text_len,
                       pn->text,
                       mock_param_kind(tc, pn) == MK_PARAM_COPY ? ".deepcopy()"
                                                                : "");
            }
            mk_put(b, np > 1 ? "))\n" : ")\n");
        }
        mk_put(b, "        self.order.append(\"%.*s\")\n", sl, sig->text);
        if (slot_returns_none(sig)) {
            continue;
        }
        if (np == 0) {
            mk_put(b, "        " MK_PH "n = self.calls.%.*s\n", sl, sig->text);
        } else {
            mk_put(b, "        " MK_PH "n = len(self.calls.%.*s)\n", sl,
                   sig->text);
        }
        mk_put(b, "        if " MK_PH "n > len(self.returns.%.*s):\n", sl,
               sig->text);
        mk_put(b,
               "            fault(f\"Mock[%s].%.*s: no scripted return for "
               "call {" MK_PH "n}\")\n",
               shown, sl, sig->text);
        mk_put(b, "        return self.returns.%.*s[" MK_PH "n - 1]\n", sl,
               sig->text);
    }
}

typedef struct {
    const velo_ast_node_t *proto;
    const char *names[3]; /* C, S, M: the minted texts */
    bool bad;
} mk_patch_t;

/* A placeholder's slot / parameter indices: `A<s>_<p>` or `R<s>`. */
static bool
mk_indices(const char *t, uint32_t len, size_t *s, size_t *p)
{
    size_t i = 1;
    *s = 0;
    *p = 0;
    if (i >= len || t[i] < '0' || t[i] > '9') {
        return false;
    }
    while (i < len && t[i] >= '0' && t[i] <= '9') {
        *s = *s * 10 + (size_t)(t[i++] - '0');
    }
    if (t[0] == 'R') {
        return i == len;
    }
    if (i >= len || t[i] != '_') {
        return false;
    }
    i++;
    while (i < len && t[i] >= '0' && t[i] <= '9') {
        *p = *p * 10 + (size_t)(t[i++] - '0');
    }
    return i == len;
}

/* Replace each placeholder: a struct name by its minted text, a parameter or
 * return type by a copy of the slot's own annotation. */
static velo_ast_visit_t
mk_patch_visit(velo_ast_node_t **slot, void *ctx)
{
    mk_patch_t *mp = ctx;
    velo_ast_node_t *n = *slot;
    if (n->text == NULL || n->text_len <= MK_PH_LEN ||
        memcmp(n->text, MK_PH, MK_PH_LEN) != 0 ||
        (n->kind != VELO_AST_TYPE && n->kind != VELO_AST_IDENT &&
         n->kind != VELO_AST_STRUCT_DECL)) {
        return VELO_AST_VISIT_DESCEND;
    }
    const char *t = n->text + MK_PH_LEN;
    uint32_t len = n->text_len - MK_PH_LEN;
    if (len == 1 && (t[0] == 'C' || t[0] == 'S' || t[0] == 'M')) {
        const char *nm = mp->names[t[0] == 'C' ? 0 : t[0] == 'S' ? 1 : 2];
        n->text = nm;
        n->text_len = (uint32_t)strlen(nm);
        return VELO_AST_VISIT_DESCEND;
    }
    if (len == 1 && t[0] == 'n') {
        return VELO_AST_VISIT_DESCEND; /* the method's local */
    }
    size_t s = 0;
    size_t p = 0;
    const velo_ast_list_t *slots = &mp->proto->b->items;
    if (n->kind != VELO_AST_TYPE || (t[0] != 'A' && t[0] != 'R') ||
        !mk_indices(t, len, &s, &p) || s >= slots->count) {
        mp->bad = true;
        return VELO_AST_VISIT_STOP;
    }
    const velo_ast_node_t *sig = slots->items[s];
    const velo_ast_node_t *src =
        t[0] == 'R'
            ? sig->a
            : (p >= 1 && p < sig->items.count ? sig->items.items[p]->a : NULL);
    velo_ast_node_t *copy = src != NULL ? velo_ast_clone(src) : NULL;
    if (copy == NULL) {
        mp->bad = true;
        return VELO_AST_VISIT_STOP;
    }
    velo_ast_free(n);
    *slot = copy;
    return VELO_AST_VISIT_SKIP;
}

/* Hand @p toks to the PROGRAM, which the parsed nodes borrow from. */
static bool
mk_own_tokens(velo_ast_node_t *prog, velo_token_list_t *toks)
{
    velo_token_list_t *g =
        realloc(prog->aux_tokens, (prog->naux_tokens + 1) * sizeof *g);
    if (g == NULL) {
        return false;
    }
    prog->aux_tokens = g;
    prog->aux_tokens[prog->naux_tokens++] = *toks;
    return true;
}

/* Mint @p proto's mock (once per program: a second check finds it by name)
 * and return its STRUCT_DECL, or NULL (reported). */
static const velo_ast_node_t *
mock_mint(tc_t *tc, const velo_ast_node_t *proto, const velo_ast_node_t *at)
{
    char mname[256];
    char cname[288];
    char sname[288];
    if (!mock_name(tc, proto, "", mname, sizeof mname) ||
        !mock_name(tc, proto, "calls", cname, sizeof cname) ||
        !mock_name(tc, proto, "returns", sname, sizeof sname)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "Mock[%.*s]: the protocol's name is too long to mint a mock",
                (int)proto->text_len, proto->text);
        return NULL;
    }
    const velo_ast_node_t *have =
        struct_lookup_any(tc, mname, (uint32_t)strlen(mname));
    if (have != NULL) {
        return have;
    }
    /* A `self` slot promises a read-only receiver, which a recording fake
     * cannot keep (and a copied receiver would lose its record). */
    for (size_t s = 0; s < proto->b->items.count; s++) {
        const velo_ast_node_t *sig = proto->b->items.items[s];
        if (sig->items.count > 0 && !sig->items.items[0]->flag) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "Mock[%.*s]: slot '%.*s' takes `self`, so a mock cannot "
                    "record its calls; a mocked slot is spelled `mut self`",
                    (int)proto->text_len, proto->text, (int)sig->text_len,
                    sig->text);
            return NULL;
        }
    }
    /* A parameter the mock cannot record is refused in Mock's words, at the
     * use, not as a store error inside P's module. */
    const uint16_t check_mod = tc->cur_mod;
    tc->cur_mod = proto->mod_id;
    for (size_t s = 0; s < proto->b->items.count && !tc->failed; s++) {
        const velo_ast_node_t *sig = proto->b->items.items[s];
        for (size_t p = 1; p < sig->items.count; p++) {
            const velo_ast_node_t *pn = sig->items.items[p];
            if (mock_param_kind(tc, pn) == MK_PARAM_NONE && !tc->failed) {
                tc->cur_mod = check_mod;
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "Mock[%.*s]: slot '%.*s' takes '%.*s' immutably at a "
                        "type a mock cannot deep-copy, so it cannot record "
                        "it",
                        (int)proto->text_len, proto->text, (int)sig->text_len,
                        sig->text, (int)pn->text_len, pn->text);
                return NULL;
            }
        }
    }
    tc->cur_mod = check_mod;
    if (tc->failed) {
        return NULL;
    }
    /* P as written where it is not main's: `Mock[svc.Up]`. */
    char shown[200];
    const char *qm = NULL;
    uint32_t qlen = 0;
    bool qual = mod_qualifier(tc, proto->mod_id, &qm, &qlen);
    (void)snprintf(shown, sizeof shown, "%.*s%s%.*s", qual ? (int)qlen : 0,
                   qual ? qm : "", qual ? "." : "", (int)proto->text_len,
                   proto->text);
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    mk_buf_t b = {0};
    const uint16_t write_mod = tc->cur_mod;
    tc->cur_mod = proto->mod_id;
    mock_write(tc, &b, proto, shown);
    tc->cur_mod = write_mod;
    if (b.oom) {
        free(b.buf);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    char *src = (char *)velo_ast_own_text(prog, b.buf, b.len);
    free(b.buf);
    const char *names[3] = {
        velo_ast_own_text(prog, cname, strlen(cname)),
        velo_ast_own_text(prog, sname, strlen(sname)),
        velo_ast_own_text(prog, mname, strlen(mname)),
    };
    /* mock_name bounds the protocol's name, so the shown names fit. */
    char pretty[3][272];
    (void)snprintf(pretty[2], 256, "Mock[%s]", shown);
    (void)snprintf(pretty[0], sizeof pretty[0], "%.255s.calls", pretty[2]);
    (void)snprintf(pretty[1], sizeof pretty[1], "%.255s.returns", pretty[2]);
    if (src == NULL || names[0] == NULL || names[1] == NULL ||
        names[2] == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    velo_token_list_t toks;
    velo_ast_node_t *snip = NULL;
    velo_parse_diag_t pd = {0};
    if (velo_lexer_run(src, strlen(src), &toks) != VELO_SUCCESS ||
        velo_parse(&toks, &snip, &pd) != VELO_SUCCESS || snip == NULL ||
        snip->items.count != 3) {
        velo_ast_free(snip);
        velo_token_list_destroy(&toks);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "internal error: Mock[%.*s] built no valid code",
                (int)proto->text_len, proto->text);
        return NULL;
    }
    if (!mk_own_tokens(prog, &toks)) {
        velo_ast_free(snip);
        velo_token_list_destroy(&toks);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    /* An f-string's sub-lex tokens ride the snippet's program node. */
    bool lost = false;
    for (size_t i = 0; i < snip->naux_tokens; i++) {
        if (!mk_own_tokens(prog, &snip->aux_tokens[i])) {
            lost = true; /* leaked, not freed: a parsed node may borrow it */
        }
    }
    free(snip->aux_tokens);
    snip->aux_tokens = NULL;
    snip->naux_tokens = 0;
    if (lost) {
        velo_ast_free(snip);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    mk_patch_t mp = {proto, {names[0], names[1], names[2]}, false};
    const velo_ast_node_t *mock = NULL;
    const uint16_t saved_mod = tc->cur_mod;
    for (size_t i = 0; i < snip->items.count; i++) {
        velo_ast_node_t *d = snip->items.items[i];
        snip->items.items[i] = NULL;
        (void)mk_patch_visit(&d, &mp);
        (void)velo_ast_visit_slots(&d, mk_patch_visit, &mp);
        if (mp.bad || d->kind != VELO_AST_STRUCT_DECL) {
            velo_ast_free(d);
            mp.bad = true;
            continue;
        }
        velo_ast_stamp_position(d, proto->line, proto->col);
        item_macro_set_mod_ids(d, proto->mod_id);
        d->mono_clone = true; /* a front-end name: in no import list */
        d->src_name = velo_ast_own_text(prog, pretty[i], strlen(pretty[i]));
        d->src_name_len = (uint32_t)strlen(pretty[i]);
        if (!program_append(tc, prog, d)) {
            velo_ast_free(d);
            mp.bad = true;
            continue;
        }
        if (velo_ast_own(prog, d)) {
            d->prog_owned = true;
        }
        if (!struct_table_append(tc, d)) {
            mp.bad = true;
            continue;
        }
        if (i == 2) {
            mock = d;
        }
    }
    snip->items.count = 0;
    velo_ast_free(snip);
    if (mp.bad || mock == NULL) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "internal error: Mock[%.*s] built no valid code",
                    (int)proto->text_len, proto->text);
        }
        return NULL;
    }
    /* The fields resolve in P's module, as its slots do. */
    tc->cur_mod = proto->mod_id;
    size_t n = prog->items.count;
    for (size_t i = n - 3; i < n && !tc->failed; i++) {
        check_struct_fields(tc, prog->items.items[i]);
    }
    tc->cur_mod = saved_mod;
    return mock;
}

/* Give @p n's children to the program (recorded types may point into them)
 * and empty it. */
static void
mock_orphan(velo_ast_node_t *prog, velo_ast_node_t *n)
{
    for (size_t i = 0; i < n->items.count; i++) {
        (void)velo_ast_own(prog, n->items.items[i]);
    }
    n->items.count = 0;
    if (n->a != NULL) {
        (void)velo_ast_own(prog, n->a);
        n->a = NULL;
    }
    if (n->b != NULL) {
        (void)velo_ast_own(prog, n->b);
        n->b = NULL;
    }
}

/* @ref tc_mock_rewrite_type (typecheck_mock.h). */
void
tc_mock_rewrite_type(tc_t *tc, const velo_ast_node_t *type_node)
{
    if (type_node == NULL || type_node->kind != VELO_AST_TYPE ||
        type_node->items.count != 1 || tc->failed ||
        mock_marker_of(tc, type_node) == NULL) {
        return;
    }
    const velo_ast_node_t *proto =
        mock_protocol_of(tc, type_node->items.items[0]);
    if (proto == NULL) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "Mock[...] takes a protocol");
        }
        return;
    }
    const velo_ast_node_t *mock = mock_mint(tc, proto, type_node);
    if (mock == NULL) {
        return;
    }
    velo_ast_node_t *n = (velo_ast_node_t *)type_node;
    mock_orphan((velo_ast_node_t *)tc->program, n);
    n->text = mock->text;
    n->text_len = mock->text_len;
}

/* @ref tc_mock_rewrite_call (typecheck_mock.h). */
void
tc_mock_rewrite_call(tc_t *tc, const velo_ast_node_t *call)
{
    const velo_ast_node_t *callee = call != NULL ? call->a : NULL;
    if (callee == NULL || callee->kind != VELO_AST_INDEX || tc->failed ||
        callee->a == NULL || mock_marker_of(tc, callee->a) == NULL) {
        return;
    }
    const velo_ast_node_t *proto = mock_protocol_of(tc, callee->b);
    if (proto == NULL) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "Mock[...] takes a protocol");
        }
        return;
    }
    if (call->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "Mock[%.*s]() takes no arguments: script it through "
                "`returns`",
                (int)proto->text_len, proto->text);
        return;
    }
    const velo_ast_node_t *mock = mock_mint(tc, proto, callee);
    if (mock == NULL) {
        return;
    }
    velo_ast_node_t *n = (velo_ast_node_t *)callee;
    mock_orphan((velo_ast_node_t *)tc->program, n);
    n->kind = VELO_AST_IDENT;
    n->text = mock->text;
    n->text_len = mock->text_len;
}
