/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The query session: resolving a spec to a module, the two parses, the
 * declaration list and the token-level readers the printers share. */

#include "velo/lang/query.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/meta.h"
#include "velo/lang/parser.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"

#include "query_internal.h"

/* ------------------------------------------------------------- strings --- */

void
q_str_put(q_str_t *s, const char *text, size_t n)
{
    if (s->oom) {
        return;
    }
    if (s->p == NULL || s->n + n + 1 > s->cap) {
        size_t cap = s->cap != 0 ? s->cap : 64;
        while (cap < s->n + n + 1) {
            cap *= 2;
        }
        char *p = realloc(s->p, cap);
        if (p == NULL) {
            s->oom = true;
            return;
        }
        s->p = p;
        s->cap = cap;
    }
    if (n != 0) {
        memcpy(s->p + s->n, text, n);
    }
    s->n += n;
    // n is bounded by the growth above: a byte count, not an index from input
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
    s->p[s->n] = '\0';
}

void
q_str_puts(q_str_t *s, const char *text)
{
    q_str_put(s, text, strlen(text));
}

void
q_str_free(q_str_t *s)
{
    free(s->p);
    *s = (q_str_t){0};
}

const char *
q_str_c(const q_str_t *s)
{
    return s->p != NULL ? s->p : "";
}

bool
q_str_read(q_str_t *s, FILE *f)
{
    char chunk[16384];
    for (;;) {
        size_t n = fread(chunk, 1, sizeof chunk, f);
        q_str_put(s, chunk, n);
        if (n < sizeof chunk) {
            break;
        }
    }
    return ferror(f) == 0 && !s->oom;
}

static char *
dup_range(const char *text, size_t n)
{
    char *p = malloc(n + 1);
    if (p != NULL) {
        memcpy(p, text, n);
        p[n] = '\0';
    }
    return p;
}

static bool
text_is(const char *text, size_t n, const char *other, size_t m)
{
    return n == m && (n == 0 || memcmp(text, other, n) == 0);
}

/* ----------------------------------------------------- token-level reads ---
 */

static bool
is_structural(velo_token_kind_t kind)
{
    return kind == VELO_TOK_NEWLINE || kind == VELO_TOK_INDENT ||
           kind == VELO_TOK_DEDENT;
}

size_t
q_decl_token(const velo_token_list_t *toks, uint32_t line)
{
    size_t lo = 0;
    size_t hi = toks->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (toks->tokens[mid].line < line) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    while (lo + 1 < toks->count && is_structural(toks->tokens[lo].kind)) {
        lo++;
    }
    return lo;
}

/* A declaration whose header ends at its block's `:`, not its newline. */
static bool
has_block(const velo_token_list_t *toks, size_t i)
{
    switch (toks->tokens[i].kind) {
    case VELO_TOK_KW_TASK:
    case VELO_TOK_KW_ASYNC:
    case VELO_TOK_KW_DEF:
    case VELO_TOK_KW_STRUCT:
    case VELO_TOK_KW_ERROR:
    case VELO_TOK_KW_PROTOCOL:
    case VELO_TOK_KW_ENUM:
        return true;
    default:
        return false;
    }
}

bool
q_spells_a_name(const velo_token_t *toks, size_t i)
{
    if (toks[i].kind == VELO_TOK_IDENT) {
        return true;
    }
    return toks[i].kind == VELO_TOK_KW_ERROR && i != 0 &&
           (toks[i - 1].kind == VELO_TOK_DOT ||
            toks[i - 1].kind == VELO_TOK_KW_TASK ||
            toks[i - 1].kind == VELO_TOK_KW_DEF);
}

void
q_signature(const velo_token_list_t *toks, size_t i, q_str_t *out)
{
    const bool block = has_block(toks, i);
    const size_t first = i;
    int depth = 0;
    const velo_token_t *prev = NULL;
    for (; i < toks->count; i++) {
        const velo_token_t *t = &toks->tokens[i];
        /* An unclosed bracket suppresses NEWLINE: the next declaration ends a
         * header that never closed. */
        if (t->kind == VELO_TOK_EOF ||
            (depth == 0 && t->kind == VELO_TOK_NEWLINE) ||
            (i != first && velo_token_opens_decl(t))) {
            return;
        }
        if (is_structural(t->kind)) {
            continue; /* a NEWLINE or an INDENT inside brackets */
        }
        if (t->kind == VELO_TOK_LPAREN || t->kind == VELO_TOK_LBRACKET ||
            t->kind == VELO_TOK_LBRACE) {
            depth++;
        } else if (t->kind == VELO_TOK_RPAREN || t->kind == VELO_TOK_RBRACKET ||
                   t->kind == VELO_TOK_RBRACE) {
            depth--;
        } else if (block && depth == 0 && t->kind == VELO_TOK_COLON) {
            return;
        }
        if (prev != NULL) {
            /* The gap holds spacing, or a line break and comments to fold. A
             * lexeme that stops short of its closing quote leaves the quote
             * in the gap, which is copied like spacing. */
            const char *gap = prev->lexeme + prev->length;
            size_t n = (size_t)(t->lexeme - gap);
            if (memchr(gap, '\n', n) == NULL) {
                q_str_put(out, gap, n);
            } else if (t->kind == VELO_TOK_RPAREN ||
                       t->kind == VELO_TOK_RBRACKET ||
                       t->kind == VELO_TOK_RBRACE) {
                if (out->n != 0 && out->p[out->n - 1] == ',') {
                    out->p[--out->n] = '\0';
                }
            } else if (prev->kind != VELO_TOK_LPAREN &&
                       prev->kind != VELO_TOK_LBRACKET &&
                       prev->kind != VELO_TOK_LBRACE) {
                q_str_put(out, " ", 1);
            }
        }
        q_str_put(out, t->lexeme, t->length);
        prev = t;
    }
}

