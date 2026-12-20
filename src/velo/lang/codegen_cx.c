/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C-expression AST: builders + the serializer. See the
 * design note in codegen_internal.h. This TU depends on codegen.c only
 * through cg_fail — a CX_DELEGATE's writer arrives as a function pointer, so
 * the lowering code above it never has to be visible here. */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast_visit.h" /* velo_ast_visit (cg_check_unit_names) */
#include "velo/lang/codegen_internal.h"
#include "velo/types.h"

/* Fallback when the arena cannot allocate: cg_fail(OOM) has latched, the
 * output will be discarded, and builders keep returning THIS node so callers
 * never see NULL. It must stay empty — cx_push refuses to grow it. */
static cx_node_t cx_oom_node = {.kind = CX_TEXT, .text = "", .text_len = 0};

bool
cg_c_ident_ok(const char *s, size_t n)
{
    if (s == NULL || n == 0 || (s[0] >= '0' && s[0] <= '9')) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

void
cg_check_c_ident(cg_t *cg, const char *s, size_t n)
{
    if (!cg_c_ident_ok(s, n)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "internal: a name that is not a C identifier reached the C "
                "emitter");
    }
}

/* Is @p s (@p n bytes) C identifiers joined by single dots? */
static bool
dotted_c_ident_ok(const char *s, size_t n)
{
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == '.') {
            if (!cg_c_ident_ok(s + start, i - start)) {
                return false;
            }
            start = i + 1;
        }
    }
    return true;
}

/* Does @p n carry a name the C backend writes as an identifier, and is it
 * not one? The kinds whose name an emitter writes directly; a pattern's or a
 * type's name reaches the C through emit_ident or resolution, a meta node's
 * never (astvalue_reify.c checks every slot a macro mints). */
static velo_ast_visit_t
unit_name_bad(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t **bad = (const velo_ast_node_t **)ctx;
    bool named = false;
    switch (n->kind) {
    case VELO_AST_IDENT:
        /* A package qualifier (`pkg.geo` in `case pkg.geo.Circle(r)`) is an
         * IDENT spelling the dotted path; the C backend resolves it, never
         * writes it, and no dot can escape a C expression. */
        if (n->text_len > 0 && !dotted_c_ident_ok(n->text, n->text_len)) {
            *bad = n;
            return VELO_AST_VISIT_STOP;
        }
        break;
    case VELO_AST_TASK_DECL:
    case VELO_AST_PARAM:
    case VELO_AST_LET:
    case VELO_AST_FOR:
    case VELO_AST_KWARG:
    case VELO_AST_ATTR:
    case VELO_AST_WITH:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        named = true;
        break;
    default:
        break;
    }
    if ((named && n->text_len > 0 && !cg_c_ident_ok(n->text, n->text_len)) ||
        (n->label_len > 0 && !cg_c_ident_ok(n->label, n->label_len))) {
        *bad = n;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
cg_check_unit_names(cg_t *cg, const velo_ast_node_t *unit)
{
    const velo_ast_node_t *bad = NULL;
    if (velo_ast_visit(unit, unit_name_bad, (void *)&bad)) {
        cg_fail(cg, bad, VELO_CG_UNSUPPORTED,
                "internal: a name that is not a C identifier reached the C "
                "backend");
    }
}

/* Emit a user identifier verbatim (preserving the name), suffixed only if it
 * would collide with a C name the unit uses (cg_ident_escape). Text that is
 * not a C identifier fails the unit instead (cg_check_c_ident). */
void
emit_ident(cg_t *cg, const char *text, uint32_t len)
{
    cg_check_c_ident(cg, text, len);
    if (cg->failed) {
        return;
    }
    fwrite(text, 1, len, cg->out);
    fputs(cg_ident_escape(cg, text, len), cg->out);
}

/* Emit @p text as a C string literal (the bytes escaped so the C compiler
 * reproduces them exactly — the runtime helper then applies the domain
 * escapes). */
static void
emit_c_string(cg_t *cg, const char *text, uint32_t len)
{
    bool after_octal = false;
    fputc('"', cg->out);
    for (uint32_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)text[i];
        /* A digit right after an octal escape is legal C but MSVC warns
         * (C4125, fatal under /WX): close and reopen the literal. */
        if (after_octal && ch >= '0' && ch <= '9') {
            fputs("\" \"", cg->out);
        }
        after_octal = false;
        switch (ch) {
        case '"':
            fputs("\\\"", cg->out);
            break;
        case '\\':
            fputs("\\\\", cg->out);
            break;
        case '\n':
            fputs("\\n", cg->out);
            break;
        case '\t':
            fputs("\\t", cg->out);
            break;
        case '\r':
            fputs("\\r", cg->out);
            break;
        case '?':
            fputs("\\?", cg->out); /* avoid forming a trigraph (`??=` etc.) */
            break;
        default:
            if (ch < 0x20 || ch >= 0x7f) {
                fprintf(cg->out, "\\%03o", ch); /* 3-digit octal: unambiguous */
                after_octal = true;
            } else {
                fputc((int)ch, cg->out);
            }
            break;
        }
    }
    fputc('"', cg->out);
}

static cx_node_t *
cx_new(cg_t *cg, cx_kind_t kind)
{
    cx_node_t *n = velo_arena_alloc(&cg->cx_arena, sizeof *n);
    if (n == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return &cx_oom_node;
    }
    memset(n, 0, sizeof *n);
    n->kind = kind;
    return n;
}

/* A snippet BORROWING @p bytes — for a C literal or AST text that outlives
 * emission. */
cx_node_t *
cx_text_n(cg_t *cg, const char *bytes, uint32_t len)
{
    cx_node_t *n = cx_new(cg, CX_TEXT);
    if (n != &cx_oom_node) {
        n->text = bytes;
        n->text_len = len;
    }
    return n;
}

cx_node_t *
cx_text(cg_t *cg, const char *s)
{
    return cx_text_n(cg, s, (uint32_t)strlen(s));
}

/* Arena-copy @p bytes into a node of kind @p kind (CX_TEXT for a snippet the
 * caller is about to free, CX_CSTR for raw string-literal bytes). */
cx_node_t *
cx_copy_n(cg_t *cg, cx_kind_t kind, const char *bytes, uint32_t len)
{
    cx_node_t *n = cx_new(cg, kind);
    if (n == &cx_oom_node) {
        return n;
    }
    char *dup = velo_arena_alloc(&cg->cx_arena, len);
    if (dup == NULL && len > 0) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return &cx_oom_node;
    }
    if (len > 0) {
        memcpy(dup, bytes, len);
    }
    n->text = dup;
    n->text_len = len;
    return n;
}

