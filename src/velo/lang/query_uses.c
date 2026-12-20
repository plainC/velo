/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* --uses and --callers: every site that names one declaration, read off the
 * checker's stamps in each program of the module set. A declaration is
 * compared by module identity and source name, never by pointer: every program
 * has its own tree. What the checker did not see (a broken module, a template
 * nothing instantiates, a macro's body) is listed from the tokens, marked. */

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL: minted names */
#include "velo/lang/prelude.h"
#include "velo/lang/prune.h" /* velo_lang_prune_enum_name_tasks */
#include "velo/lang/query.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

#include "query_internal.h"

#define Q_UNRESOLVED_TEMPLATE "unresolved:never-instantiated"
#define Q_UNRESOLVED_MACRO "unresolved:macro-body"
#define Q_UNRESOLVED_COMPILE_TIME "unresolved:compile-time"

/* A generic or macro that some scanned program did or did not check. */
typedef struct {
    char *module;
    char *name;
} q_seen_t;

/* The lines of one compile-time form. */
typedef struct {
    uint32_t first;
    uint32_t last;
} q_range_t;

/* A mention the tokens found: dropped later if a check covers it. */
typedef struct {
    q_module_t *module;
    uint32_t line;
    uint32_t col;
    q_str_t enclosing;
    char *template_name; /* the unchecked generic or macro holding it */
    bool macro;
    bool compile_time;   /* in an `@` form: folded away, or a dead `@if` arm */
    bool case_unchecked; /* in a `# @case` program that does not check */
} q_mention_t;

typedef struct {
    q_modset_t set;
    q_sites_t sites;
    const char *name;
    uint32_t name_len;
    const char *owner;
    uint32_t owner_len;
    const char *key;  /* the target's module */
    const char *stem; /* its name, as an import spells it */
    bool callers;
    /* a prelude helper the checker calls without anyone spelling it (a list
     * comparison's `_list_cmp`): every module can hold a use */
    bool implicit;
    bool oom;

    /* The program being read. */
    const velo_ast_node_t *program;
    bool *in_target; /* per mod_id: is it the target's module */
    q_module_t **shown;
    const velo_ast_node_t *top;
    const velo_ast_node_t *task;
    const char *file;

    q_seen_t *seen;
    size_t nseen;
    size_t seen_cap;
    q_mention_t *mentions;
    size_t nmentions;
    size_t mentions_cap;
    q_range_t *ranges; /* of the module whose tokens are being read */
    size_t nranges;
    size_t ranges_cap;
} q_scan_t;

static bool
same_text(const char *a, uint32_t an, const char *b, uint32_t bn)
{
    return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

/* Is the declaration asked about the stdlib `time` module's `sleep`, the
 * task a lowered statement `time.sleep(d)` (velo_ast_lower_time_sleep)
 * stands for? */
static bool
is_time_sleep(const q_scan_t *u)
{
    if (u->owner != NULL || !same_text("sleep", 5, u->name, u->name_len)) {
        return false;
    }
    for (size_t i = 0; i < u->program->nmod_paths; i++) {
        const char *path = u->program->mod_paths[i];
        if (u->in_target[i] && path != NULL && strcmp(path, "<time>") == 0) {
            return true;
        }
    }
    return false;
}

/* Is @p d, a member of @p owner when not NULL, the declaration asked about?
 * A lowered `time.sleep(d)` park is a call of `time.sleep`. */
static bool
is_target(const q_scan_t *u, const velo_ast_node_t *d,
          const velo_ast_node_t *owner)
{
    if (d->kind == VELO_AST_SLEEP) {
        return is_time_sleep(u);
    }
    const velo_ast_node_t *home = owner != NULL ? owner : d;
    const char *name;
    uint32_t len;
    if (home->text == NULL || home->mod_id >= u->program->nmod_paths ||
        !u->in_target[home->mod_id] || (owner != NULL) != (u->owner != NULL)) {
        return false;
    }
    q_source_name(home, &name, &len);
    if (owner == NULL) {
        return same_text(name, len, u->name, u->name_len);
    }
    if (!same_text(name, len, u->owner, u->owner_len)) {
        return false;
    }
    q_source_name(d, &name, &len);
    return same_text(name, len, u->name, u->name_len);
}

/* Is @p d a task the compiler minted for a parallel comprehension or a
 * `parallel for` (`__par___I___<n>`, `__pfor___I___<n>`)? */
static bool
is_synthesized_worker(const velo_ast_node_t *d)
{
    static const char par[] = "__par" VELO_MANGLE_JOINT_INTERNAL;
    static const char pfor[] = "__pfor" VELO_MANGLE_JOINT_INTERNAL;
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->derived &&
           d->text != NULL &&
           ((d->text_len >= sizeof par - 1 &&
             memcmp(d->text, par, sizeof par - 1) == 0) ||
            (d->text_len >= sizeof pfor - 1 &&
             memcmp(d->text, pfor, sizeof pfor - 1) == 0));
}

/* A site inside a synthesized worker belongs to the declaration the user
 * wrote the comprehension or loop in: the task (or method, with its struct)
 * of the worker's module whose line is the greatest one at or before the
 * site's. Replaces *@p top and *@p task by it. */
static void
owner_of_synthesized(const velo_ast_node_t *program, uint32_t line,
                     const velo_ast_node_t **top, const velo_ast_node_t **task)
{
    const velo_ast_node_t *worker = *top;
    if (program == NULL || !is_synthesized_worker(worker)) {
        return;
    }
    const velo_ast_node_t *best_top = NULL;
    const velo_ast_node_t *best_task = NULL;
    uint32_t best_line = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        /* A static method is hoisted into a derived top-level task. */
        if (d->mod_id != worker->mod_id ||
            (d->derived && d->static_of == NULL)) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL && d->line <= line &&
            d->line >= best_line) {
            best_top = d;
            best_task = NULL;
            best_line = d->line;
        } else if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL) {
            for (size_t k = 0; k < d->b->items.count; k++) {
                const velo_ast_node_t *m = d->b->items.items[k];
                if (m->kind == VELO_AST_TASK_DECL && !m->derived &&
                    m->line <= line && m->line >= best_line) {
                    best_top = d;
                    best_task = m;
                    best_line = m->line;
                }
            }
        }
    }
    if (best_top != NULL) {
        *top = best_top;
        *task = best_task;
    }
}