uint32_t
q_decl_end_line(const velo_token_list_t *toks, size_t i)
{
    int depth = 0;
    bool in_block = false;
    uint32_t end = i < toks->count ? toks->tokens[i].line : 0;
    const size_t first = i;
    for (; i < toks->count; i++) {
        const velo_token_t *t = &toks->tokens[i];
        if (t->kind == VELO_TOK_EOF ||
            (i != first && velo_token_opens_decl(t))) {
            break;
        }
        if (t->kind == VELO_TOK_INDENT) {
            depth++;
            in_block = true;
            continue;
        }
        if (t->kind == VELO_TOK_DEDENT) {
            if (--depth <= 0) {
                break;
            }
            continue;
        }
        if (t->kind == VELO_TOK_NEWLINE) {
            if (!in_block) {
                /* A body may follow on the next line as an INDENT. */
                if (i + 1 >= toks->count ||
                    toks->tokens[i + 1].kind != VELO_TOK_INDENT) {
                    break;
                }
            }
            continue;
        }
        uint32_t last = t->line;
        for (uint32_t k = 0; k < t->length; k++) {
            last += t->lexeme[k] == '\n' ? 1U : 0U;
        }
        if (last > end) {
            end = last;
        }
    }
    return end;
}

static void
q_type_text(const struct velo_lang_type *t, q_str_t *out)
{
    if (t != NULL && t->kind == VELO_LT_ERRUNION) {
        q_type_text(t->elem, out);
        q_str_puts(out, " ! ");
        if (t->sdecl != NULL) {
            q_str_put(out, t->sdecl->text, t->sdecl->text_len);
        }
        return;
    }
    FILE *f = tmpfile();
    if (f == NULL) {
        q_str_put(out, "?", 1);
        return;
    }
    velo_lang_type_spell(t, f);
    if (fseek(f, 0, SEEK_SET) != 0 || !q_str_read(out, f)) {
        q_str_put(out, "?", 1);
    }
    fclose(f);
}

void
q_source_name(const velo_ast_node_t *decl, const char **name, uint32_t *len)
{
    if (decl->mono_clone && decl->src_name != NULL) {
        /* A clone's source name spells its arguments: `Box[int]`. */
        const char *bracket = memchr(decl->src_name, '[', decl->src_name_len);
        *name = decl->src_name;
        *len = bracket != NULL ? (uint32_t)(bracket - decl->src_name)
                               : decl->src_name_len;
    } else if (decl->static_of != NULL && decl->src_name != NULL &&
               decl->src_name_len > decl->static_of->text_len + 1) {
        /* A static method's `<Struct>.<name>`: the name past its struct's. */
        const uint32_t skip = decl->static_of->text_len + 1;
        *name = decl->src_name + skip;
        *len = decl->src_name_len - skip;
    } else {
        *name = decl->text;
        *len = decl->text_len;
    }
}

bool
q_path_is_absolute(const char *p)
{
    return p[0] == '/' || p[0] == '\\' ||
           (p[0] != '\0' && p[1] == ':'); /* a Windows drive */
}

const char *
q_path_base(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    return base;
}

void
q_module_name(const velo_ast_node_t *program, uint16_t mod_id,
              const char *main_name, q_str_t *out)
{
    if (mod_id == 0 && main_name != NULL) {
        q_str_puts(out, main_name);
        return;
    }
    /* An imported module's canonical name, which every import of it spells
     * (`gpu.cuda`, never the file's stem `cuda`). */
    for (size_t i = 0; mod_id != 0 && i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && !imp->derived &&
            imp->import_from == mod_id) {
            q_str_put(out, imp->text, imp->text_len);
            return;
        }
    }
    const char *base = q_path_base(
        mod_id < program->nmod_paths ? program->mod_paths[mod_id] : "");
    size_t n = strlen(base);
    if (n > 2 && base[0] == '<' && base[n - 1] == '>') {
        q_str_put(out, base + 1, n - 2);
    } else if (n > 5 && strcmp(base + n - 5, ".velo") == 0) {
        q_str_put(out, base, n - 5);
    } else {
        q_str_put(out, base, n);
    }
}

/* ------------------------------------------------------- the declarations ---
 */

static const q_item_t *q_item_find(const q_session_t *s, const char *owner,
                                   size_t owner_len, const char *name,
                                   size_t name_len);

static q_item_t *
item_add(q_session_t *s, const char *kind, const char *name, uint32_t name_len,
         uint32_t line)
{
    if (s->nitems == s->items_cap) {
        size_t cap = s->items_cap != 0 ? s->items_cap * 2 : 64;
        q_item_t *items = realloc(s->items, cap * sizeof(*items));
        if (items == NULL) {
            return NULL;
        }
        s->items = items;
        s->items_cap = cap;
    }
    q_item_t *it = &s->items[s->nitems++];
    *it = (q_item_t){.kind = kind,
                     .name = name,
                     .name_len = name_len,
                     .line = line,
                     .first_line = line,
                     .group_line = line};
    return it;
}

static const char *
decl_kind_name(const velo_ast_node_t *d)
{
    switch (d->kind) {
    case VELO_AST_TASK_DECL:
        return "task";
    case VELO_AST_STRUCT_DECL:
        return d->op == VELO_TOK_KW_ERROR ? "error struct" : "struct";
    case VELO_AST_PROTOCOL_DECL:
        return "protocol";
    case VELO_AST_ENUM_DECL:
        return "enum";
    case VELO_AST_SUM_DECL:
    case VELO_AST_REFINE_DECL:
        return "type";
    case VELO_AST_CONST_DECL:
        return "const";
    case VELO_AST_IMPORT:
        return "import";
    default:
        return NULL;
    }
}

static void
item_source(const q_session_t *s, q_item_t *it, const velo_ast_node_t *d)
{
    size_t i = q_decl_token(&s->toks, d->line);
    q_signature(&s->toks, i, &it->signature);
    for (size_t m = 0; m < d->metas.count; m++) {
        const velo_ast_node_t *meta = d->metas.items[m];
        size_t mt = q_decl_token(&s->toks, meta->line);
        if (m != 0) {
            q_str_put(&it->decorators, "\n", 1);
        }
        q_signature(&s->toks, mt, &it->decorators);
        if (meta->line < it->first_line) {
            it->first_line = meta->line;
        }
    }
    it->doc = d->doc;
    it->doc_len = d->doc_len;
}

