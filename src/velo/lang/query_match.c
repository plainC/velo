/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* --match: structural search. A pattern is velo source with holes, parsed by
 * the one parser into the one tree shape, so a pattern needs no grammar of its
 * own. Syntax comes from each module's recovering parse, which is what the
 * source says; what a name means comes from the checker's stamps, looked up by
 * source position, so an alias matches the name it stands for. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_assert.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/query.h"

#include "query_internal.h"

/* `$x` is spelled as an identifier no source uses, so the parser takes it in
 * every position a name can stand. */
#define Q_HOLE "q__hole_"
#define Q_HOLE_LEN 8u
#define Q_HOLE_ANY "q__hole__"
#define Q_HOLE_REST "q__rest"
#define Q_MAX_BINDS 32

typedef struct {
    const char *name;
    uint32_t len;
    const velo_ast_node_t *node; /**< What it stands for; NULL: @c text. */
    const char *text;            /**< A bound name: `for $i in ...`. */
    uint32_t text_len;
} q_bind_t;

typedef struct {
    uint32_t line;
    uint32_t col;
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner;
    const char *spelled; /**< The name stamped; NULL for a folded const. */
    uint32_t spelled_len;
} q_stamp_t;

typedef struct {
    const q_session_t *s;
    q_stamp_t *stamps;
    size_t nstamps;
    size_t stamps_cap;
    bool sorted;
    bool oom;

    q_bind_t binds[Q_MAX_BINDS];
    int nbinds;
    const velo_ast_node_t **hits;
    size_t nhits;
    size_t hits_cap;
} q_matcher_t;

static bool
is_hole_text(const char *text, uint32_t len)
{
    return text != NULL && len >= Q_HOLE_LEN &&
           memcmp(text, Q_HOLE, Q_HOLE_LEN) == 0;
}

static bool
is_rest(const velo_ast_node_t *n)
{
    const velo_ast_node_t *e = n->kind == VELO_AST_EXPR_STMT ? n->a : n;
    return e != NULL && e->kind == VELO_AST_IDENT &&
           e->text_len == strlen(Q_HOLE_REST) &&
           memcmp(e->text, Q_HOLE_REST, e->text_len) == 0;
}

static bool
same_text(const char *a, uint32_t an, const char *b, uint32_t bn)
{
    return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

/* ------------------------------------------------------------ the stamps ---
 */

static void
stamp_visit(void *ctx, const q_stamp_walk_t *w, const velo_ast_node_t *at,
            const velo_ast_node_t *decl, const velo_ast_node_t *owner,
            const char *kind)
{
    (void)w;
    q_matcher_t *m = ctx;
    if (decl->kind == VELO_AST_SLEEP) {
        return; /* a lowered `time.sleep(d)` names no declaration */
    }
    /* `Color.RED` stamps the enum and the member at one node, and the source's
     * `Color` is its own node: the enum's stamp belongs on the base. */
    if (at->kind == VELO_AST_ATTR && strcmp(kind, "ref") == 0 &&
        decl->kind == VELO_AST_ENUM_DECL) {
        if (at->a == NULL || at->a->kind != VELO_AST_IDENT) {
            return;
        }
        at = at->a;
    }
    if (m->nstamps == m->stamps_cap) {
        size_t cap = m->stamps_cap != 0 ? m->stamps_cap * 2 : 256;
        q_stamp_t *grown = realloc(m->stamps, cap * sizeof(*grown));
        if (grown == NULL) {
            m->oom = true;
            return;
        }
        m->stamps = grown;
        m->stamps_cap = cap;
    }
    const bool name = at->kind == VELO_AST_IDENT || at->kind == VELO_AST_ATTR ||
                      at->kind == VELO_AST_TYPE;
    m->stamps[m->nstamps++] = (q_stamp_t){at->line,
                                          at->col,
                                          decl,
                                          owner,
                                          name ? at->text : NULL,
                                          name ? at->text_len : 0};
}

static int
stamp_cmp(const void *a, const void *b)
{
    const q_stamp_t *x = a;
    const q_stamp_t *y = b;
    int c = (x->line > y->line) - (x->line < y->line);
    return c != 0 ? c : (x->col > y->col) - (x->col < y->col);
}

/* The main module's stamps. A clone repeats its template's positions, with
 * the one meaning a source position has. */
static void
read_stamps(q_matcher_t *m)
{
    const velo_ast_node_t *program = m->s->loaded.merged;
    m->nstamps = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->mod_id == 0 && d->kind != VELO_AST_IMPORT &&
            !q_stamps_walk(d, stamp_visit, m)) {
            m->oom = true;
        }
    }
    if (m->nstamps != 0) {
        qsort(m->stamps, m->nstamps, sizeof(*m->stamps), stamp_cmp);
    }
}