static void
add_site(q_scan_t *u, const velo_ast_node_t *at, const char *kind)
{
    /* The module the site is in was set for this top-level declaration; a
     * module outside the set is not reported. */
    if (u->file == NULL || at->line == 0) {
        return;
    }
    q_site_t *s = q_site_add(&u->sites, u->file, at->line, at->col, kind);
    if (s != NULL) {
        const velo_ast_node_t *top = u->top;
        const velo_ast_node_t *task = u->task;
        owner_of_synthesized(u->program, at->line, &top, &task);
        q_site_enclosing(s, top, task);
    }
}

/* The struct, protocol or enum a value of @p recv's type is declared by. */
static const velo_ast_node_t *
receiver_decl(const velo_ast_node_t *recv)
{
    return recv != NULL && recv->rtype != NULL ? recv->rtype->sdecl : NULL;
}

/* The member of @p type named like @p attr, of a method container. */
static const velo_ast_node_t *
method_of(const velo_ast_node_t *type, const velo_ast_node_t *attr)
{
    if (type == NULL || type->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < type->b->items.count; i++) {
        const velo_ast_node_t *m = type->b->items.items[i];
        if (m->text != NULL &&
            same_text(m->text, m->text_len, attr->text, attr->text_len)) {
            return m;
        }
    }
    return NULL;
}

static void stamps_walk(q_stamp_walk_t *w, const velo_ast_node_t *n);

/* A CALL: the callee's stamps are this call's, so the callee is not a second
 * use; the receiver of a method call is walked as an expression of its own. */