/* The top-level declaration of the checked tree that @p d's name reaches: a
 * non-generic one only, so its recorded types are the written ones. */
static const velo_ast_node_t *
checked_twin(const q_session_t *s, const velo_ast_node_t *owner,
             const velo_ast_node_t *d)
{
    if (s->types == NULL) {
        return NULL;
    }
    const velo_ast_list_t *top = &s->loaded.merged->items;
    for (size_t i = 0; i < top->count; i++) {
        const velo_ast_node_t *m = top->items[i];
        if (owner != NULL && m->mod_id == s->mod_id &&
            q_is_static_method_of(m, owner->text, owner->text_len, d->text,
                                  d->text_len)) {
            return m;
        }
        if (m->mod_id != s->mod_id ||
            !text_is(m->text, m->text_len,
                     owner != NULL ? owner->text : d->text,
                     owner != NULL ? owner->text_len : d->text_len)) {
            continue;
        }
        if (owner == NULL) {
            return m->kind == d->kind ? m : NULL;
        }
        if (m->b == NULL) {
            return NULL;
        }
        for (size_t k = 0; k < m->b->items.count; k++) {
            const velo_ast_node_t *t = m->b->items.items[k];
            if (text_is(t->text, t->text_len, d->text, d->text_len)) {
                return t;
            }
        }
    }
    return NULL;
}

/* An unannotated task's signature gets the checker's inferred return. */
static void
item_inferred_return(const q_session_t *s, q_item_t *it,
                     const velo_ast_node_t *owner, const velo_ast_node_t *d)
{
    if (d->kind != VELO_AST_TASK_DECL || d->a != NULL) {
        return;
    }
    const velo_ast_node_t *twin = checked_twin(s, owner, d);
    if (twin != NULL && twin->rtype != NULL) {
        q_str_puts(&it->signature, " -> ");
        q_type_text(twin->rtype, &it->signature);
        it->inferred = true;
    }
}

/* An item macro injects through @derive's own primitive: the two share a mark
 * and neither records which attribute asked. */
bool
q_is_generated(const velo_ast_node_t *m)
{
    /* A hoisted static method is derived to be reachable by its flat name,
     * but its source is the struct's member. */
    return m->expanded_from != NULL || (m->derived && m->static_of == NULL);
}

bool
q_is_static_method_of(const velo_ast_node_t *d, const char *owner,
                      uint32_t owner_len, const char *name, uint32_t name_len)
{
    if (d->kind != VELO_AST_TASK_DECL || d->static_of == NULL) {
        return false;
    }
    const char *n;
    uint32_t len;
    q_source_name(d, &n, &len);
    return text_is(d->static_of->text, d->static_of->text_len, owner,
                   owner_len) &&
           text_is(n, len, name, name_len);
}

/* The methods only the checker's expansion passes made: nothing in the source
 * spells them, so their signature comes from the checker's types. */
static bool
items_generated(q_session_t *s, const velo_ast_node_t *d)
{
    if (s->types == NULL) {
        return true;
    }
    const velo_ast_list_t *top = &s->loaded.merged->items;
    for (size_t i = 0; i < top->count; i++) {
        const velo_ast_node_t *c = top->items[i];
        const char *cname;
        uint32_t clen;
        q_source_name(c, &cname, &clen);
        if (c->mod_id != s->mod_id || c->kind != d->kind || c->b == NULL ||
            !text_is(cname, clen, d->text, d->text_len)) {
            continue;
        }
        for (size_t k = 0; k < c->b->items.count; k++) {
            const velo_ast_node_t *m = c->b->items.items[k];
            if (m->kind != VELO_AST_TASK_DECL || !q_is_generated(m)) {
                continue;
            }
            if (q_item_find(s, d->text, d->text_len, m->text, m->text_len) !=
                NULL) {
                continue; /* a generic's next clone */
            }
            q_item_t *it = item_add(s, "method", m->text, m->text_len, d->line);
            if (it == NULL) {
                return false;
            }
            it->owner = d->text;
            it->owner_len = d->text_len;
            it->generated = true;
            it->doc = m->doc;
            it->doc_len = m->doc_len;
            q_signature_of_ast(m, &it->signature);
        }
    }
    return true;
}

static bool
items_of_container(q_session_t *s, const velo_ast_node_t *d)
{
    /* Fields, or an enum's members. */
    if (d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_ENUM_DECL) {
        for (size_t k = 0; k < d->items.count; k++) {
            const velo_ast_node_t *f = d->items.items[k];
            if (f->text == NULL) {
                continue;
            }
            q_item_t *it =
                item_add(s, d->kind == VELO_AST_ENUM_DECL ? "member" : "field",
                         f->text, f->text_len, f->line);
            if (it == NULL) {
                return false;
            }
            it->owner = d->text;
            it->owner_len = d->text_len;
            it->group_line = d->line;
            q_signature(&s->toks, q_decl_token(&s->toks, f->line),
                        &it->signature);
        }
    }
    for (size_t k = 0; d->b != NULL && k < d->b->items.count; k++) {
        const velo_ast_node_t *m = d->b->items.items[k];
        if (m->kind != VELO_AST_TASK_DECL || m->text == NULL) {
            continue;
        }
        q_item_t *it = item_add(s, "method", m->text, m->text_len, m->line);
        if (it == NULL) {
            return false;
        }
        it->owner = d->text;
        it->owner_len = d->text_len;
        it->group_line = d->line;
        item_source(s, it, m);
        item_inferred_return(s, it, d, m);
    }
    return items_generated(s, d);
}

/* A column-1 declaration the recovering parse dropped: its header still
 * answers an outline. */