/* The first stamp at @p t's position, or NULL. An f-string's names share one
 * position, and an enum member holds two stamps, so a reader scans the run. */
static const q_stamp_t *
stamp_at(const q_matcher_t *m, const velo_ast_node_t *t)
{
    if (m->nstamps == 0) {
        return NULL;
    }
    q_stamp_t key = {.line = t->line, .col = t->col};
    const q_stamp_t *hit =
        bsearch(&key, m->stamps, m->nstamps, sizeof(*m->stamps), stamp_cmp);
    while (hit != NULL && hit != m->stamps && stamp_cmp(hit - 1, &key) == 0) {
        hit--;
    }
    return hit;
}

/* ---------------------------------------------------------- the matching ---
 */

static bool match_node(q_matcher_t *m, const velo_ast_node_t *p,
                       const velo_ast_node_t *t);

/* Are two source subtrees the same? A hole used twice asks this. */
static bool
same_tree(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->kind != b->kind || a->op != b->op || a->flag != b->flag ||
        !same_text(a->text, a->text_len, b->text, b->text_len) ||
        a->items.count != b->items.count) {
        return false;
    }
    for (size_t i = 0; i < a->items.count; i++) {
        if (!same_tree(a->items.items[i], b->items.items[i])) {
            return false;
        }
    }
    return same_tree(a->a, b->a) && same_tree(a->b, b->b) &&
           same_tree(a->c, b->c);
}

static bool
bound_same(const q_bind_t *b, const velo_ast_node_t *t, const char *text,
           uint32_t len)
{
    if (b->node != NULL && t != NULL) {
        return same_tree(b->node, t);
    }
    const char *have = b->node != NULL ? b->node->text : b->text;
    uint32_t have_len = b->node != NULL ? b->node->text_len : b->text_len;
    const char *want = t != NULL ? t->text : text;
    uint32_t want_len = t != NULL ? t->text_len : len;
    const bool name = (b->node == NULL || b->node->kind == VELO_AST_IDENT) &&
                      (t == NULL || t->kind == VELO_AST_IDENT);
    return name && same_text(have, have_len, want, want_len);
}

/* Binds a hole to a node, or to a bound name's text when @p t is NULL. A hole
 * bound before must stand for the same source. */
static bool
bind_hole(q_matcher_t *m, const char *name, uint32_t len,
          const velo_ast_node_t *t, const char *text, uint32_t text_len)
{
    if (same_text(name, len, Q_HOLE_ANY, (uint32_t)strlen(Q_HOLE_ANY))) {
        return true;
    }
    for (int i = 0; i < m->nbinds; i++) {
        if (same_text(m->binds[i].name, m->binds[i].len, name, len)) {
            return bound_same(&m->binds[i], t, text, text_len);
        }
    }
    m->binds[m->nbinds++] = (q_bind_t){name, len, t, text, text_len};
    return true;
}

/* The pattern qualifier @p q (an IDENT, or ATTRs down to one) as dotted
 * text into @p out (`gpu.cuda`). False for any other shape. */
static bool
qualifier_text(const velo_ast_node_t *q, q_str_t *out)
{
    if (q == NULL) {
        return false;
    }
    if (q->kind == VELO_AST_ATTR) {
        if (!qualifier_text(q->a, out)) {
            return false;
        }
        q_str_put(out, ".", 1);
        q_str_put(out, q->text, q->text_len);
        return true;
    }
    if (q->kind != VELO_AST_IDENT) {
        return false;
    }
    q_str_put(out, q->text, q->text_len);
    return true;
}

/* Does qualifier @p qual name module @p mod: its whole path (`gpu.cuda`) or
 * its last segment, the local name `from gpu import cuda` binds? */
static bool
qualifier_names_module(const q_str_t *qual, const q_str_t *mod)
{
    const char *m = q_str_c(mod);
    const char *dot = strrchr(m, '.');
    const char *tail = dot != NULL ? dot + 1 : m;
    return same_text(q_str_c(qual), (uint32_t)qual->n, m, (uint32_t)mod->n) ||
           same_text(q_str_c(qual), (uint32_t)qual->n, tail,
                     (uint32_t)strlen(tail));
}

/* Does the stamped declaration answer to the pattern's name, `name` or
 * `scope.name`, where a scope is its module or its struct? */