/* Arena-copy @p len bytes into the cx arena, returning a pointer that outlives
 * the build + render — for a SYNTHETIC name handed to a BORROW-the-pointer
 * emitter (cx_ident / lower_native_async_spawn), which a caller stack buffer
 * cannot satisfy (it dangles by render time). On OOM cg is failed and render is
 * discarded.
 *
 * ALWAYS NUL-TERMINATES, and that is a class fix rather than a convenience.
 * Callers still carry the length (nothing passes the NUL on to cx_ident), but
 * the result is now also a valid C string — because a caller that formats it
 * with %s otherwise walks off the end into whatever the arena holds next. That
 * has bitten TWICE: once bleeding the next interned string into a type name,
 * and once emitting `velo__main_implicit_endno collis:;` — uncompilable C, in a
 * corpus case unrelated to the change that exposed it. Both were per-site fixes
 * to a shared hazard; terminating here removes the hazard. The extra byte is
 * absorbed by the arena's alignment padding. */
const char *
cx_intern(cg_t *cg, const char *bytes, uint32_t len)
{
    char *dup = velo_arena_alloc(&cg->cx_arena, (size_t)len + 1);
    if (dup == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return "";
    }
    if (len > 0) {
        memcpy(dup, bytes, len);
    }
    dup[len] = '\0';
    return dup;
}

cx_node_t *
cx_source_license(cg_t *cg)
{
    if (cg->prog->spdx == NULL) {
        return cx_seq(cg);
    }
    return cx_textf(cg, "/* SPDX-License-Identifier: %.*s */\n",
                    (int)cg->prog->spdx_len, cg->prog->spdx);
}