static bool
items_unparsed(q_session_t *s)
{
    for (size_t i = 0; i < s->toks.count; i++) {
        const velo_token_t *t = &s->toks.tokens[i];
        if (!velo_token_opens_decl(t) || t->kind == VELO_TOK_AT) {
            continue;
        }
        bool parsed = false;
        for (size_t k = 0; k < s->tree->items.count && !parsed; k++) {
            parsed = s->tree->items.items[k]->line == t->line;
        }
        if (parsed) {
            continue;
        }
        size_t n = i + 1;
        while (n < s->toks.count && !q_spells_a_name(s->toks.tokens, n) &&
               s->toks.tokens[n].kind != VELO_TOK_NEWLINE &&
               s->toks.tokens[n].kind != VELO_TOK_EOF) {
            n++;
        }
        const velo_token_t *name = &s->toks.tokens[n];
        bool named = n < s->toks.count && q_spells_a_name(s->toks.tokens, n);
        q_item_t *it = item_add(s, "unparsed", named ? name->lexeme : "",
                                named ? name->length : 0, t->line);
        if (it == NULL) {
            return false;
        }
        it->unparsed = true;
        q_signature(&s->toks, i, &it->signature);
    }
    return true;
}

static int
item_cmp(const void *a, const void *b)
{
    const q_item_t *x = a;
    const q_item_t *y = b;
    if (x->group_line != y->group_line) {
        return x->group_line < y->group_line ? -1 : 1;
    }
    /* The top-level line first, then its members in source order, generated
     * ones (which carry the owner's line) after them, by name. */
    const bool xtop = x->owner == NULL;
    const bool ytop = y->owner == NULL;
    if (xtop != ytop) {
        return xtop ? -1 : 1;
    }
    const bool xgen = x->generated;
    const bool ygen = y->generated;
    if (xgen != ygen) {
        return xgen ? 1 : -1;
    }
    if (x->line != y->line) {
        return x->line < y->line ? -1 : 1;
    }
    size_t n = x->name_len < y->name_len ? x->name_len : y->name_len;
    int c = n != 0 ? memcmp(x->name, y->name, n) : 0;
    if (c != 0) {
        return c;
    }
    return (x->name_len > y->name_len) - (x->name_len < y->name_len);
}

static bool
q_items_build(q_session_t *s)
{
    if (s->tree != NULL) {
        for (size_t i = 0; i < s->tree->items.count; i++) {
            const velo_ast_node_t *d = s->tree->items.items[i];
            const char *kind = decl_kind_name(d);
            if (kind == NULL) {
                continue;
            }
            q_item_t *it = item_add(s, kind, d->text, d->text_len, d->line);
            if (it == NULL) {
                return false;
            }
            item_source(s, it, d);
            item_inferred_return(s, it, NULL, d);
            if (d->kind != VELO_AST_IMPORT && !items_of_container(s, d)) {
                return false;
            }
        }
    }
    if (s->tree != NULL && s->broken && !items_unparsed(s)) {
        return false;
    }
    if (s->nitems != 0) {
        qsort(s->items, s->nitems, sizeof(*s->items), item_cmp);
    }
    return true;
}

static const q_item_t *
q_item_find(const q_session_t *s, const char *owner, size_t owner_len,
            const char *name, size_t name_len)
{
    for (size_t i = 0; i < s->nitems; i++) {
        const q_item_t *it = &s->items[i];
        if (strcmp(it->kind, "import") == 0 ||
            !text_is(it->name, it->name_len, name, name_len)) {
            continue;
        }
        if (owner == NULL
                ? it->owner == NULL
                : (it->owner != NULL &&
                   text_is(it->owner, it->owner_len, owner, owner_len))) {
            return it;
        }
    }
    return NULL;
}

static int
checked_cmp(const void *a, const void *b)
{
    const velo_ast_node_t *x = ((const q_decl_t *)a)->decl;
    const velo_ast_node_t *y = ((const q_decl_t *)b)->decl;
    const velo_ast_node_t *xo = ((const q_decl_t *)a)->owner;
    const velo_ast_node_t *yo = ((const q_decl_t *)b)->owner;
    if (xo != NULL && yo != NULL) {
        x = xo;
        y = yo;
    }
    size_t n = x->text_len < y->text_len ? x->text_len : y->text_len;
    int c = n != 0 ? memcmp(x->text, y->text, n) : 0;
    if (c != 0) {
        return c;
    }
    return (x->text_len > y->text_len) - (x->text_len < y->text_len);
}

size_t
q_find_checked(const q_session_t *s, const q_item_t *item, q_decl_t *out,
               size_t max)
{
    size_t n = 0;
    if (s->types == NULL) {
        return 0;
    }
    const velo_ast_list_t *top = &s->loaded.merged->items;
    const char *want = item->owner != NULL ? item->owner : item->name;
    uint32_t want_len = item->owner != NULL ? item->owner_len : item->name_len;
    for (size_t i = 0; i < top->count && n < max; i++) {
        const velo_ast_node_t *d = top->items[i];
        const char *name;
        uint32_t len;
        if (d->kind == VELO_AST_IMPORT || d->mod_id != s->mod_id ||
            d->text == NULL) {
            continue;
        }
        if (d->static_of != NULL) {
            /* Answered as the top-level task it runs as: the compiler's
             * reports name it so. */
            if (item->owner != NULL &&
                q_is_static_method_of(d, item->owner, item->owner_len,
                                      item->name, item->name_len)) {
                out[n++] = (q_decl_t){d, NULL};
            }
            continue;
        }
        q_source_name(d, &name, &len);
        if (!text_is(name, len, want, want_len)) {
            continue;
        }
        if (item->owner == NULL) {
            out[n++] = (q_decl_t){d, NULL};
            continue;
        }
        if (d->b == NULL) {
            continue;
        }
        for (size_t k = 0; k < d->b->items.count && n < max; k++) {
            const velo_ast_node_t *m = d->b->items.items[k];
            if (m->kind == VELO_AST_TASK_DECL &&
                text_is(m->text, m->text_len, item->name, item->name_len)) {
                out[n++] = (q_decl_t){m, d};
            }
        }
    }
    if (n != 0) {
        qsort(out, n, sizeof(*out), checked_cmp);
    }
    return n;
}