static bool
stamp_answers(const q_matcher_t *m, const q_stamp_t *st,
              const velo_ast_node_t *p)
{
    const char *name;
    uint32_t len;
    const velo_ast_node_t *d = st->decl;
    q_source_name(d, &name, &len);
    if (!same_text(p->text, p->text_len, name, len)) {
        return false;
    }
    if (p->kind != VELO_AST_ATTR) {
        return st->owner == NULL;
    }
    if (st->owner != NULL) {
        q_source_name(st->owner, &name, &len);
        return same_text(p->a->text, p->a->text_len, name, len);
    }
    q_str_t mod = {0};
    q_module_name(m->s->loaded.merged, d->mod_id, m->s->module, &mod);
    q_str_t qual = {0};
    bool same =
        qualifier_text(p->a, &qual) && qualifier_names_module(&qual, &mod);
    q_str_free(&qual);
    q_str_free(&mod);
    return same;
}

/* Is the pattern's name written exactly as the source writes it? */
static bool
spelled_alike(const velo_ast_node_t *p, const velo_ast_node_t *t)
{
    if (p->kind != t->kind ||
        !same_text(p->text, p->text_len, t->text, t->text_len)) {
        return false;
    }
    return p->kind != VELO_AST_ATTR ||
           (t->a != NULL && t->a->kind == VELO_AST_IDENT &&
            same_text(p->a->text, p->a->text_len, t->a->text, t->a->text_len));
}

/* A folded const has no spelling of its own, so its name is read off @p t. */
static bool
const_named(const q_stamp_t *st, const velo_ast_node_t *t)
{
    const char *name;
    uint32_t len;
    q_source_name(st->decl, &name, &len);
    return same_text(t->text, t->text_len, name, len);
}

/* A pattern's name, against a name-shaped node of the source. A top-level
 * declaration's stamp settles it either way, unless the pattern writes what the
 * source writes; a member's only says yes, because `p.x` in a pattern is also
 * just that source. @return true when the
 * checker decided, the verdict in @p verdict. */
static bool
match_stamped(const q_matcher_t *m, const velo_ast_node_t *p,
              const velo_ast_node_t *t, bool *verdict)
{
    const bool pname = p->kind == VELO_AST_IDENT || p->kind == VELO_AST_TYPE ||
                       (p->kind == VELO_AST_ATTR && p->a != NULL &&
                        p->a->kind == VELO_AST_IDENT &&
                        !is_hole_text(p->a->text, p->a->text_len));
    const bool tname = t->kind == VELO_AST_IDENT || t->kind == VELO_AST_ATTR ||
                       t->kind == VELO_AST_TYPE;
    if (!pname || !tname) {
        return false;
    }
    const q_stamp_t *st = stamp_at(m, t);
    const q_stamp_t *end = m->stamps + m->nstamps;
    const bool verbatim = spelled_alike(p, t);
    bool settled = false;
    for (; st != NULL && st < end && st->line == t->line && st->col == t->col;
         st++) {
        if (st->spelled != NULL
                ? !same_text(st->spelled, st->spelled_len, t->text, t->text_len)
                : !const_named(st, t)) {
            continue; /* another name of this f-string */
        }
        if (stamp_answers(m, st, p)) {
            *verdict = true;
            return true;
        }
        settled |= st->owner == NULL && st->spelled != NULL && !verbatim;
    }
    *verdict = false;
    return settled;
}

static void
hit_add(q_matcher_t *m, const velo_ast_node_t *t)
{
    if (m->nhits == m->hits_cap) {
        size_t cap = m->hits_cap != 0 ? m->hits_cap * 2 : 16;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)m->hits, cap * sizeof(*grown));
        if (grown == NULL) {
            m->oom = true;
            return;
        }
        m->hits = grown;
        m->hits_cap = cap;
    }
    m->hits[m->nhits++] = t;
}

/* Tries one node as the pattern statement. */
static bool
search_one(q_matcher_t *m, const velo_ast_node_t *p, const velo_ast_node_t *t,
           bool all)
{
    int binds = m->nbinds;
    size_t hits = m->nhits;
    if (!match_node(m, p, t)) {
        m->nbinds = binds;
        m->nhits = hits;
        return false;
    }
    if (all) {
        if (m->nhits == hits) {
            hit_add(m, t->kind == VELO_AST_EXPR_STMT ? t->a : t);
        }
        m->nbinds = binds;
    }
    return true;
}