static void
stamps_call(q_stamp_walk_t *w, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    const velo_ast_node_t *r = n->resolved_decl;
    const velo_ast_node_t *at = callee != NULL ? callee : n;
    if (r != NULL && r->kind == VELO_AST_TASK_DECL && r->body_of != NULL) {
        /* A worker's calls are its source task's; the call a rewritten task
         * makes of its worker is the rewrite, not a use. */
        if (w->task != r->body_of) {
            const velo_ast_node_t *src = velo_ast_source_task(r);
            w->fn(w->ctx, w, at, src, src->static_of, "call");
        }
    } else if (r != NULL) {
        /* `P.make(...)` calls the task a static method was hoisted into: a
         * call of the struct's member. */
        w->fn(w->ctx, w, at, r, r->static_of,
              r->kind == VELO_AST_STRUCT_DECL ? "construct" : "call");
    } else if (callee != NULL && callee->kind == VELO_AST_ATTR) {
        const velo_ast_node_t *type = receiver_decl(callee->a);
        const velo_ast_node_t *m = method_of(type, callee);
        if (m != NULL) {
            w->fn(w->ctx, w, at, m, type, "call");
        }
    }
    if (callee != NULL && callee->kind == VELO_AST_IDENT &&
        callee->named_decl != NULL) {
        /* The type a rewritten `P.make(...)` / `Mode.of(n)` was written on,
         * a reference at the callee as `Mode` of `Mode.SLOW` is. */
        w->fn(w->ctx, w, callee, callee->named_decl, NULL, "ref");
    }
    if (callee != NULL && callee->kind == VELO_AST_ATTR) {
        stamps_walk(w, callee->a);
    } else if (callee != NULL && callee->kind != VELO_AST_IDENT) {
        stamps_walk(w, callee);
    }
    for (size_t i = 0; i < n->items.count; i++) {
        stamps_walk(w, n->items.items[i]);
    }
}

/* The stamps of one node, a CALL aside. A rewritten self tail call is a
 * `continue` that keeps the call's position: still a call of its task (a
 * worker's, of its source task). */
static void
stamps_node(q_stamp_walk_t *w, const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_SLEEP && n->text != NULL) {
        /* a lowered `time.sleep(d)`: the park is its own site */
        w->fn(w->ctx, w, n, n, NULL, "call");
    }
    if (w->task != NULL && n->kind == VELO_AST_CONTINUE &&
        velo_ast_is_tail_call_site(velo_ast_tail_loop(w->task), n)) {
        const velo_ast_node_t *src = velo_ast_source_task(w->task);
        w->fn(w->ctx, w, n, src, src->static_of, "call");
        return;
    }
    if (n->named_decl != NULL) {
        w->fn(w->ctx, w, n, n->named_decl, NULL,
              n->named_decl->kind == VELO_AST_CONST_DECL ? "ref" : "type");
    } else if (n->resolved_decl != NULL && n->kind != VELO_AST_ATTR) {
        w->fn(w->ctx, w, n, n->resolved_decl, NULL,
              n->kind == VELO_AST_PATTERN ? "pattern" : "ref");
    }
    if (n->kind != VELO_AST_ATTR) {
        return;
    }
    const velo_ast_node_t *base = n->resolved_decl;
    if (base != NULL && base->kind == VELO_AST_ENUM_DECL) {
        w->fn(w->ctx, w, n, base, NULL, "ref");
        w->fn(w->ctx, w, n, n, base, "member");
    } else if (base != NULL) {
        w->fn(w->ctx, w, n, base, NULL, "ref");
    } else {
        const velo_ast_node_t *type = receiver_decl(n->a);
        if (type != NULL) {
            const velo_ast_node_t *m = method_of(type, n);
            w->fn(w->ctx, w, n, m != NULL ? m : n, type,
                  m != NULL ? "ref" : "field");
        }
    }
}

static void
stamps_walk(q_stamp_walk_t *w, const velo_ast_node_t *n)
{
    if (n == NULL || w->oom || n->tparam_spelled) {
        return;
    }
    if (n->kind == VELO_AST_CALL) {
        stamps_call(w, n);
        return;
    }
    stamps_node(w, n);
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            w->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            stamps_walk(w, kids[i]);
        }
        free((void *)kids);
        return;
    }
    const velo_ast_node_t *task = w->task;
    if (n->kind == VELO_AST_TASK_DECL) {
        w->task = n;
    }
    stamps_walk(w, n->a);
    stamps_walk(w, n->b);
    stamps_walk(w, n->c);
    stamps_walk(w, n->result_type);
    for (size_t i = 0; i < n->items.count; i++) {
        stamps_walk(w, n->items.items[i]);
    }
    for (size_t i = 0; i < n->spelled_args.count; i++) {
        stamps_walk(w, n->spelled_args.items[i]);
    }
    w->task = task;
}