void
q_signature_of_ast(const velo_ast_node_t *decl, q_str_t *out)
{
    q_str_puts(out, decl->flag ? "async def " : "def ");
    q_str_put(out, decl->text, decl->text_len);
    q_str_put(out, "(", 1);
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        const struct velo_lang_type *t = p->rtype != NULL ? p->rtype
                                         : p->a != NULL   ? p->a->rtype
                                                          : NULL;
        if (i != 0) {
            q_str_puts(out, ", ");
        }
        if (p->flag) {
            q_str_puts(out, "mut ");
        }
        q_str_put(out, p->text, p->text_len);
        const bool self = p->text_len == 4 && memcmp(p->text, "self", 4) == 0;
        if (t != NULL && !self) {
            q_str_puts(out, ": ");
            q_type_text(t, out);
        }
    }
    q_str_put(out, ")", 1);
    const struct velo_lang_type *r =
        decl->a != NULL ? decl->a->rtype : decl->rtype;
    if (r != NULL) {
        q_str_puts(out, " -> ");
        q_type_text(r, out);
    }
}

/* ------------------------------------------------------------------ JSON ---
 */

/* The length of the UTF-8 sequence at @p p, or 0 for an invalid one. */
static size_t
utf8_len(const char *p, size_t n)
{
    unsigned char c = (unsigned char)p[0];
    size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    if (len == 0 || c > 0xF4 || len > n) {
        return 0;
    }
    for (size_t i = 1; i < len; i++) {
        if (((unsigned char)p[i] & 0xC0) != 0x80) {
            return 0;
        }
    }
    return len;
}

void
q_json_str(FILE *out, const char *text, size_t n)
{
    fputc('"', out);
    for (size_t i = 0; i < n; i++) {
        // text holds n bytes: q_str_c gives "" only when the string is empty
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
        unsigned char c = (unsigned char)text[i];
        if (c >= 0x80) {
            size_t len = utf8_len(text + i, n - i);
            if (len == 0) {
                fputs("\xef\xbf\xbd", out); /* U+FFFD: JSON is UTF-8 */
            } else {
                fwrite(text + i, 1, len, out);
                i += len - 1;
            }
        } else if (c == '"' || c == '\\') {
            fputc('\\', out);
            fputc(c, out);
        } else if (c == '\n') {
            fputs("\\n", out);
        } else if (c < 0x20) {
            fprintf(out, "\\u%04x", (unsigned)c);
        } else {
            fputc(c, out);
        }
    }
    fputc('"', out);
}

void
q_json_header(const q_session_t *s, FILE *out)
{
    fputs("\"module\":", out);
    q_json_str(out, s->module, strlen(s->module));
    if (s->from_module != NULL) {
        fputs(",\"from\":", out);
        q_json_str(out, s->from_module, strlen(s->from_module));
    }
    fputs(",\"errors\":[", out);
    if (s->broken) {
        fputs("{\"file\":", out);
        if (s->err_file.n != 0) {
            q_json_str(out, q_str_c(&s->err_file), s->err_file.n);
        } else {
            fputs("null", out);
        }
        fprintf(out, ",\"line\":%u,\"col\":%u,\"message\":", s->err_line,
                s->err_col);
        if (s->err_msg.p != NULL) {
            q_json_str(out, s->err_msg.p, s->err_msg.n);
        } else {
            fputs("\"\"", out);
        }
        fputc('}', out);
    }
    fputs("],", out);
}

void
q_text_header(const q_session_t *s, FILE *out)
{
    fprintf(out, "module %s", s->module);
    if (s->from_module != NULL) {
        fprintf(out, " from %s", s->from_module);
    }
    fputc('\n', out);
    q_text_error(s, out);
}

void
q_text_error(const q_session_t *s, FILE *out)
{
    if (s->broken) {
        fprintf(out, "error %s%s%u:%u: %s\n", q_str_c(&s->err_file),
                s->err_file.n != 0 ? ":" : "", s->err_line, s->err_col,
                q_str_c(&s->err_msg));
    }
}

/* --------------------------------------------------------------- session ---
 */

/* The first error only; a message loses the directory the module was named
 * by, so the bytes do not depend on where the query ran from. */
static void
session_fail(q_session_t *s, const char *file, uint32_t line, uint32_t col,
             const char *msg)
{
    if (s->broken) {
        return;
    }
    s->broken = true;
    /* An imported module's error is at that module's line. */
    if (file != NULL && strcmp(q_path_base(file), q_path_base(s->path)) != 0) {
        q_str_puts(&s->err_file, q_path_base(file));
    }
    s->err_line = line;
    s->err_col = col;
    size_t dn = strlen(s->dir);
    const char *p = msg;
    while (*p != '\0') {
        const char *hit = dn != 0 ? strstr(p, s->dir) : NULL;
        if (hit == NULL) {
            q_str_puts(&s->err_msg, p);
            break;
        }
        q_str_put(&s->err_msg, p, (size_t)(hit - p));
        p = hit + dn;
    }
}

char *
q_read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    q_str_t s = {0};
    bool ok = q_str_read(&s, f);
    fclose(f);
    if (!ok) {
        q_str_free(&s);
        return NULL;
    }
    *len = s.n;
    return s.p != NULL ? s.p : calloc(1, 1);
}

