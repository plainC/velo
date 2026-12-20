/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prune.c
 * @brief Reachability pruning of a merged program (see prune.h).
 */

#include "velo/lang/prune.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_imports.h" /* the walk's import scope */
#include "velo/lang/mangle.h"      /* velo_mangle_derived_task */
#include "velo/lang/meta.h"        /* velo_lang_enum_str_form */

/* A declaration kind that DECLARES a name, i.e. one the walk may drop. An
 * IMPORT is the other thing merge_program carries, and it is always kept: it
 * is the input to velo_ast_visible_from, so dropping one would silently
 * narrow the scope every later lookup resolves in — and it emits nothing, so
 * keeping it costs a backend nothing. */
static bool
prune_is_decl(const velo_ast_node_t *d)
{
    switch (d->kind) {
    case VELO_AST_TASK_DECL:
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_PROTOCOL_DECL:
    case VELO_AST_ENUM_DECL:
    case VELO_AST_SUM_DECL:
    case VELO_AST_REFINE_DECL:
    case VELO_AST_CONST_DECL:
        return true;
    default:
        return false;
    }
}

/* Does this node's `text` slot hold a NAME (something that can resolve to a
 * declaration), rather than a literal's lexeme?
 *
 * The list is the LITERAL kinds, and it is an exclusion list on purpose: a
 * new node kind whose text is a name is then covered the day it is added,
 * while a new LITERAL kind merely costs one over-approximation — a program
 * that keeps a declaration it does not need. The asymmetry is the whole
 * safety argument for this pass: over-reaching emits dead code, under-
 * reaching emits a call to a symbol that is not there. An f-string is in the
 * list even though the parser desugars it away before any backend sees one —
 * a STRING is what survives, and the kind is named here so the rule reads
 * completely rather than relying on that. */
static bool
prune_text_is_name(velo_ast_kind_t kind)
{
    switch (kind) {
    case VELO_AST_STRING:
    case VELO_AST_FSTRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_BOOL:
    case VELO_AST_DURATION:
        return false;
    default:
        return true;
    }
}

/* One name the walk has already resolved, in one module. */
typedef struct {
    const char *text;
    uint32_t len;
    uint16_t mod;
    bool used;
} prune_memo_t;

typedef struct {
    const velo_ast_node_t *prog;
    /* Per top-level item: reached (kept in the output). */
    bool *reached;
    size_t nitems;
    /* Worklist of reached declaration indices whose subtree is not walked yet.
     * Bounded by nitems — an index is pushed only on the transition to
     * reached — so it needs no growth. */
    size_t *stack;
    size_t ntop;
    /* Candidate index: item indices bucketed by declaration name, so
     * resolving a name costs a bucket walk rather than a scan of every
     * declaration. A NARROWING INDEX, never a second copy of the scope rule:
     * velo_ast_reachable_as still decides every candidate it produces. */
    int32_t *buckets;
    int32_t *next;
    size_t nbuckets;
    /* (module, name) pairs already resolved — the memo that keeps this walk
     * linear in the distinct names a program mentions rather than in the
     * number of times it mentions them. */
    prune_memo_t *memo;
    size_t memo_cap;
    size_t memo_count;
    /* The item indices of every IMPORT node, collected once: the
     * alias and dotted arms scan the imports per resolved name, and scanning
     * every item to find them made the walk quadratic in the declarations. */
    size_t *imports;
    size_t nimports;
    bool oom;
} prune_t;