/* Every descendant of @p t a pattern statement can stand for. With @p all, each
 * is a hit; otherwise the first ends the search. */
static bool
search(q_matcher_t *m, const velo_ast_node_t *p, const velo_ast_node_t *t,
       bool all)
{
    if (t == NULL) {
        return false;
    }
    if (velo_ast_is_chain(t)) {
        const velo_ast_node_t **spine = NULL;
        const velo_ast_node_t **kids = NULL;
        size_t ns = 0;
        size_t nk = 0;
        bool found = false;
        if (!velo_ast_spine_collect(t, &spine, &ns) ||
            !velo_ast_chain_children(t, &kids, &nk)) {
            m->oom = true;
            free((void *)spine);
            return false;
        }
        for (size_t i = 0; i < ns && (all || !found); i++) {
            found |= search_one(m, p, spine[i], all);
        }
        for (size_t i = 0; i < nk && (all || !found); i++) {
            found |= search(m, p, kids[i], all);
        }
        free((void *)spine);
        free((void *)kids);
        return found;
    }
    bool found = search_one(m, p, t, all);
    const velo_ast_node_t *kids[] = {t->a, t->b, t->c};
    for (size_t i = 0; i < 3 && (all || !found); i++) {
        found |= search(m, p, kids[i], all);
    }
    /* A comparison chain's links are the checker's, not source. */
    size_t nitems = t->kind == VELO_AST_CHAIN && t->aux >= 2
                        ? (size_t)t->aux + 1
                        : t->items.count;
    for (size_t i = 0; i < nitems && i < t->items.count && (all || !found);
         i++) {
        found |= search(m, p, t->items.items[i], all);
    }
    return found;
}

/* A block in a pattern means "somewhere inside": each statement stands for a
 * descendant of the source block, in any order. The last is what is reported.
 */
static bool
match_block(q_matcher_t *m, const velo_ast_node_t *p, const velo_ast_node_t *t)
{
    for (size_t i = 0; i < p->items.count; i++) {
        const velo_ast_node_t *st = p->items.items[i];
        const bool last = i + 1 == p->items.count;
        if (is_rest(st)) {
            continue;
        }
        if (!search(m, st, t, last)) {
            return false;
        }
    }
    return true;
}

/* An argument list; `$...` takes the rest of it. */
static bool
match_list(q_matcher_t *m, const velo_ast_list_t *p, const velo_ast_list_t *t)
{
    for (size_t i = 0; i < p->count; i++) {
        if (is_rest(p->items[i])) {
            return true;
        }
        if (i >= t->count || !match_node(m, p->items[i], t->items[i])) {
            return false;
        }
    }
    return p->count == t->count;
}

/* A declaration is no expression, whatever walks reach it. */
static bool
is_declaration(const velo_ast_node_t *t)
{
    switch (t->kind) {
    case VELO_AST_BLOCK:
    case VELO_AST_TASK_DECL:
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_PROTOCOL_DECL:
    case VELO_AST_ENUM_DECL:
    case VELO_AST_SUM_DECL:
    case VELO_AST_REFINE_DECL:
    case VELO_AST_CONST_DECL:
    case VELO_AST_PARAM:
    case VELO_AST_FIELD:
        return true;
    default:
        return false;
    }
}

/* Does @p p match the park a statement `<q>.sleep(<d>)` was lowered to
 * (velo_ast_lower_time_sleep: @p t's text is q, its `a` is d)? As the call
 * it was written as; the qualifier is matched as written. The park keeps no
 * record of `duration=`, so a positional and a keyword argument match alike. */
static bool
match_time_sleep(q_matcher_t *m, const velo_ast_node_t *p,
                 const velo_ast_node_t *t)
{
    const velo_ast_node_t *callee = p->a;
    if (p->kind != VELO_AST_CALL || callee == NULL ||
        callee->kind != VELO_AST_ATTR || p->items.count != 1 ||
        !same_text(callee->text, callee->text_len, "sleep", 5) ||
        callee->a == NULL || callee->a->kind != VELO_AST_IDENT) {
        return false;
    }
    const velo_ast_node_t *q = callee->a;
    if (is_hole_text(q->text, q->text_len)) {
        if (!bind_hole(m, q->text, q->text_len, NULL, t->text, t->text_len)) {
            return false;
        }
    } else if (!same_text(q->text, q->text_len, t->text, t->text_len)) {
        return false;
    }
    const velo_ast_node_t *arg = p->items.items[0];
    if (arg->kind == VELO_AST_KWARG) {
        if (!same_text(arg->text, arg->text_len, "duration", 8)) {
            return false;
        }
        arg = arg->a;
    }
    return match_node(m, arg, t->a);
}