static bool
session_parse(q_session_t *s, const char *source, size_t len)
{
    if (velo_lexer_run(source, len, &s->toks) == VELO_ERROR_OUT_OF_MEMORY) {
        return false;
    }
    s->have_toks = true;
    if (s->toks.error != VELO_SUCCESS) {
        /* What precedes the bad line still outlines. */
        session_fail(s, NULL, s->toks.error_line, s->toks.error_col,
                     s->toks.error_msg);
        size_t keep = 0;
        for (uint32_t l = 1; l < s->toks.error_line && keep < len; keep++) {
            l += source[keep] == '\n' ? 1U : 0U;
        }
        velo_token_list_destroy(&s->toks);
        s->have_toks = false;
        if (velo_lexer_run(source, keep, &s->toks) ==
            VELO_ERROR_OUT_OF_MEMORY) {
            return false;
        }
        s->have_toks = true;
        if (s->toks.error != VELO_SUCCESS) {
            return true;
        }
    }
    velo_parse_diag_t diag = {0};
    velo_error_code_t rc = velo_parse_recovering(&s->toks, &s->tree, &diag);
    if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        return false;
    }
    if (rc != VELO_SUCCESS) {
        session_fail(s, NULL, diag.error_line, diag.error_col, diag.error_msg);
    }
    return true;
}

/* A module with no `main` is a library, and a generic nothing instantiates is
 * no error in one. A program's is, unless a scan only asks what names mean. */
static bool
session_reads_library(const q_session_t *s)
{
    if (s->scanning) {
        return true;
    }
    for (size_t i = 0; s->tree != NULL && i < s->tree->items.count; i++) {
        const velo_ast_node_t *d = s->tree->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL &&
            text_is(d->text, d->text_len, "main", 4)) {
            return false;
        }
    }
    return true;
}

bool
q_entry_has_main(const velo_ast_node_t *program)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->mod_id == 0 &&
            text_is(d->text, d->text_len, "main", 4)) {
            return true;
        }
    }
    return false;
}

/* Finds @p s's module among the modules of the importer's loaded graph and
 * sets s->mod_id, or s->not_imported. False on OOM. */
static bool
session_find_in_importer(q_session_t *s)
{
    char *key = q_module_key(s->path);
    if (key == NULL) {
        return false;
    }
    const velo_ast_node_t *program = s->loaded.merged;
    bool found = false;
    for (size_t i = 0; i < program->nmod_paths && !found; i++) {
        char *k = q_module_key(program->mod_paths[i]);
        if (k == NULL) {
            free(key);
            return false;
        }
        found = strcmp(k, key) == 0;
        if (found) {
            s->mod_id = (uint16_t)i;
        }
        free(k);
    }
    free(key);
    s->not_imported = !found;
    return true;
}

static void
session_check(q_session_t *s)
{
    if (s->broken) {
        return;
    }
    /* The list, because a diagnostic names its own module there: an error in
     * an import is at that module's line. */
    velo_lang_eval_diag_t diag = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    const bool from = s->from_path != NULL;
    velo_error_code_t rc = velo_lang_load_rooted(
        from ? s->from_path : s->path, from ? s->from_root : s->extra_root,
        from ? NULL : s->entry_src,
        !from && s->entry_src != NULL ? s->entry_len : 0, &s->loaded, &diags,
        &diag);
    s->have_loaded = rc == VELO_SUCCESS;
    if (rc == VELO_SUCCESS && from &&
        (!session_find_in_importer(s) || s->not_imported)) {
        if (!s->not_imported) {
            session_fail(s, NULL, 0, 0, "out of memory");
        }
        velo_lang_diag_list_destroy(&diags);
        return;
    }
    if (rc == VELO_SUCCESS) {
        s->loaded.merged->library_check =
            from ? !q_entry_has_main(s->loaded.merged)
                 : session_reads_library(s);
        rc = velo_lang_typecheck_diags(s->loaded.merged, &diag, &diags, NULL,
                                       &s->types);
    }
    if (rc != VELO_SUCCESS) {
        const velo_lang_diag_t *first = NULL;
        for (size_t i = 0; i < diags.count && first == NULL; i++) {
            if (diags.items[i].severity == VELO_LANG_SEVERITY_ERROR) {
                first = &diags.items[i];
            }
        }
        velo_lang_typeinfo_free(s->types);
        s->types = NULL;
        const char *at = first != NULL ? first->path : diag.path;
        if (from && (at == NULL || at[0] == '\0')) {
            at = s->from_path; /* the entry's own: the importer's */
        }
        if (first != NULL) {
            session_fail(s, at, first->line, first->col, first->msg);
        } else {
            session_fail(s, at, diag.line, diag.col, diag.msg);
        }
    }
    velo_lang_diag_list_destroy(&diags);
}

void
q_session_free(q_session_t *s)
{
    for (size_t i = 0; i < s->nitems; i++) {
        q_str_free(&s->items[i].signature);
        q_str_free(&s->items[i].decorators);
    }
    free(s->items);
    velo_lang_typeinfo_free(s->types);
    if (s->have_loaded) {
        velo_lang_loaded_free(&s->loaded);
    }
    velo_ast_free(s->tree);
    if (s->have_toks) {
        velo_token_list_destroy(&s->toks);
    }
    q_str_free(&s->err_msg);
    q_str_free(&s->err_file);
    free(s->entry_src);
    free(s->path);
    free(s->module);
    free(s->dir);
    free(s->extra_root);
    free(s->from_path);
    free(s->from_module);
    free(s->from_root);
}

bool
q_session_set_root(q_session_t *s, const char *root)
{
    free(s->extra_root);
    s->extra_root = root != NULL ? dup_range(root, strlen(root)) : NULL;
    return root == NULL || s->extra_root != NULL;
}

void
q_session_blame(q_session_t *s, const q_module_t *from)
{
    if (s->broken) {
        return;
    }
    s->broken = true;
    s->err_line = from->err_line;
    s->err_col = from->err_col;
    q_str_puts(&s->err_msg, q_str_c(&from->err_msg));
    q_str_puts(&s->err_file, q_str_c(&from->err_file));
}

/* ---------------------------------------------------------- spec resolve ---
 */

static bool
has_velo_suffix(const char *text, size_t n)
{
    return n > 5 && memcmp(text + n - 5, ".velo", 5) == 0;
}