bool
q_stamps_walk(const velo_ast_node_t *decl, q_stamp_fn fn, void *ctx)
{
    q_stamp_walk_t w = {.fn = fn, .ctx = ctx};
    stamps_walk(&w, decl);
    return !w.oom;
}

static void
use_visit(void *ctx, const q_stamp_walk_t *w, const velo_ast_node_t *at,
          const velo_ast_node_t *decl, const velo_ast_node_t *owner,
          const char *kind)
{
    q_scan_t *u = ctx;
    const bool call =
        strcmp(kind, "call") == 0 || strcmp(kind, "construct") == 0;
    if ((u->callers && !call) || !is_target(u, decl, owner)) {
        return;
    }
    u->task = w->task;
    add_site(u, at, kind);
}

/* A `from X import name` is a use of `name`, whatever it is aliased to. */
static void
walk_import(q_scan_t *u, const velo_ast_node_t *imp)
{
    if (u->callers || u->owner != NULL ||
        imp->import_from >= u->program->nmod_paths ||
        !u->in_target[imp->import_from]) {
        return;
    }
    for (size_t i = 0; i < imp->items.count; i++) {
        const velo_ast_node_t *nm = imp->items.items[i];
        if (same_text(nm->text, nm->text_len, u->name, u->name_len)) {
            q_site_t *s =
                q_site_add(&u->sites, u->file, nm->line, nm->col, "import");
            if (s != NULL) {
                q_str_puts(&s->enclosing, "-");
            }
        }
    }
}

static void
note_seen(q_scan_t *u, const char *key, const velo_ast_node_t *clone)
{
    const char *name;
    uint32_t len;
    q_source_name(clone, &name, &len);
    if (u->nseen == u->seen_cap) {
        size_t cap = u->seen_cap != 0 ? u->seen_cap * 2 : 32;
        q_seen_t *grown = realloc(u->seen, cap * sizeof(*grown));
        if (grown == NULL) {
            u->oom = true;
            return;
        }
        u->seen = grown;
        u->seen_cap = cap;
    }
    q_str_t k = {0};
    q_str_t n = {0};
    q_str_puts(&k, key);
    q_str_put(&n, name, len);
    u->seen[u->nseen++] = (q_seen_t){k.p, n.p};
}