/* Does @p p match @p t? What a pattern leaves out it does not constrain, so
 * `return` matches any return and `spawn f()` a spawn inside any domain. */
static bool
match_node(q_matcher_t *m, const velo_ast_node_t *p, const velo_ast_node_t *t)
{
    if (p == NULL) {
        return true;
    }
    if (t == NULL) {
        return false;
    }
    if (p->kind == VELO_AST_EXPR_STMT) {
        return match_node(m, p->a, t->kind == VELO_AST_EXPR_STMT ? t->a : t);
    }
    if (t->kind == VELO_AST_SLEEP && t->text != NULL) {
        return match_time_sleep(m, p, t);
    }
    /* An `assert` matches by its condition and message: the rendering of
     * its operands in the fault text is the compiler's, not source. */
    const velo_ast_node_t *p_head = velo_ast_assert_head(p);
    if (p_head != NULL) {
        const velo_ast_node_t *t_head = velo_ast_assert_head(t);
        return t_head != NULL && match_node(m, p->a, t->a) &&
               match_node(m, p_head, t_head);
    }
    if ((p->kind == VELO_AST_IDENT || p->kind == VELO_AST_TYPE) &&
        is_hole_text(p->text, p->text_len)) {
        return !is_declaration(t) &&
               bind_hole(m, p->text, p->text_len, t, NULL, 0);
    }
    bool verdict = false;
    if (match_stamped(m, p, t, &verdict)) {
        return verdict && match_list(m, &p->items, &t->items);
    }
    if (p->kind != t->kind || (p->op != 0 && p->op != t->op) ||
        (p->flag && !t->flag)) {
        return false;
    }
    if (p->kind == VELO_AST_COMPREHENSION && p->ival != t->ival) {
        return false; /* the count of tuple targets */
    }
    if ((p->kind == VELO_AST_PATTERN && p->aux != t->aux) ||
        (p->kind == VELO_AST_BOOL && p->flag != t->flag) ||
        (p->kind == VELO_AST_TYPE && p->flag != t->flag)) { /* `shared` */
        return false;
    }
    if (is_hole_text(p->text, p->text_len)) {
        if (t->text == NULL ||
            !bind_hole(m, p->text, p->text_len, NULL, t->text, t->text_len)) {
            return false;
        }
    } else if (p->text != NULL &&
               !same_text(p->text, p->text_len, t->text, t->text_len)) {
        return false;
    }
    if (p->kind == VELO_AST_BLOCK) {
        return match_block(m, p, t);
    }
    if (p->kind == VELO_AST_CHAIN) {
        /* The same comparisons over matching operands (a checked target
         * also holds its links, which are not source). */
        if (p->aux != t->aux || p->ival != t->ival || p->op != t->op ||
            p->flag != t->flag || t->items.count < (size_t)t->aux + 1) {
            return false;
        }
        for (size_t i = 0; i <= (size_t)p->aux; i++) {
            if (!match_node(m, p->items.items[i], t->items.items[i])) {
                return false;
            }
        }
        return true;
    }
    return match_node(m, p->a, t->a) && match_node(m, p->b, t->b) &&
           match_node(m, p->c, t->c) && match_list(m, &p->items, &t->items);
}

/* ----------------------------------------------------------- the pattern ---
 */