static uint32_t
prune_hash(const char *s, uint32_t len)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < len; i++) {
        h ^= (uint32_t)(unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

static bool
prune_memo_grow(prune_t *p)
{
    size_t newcap = p->memo_cap == 0 ? 1024 : p->memo_cap * 2;
    prune_memo_t *slots = (prune_memo_t *)calloc(newcap, sizeof(*slots));
    if (slots == NULL) {
        return false;
    }
    for (size_t i = 0; i < p->memo_cap; i++) {
        if (!p->memo[i].used) {
            continue;
        }
        size_t h = (prune_hash(p->memo[i].text, p->memo[i].len) ^
                    (uint32_t)p->memo[i].mod) &
                   (newcap - 1);
        while (slots[h].used) {
            h = (h + 1) & (newcap - 1);
        }
        slots[h] = p->memo[i];
    }
    free(p->memo);
    p->memo = slots;
    p->memo_cap = newcap;
    return true;
}

/* True when (mod, name) was resolved before; records it otherwise. An OOM
 * here degrades to "not seen" (the walk then re-resolves the name), which
 * costs time and never correctness — so it is flagged, not fatal. */
static bool
prune_memo_seen(prune_t *p, uint16_t mod, const char *text, uint32_t len)
{
    if (p->memo_count * 4 >= p->memo_cap * 3 && !prune_memo_grow(p)) {
        p->oom = true;
        return false;
    }
    size_t h = (prune_hash(text, len) ^ (uint32_t)mod) & (p->memo_cap - 1);
    while (p->memo[h].used) {
        if (p->memo[h].mod == mod && p->memo[h].len == len &&
            memcmp(p->memo[h].text, text, len) == 0) {
            return true;
        }
        h = (h + 1) & (p->memo_cap - 1);
    }
    p->memo[h].used = true;
    p->memo[h].mod = mod;
    p->memo[h].text = text;
    p->memo[h].len = len;
    p->memo_count++;
    return false;
}

static void
prune_mark(prune_t *p, size_t idx)
{
    if (p->reached[idx]) {
        return;
    }
    p->reached[idx] = true;
    p->stack[p->ntop++] = idx;
}

/* Mark every declaration the name @p text resolves to FROM module @p from.
 *
 * Candidates come from the name index (declarations spelled @p text) and,
 * for an ALIASED import (`from X import y as z`), from the real name the
 * alias stands for — the one shape where the used spelling and the declared
 * one differ. Which of those candidates is actually in scope is
 * velo_ast_reachable_as's call, every time. */
static void prune_resolve_now(prune_t *p, uint16_t from, const char *text,
                              uint32_t len);

static void
prune_resolve(prune_t *p, uint16_t from, const char *text, uint32_t len)
{
    if (text == NULL || len == 0) {
        return;
    }
    if (prune_memo_seen(p, from, text, len)) {
        return;
    }
    prune_resolve_now(p, from, text, len);
}

/* prune_resolve without the memo — for a name held in TRANSIENT storage (the
 * enum's minted derive-task spelling, a stack buffer): the memo keeps the
 * text POINTER, so memoizing it left a dangling entry the next lookup read
 * (an ASan stack-use-after-scope, once the placement walk
 * started running this pass under the instrumented unit sweeps). */
static void
prune_resolve_now(prune_t *p, uint16_t from, const char *text, uint32_t len)
{
    size_t h = prune_hash(text, len) & (p->nbuckets - 1);
    for (int32_t i = p->buckets[h]; i >= 0; i = p->next[i]) {
        const velo_ast_node_t *d = p->prog->items.items[i];
        if (velo_ast_reachable_as(p->prog, from, d, text, len)) {
            prune_mark(p, (size_t)i);
        }
    }
    /* The alias arm. An import list is a handful of nodes, so this is a scan
     * of the imports @p from wrote, not of the declarations. */
    for (size_t k = 0; k < p->nimports; k++) {
        const velo_ast_node_t *imp = p->prog->items.items[p->imports[k]];
        if (imp->flag || imp->mod_id != from) {
            continue;
        }
        for (size_t j = 0; j < imp->items.count; j++) {
            const velo_ast_node_t *nm = imp->items.items[j];
            if (nm->a == NULL || nm->a->text_len != len ||
                memcmp(nm->a->text, text, len) != 0) {
                continue;
            }
            /* nm->text is the REAL name; ask the index for it, and let the
             * scope rule confirm each hit under the alias the source used. */
            size_t rh = prune_hash(nm->text, nm->text_len) & (p->nbuckets - 1);
            for (int32_t i = p->buckets[rh]; i >= 0; i = p->next[i]) {
                const velo_ast_node_t *d = p->prog->items.items[i];
                if (velo_ast_reachable_as(p->prog, from, d, text, len)) {
                    prune_mark(p, (size_t)i);
                }
            }
        }
    }
}

/* Mark what `<qualifier>.<member>` names, where @p qualifier is a module @p
 * from reached through a DOTTED import (`import math`, `import math as m`).
 *
 * A dotted import binds NO flat name — it binds the module as a QUALIFIER —
 * so velo_ast_visible_from deliberately answers `false` for every one of its
 * declarations, and the flat walk above can never reach them. That is not a
 * hole in the scope rule but the other half of it, and the checker
 * (typecheck_types_lookup.c's module_lookup) and both backends each already
 * scan the flagged IMPORT nodes for it. This is that scan, and it shares the
 * piece that can actually drift: which spelling goes before the dot is
 * velo_ast_import_qualifier's, the one copy of the alias rule.
 *
 * A module's own PRIVATE names (`_helper`) stay unreachable here for the same
 * reason they are unreachable through an import: the leading underscore IS
 * the access control, and a dotted qualifier does not lift it. A DERIVED body
 * (@p derived) is the one exception, as in the checker: `@derive[json]` code
 * calls json's private support tasks. */
static void
prune_resolve_dotted(prune_t *p, uint16_t from, const char *qual, uint32_t qlen,
                     const char *member, uint32_t mlen, bool derived)
{
    for (size_t k = 0; k < p->nimports; k++) {
        const velo_ast_node_t *imp = p->prog->items.items[p->imports[k]];
        if (!imp->flag || imp->mod_id != from) {
            continue;
        }
        const char *q = NULL;
        uint32_t ql = 0;
        velo_ast_import_qualifier(imp, &q, &ql);
        if (ql != qlen || memcmp(q, qual, qlen) != 0) {
            continue;
        }
        size_t h = prune_hash(member, mlen) & (p->nbuckets - 1);
        for (int32_t i = p->buckets[h]; i >= 0; i = p->next[i]) {
            const velo_ast_node_t *d = p->prog->items.items[i];
            if (d->mod_id == imp->import_from && d->text_len == mlen &&
                memcmp(d->text, member, mlen) == 0 &&
                (derived || !velo_ast_name_is_private(d->text, d->text_len))) {
                prune_mark(p, (size_t)i);
            }
        }
    }
}

/* prune_walk's state. `from` is the module that WROTE the declaration being
 * walked, which is the module its names resolve in (a struct method resolves
 * in the module that declared the struct, not in the importer's). */
typedef struct {
    prune_t *p;
    uint16_t from;
    bool derived; /* inside a derived task or method */
} prune_walk_t;

static void prune_walk_in(prune_t *p, const velo_ast_node_t *node,
                          uint16_t from, bool derived);

static velo_ast_visit_t
prune_walk_visit(const velo_ast_node_t *node, void *ctx)
{
    prune_t *p = ((prune_walk_t *)ctx)->p;
    uint16_t from = ((prune_walk_t *)ctx)->from;
    bool derived = ((prune_walk_t *)ctx)->derived;
    if (!derived && node->kind == VELO_AST_TASK_DECL && node->derived) {
        prune_walk_in(p, node, from, true); /* a derived method */
        return VELO_AST_VISIT_SKIP;
    }
    if (node->text != NULL && node->text_len > 0 &&
        prune_text_is_name(node->kind)) {
        prune_resolve(p, from, node->text, node->text_len);
        /* `<base>.<this node's text>` where the base is a bare name: the
         * DOTTED-member shape (an ATTR `math.pi`, a CALL `math.sqrt(x)`, a
         * qualified TYPE `shapes.Drawable`). Tried on any node that has
         * both, and WITHOUT testing the base's kind: the three shapes do not
         * spell the base the same way (a dotted TYPE's is not an IDENT node
         * — examples/imports_protocol_sum/app.velo's `shapes.Drawable` is
         * the case that proved it), and a base that is not a qualifier
         * matches no dotted import and marks nothing, so the test buys
         * nothing and an enumeration of kinds would be one more list to keep
         * in step with the parser. */
        if (node->a != NULL && node->a->text != NULL && node->a->text_len > 0) {
            prune_resolve_dotted(p, from, node->a->text, node->a->text_len,
                                 node->text, node->text_len, derived);
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Collect every name @p node's subtree mentions (including `result_type` and
 * `metas`: `@` decorators name things too), resolving each in @p from.
 * `@derive[iter]`'s synthesized methods resolve through the same table, and an
 * `@extern`'s arguments carry the header and library this declaration's link
 * line needs. They are held beside `items`, not in it, so a walk that only
 * followed the child slots would miss them. */
static void
prune_walk_in(prune_t *p, const velo_ast_node_t *node, uint16_t from,
              bool derived)
{
    prune_walk_t w = {p, from, derived || node->derived};
    (void)velo_ast_visit_ex(node,
                            VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
                            prune_walk_visit, &w);
}

static void
prune_walk(prune_t *p, const velo_ast_node_t *node, uint16_t from)
{
    prune_walk_in(p, node, from, false);
}

/* Could @p d be an enum's minted name task: a derived task the checker
 * minted, not one a macro expanded? */
static bool
prune_is_name_task_candidate(const velo_ast_node_t *d)
{
    return d->kind == VELO_AST_TASK_DECL && d->derived &&
           d->expanded_from == NULL && d->text != NULL;
}

velo_error_code_t
velo_lang_prune_enum_name_tasks(const velo_ast_node_t *program, bool *flags)
{
    size_t n = program->items.count;
    size_t nbuckets = 64;
    while (nbuckets < n * 2) {
        nbuckets *= 2;
    }
    int32_t *buckets = (int32_t *)malloc(nbuckets * sizeof(int32_t));
    int32_t *next = (int32_t *)malloc((n > 0 ? n : 1) * sizeof(int32_t));
    if (buckets == NULL || next == NULL) {
        free(buckets);
        free(next);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < nbuckets; i++) {
        buckets[i] = -1;
    }
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        flags[i] = false;
        next[i] = -1;
        if (prune_is_name_task_candidate(d)) {
            size_t h = prune_hash(d->text, d->text_len) & (nbuckets - 1);
            next[i] = buckets[h];
            buckets[h] = (int32_t)i;
        }
    }
    static const char *const roles[] = {"name", "ident"};
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *e = program->items.items[i];
        if (e->kind != VELO_AST_ENUM_DECL) {
            continue;
        }
        for (size_t r = 0; r < sizeof roles / sizeof roles[0]; r++) {
            char minted[512];
            int mn = velo_mangle_derived_task(minted, sizeof minted, e->text,
                                              e->text_len, e->mod_id, roles[r]);
            if (mn <= 0 || (size_t)mn >= sizeof minted) {
                continue; /* a name of 512 bytes or more is not flagged */
            }
            size_t h = prune_hash(minted, (uint32_t)mn) & (nbuckets - 1);
            for (int32_t j = buckets[h]; j >= 0; j = next[j]) {
                const velo_ast_node_t *d = program->items.items[j];
                if (d->mod_id == e->mod_id && d->text_len == (uint32_t)mn &&
                    memcmp(minted, d->text, (size_t)mn) == 0) {
                    flags[j] = true;
                }
            }
        }
    }
    free(buckets);
    free(next);
    return VELO_SUCCESS;
}

/* The reachability walk itself: fill @p reached (program->items.count
 * entries, caller-owned) — true for each declaration reachable from the main
 * module. Shared by velo_lang_prune_apply and velo_lang_prune_reachable;
 * frees its own scratch. VELO_ERROR_OUT_OF_MEMORY leaves @p reached
 * unspecified. */
static velo_error_code_t
prune_compute_scoped(const velo_ast_node_t *program, bool *reached)
{
    size_t n = program->items.count;

    prune_t p = {0};
    p.prog = program;
    p.nitems = n;
    p.nbuckets = 64;
    while (p.nbuckets < n * 2) {
        p.nbuckets *= 2;
    }
    p.reached = reached;
    p.stack = (size_t *)calloc(n > 0 ? n : 1, sizeof(size_t));
    p.buckets = (int32_t *)malloc(p.nbuckets * sizeof(int32_t));
    p.next = (int32_t *)malloc((n > 0 ? n : 1) * sizeof(int32_t));
    p.imports = (size_t *)malloc((n > 0 ? n : 1) * sizeof(size_t));
    bool *name_task = (bool *)malloc((n > 0 ? n : 1) * sizeof(bool));
    if (p.stack == NULL || p.buckets == NULL || p.next == NULL ||
        p.imports == NULL || name_task == NULL ||
        velo_lang_prune_enum_name_tasks(program, name_task) != VELO_SUCCESS) {
        free(p.stack);
        free(p.buckets);
        free(p.next);
        free(p.imports);
        free(name_task);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < p.nbuckets; i++) {
        p.buckets[i] = -1;
    }
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        p.next[i] = -1;
        if (d->kind == VELO_AST_IMPORT) {
            p.imports[p.nimports++] = i;
        }
        if (!prune_is_decl(d) || d->text == NULL || d->text_len == 0) {
            continue;
        }
        size_t h = prune_hash(d->text, d->text_len) & (p.nbuckets - 1);
        p.next[i] = p.buckets[h];
        p.buckets[h] = (int32_t)i;
    }
    /* ROOTS: the main module's own declarations, whole, but for an enum's
     * minted name task: it is reached from the code that renders the enum. */
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (prune_is_decl(d) && d->mod_id == 0 && !name_task[i]) {
            prune_mark(&p, i);
        }
    }
    free(name_task);
    /* ...and every top-level ACTION (`@compile_assert`, held in the
     * PROGRAM's own `actions` list, never in `items` — CLAUDE.md's `@`
     * row). A checked action is re-evaluated by every type check, the
     * pruning re-check included, so a declaration it alone names (a struct
     * whose only mention is `@sizeof(S)` inside an imported module's
     * assert) must survive the prune or that re-check reports "unknown
     * type" and the program newly declines (the one
     * missed edge). The action fires in ITS module's scope. */
    for (size_t i = 0; i < program->actions.count; i++) {
        const velo_ast_node_t *act = program->actions.items[i];
        prune_walk(&p, act, act->mod_id);
    }
    while (p.ntop > 0) {
        size_t idx = p.stack[--p.ntop];
        const velo_ast_node_t *d = program->items.items[idx];
        prune_walk(&p, d, d->mod_id);
        /* A reached ENUM the checker saw rendered nested (in a container, a
         * tuple, an optional) carries its minted name task WITH it: nothing
         * in the source spells that task's name, yet the render calls it. A
         * top-level `str(e)` / `print(e)` needs nothing here, since the
         * checker rewrote it into a call of the task by name. The spelling
         * is velo_mangle_derived_task's. */
        if (d->kind == VELO_AST_ENUM_DECL && d->rendered &&
            velo_lang_enum_str_form(d) == VELO_ENUM_STR_NAME_TASK) {
            char minted[512];
            int mn = velo_mangle_derived_task(minted, sizeof minted, d->text,
                                              d->text_len, d->mod_id, "name");
            if (mn > 0 && (size_t)mn < sizeof minted) {
                prune_resolve_now(&p, d->mod_id, minted, (uint32_t)mn);
            }
        }
    }

    free(p.buckets);
    free(p.next);
    free(p.stack);
    free(p.memo);
    free(p.imports);
    return VELO_SUCCESS;
}