/* A printf-formatted snippet rendered into the arena at build time. */
cx_node_t *
cx_textf(cg_t *cg, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char small_buf[64];
    int need = vsnprintf(small_buf, sizeof small_buf, fmt, ap);
    va_end(ap);
    if (need < 0) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED, "format failure");
        return &cx_oom_node;
    }
    if ((size_t)need < sizeof small_buf) {
        return cx_copy_n(cg, CX_TEXT, small_buf, (uint32_t)need);
    }
    char *buf = velo_arena_alloc(&cg->cx_arena, (size_t)need + 1);
    if (buf == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return &cx_oom_node;
    }
    va_start(ap, fmt);
    vsnprintf(buf, (size_t)need + 1, fmt, ap);
    va_end(ap);
    cx_node_t *n = cx_new(cg, CX_TEXT);
    if (n != &cx_oom_node) {
        n->text = buf;
        n->text_len = (uint32_t)need;
    }
    return n;
}

cx_node_t *
cx_int64_literal(cg_t *cg, int64_t v)
{
    if (v == INT64_MIN) {
        /* No decimal token spells it: 9223372036854775808 does not fit any
         * signed C type. Reached by a bare prefixed literal that wraps
         * (0x8000000000000000) and by its negation (the UNARY
         * arm in codegen.c: the VM's wrapping negate gives INT64_MIN again). */
        return cx_text(cg, "INT64_MIN");
    }
    return cx_textf(cg, "((int64_t)%lld)", (long long)v);
}

cx_node_t *
cx_seq(cg_t *cg)
{
    return cx_new(cg, CX_SEQ);
}

void
cx_push(cg_t *cg, cx_node_t *seq, cx_node_t *kid)
{
    if (seq == &cx_oom_node || cg->failed) {
        return;
    }
    if (seq->nkids == seq->kids_cap) {
        uint32_t cap = seq->kids_cap == 0 ? 4 : seq->kids_cap * 2;
        cx_node_t **grown =
            (cx_node_t **)velo_arena_alloc(&cg->cx_arena, cap * sizeof *grown);
        if (grown == NULL) {
            cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return;
        }
        if (seq->nkids > 0) {
            memcpy((void *)grown, (const void *)seq->kids,
                   seq->nkids * sizeof *grown);
        }
        seq->kids = grown;
        seq->kids_cap = cap;
    }
    seq->kids[seq->nkids++] = kid;
}

cx_node_t *
cx_paren(cg_t *cg, cx_node_t *inner)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, inner);
    cx_push(cg, seq, cx_text(cg, ")"));
    if (seq != &cx_oom_node) {
        seq->paren_inner = inner;
    }
    return seq;
}

cx_node_t *
cx_unparen(cx_node_t *n)
{
    bool intact = n->paren_inner != NULL && n->kind == CX_SEQ &&
                  n->nkids == 3 && n->kids[1] == n->paren_inner;
    return intact ? n->paren_inner : n;
}

cx_node_t *
cx_ident(cg_t *cg, const char *text, uint32_t len)
{
    cx_node_t *n = cx_new(cg, CX_IDENT);
    if (n != &cx_oom_node) {
        n->text = text;
        n->text_len = len;
    }
    return n;
}

cx_node_t *
cx_delegate(cg_t *cg, cx_emit_fn fn, uint16_t mod, const velo_ast_node_t *ast)
{
    cx_node_t *n = cx_new(cg, CX_DELEGATE);
    if (n != &cx_oom_node) {
        n->fn = fn;
        n->mod = mod;
        n->ast = ast;
    }
    return n;
}

/* cx_delegate with the full payload, for helpers that also take a prefix
 * string, a resolved type, an emission category, or an opaque extra. */
cx_node_t *
cx_delegate2(cg_t *cg, cx_emit_fn fn, uint16_t mod, const velo_ast_node_t *ast,
             const char *text, const struct velo_lang_type *type, int ct,
             const void *aux)
{
    cx_node_t *n = cx_delegate(cg, fn, mod, ast);
    if (n != &cx_oom_node) {
        n->text = text;
        n->type = type;
        n->ct = ct;
        n->aux = aux;
    }
    return n;
}

void
cx_write(cg_t *cg, const cx_node_t *n)
{
    if (cg->failed) {
        return;
    }
    switch (n->kind) {
    case CX_TEXT:
        fwrite(n->text, 1, n->text_len, cg->out);
        return;
    case CX_SEQ:
        for (uint32_t i = 0; i < n->nkids; i++) {
            cx_write(cg, n->kids[i]);
        }
        return;
    case CX_IDENT:
        emit_ident(cg, n->text, n->text_len);
        return;
    case CX_CSTR:
        emit_c_string(cg, n->text, n->text_len);
        return;
    case CX_DELEGATE:
        n->fn(cg, n);
        return;
    }
}