static bool
is_word_char(char c)
{
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

/* Does the word @p w stand at @p p of @p start, as a whole word? */
static bool
word_at(const char *start, const char *p, const char *w)
{
    size_t n = strlen(w);
    return strncmp(p, w, n) == 0 && !is_word_char(p[n]) &&
           (p == start || !is_word_char(p[-1]));
}

/* Past the quoted literal opening at @p p. */
static const char *
skip_quoted(const char *p)
{
    char quote = *p++;
    while (*p != '\0' && *p != quote) {
        p += p[0] == '\\' && p[1] != '\0' ? 2 : 1;
    }
    return *p != '\0' ? p + 1 : p;
}

/* Where `with Domain(...)` at @p p needs the `as` the grammar asks for: past
 * its closing parenthesis, when a `:` follows. NULL otherwise. */
static const char *
domain_needs_as(const char *start, const char *p)
{
    if (!word_at(start, p, "Domain") || p - start < 5 ||
        strncmp(p - 5, "with ", 5) != 0 || p[6] != '(') {
        return NULL;
    }
    int depth = 0;
    for (const char *q = p + 6; *q != '\0';) {
        if (*q == '"' || *q == '\'') {
            q = skip_quoted(q);
            continue;
        }
        depth += *q == '(' ? 1 : *q == ')' ? -1 : 0;
        q++;
        if (depth == 0) {
            const char *after = q;
            while (*after == ' ') {
                after++;
            }
            return *after == ':' ? q : NULL;
        }
    }
    return NULL;
}

/* The pattern as source: holes spelled, `with Domain()` and `spawn` given what
 * the grammar asks for and a pattern need not say, every line indented into one
 * task body. */
static void
pattern_source(const char *pattern, q_str_t *out)
{
    q_str_puts(out,
               "\"\"\"p.\"\"\"\n\n\ntask q__pattern():\n    \"\"\"p.\"\"\"\n"
               "    ");
    const char *as_at = NULL;
    bool spawn = false;
    bool inside = false;
    int depth = 0;
    for (const char *p = pattern; *p != '\0';) {
        if (p == as_at) {
            q_str_puts(out, " as " Q_HOLE_ANY);
        }
        if (*p == '"' || *p == '\'') {
            const char *end = skip_quoted(p);
            q_str_put(out, p, (size_t)(end - p));
            p = end;
        } else if (strncmp(p, "$...", 4) == 0) {
            q_str_puts(out, Q_HOLE_REST);
            p += 4;
        } else if (*p == '$') {
            q_str_puts(out, Q_HOLE);
            p++;
            while (is_word_char(*p)) {
                q_str_put(out, p, 1);
                p++;
            }
        } else if (*p == '\n') {
            const bool close = depth == 0 && spawn && !inside;
            q_str_puts(out, close ? " inside " Q_HOLE_ANY "\n    " : "\n    ");
            spawn = depth != 0 && spawn;
            inside = depth != 0 && inside;
            p++;
        } else {
            const char *need = domain_needs_as(pattern, p);
            as_at = need != NULL ? need : as_at;
            spawn |= word_at(pattern, p, "spawn");
            inside |= word_at(pattern, p, "inside");
            depth += *p == '(' || *p == '[' ? 1 : 0;
            depth -= *p == ')' || *p == ']' ? 1 : 0;
            q_str_put(out, p, 1);
            p++;
        }
    }
    q_str_puts(out, spawn && !inside ? " inside " Q_HOLE_ANY "\n" : "\n");
}

/* The names a module must spell to match: a dotted name's last part, because
 * its scope may be an alias. */
static void
pattern_words(const velo_ast_node_t *p, q_str_t *words, size_t *n)
{
    if (p == NULL) {
        return;
    }
    if ((p->kind == VELO_AST_IDENT || p->kind == VELO_AST_ATTR ||
         p->kind == VELO_AST_TYPE) &&
        !is_hole_text(p->text, p->text_len) && !is_rest(p) &&
        !velo_ast_callee_is_pinned_builtin(p)) {
        q_str_put(words, p->text, p->text_len);
        q_str_put(words, "", 1);
        (*n)++;
    }
    if (p->kind == VELO_AST_ATTR && p->a != NULL &&
        p->a->kind == VELO_AST_IDENT) {
        return;
    }
    pattern_words(p->a, words, n);
    pattern_words(p->b, words, n);
    pattern_words(p->c, words, n);
    for (size_t i = 0; i < p->items.count; i++) {
        pattern_words(p->items.items[i], words, n);
    }
}

static bool
spells_all(const char *source, const q_str_t *words, size_t n)
{
    const char *w = q_str_c(words);
    for (size_t i = 0; i < n; i++) {
        if (strstr(source, w) == NULL) {
            return false;
        }
        w += strlen(w) + 1;
    }
    return true;
}

/* ------------------------------------------------------------- the scan --- */

typedef struct {
    q_matcher_t m;
    const velo_ast_node_t *pattern;
    q_sites_t sites;
    const q_module_t *module;
    const char *kind;
    size_t found;
    const velo_ast_node_t *top;
    const velo_ast_node_t *task;
} q_match_scan_t;

static void
source_line(const q_session_t *s, uint32_t line, q_str_t *out)
{
    const char *p = s->toks.source;
    const char *end = p + s->toks.source_len;
    for (uint32_t l = 1; p < end && l < line; l++) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        p = nl != NULL ? nl + 1 : end;
    }
    while (p < end && (*p == ' ' || *p == '\t')) {
        p++;
    }
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    const char *stop = nl != NULL ? nl : end;
    if (stop > p && stop[-1] == '\r') {
        stop--;
    }
    q_str_put(out, p, (size_t)(stop - p));
}