/* Is @p text (@p n bytes) a dotted MODULE PATH (`pkg.mod`): two or more
 * identifier segments joined by '.'? A file path (`./sub/lib`, `lib.velo`)
 * is not. */
static bool
is_module_path(const char *text, size_t n)
{
    if (has_velo_suffix(text, n) || memchr(text, '.', n) == NULL) {
        return false;
    }
    size_t seg = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || text[i] == '.') {
            if (seg == 0) {
                return false;
            }
            seg = 0;
            continue;
        }
        char ch = text[i];
        bool ok = ch == '_' || (ch >= 'a' && ch <= 'z') ||
                  (ch >= 'A' && ch <= 'Z') ||
                  (seg > 0 && ch >= '0' && ch <= '9');
        if (!ok) {
            return false;
        }
        seg++;
    }
    return true;
}

/* Binds @p s to the module @p text names, exactly as written. False when
 * there is none. */
static bool
session_bind_exact(q_session_t *s, const char *text, size_t n, char **source,
                   size_t *len)
{
    bool made_root = false;
    const char *embedded = velo_lang_stdlib_source(text, n);
    if (embedded == NULL && is_module_path(text, n)) {
        /* A standard package reserves its head, as the loader does: a
         * `gpu.x` that is no stdlib module is no file either. */
        const char *dot = memchr(text, '.', n);
        if (velo_lang_stdlib_is_package(text, (size_t)(dot - text))) {
            return false;
        }
    }
    if (embedded != NULL && !has_velo_suffix(text, n)) {
        s->module = dup_range(text, n);
        s->path = malloc(n + 3);
        s->dir = calloc(1, 1);
        *len = strlen(embedded);
        *source = dup_range(embedded, *len);
        if (s->path != NULL) {
            snprintf(s->path, n + 3, "<%.*s>", (int)n, text);
        }
    } else {
        q_str_t p = {0};
        /* A dotted name is a package module under the working directory:
         * `pkg.mod` is pkg/mod.velo, named `pkg.mod`, and its imports also
         * resolve from the working directory (the root above the package). */
        const bool dotted = is_module_path(text, n);
        if (dotted) {
            for (size_t i = 0; i < n; i++) {
                char ch = text[i];
                if (ch == '.') {
                    ch = '/';
                }
                q_str_put(&p, &ch, 1);
            }
        } else {
            q_str_put(&p, text, n);
        }
        if (!has_velo_suffix(text, n)) {
            q_str_puts(&p, ".velo");
        }
        *source = q_read_file(q_str_c(&p), len);
        if (*source == NULL) {
            q_str_free(&p);
            return false;
        }
        s->path = dup_range(q_str_c(&p), p.n);
        const char *base = q_path_base(q_str_c(&p));
        s->dir = dup_range(q_str_c(&p), (size_t)(base - q_str_c(&p)));
        s->module =
            dotted ? dup_range(text, n) : dup_range(base, strlen(base) - 5);
        if (dotted && s->extra_root == NULL) {
            s->extra_root = calloc(1, 1); /* "": the working directory */
            made_root = true;
        }
        q_str_free(&p);
        if (dotted && s->extra_root == NULL) {
            free(s->module);
            s->module = NULL;
        }
    }
    if (s->path != NULL && s->module != NULL && s->dir != NULL &&
        *source != NULL) {
        return true;
    }
    /* session_bind_spec tries the next prefix on this session. */
    free(s->path);
    free(s->module);
    free(s->dir);
    if (made_root) {
        free(s->extra_root);
        s->extra_root = NULL;
    }
    free(*source);
    s->path = NULL;
    s->module = NULL;
    s->dir = NULL;
    *source = NULL;
    return false;
}

/* Binds @p s to the module @p text names; a renamed standard module's old
 * name (`cuda`) that is no module as written binds the new one, as an import
 * of it does, and is recorded in s->renamed. False when there is none. */
static bool
session_bind(q_session_t *s, const char *text, size_t n, char **source,
             size_t *len)
{
    if (session_bind_exact(s, text, n, source, len)) {
        return true;
    }
    const velo_lang_module_rename_t *rn = velo_lang_module_rename_find(text, n);
    if (rn == NULL || !session_bind_exact(s, rn->new_name, strlen(rn->new_name),
                                          source, len)) {
        return false;
    }
    s->renamed = rn;
    return true;
}

/* Says on @p err that the module @p s is bound to was asked for by an old
 * name: the loader's warning for the same rename, as an import writes it. */
static void
warn_renamed(const q_session_t *s, const char *flag, FILE *err)
{
    if (s->renamed == NULL) {
        return;
    }
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    if (velo_lang_meta_warn_module_renamed(
            s->renamed->old_name, (uint32_t)strlen(s->renamed->old_name),
            s->renamed->new_name, s->renamed->removed_in, false, "", 0, 0,
            &diags) &&
        diags.count > 0) {
        fprintf(err, "velo: %s: warning: %s\n", flag, diags.items[0].msg);
    }
    velo_lang_diag_list_destroy(&diags);
}

/* Splits `<module>.<rest>`: `.velo.` ends a path, else the longest dotted
 * prefix naming a module wins. */
static bool
session_bind_spec(q_session_t *s, const char *spec, const char **rest,
                  char **source, size_t *len)
{
    const char *v = strstr(spec, ".velo.");
    if (v != NULL) {
        *rest = v + 6;
        return session_bind(s, spec, (size_t)(v + 5 - spec), source, len);
    }
    for (const char *dot = strrchr(spec, '.'); dot != NULL;) {
        *rest = dot + 1;
        if (session_bind(s, spec, (size_t)(dot - spec), source, len)) {
            return true;
        }
        const char *prev = NULL;
        for (const char *p = spec; p < dot; p++) {
            prev = *p == '.' ? p : prev;
        }
        dot = prev;
    }
    return false;
}