static bool
was_seen(const q_scan_t *u, const char *key, const char *name)
{
    for (size_t i = 0; i < u->nseen; i++) {
        if (strcmp(u->seen[i].module, key) == 0 &&
            strcmp(u->seen[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

/* A checked program: its stamps, for every module of the set it holds. */
static void
read_program(q_scan_t *u, const velo_ast_node_t *program)
{
    u->program = program;
    size_t nm = program->nmod_paths;
    u->in_target = calloc(nm + 1, sizeof(*u->in_target));
    u->shown = (q_module_t **)calloc(nm + 1, sizeof(*u->shown));
    if (u->in_target == NULL || u->shown == NULL) {
        u->oom = true;
        nm = 0;
    }
    for (size_t i = 0; i < nm; i++) {
        char *key = q_module_key(program->mod_paths[i]);
        if (key == NULL) {
            u->oom = true;
            break;
        }
        u->in_target[i] = strcmp(key, u->key) == 0;
        u->shown[i] = q_modset_find(&u->set, key);
        if (u->shown[i] != NULL) {
            u->shown[i]->covered = true;
        }
        free(key);
    }
    size_t nitems = program->items.count;
    bool *name_task = NULL;
    if (!u->oom && nm != 0) {
        name_task = (bool *)malloc((nitems > 0 ? nitems : 1) * sizeof(bool));
        if (name_task == NULL || velo_lang_prune_enum_name_tasks(
                                     program, name_task) != VELO_SUCCESS) {
            u->oom = true;
        }
    }
    for (size_t i = 0; !u->oom && i < nitems && nm != 0; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        const q_module_t *m = d->mod_id < nm ? u->shown[d->mod_id] : NULL;
        /* The loader's implicit prelude import is written nowhere: no site.
         * Nor is an enum's minted name task. */
        if (m == NULL || (d->kind == VELO_AST_IMPORT && d->derived) ||
            name_task[i]) {
            continue;
        }
        if (d->mono_clone) {
            note_seen(u, m->key, d);
        }
        u->file = m->show;
        u->top = d->kind == VELO_AST_IMPORT ? NULL : d;
        u->task = NULL;
        if (d->kind == VELO_AST_IMPORT) {
            walk_import(u, d);
        } else if (!q_stamps_walk(d, use_visit, u)) {
            u->oom = true;
        }
    }
    free(name_task);
    free(u->in_target);
    free((void *)u->shown);
    u->in_target = NULL;
    u->shown = NULL;
}

/* The generic or macro of @p tree around @p line: what a check does not read
 * as written. */
static const velo_ast_node_t *
template_at(const q_session_t *s, uint32_t line, bool *macro)
{
    const velo_ast_node_t *tree = s->tree;
    for (size_t i = 0; tree != NULL && i < tree->items.count; i++) {
        const velo_ast_node_t *d = tree->items.items[i];
        const bool task = d->kind == VELO_AST_TASK_DECL;
        if ((!task && d->kind != VELO_AST_STRUCT_DECL) || d->line > line) {
            continue;
        }
        bool is_macro = false;
        for (size_t k = 0; k < d->metas.count; k++) {
            const velo_ast_node_t *m = d->metas.items[k];
            is_macro |= same_text(m->text, m->text_len, "macro", 5);
        }
        bool generic = velo_ast_decl_is_generic(d);
        if (!generic && !is_macro) {
            continue;
        }
        size_t tok = q_decl_token(&s->toks, d->line);
        if (line <= q_decl_end_line(&s->toks, tok)) {
            *macro = is_macro;
            return d;
        }
    }
    return NULL;
}

/* The last line of @p n's subtree. */
static uint32_t
last_line(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return 0;
    }
    uint32_t last = n->line;
    const velo_ast_node_t *kids[] = {n->a, n->b, n->c};
    for (size_t i = 0; i < 3; i++) {
        uint32_t l = last_line(kids[i]);
        last = l > last ? l : last;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        uint32_t l = last_line(n->items.items[i]);
        last = l > last ? l : last;
    }
    return last;
}

/* The line ranges of the compile-time forms under @p n: those fold away, so a
 * name there has no stamp. */
static void
meta_ranges(q_scan_t *u, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_META || n->kind == VELO_AST_META_IF ||
        n->kind == VELO_AST_META_FOR) {
        if (u->nranges == u->ranges_cap) {
            size_t cap = u->ranges_cap != 0 ? u->ranges_cap * 2 : 32;
            q_range_t *grown = realloc(u->ranges, cap * sizeof(*grown));
            if (grown == NULL) {
                u->oom = true;
                return;
            }
            u->ranges = grown;
            u->ranges_cap = cap;
        }
        u->ranges[u->nranges++] = (q_range_t){n->line, last_line(n)};
        return;
    }
    meta_ranges(u, n->a);
    meta_ranges(u, n->b);
    meta_ranges(u, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        meta_ranges(u, n->items.items[i]);
    }
    for (size_t i = 0; i < n->metas.count; i++) {
        meta_ranges(u, n->metas.items[i]);
    }
    for (size_t i = 0; i < n->actions.count; i++) {
        meta_ranges(u, n->actions.items[i]);
    }
}

static bool
in_meta_range(const q_scan_t *u, uint32_t line)
{
    for (size_t i = 0; i < u->nranges; i++) {
        if (u->ranges[i].first <= line && line <= u->ranges[i].last) {
            return true;
        }
    }
    return false;
}

/* Does an f-string's text spell the name as a whole word? Its holes are lexed
 * later, so a token walk does not see them. */
static bool
fstring_spells(const velo_token_t *t, const char *name, uint32_t len)
{
    for (uint32_t i = 0; t->length >= len && i + len <= t->length; i++) {
        const char *p = t->lexeme + i;
        const bool before =
            i != 0 && (p[-1] == '_' || isalnum((unsigned char)p[-1]));
        const bool after = i + len < t->length &&
                           (p[len] == '_' || isalnum((unsigned char)p[len]));
        if (!before && !after && memcmp(p, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* The identifier tokens spelling the name, in a module's own session. A value
 * carries a member anywhere, but a top-level name needs its module named. */
static void
read_mentions(q_scan_t *u, q_module_t *m, const q_session_t *s, bool cases)
{
    if (u->owner == NULL && strcmp(m->key, u->key) != 0 &&
        strstr(m->source, u->stem) == NULL) {
        return;
    }
    u->nranges = 0;
    meta_ranges(u, s->tree);
    for (size_t i = 0; s->have_toks && i < s->toks.count; i++) {
        const velo_token_t *t = &s->toks.tokens[i];
        const bool word =
            t->kind == VELO_TOK_FSTRING
                ? fstring_spells(t, u->name, u->name_len)
                : q_spells_a_name(s->toks.tokens, i) &&
                      same_text(t->lexeme, t->length, u->name, u->name_len) &&
                      /* a member is only spelled after a dot */
                      (u->owner == NULL ||
                       (i != 0 && t[-1].kind == VELO_TOK_DOT));
        if (!word) {
            continue;
        }
        if (u->nmentions == u->mentions_cap) {
            size_t cap = u->mentions_cap != 0 ? u->mentions_cap * 2 : 32;
            q_mention_t *grown = realloc(u->mentions, cap * sizeof(*grown));
            if (grown == NULL) {
                u->oom = true;
                return;
            }
            u->mentions = grown;
            u->mentions_cap = cap;
        }
        q_mention_t *e = &u->mentions[u->nmentions++];
        *e = (q_mention_t){.module = m,
                           .line = t->line,
                           .col = t->col,
                           .case_unchecked = cases && s->types == NULL};
        q_enclosing_at(s->tree, t->line, &e->enclosing);
        e->compile_time = in_meta_range(u, t->line);
        bool macro = false;
        const velo_ast_node_t *d = template_at(s, t->line, &macro);
        if (d != NULL) {
            q_str_t name = {0};
            q_str_put(&name, d->text, d->text_len);
            e->template_name = name.p;
            e->macro = macro;
        }
    }
}

static bool
site_on_line(const q_sites_t *sites, size_t n, const char *file, uint32_t line)
{
    for (size_t i = 0; i < n; i++) {
        if (sites->p[i].line == line &&
            strcmp(q_str_c(&sites->p[i].file), file) == 0) {
            return true;
        }
    }
    return false;
}

/* What the tokens found and no check explained. */
static void
finish_mentions(q_scan_t *u, const q_module_t *target, uint32_t decl_line,
                bool *errors)
{
    const size_t resolved = u->sites.n;
    for (size_t i = 0; i < u->nmentions; i++) {
        q_mention_t *e = &u->mentions[i];
        const char *kind = NULL;
        if (e->case_unchecked) {
            kind = Q_UNRESOLVED_CASES;
        } else if (e->template_name != NULL) {
            if (e->macro) {
                kind = Q_UNRESOLVED_MACRO;
            } else if (!was_seen(u, e->module->key, e->template_name)) {
                kind = e->module->covered ? Q_UNRESOLVED_TEMPLATE
                                          : Q_UNRESOLVED_BROKEN;
            }
        } else if (!e->module->covered) {
            kind = Q_UNRESOLVED_BROKEN;
        } else if (e->compile_time && !site_on_line(&u->sites, resolved,
                                                    e->module->show, e->line)) {
            kind = Q_UNRESOLVED_COMPILE_TIME;
        }
        if (e->module == target && e->line == decl_line) {
            kind = NULL; /* the declaration itself */
        }
        if (kind != NULL) {
            q_site_t *s =
                q_site_add(&u->sites, e->module->show, e->line, e->col, kind);
            if (s != NULL) {
                q_str_put(&s->enclosing, q_str_c(&e->enclosing),
                          e->enclosing.n);
            }
            if (strcmp(kind, Q_UNRESOLVED_BROKEN) == 0) {
                e->module->blamed = true;
                *errors = true;
            }
        }
        q_str_free(&e->enclosing);
        free(e->template_name);
    }
    free(u->mentions);
}

/* Does @p source declare a macro or a generic? Its code lands in the module
 * that expands or instantiates it, which need not spell what that code names.
 */
static bool
declares_template(const char *source)
{
    if (strstr(source, "@macro") != NULL) {
        return true;
    }
    for (const char *p = source; p != NULL && *p != '\0';) {
        const char *q = p;
        while (*q == ' ') {
            q++;
        }
        const size_t kw = strncmp(q, "task ", 5) == 0     ? 5
                          : strncmp(q, "def ", 4) == 0    ? 4
                          : strncmp(q, "struct ", 7) == 0 ? 7
                                                          : 0;
        if (kw != 0) {
            q += kw;
            while (*q == '_' || isalnum((unsigned char)*q)) {
                q++;
            }
            if (*q == '[') {
                return true;
            }
        }
        p = strchr(p, '\n');
        p = p != NULL ? p + 1 : NULL;
    }
    return false;
}

/* Is @p name (@p len bytes) one of the prelude's compiler-called helpers,
 * `_<row>` of VELO_PRELUDE_HELPERS? */
static bool
is_prelude_helper(const char *name, uint32_t len)
{
#define Q_HELPER(row, triggers)                                                \
    if (len == sizeof("_" #row) - 1 && memcmp(name, "_" #row, len) == 0) {     \
        return true;                                                           \
    }
    VELO_PRELUDE_HELPERS(Q_HELPER)
#undef Q_HELPER
    return false;
}

/* Which modules can hold a use: those spelling the name, then those that can
 * expand a template of a module already picked. */
static void
pick_modules(q_scan_t *u)
{
    q_str_t name = {0};
    q_str_put(&name, u->name, u->name_len);
    for (size_t i = 0; i < u->set.n; i++) {
        u->set.mods[i].picked = u->implicit || strstr(u->set.mods[i].source,
                                                      q_str_c(&name)) != NULL;
    }
    q_str_free(&name);
    for (bool grew = true; grew;) {
        grew = false;
        for (size_t i = 0; i < u->set.n; i++) {
            const q_module_t *m = &u->set.mods[i];
            if (!m->picked || !declares_template(m->source)) {
                continue;
            }
            q_str_t stem = {0};
            const char *base = q_path_base(m->show);
            const char *dot = strstr(base, ".velo");
            q_str_put(&stem, base,
                      dot != NULL ? (size_t)(dot - base) : strlen(base));
            for (size_t k = 0; k < u->set.n; k++) {
                q_module_t *o = &u->set.mods[k];
                if (!o->picked && strstr(o->source, q_str_c(&stem)) != NULL) {
                    o->picked = true;
                    grew = true;
                }
            }
            q_str_free(&stem);
        }
    }
}

static void
scan_module(q_scan_t *u, q_module_t *m)
{
    const size_t ncases = q_case_count(m->source);
    for (size_t k = 0; k < (ncases != 0 ? ncases : 1) && !u->oom; k++) {
        q_session_t s = {0};
        const bool ok = q_session_set_root(&s, m->root) &&
                        (ncases != 0 ? q_session_open_case(&s, m->load, true, k)
                                     : q_session_open(&s, m->load, true));
        if (!ok) {
            u->oom = true;
            q_session_free(&s);
            return;
        }
        if (s.types != NULL) {
            read_program(u, s.loaded.merged);
        } else if (ncases == 0) {
            m->err_line = s.err_line;
            m->err_col = s.err_col;
            q_str_puts(&m->err_msg, q_str_c(&s.err_msg));
            q_str_puts(&m->err_file,
                       s.err_file.n != 0 ? q_str_c(&s.err_file) : m->show);
        }
        read_mentions(u, m, &s, ncases != 0);
        q_session_free(&s);
    }
}

int
q_print_uses(q_session_t *s, const q_item_t *item, bool callers,
             const velo_query_scan_opts_t *opts, FILE *out, FILE *err)
{
    const char *flag = callers ? "--callers" : "--uses";
    const bool callable = strcmp(item->kind, "task") == 0 ||
                          strcmp(item->kind, "method") == 0 ||
                          strcmp(item->kind, "struct") == 0 ||
                          strcmp(item->kind, "error struct") == 0;
    if (callers && !callable) {
        fprintf(err, "velo: --callers: %.*s is a %s, not a task or a struct\n",
                (int)item->name_len, item->name, item->kind);
        return VELO_QUERY_EXIT_REFUSED;
    }
    q_scan_t u = {.name = item->name,
                  .name_len = item->name_len,
                  .owner = item->owner,
                  .owner_len = item->owner_len,
                  .stem = s->module,
                  .callers = callers};
    /* A checkout's stdlib file is the embedded module: programs load that. */
    const char *base = q_path_base(s->path);
    const size_t blen = strlen(base);
    const char *embedded =
        blen > 5 ? velo_lang_stdlib_source(base, blen - 5) : NULL;
    size_t own_len = 0;
    char *own = s->path[0] != '<' ? q_read_file(s->path, &own_len) : NULL;
    q_str_t twin = {0};
    if (embedded != NULL && own != NULL && strcmp(embedded, own) == 0) {
        q_str_puts(&twin, "<");
        q_str_put(&twin, base, blen - 5);
        q_str_puts(&twin, ">");
    }
    const bool grouped = own != NULL && q_case_count(own) != 0;
    free(own);
    if (grouped) {
        fprintf(err,
                "velo: %s: %s is a `# @case` file, whose programs share names; "
                "name a declaration of an ordinary module\n",
                flag, s->path);
        q_str_free(&twin);
        return VELO_QUERY_EXIT_REFUSED;
    }
    const char *path = twin.n != 0 ? q_str_c(&twin) : s->path;
    char *key = q_module_key(path);
    const bool stdlib = path[0] == '<';
    if (key == NULL ||
        !q_modset_build(&u.set, opts->roots, stdlib, flag, err)) {
        free(key);
        q_str_free(&twin);
        q_modset_free(&u.set);
        return VELO_QUERY_EXIT_REFUSED;
    }
    u.key = key;
    u.implicit = stdlib && strcmp(s->module, VELO_PRELUDE_MODULE) == 0 &&
                 is_prelude_helper(item->name, item->name_len);
    if (!stdlib) {
        size_t len = 0;
        char *source = q_read_file(s->path, &len);
        if (source != NULL) {
            q_modset_add(&u.set, s->path,
                         q_path_is_absolute(s->path) ? q_path_base(s->path)
                                                     : s->path,
                         key, source);
        }
        free(source);
    }
    q_modset_sort(&u.set);
    pick_modules(&u);
    for (size_t i = 0; i < u.set.n && !u.oom; i++) {
        if (u.set.mods[i].picked) {
            scan_module(&u, &u.set.mods[i]);
        }
    }
    bool errors = s->broken;
    const q_module_t *home = q_modset_find(&u.set, key);
    finish_mentions(&u, home, item->line, &errors);
    for (size_t i = 0; i < u.set.n; i++) {
        if (u.set.mods[i].blamed) {
            q_session_blame(s, &u.set.mods[i]);
        }
    }
    q_sites_finish(&u.sites);

    q_str_t name = {0};
    q_str_puts(&name, s->module);
    q_str_puts(&name, ".");
    if (item->owner != NULL) {
        q_str_put(&name, item->owner, item->owner_len);
        q_str_puts(&name, ".");
    }
    q_str_put(&name, item->name, item->name_len);
    int status = errors ? VELO_QUERY_EXIT_BROKEN : VELO_QUERY_EXIT_OK;
    if (u.oom || u.sites.oom || u.set.oom) {
        fprintf(err, "velo: %s: out of memory\n", flag);
        status = VELO_QUERY_EXIT_REFUSED;
    } else if (opts->json) {
        fputc('{', out);
        q_json_header(s, out);
        fputs("\"name\":", out);
        q_json_str(out, q_str_c(&name), name.n);
        fprintf(out, ",\"stdlib\":%s,\"files\":%zu,",
                u.set.stdlib ? "true" : "false", u.set.nfiles);
        q_sites_json(&u.sites, opts, out);
        fputs("}\n", out);
    } else {
        q_text_header(s, out);
        fprintf(out, "%s %s: %zu site%s; scanned %s%zu files\n", flag + 2,
                q_str_c(&name), u.sites.n, u.sites.n == 1 ? "" : "s",
                u.set.stdlib ? "stdlib and " : "", u.set.nfiles);
        q_sites_text(&u.sites, opts, out);
    }
    q_str_free(&name);
    for (size_t i = 0; i < u.nseen; i++) {
        free(u.seen[i].module);
        free(u.seen[i].name);
    }
    free(u.seen);
    free(u.ranges);
    q_sites_free(&u.sites);
    q_modset_free(&u.set);
    free(key);
    q_str_free(&twin);
    return status;
}