static void
try_node(q_match_scan_t *u, const velo_ast_node_t *t)
{
    q_matcher_t *m = &u->m;
    m->nbinds = 0;
    m->nhits = 0;
    if (!match_node(m, u->pattern, t)) {
        return;
    }
    if (m->nhits == 0) {
        hit_add(m, t->kind == VELO_AST_EXPR_STMT ? t->a : t);
    }
    for (size_t i = 0; i < m->nhits; i++) {
        const velo_ast_node_t *h = m->hits[i];
        q_site_t *s =
            q_site_add(&u->sites, u->module->show, h->line, h->col, u->kind);
        if (s != NULL) {
            q_site_enclosing(s, u->top, u->task);
            source_line(m->s, h->line, &s->note);
            u->found++;
        }
    }
}

static void
walk_tree(q_match_scan_t *u, const velo_ast_node_t *n)
{
    if (n == NULL || u->m.oom) {
        return;
    }
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **spine = NULL;
        const velo_ast_node_t **kids = NULL;
        size_t ns = 0;
        size_t nk = 0;
        if (!velo_ast_spine_collect(n, &spine, &ns) ||
            !velo_ast_chain_children(n, &kids, &nk)) {
            u->m.oom = true;
            free((void *)spine);
            return;
        }
        for (size_t i = 0; i < ns; i++) {
            try_node(u, spine[i]);
        }
        for (size_t i = 0; i < nk; i++) {
            walk_tree(u, kids[i]);
        }
        free((void *)spine);
        free((void *)kids);
        return;
    }
    try_node(u, n);
    const velo_ast_node_t *task = u->task;
    if (n->kind == VELO_AST_TASK_DECL) {
        u->task = n;
    }
    walk_tree(u, n->a);
    walk_tree(u, n->b);
    walk_tree(u, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        walk_tree(u, n->items.items[i]);
    }
    u->task = task;
}

/* One opened session of @p mod: the module, or one program of a `# @case`
 * file (@p cases). */
static void
scan_session(q_match_scan_t *u, q_module_t *mod, q_session_t *s, bool check,
             bool cases)
{
    u->m.s = s;
    u->m.nstamps = 0;
    u->module = mod;
    if (s->types != NULL) {
        read_stamps(&u->m);
    }
    u->kind = !s->broken || !check ? "match"
              : cases              ? Q_UNRESOLVED_CASES
                                   : Q_UNRESOLVED_BROKEN;
    u->found = 0;
    for (size_t i = 0; s->tree != NULL && i < s->tree->items.count; i++) {
        const velo_ast_node_t *d = s->tree->items.items[i];
        if (d->kind != VELO_AST_IMPORT) {
            u->top = d;
            u->task = NULL;
            walk_tree(u, d);
        }
    }
    if (!cases && (s->unparsed || (s->broken && u->found != 0))) {
        mod->blamed = true;
        mod->err_line = s->err_line;
        mod->err_col = s->err_col;
        q_str_puts(&mod->err_msg, q_str_c(&s->err_msg));
        q_str_puts(&mod->err_file,
                   s->err_file.n != 0 ? q_str_c(&s->err_file) : mod->show);
    }
    u->m.s = NULL;
}

/* @p check: the pattern has a name, so a module needs its meanings. A
 * `# @case` file is read one program at a time. */
static void
scan_module(q_match_scan_t *u, q_module_t *mod, bool check)
{
    const size_t ncases = q_case_count(mod->source);
    for (size_t k = 0; k < (ncases != 0 ? ncases : 1) && !u->m.oom; k++) {
        q_session_t s = {0};
        const bool ok =
            q_session_set_root(&s, mod->root) &&
            (ncases != 0 ? q_session_open_case(&s, mod->load, check, k)
                         : q_session_open(&s, mod->load, check));
        if (!ok) {
            u->m.oom = true;
        } else {
            scan_session(u, mod, &s, check, ncases != 0);
        }
        q_session_free(&s);
    }
}

/* `$...` must end its list. */
static bool
rest_is_last(const velo_ast_node_t *p)
{
    if (p == NULL) {
        return true;
    }
    for (size_t i = 0; i < p->items.count; i++) {
        if ((is_rest(p->items.items[i]) && i + 1 != p->items.count &&
             p->kind != VELO_AST_BLOCK) ||
            !rest_is_last(p->items.items[i])) {
            return false;
        }
    }
    return rest_is_last(p->a) && rest_is_last(p->b) && rest_is_last(p->c);
}