bool
q_session_open(q_session_t *s, const char *module, bool check)
{
    char *source = NULL;
    size_t len = 0;
    if (!session_bind(s, module, strlen(module), &source, &len)) {
        return false;
    }
    s->scanning = true;
    bool ok = session_parse(s, source, len);
    free(source);
    s->unparsed = s->broken;
    if (ok && check) {
        session_check(s);
    }
    return ok;
}

bool
q_session_open_case(q_session_t *s, const char *module, bool check,
                    size_t index)
{
    char *source = NULL;
    size_t len = 0;
    if (!session_bind(s, module, strlen(module), &source, &len)) {
        return false;
    }
    s->scanning = true;
    s->entry_src = q_case_program(source, index, &s->entry_len);
    free(source);
    if (s->entry_src == NULL) {
        return false;
    }
    bool ok = session_parse(s, s->entry_src, s->entry_len);
    s->unparsed = s->broken;
    if (ok && check) {
        session_check(s);
    }
    return ok;
}

static const char *const g_flag[] = {"--outline", "--slice",   "--facts",
                                     "--uses",    "--callers", "--match"};

/* The declaration @p rest names in the session's module. */
static const q_item_t *
item_named(const q_session_t *s, const char *rest)
{
    const char *dot = strchr(rest, '.');
    return dot != NULL ? q_item_find(s, rest, (size_t)(dot - rest), dot + 1,
                                     strlen(dot + 1))
                       : q_item_find(s, NULL, 0, rest, strlen(rest));
}

/* Binds @p s's importer to the module @p from names (`--from`), as a module
 * is bound for a query. False, with one line on @p err, when there is none. */
static bool
session_bind_from(q_session_t *s, const char *from, FILE *err)
{
    q_session_t imp = {0};
    char *source = NULL;
    size_t len = 0;
    if (!session_bind(&imp, from, strlen(from), &source, &len)) {
        fprintf(err, "velo: --facts: no module '%s' for --from\n", from);
        q_session_free(&imp);
        return false;
    }
    free(source);
    warn_renamed(&imp, "--from", err);
    s->from_path = imp.path;
    s->from_module = imp.module;
    s->from_root = imp.extra_root;
    imp.path = NULL;
    imp.module = NULL;
    imp.extra_root = NULL;
    q_session_free(&imp);
    return true;
}

int
velo_lang_query_run(velo_query_kind_t kind, const char *spec, bool json,
                    const char *from, FILE *out, FILE *err)
{
    const char *const *flag = g_flag;
    if (kind != VELO_QUERY_OUTLINE && kind != VELO_QUERY_SLICE &&
        kind != VELO_QUERY_FACTS) {
        fprintf(err, "velo: %s: scans a module set\n", flag[kind]);
        return VELO_QUERY_EXIT_REFUSED;
    }
    q_session_t s = {0};
    char *source = NULL;
    size_t len = 0;
    const char *rest = NULL;
    bool bound = kind == VELO_QUERY_OUTLINE
                     ? session_bind(&s, spec, strlen(spec), &source, &len)
                     : session_bind_spec(&s, spec, &rest, &source, &len);
    if (!bound) {
        fprintf(err, "velo: %s: no module in '%s'\n", flag[kind], spec);
        free(source);
        q_session_free(&s);
        return VELO_QUERY_EXIT_REFUSED;
    }
    warn_renamed(&s, flag[kind], err);
    if (kind == VELO_QUERY_FACTS && from != NULL &&
        !session_bind_from(&s, from, err)) {
        free(source);
        q_session_free(&s);
        return VELO_QUERY_EXIT_REFUSED;
    }
    bool ok = session_parse(&s, source, len);
    free(source);
    if (ok) {
        session_check(&s);
        ok = s.not_imported || q_items_build(&s);
    }
    int status = VELO_QUERY_EXIT_REFUSED;
    if (!ok) {
        fprintf(err, "velo: %s: out of memory\n", flag[kind]);
    } else if (s.not_imported) {
        fprintf(err,
                "velo: --facts: %s does not import %s, directly or through "
                "another module\n",
                s.from_module, s.module);
    } else if (kind == VELO_QUERY_OUTLINE) {
        status = q_print_outline(&s, json, out);
    } else {
        const q_item_t *item = item_named(&s, rest);
        if (item == NULL) {
            fprintf(err, "velo: %s: no declaration '%s' in module %s\n",
                    flag[kind], rest, s.module);
        } else if (kind == VELO_QUERY_SLICE) {
            status = q_print_slice(&s, item, json, out);
        } else {
            status = q_print_facts(&s, item, json, out, err);
        }
    }
    q_session_free(&s);
    return status;
}

int
velo_lang_query_scan(velo_query_kind_t kind, const char *spec,
                     const velo_query_scan_opts_t *opts, FILE *out, FILE *err)
{
    if (kind == VELO_QUERY_MATCH) {
        return q_print_match(spec, opts, out, err);
    }
    const char *flag = g_flag[kind];
    q_session_t s = {0};
    char *source = NULL;
    size_t len = 0;
    const char *rest = NULL;
    s.scanning = true;
    if (!session_bind_spec(&s, spec, &rest, &source, &len)) {
        fprintf(err, "velo: %s: no module in '%s'\n", flag, spec);
        free(source);
        q_session_free(&s);
        return VELO_QUERY_EXIT_REFUSED;
    }
    warn_renamed(&s, flag, err);
    bool ok = session_parse(&s, source, len);
    free(source);
    if (ok) {
        session_check(&s);
        ok = q_items_build(&s);
    }
    int status = VELO_QUERY_EXIT_REFUSED;
    const q_item_t *item = ok ? item_named(&s, rest) : NULL;
    if (!ok) {
        fprintf(err, "velo: %s: out of memory\n", flag);
    } else if (item == NULL) {
        fprintf(err, "velo: %s: no declaration '%s' in module %s\n", flag, rest,
                s.module);
    } else {
        status =
            q_print_uses(&s, item, kind == VELO_QUERY_CALLERS, opts, out, err);
    }
    q_session_free(&s);
    return status;
}