/* prune_compute_scoped inside the program's import scope
 * (velo/lang/ast_imports.h): every candidate's reachable_as asks it. */
static velo_error_code_t
prune_compute(const velo_ast_node_t *program, bool *reached)
{
    velo_ast_import_index_t *ix = velo_ast_import_scope_begin(program);
    velo_error_code_t rc = prune_compute_scoped(program, reached);
    velo_ast_import_scope_end(ix);
    return rc;
}

velo_error_code_t
velo_lang_prune_reachable(const velo_ast_node_t *program, bool *reached)
{
    if (program == NULL || reached == NULL ||
        program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        reached[i] = false;
    }
    velo_error_code_t rc = prune_compute(program, reached);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    /* A non-declaration item (an IMPORT) is "kept" by the apply; report it
     * reachable the same way, so the two answer one question. */
    for (size_t i = 0; i < program->items.count; i++) {
        if (!prune_is_decl(program->items.items[i])) {
            reached[i] = true;
        }
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_prune_apply(const velo_ast_node_t *program, velo_lang_prune_t *state)
{
    if (program == NULL || state == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    state->saved.items = NULL;
    state->saved.count = 0;
    state->saved.cap = 0;
    state->pruned_count = 0;
    state->applied = false;
    size_t n = program->items.count;
    bool *reached = (bool *)calloc(n > 0 ? n : 1, sizeof(bool));
    if (reached == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t crc = prune_compute(program, reached);
    if (crc != VELO_SUCCESS) {
        free(reached);
        return crc;
    }
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        if (!prune_is_decl(program->items.items[i]) || reached[i]) {
            kept++;
        }
    }
    velo_ast_node_t **items = NULL;
    if (kept < n) {
        items = (velo_ast_node_t **)calloc(kept > 0 ? kept : 1, sizeof(*items));
    }
    if (kept == n) {
        /* NOTHING TO PRUNE, so nothing is swapped and the caller has nothing
         * to re-check. A single-file program is the whole of this case —
         * every declaration is module 0, so every declaration is a root —
         * and it is also the case the unit codegen harness runs ~1750 times,
         * which therefore keeps exactly the cost and exactly the identity it
         * had before this pass existed. A NESTED apply lands here too: the
         * reachable set is closed under reachability. */
        free(reached);
        return VELO_SUCCESS;
    }
    if (items == NULL) {
        free(reached);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (!prune_is_decl(program->items.items[i]) || reached[i]) {
            items[w++] = program->items.items[i];
        }
    }
    free(reached);

    /* The one mutation, and the one cast. `velo_lang_typecheck_types` takes
     * the program `const` and writes each node's recorded type through it for
     * the same reason: a PROGRAM node is an in-out working structure for a
     * compile, and spelling that in every caller's signature would say less
     * than this comment does. Everything but `items` is left exactly where
     * its owner can see it — which is the point of doing this here rather
     * than on a copy. */
    velo_ast_node_t *mut = (velo_ast_node_t *)program;
    state->saved = mut->items;
    state->pruned_count = kept;
    state->applied = true;
    mut->items.items = items;
    mut->items.count = kept;
    mut->items.cap = kept;
    return VELO_SUCCESS;
}

void
velo_lang_prune_restore(const velo_ast_node_t *program,
                        velo_lang_prune_t *state)
{
    if (program == NULL || state == NULL || !state->applied) {
        return;
    }
    velo_ast_node_t *mut = (velo_ast_node_t *)program;
    velo_ast_list_t pruned = mut->items;
    velo_ast_list_t saved = state->saved;
    /* CARRY OVER WHAT THE CALLER'S WORK APPENDED. A re-check of the narrowed
     * list can append (a monomorphized clone), and such a node is owned by
     * this program's `owned` pool and referenced from the tree — dropping it
     * here would leave the pool freeing a declaration no list names, and a
     * call site pointing at it. Today's callers re-check an ALREADY
     * monomorphized tree, so this loop normally runs zero times; it is here
     * because "normally" is not a memory-safety argument. */
    for (size_t i = state->pruned_count; i < pruned.count; i++) {
        if (saved.count == saved.cap) {
            size_t newcap = saved.cap == 0 ? 8 : saved.cap * 2;
            velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
                (void *)saved.items, newcap * sizeof(*grown));
            if (grown == NULL) {
                /* Keep the PRUNED list as the program's, which still holds
                 * every appended declaration — losing declarations is the
                 * only outcome worse than a narrowed list here. */
                state->applied = false;
                mut->items = pruned;
                free((void *)saved.items);
                return;
            }
            saved.items = grown;
            saved.cap = newcap;
        }
        saved.items[saved.count++] = pruned.items[i];
    }
    free((void *)pruned.items);
    mut->items = saved;
    state->applied = false;
}