/* The pattern's one statement, parsed. NULL with one line on @p err. */
static velo_ast_node_t *
parse_pattern(const char *pattern, velo_token_list_t *toks,
              velo_ast_node_t **tree, FILE *err)
{
    q_str_t src = {0};
    velo_parse_diag_t diag = {0};
    velo_ast_node_t *stmt = NULL;
    const char *why;
    size_t holes = 0;
    for (const char *p = strchr(pattern, '$'); p != NULL;
         p = strchr(p + 1, '$')) {
        holes++;
    }
    pattern_source(pattern, &src);
    if (holes > Q_MAX_BINDS) {
        why = "too many holes";
    } else if (velo_lexer_run(q_str_c(&src), src.n, toks) == VELO_SUCCESS &&
               toks->error == VELO_SUCCESS) {
        if (velo_parse(toks, tree, &diag) == VELO_SUCCESS) {
            const velo_ast_node_t *body = (*tree)->items.items[0]->b;
            why = "one statement at a time";
            if (body != NULL && body->items.count == 1) {
                stmt = body->items.items[0];
                why = "`$...` must end its list";
                stmt = rest_is_last(stmt) ? stmt : NULL;
            }
        } else {
            why = diag.error_msg;
        }
    } else {
        why = toks->error_msg;
    }
    if (stmt == NULL) {
        fprintf(err, "velo: --match: bad pattern: %s\n", why);
    }
    q_str_free(&src);
    return stmt;
}

/* A pattern on one line, so the error stays the answer's second line. */
static void
print_pattern(const char *pattern, FILE *out)
{
    fputs("pattern ", out);
    for (const char *p = pattern; *p != '\0'; p++) {
        if (*p == '\n') {
            fputs("\\n", out);
        } else {
            fputc(*p, out);
        }
    }
    fputc('\n', out);
}

int
q_print_match(const char *pattern, const velo_query_scan_opts_t *opts,
              FILE *out, FILE *err)
{
    velo_token_list_t toks = {0};
    velo_ast_node_t *tree = NULL;
    q_match_scan_t u = {0};
    q_modset_t set = {0};
    q_str_t words = {0};
    size_t nwords = 0;
    int status = VELO_QUERY_EXIT_REFUSED;
    u.pattern = parse_pattern(pattern, &toks, &tree, err);
    if (u.pattern != NULL &&
        q_modset_build(&set, opts->roots, opts->roots == NULL, "--match",
                       err)) {
        pattern_words(u.pattern, &words, &nwords);
        q_modset_sort(&set);
        for (size_t i = 0; i < set.n && !u.m.oom; i++) {
            if (spells_all(set.mods[i].source, &words, nwords)) {
                scan_module(&u, &set.mods[i], nwords != 0);
            }
        }
        q_sites_finish(&u.sites);
        q_session_t hdr = {.module = (char *)pattern};
        for (size_t i = 0; i < set.n; i++) {
            if (set.mods[i].blamed) {
                q_session_blame(&hdr, &set.mods[i]);
            }
        }
        status = hdr.broken ? VELO_QUERY_EXIT_BROKEN : VELO_QUERY_EXIT_OK;
        if (u.m.oom || u.sites.oom || set.oom) {
            fputs("velo: --match: out of memory\n", err);
            status = VELO_QUERY_EXIT_REFUSED;
        } else if (opts->json) {
            fputc('{', out);
            q_json_header(&hdr, out);
            fprintf(out, "\"stdlib\":%s,\"files\":%zu,",
                    set.stdlib ? "true" : "false", set.nfiles);
            q_sites_json(&u.sites, opts, out);
            fputs("}\n", out);
        } else {
            print_pattern(pattern, out);
            q_text_error(&hdr, out);
            fprintf(out, "match: %zu site%s; scanned %s%zu files\n", u.sites.n,
                    u.sites.n == 1 ? "" : "s", set.stdlib ? "stdlib and " : "",
                    set.nfiles);
            q_sites_text(&u.sites, opts, out);
        }
        q_str_free(&hdr.err_msg);
        q_str_free(&hdr.err_file);
    }
    q_sites_free(&u.sites);
    q_modset_free(&set);
    q_str_free(&words);
    free(u.m.stamps);
    free((void *)u.m.hits);
    velo_ast_free(tree);
    if (toks.tokens != NULL) {
        velo_token_list_destroy(&toks);
    }
    return status;
}
