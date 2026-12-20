/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file astvalue.c
 * @brief Marshalling between `velo_ast_node_t` and the curated `ast` stdlib
 *        module's values. See astvalue.h for the contract. The "list of
 *        children" shapes (`Call.args`, `Block.body`, a `TaskDecl`'s
 *        `params`, a `StructDecl`'s `fields`, an item macro's returned
 *        methods, ...) are all plain `List[Expr]`/`List[Stmt]`/`List[Param]`/
 *        `List[Field]`/`List[TaskDecl]`. This file holds the shared half:
 *        the curated struct table, the decls/ctx/opaque registry, the
 *        operator token maps and the typed field accessors and builders;
 *        astvalue_reflect.c walks nodes into values and astvalue_reify.c
 *        values back into nodes (seam: astvalue_internal.h).
 *
 * FIELD-INDEX COUPLING, STATED ONCE: every `astval_fget_<kind>(value, i)` /
 * `astval_fset_<kind>(value, i, v)` reads or writes a `velo_lang_struct`'s
 * fields by POSITION, because that is all a struct value carries at runtime
 * (struct.h: "the type checker resolves every `p.field` to an index, so the
 * runtime object needs no field names"), and by the field's static kind
 * (a field read or written by the wrong kind aborts a Debug
 * build). The indices in astvalue.c, astvalue_reflect.c and astvalue_reify.c
 * are hand-matched to ast.velo's field DECLARATION ORDER for each curated
 * struct -- these files and ast.velo ship in the same commit and must be
 * edited together; a reordered field in ast.velo breaks them with no compiler
 * error (silently in Release when the swapped fields share a kind), which is
 * why every reflect/reify function is commented with the exact field list it
 * assumes, in order.
 */
#include "velo/lang/astvalue.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/astvalue_internal.h"
#include "velo/lang/list.h"
#include "velo/lang/slot.h" /* velo_lang_cell_of / _slot_is_cell (the sum cell) */
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* the field kinds (velo_lang_type_kind_t) */
#include "velo/text_out.h"
#include "velo/utils/log.h"

/* ---------------------------------------------------------------------- *
 * The curated struct name table, in VELO_ASTVAL_* order (astvalue.h).
 * ---------------------------------------------------------------------- */

static const char *const g_astval_names[VELO_ASTVAL_COUNT] = {
    [VELO_ASTVAL_TYPE] = "Type",
    [VELO_ASTVAL_IDENT] = "Ident",
    [VELO_ASTVAL_INT] = "Int",
    [VELO_ASTVAL_FLOAT] = "Float",
    [VELO_ASTVAL_STR] = "Str",
    [VELO_ASTVAL_BOOL] = "Bool",
    [VELO_ASTVAL_NONELIT] = "NoneLit",
    [VELO_ASTVAL_BINARY] = "Binary",
    [VELO_ASTVAL_UNARY] = "Unary",
    [VELO_ASTVAL_CALL] = "Call",
    [VELO_ASTVAL_ATTR] = "Attr",
    [VELO_ASTVAL_INDEX] = "Index",
    [VELO_ASTVAL_MULTIINDEX] = "MultiIndex",
    [VELO_ASTVAL_PROPAGATE] = "Propagate",
    [VELO_ASTVAL_LISTLIT] = "ListLit",
    [VELO_ASTVAL_TUPLELIT] = "TupleLit",
    [VELO_ASTVAL_OPAQUE] = "Opaque",
    [VELO_ASTVAL_LET] = "Let",
    [VELO_ASTVAL_ASSIGN] = "Assign",
    [VELO_ASTVAL_EXPRSTMT] = "ExprStmt",
    [VELO_ASTVAL_RETURN] = "Return",
    [VELO_ASTVAL_FAIL] = "Fail",
    [VELO_ASTVAL_IF] = "If",
    [VELO_ASTVAL_WHILE] = "While",
    [VELO_ASTVAL_FOR] = "For",
    [VELO_ASTVAL_BLOCK] = "Block",
    [VELO_ASTVAL_PASS] = "Pass",
    [VELO_ASTVAL_PARAM] = "Param",
    [VELO_ASTVAL_FIELD] = "Field",
    [VELO_ASTVAL_STRUCTDECL] = "StructDecl",
    [VELO_ASTVAL_TASKDECL] = "TaskDecl",
    [VELO_ASTVAL_CHAR] = "Char",
    [VELO_ASTVAL_BYTES] = "Bytes",
    [VELO_ASTVAL_DURATION] = "Duration",
    [VELO_ASTVAL_COND] = "Cond",
    [VELO_ASTVAL_SETLIT] = "SetLit",
    [VELO_ASTVAL_DICTLIT] = "DictLit",
    [VELO_ASTVAL_SLICE] = "Slice",
    [VELO_ASTVAL_KWARG] = "KwArg",
    [VELO_ASTVAL_BREAK] = "Break",
    [VELO_ASTVAL_CONTINUE] = "Continue",
    [VELO_ASTVAL_SLEEP] = "Sleep",
    [VELO_ASTVAL_DEFER] = "Defer",
    [VELO_ASTVAL_META] = "Meta",
    [VELO_ASTVAL_MACRO_ERROR] = "MacroError",
    [VELO_ASTVAL_SOURCEPOS] = "SourcePos",
    [VELO_ASTVAL_WITH] = "With",
    [VELO_ASTVAL_MATCH] = "Match",
    [VELO_ASTVAL_MATCHARM] = "MatchArm",
    [VELO_ASTVAL_PATTERN] = "Pattern",
};

/* The most fields any curated struct has (TaskDecl's eleven, with headroom):
 * the resolver's scratch array. A curated struct past it fails the collect
 * loudly. */
#define VELO_ASTVAL_MAX_FIELDS 32

/* THE KIND OF A CURATED FIELD, from its annotation
 * (@p field's `a`, a TYPE node) against a CLOSED vocabulary, never a name
 * search of the program (a user's own `Type` or `enum Pattern` must not
 * change how the `ast` module's structs are laid out): a scalar name (`str`,
 * `int`, `float`, `bool`), `List[...]`, one of the curated struct names
 * (STRUCT, a bare pointer), or one of the `ast` module's
 * own enums (ENUM, a bare ordinal) and sums (SUM, a cell), named in the
 * table below. These are exactly the kinds the checker's rule (slot.h
 * velo_lang_slot_kind_of_type over the FIELD rtype) gives the same
 * annotations; typecheck_macro.c cross-checks the two where live types exist
 * (every build) and test_lang_astvalue pins them. Anything else is drift
 * between this file and ast.velo: false, loudly. */
static bool
astval_field_kind(const velo_ast_node_t *decl, const velo_ast_node_t *field,
                  velo_lang_type_kind_t *kind)
{
    static const struct {
        const char *name;
        velo_lang_type_kind_t kind;
        size_t nargs;
    } k_vocab[] = {
        {"str", VELO_LT_STRING, 0},   {"int", VELO_LT_INT, 0},
        {"float", VELO_LT_FLOAT, 0},  {"bool", VELO_LT_BOOL, 0},
        {"List", VELO_LT_LIST, 1},    {"BinOp", VELO_LT_ENUM, 0},
        {"UnOp", VELO_LT_ENUM, 0},    {"AssignOp", VELO_LT_ENUM, 0},
        {"PatKind", VELO_LT_ENUM, 0}, {"Expr", VELO_LT_SUM, 0},
        {"Stmt", VELO_LT_SUM, 0},
    };
    const velo_ast_node_t *t = field != NULL ? field->a : NULL;
    if (t != NULL && t->kind == VELO_AST_TYPE && t->text != NULL &&
        t->a == NULL) {
        for (size_t i = 0; i < sizeof k_vocab / sizeof k_vocab[0]; i++) {
            if (t->text_len == strlen(k_vocab[i].name) &&
                memcmp(t->text, k_vocab[i].name, t->text_len) == 0 &&
                t->items.count == k_vocab[i].nargs) {
                *kind = k_vocab[i].kind;
                return true;
            }
        }
        for (size_t k = 0; t->items.count == 0 && k < VELO_ASTVAL_COUNT; k++) {
            const char *name = g_astval_names[k];
            if (name != NULL && t->text_len == strlen(name) &&
                memcmp(t->text, name, t->text_len) == 0) {
                *kind = VELO_LT_STRUCT;
                return true;
            }
        }
    }
    VELO_ERROR("astvalue: curated struct '%.*s' field '%.*s' has a type this "
               "file cannot lay out -- astvalue.c and ast.velo have drifted "
               "apart",
               (int)decl->text_len, decl->text,
               field != NULL ? (int)field->text_len : 0,
               field != NULL ? field->text : "");
    return false;
}

/* The curated struct index @p item names, or VELO_ASTVAL_COUNT. */
static size_t
astval_curated_index(const velo_ast_node_t *item)
{
    if (item == NULL || item->kind != VELO_AST_STRUCT_DECL ||
        item->text == NULL) {
        return VELO_ASTVAL_COUNT;
    }
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        const char *name = g_astval_names[k];
        /* A row added to astvalue.h without its g_astval_names entry (the
         * drift the collect exists to report) leaves this slot NULL --
         * guard it here rather than crash on strlen(NULL), so the collect's
         * own drift diagnostic is what fires. */
        if (name != NULL && item->text_len == strlen(name) &&
            memcmp(item->text, name, item->text_len) == 0) {
            return k;
        }
    }
    return VELO_ASTVAL_COUNT;
}

bool
velo_astvalue_ast_module(const velo_ast_node_t *program, uint16_t *mod_id)
{
    if (program == NULL) {
        return false;
    }
    /* The module declaring EVERY curated struct name: a user module that
     * shadows one (`struct Ident`) declares far from all of them. */
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *cand = program->items.items[i];
        if (astval_curated_index(cand) == VELO_ASTVAL_COUNT) {
            continue;
        }
        bool seen[VELO_ASTVAL_COUNT] = {false};
        size_t nseen = 0;
        for (size_t j = 0; j < program->items.count; j++) {
            const velo_ast_node_t *it = program->items.items[j];
            size_t k = astval_curated_index(it);
            if (k != VELO_ASTVAL_COUNT && it->mod_id == cand->mod_id &&
                !seen[k]) {
                seen[k] = true;
                nseen++;
            }
        }
        if (nseen == VELO_ASTVAL_COUNT) {
            *mod_id = cand->mod_id;
            return true;
        }
    }
    return false;
}

bool
velo_astvalue_decls_collect(const velo_ast_node_t *program,
                            velo_astvalue_decls_t *out)
{
    if (out != NULL) {
        memset(out, 0, sizeof(*out)); /* fini-safe on every failure */
    }
    if (program == NULL || out == NULL) {
        return false;
    }
    uint16_t mod = 0;
    bool scoped = velo_astvalue_ast_module(program, &mod);
    size_t n = program->items.count;
    const velo_ast_node_t **cands =
        n > 0 ? (const velo_ast_node_t **)calloc(n, sizeof(*cands)) : NULL;
    if (n > 0 && cands == NULL) {
        return false;
    }
    size_t nc = 0;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *it = program->items.items[i];
        if (!scoped || it->mod_id == mod) {
            cands[nc++] = it;
        }
    }
    bool ok = velo_astvalue_decls_collect_from(cands, nc, out);
    free((void *)cands);
    return ok;
}

bool
velo_astvalue_decls_collect_from(const velo_ast_node_t *const *cands,
                                 size_t ncands, velo_astvalue_decls_t *out)
{
    if ((cands == NULL && ncands > 0) || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    bool ok = true;
    for (size_t i = 0; i < ncands; i++) {
        const velo_ast_node_t *item = cands[i];
        size_t k = astval_curated_index(item);
        if (k != VELO_ASTVAL_COUNT) {
            out->decl[k] = item; /* unscoped: the last one, as before */
        }
    }
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        if (out->decl[k] == NULL) {
            const char *name =
                g_astval_names[k] != NULL ? g_astval_names[k] : "<unnamed>";
            VELO_ERROR("astvalue: the `ast` module is missing curated "
                       "struct '%s' -- astvalue.c and ast.velo have "
                       "drifted apart",
                       name);
            ok = false;
        }
    }
    if (!ok) {
        return false;
    }
    /* One TYPED layout per curated decl (docs/vm-debox-design.md
     * §R10): each field's kind resolved from its ANNOTATION, never its
     * rtype -- under `--ast-roundtrip` the program these decls came from has
     * already freed its recorded types, and an unchecked load
     * never recorded them. */
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        const velo_ast_node_t *d = out->decl[k];
        velo_lang_type_kind_t kinds[VELO_ASTVAL_MAX_FIELDS];
        if (d->items.count > VELO_ASTVAL_MAX_FIELDS) {
            VELO_ERROR("astvalue: curated struct '%s' has %zu fields, more "
                       "than the %d this file lays out",
                       g_astval_names[k], d->items.count,
                       VELO_ASTVAL_MAX_FIELDS);
            velo_astvalue_decls_fini(out);
            return false;
        }
        for (size_t i = 0; i < d->items.count; i++) {
            if (!astval_field_kind(d, d->items.items[i], &kinds[i])) {
                velo_astvalue_decls_fini(out);
                return false;
            }
        }
        out->layout[k] =
            velo_lang_struct_layouts_intern_kinds(&out->layouts, d, kinds);
        if (out->layout[k] == NULL) {
            velo_astvalue_decls_fini(out);
            return false;
        }
    }
    return true;
}

bool
velo_astvalue_decls_kinds_agree(const velo_astvalue_decls_t *decls,
                                const velo_lang_struct_layouts_t *typed)
{
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        const velo_lang_struct_layout_t *mine = decls->layout[k];
        const velo_lang_struct_layout_t *theirs =
            velo_lang_struct_layouts_find(typed, decls->decl[k]);
        if (mine == NULL || theirs == NULL || !theirs->typed ||
            theirs->nfields != mine->nfields) {
            VELO_ERROR("astvalue: no typed layout to compare curated struct "
                       "'%s' against",
                       g_astval_names[k]);
            return false;
        }
        for (uint32_t i = 0; i < mine->nfields; i++) {
            if (mine->kinds[i] != theirs->kinds[i]) {
                VELO_ERROR("astvalue: curated struct '%s' field %u: the "
                           "annotation rule lays it out as kind %d, the "
                           "checker as kind %d",
                           g_astval_names[k], i, (int)mine->kinds[i],
                           (int)theirs->kinds[i]);
                return false;
            }
        }
    }
    return true;
}

void
velo_astvalue_decls_fini(velo_astvalue_decls_t *decls)
{
    if (decls == NULL) {
        return;
    }
    velo_lang_struct_layouts_free(&decls->layouts);
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        decls->layout[k] = NULL;
    }
}

velo_astvalue_kind_t
astval_decl_lookup(const velo_astvalue_decls_t *decls,
                   const velo_ast_node_t *decl)
{
    for (size_t k = 0; k < VELO_ASTVAL_COUNT; k++) {
        if (decls->decl[k] == decl) {
            return (velo_astvalue_kind_t)k;
        }
    }
    return VELO_ASTVAL_COUNT;
}

/* ---------------------------------------------------------------------- *
 * The Opaque-handle registry.
 * ---------------------------------------------------------------------- */

void
velo_astvalue_ctx_init(velo_astvalue_ctx_t *ctx)
{
    if (ctx != NULL) {
        ctx->opaque_nodes = NULL;
        ctx->opaque_count = 0;
        ctx->opaque_cap = 0;
        ctx->reify_depth = 0;
        ctx->opaque_census = NULL;
        ctx->opaque_census_user = NULL;
        ctx->reify_err[0] = '\0';
        ctx->reify_bytes = 0;
        ctx->reify_limit = 0;
        ctx->owner_program = NULL;
        ctx->cur_mod = 0;
        ctx->reflect_depth = 0;
    }
}

void
velo_astvalue_ctx_fini(velo_astvalue_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    free((void *)ctx->opaque_nodes);
    ctx->opaque_nodes = NULL;
    ctx->opaque_count = 0;
    ctx->opaque_cap = 0;
}

/* Registers `node` (borrowed) and returns its handle, or -1 on OOM. */
int64_t
astval_opaque_register(velo_astvalue_ctx_t *ctx, const velo_ast_node_t *node)
{
    if (ctx->opaque_count == ctx->opaque_cap) {
        size_t newcap = ctx->opaque_cap == 0 ? 8 : ctx->opaque_cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)ctx->opaque_nodes, newcap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        ctx->opaque_nodes = grown;
        ctx->opaque_cap = newcap;
    }
    ctx->opaque_nodes[ctx->opaque_count] = node;
    /* `node` is NULL for an absent optional child (e.g. a bare `return`'s
     * missing value -- reflect_expr(NULL) registers it as Opaque too, so
     * reify's clone step can hand back NULL rather than fabricating a
     * node); there is no velo_ast_kind_t to tally for "nothing here", and
     * dereferencing it would crash a caller that happens to have wired a
     * census hook. */
    if (ctx->opaque_census != NULL && node != NULL) {
        ctx->opaque_census(ctx->opaque_census_user, node->kind);
    }
    return (int64_t)(ctx->opaque_count++);
}

/* Resolves a handle back to its borrowed node, or NULL if out of range. */
const velo_ast_node_t *
astval_opaque_resolve(const velo_astvalue_ctx_t *ctx, int64_t handle)
{
    if (handle < 0 || (size_t)handle >= ctx->opaque_count) {
        return NULL;
    }
    return ctx->opaque_nodes[(size_t)handle];
}

/* ---------------------------------------------------------------------- *
 * BinOp / UnOp / AssignOp <-> velo_token_kind_t maps.
 *
 * An enum value has no VELO_LANG_ENUM runtime kind -- it is a bare `int64_t`
 * ordinal (value.h; VELO_OP_MATCH_TYPE tags only VELO_LANG_STRUCT values).
 * These tables are the ONE place the ordinal <-> token mapping is spelled,
 * matching ast.velo's BinOp/UnOp/AssignOp member order exactly.
 * ---------------------------------------------------------------------- */

static const velo_token_kind_t g_binop_tok[] = {
    [0] = VELO_TOK_PLUS,       /* ADD */
    [1] = VELO_TOK_MINUS,      /* SUB */
    [2] = VELO_TOK_STAR,       /* MUL */
    [3] = VELO_TOK_SLASH,      /* DIV */
    [4] = VELO_TOK_SLASHSLASH, /* FLOORDIV */
    [5] = VELO_TOK_PERCENT,    /* MOD */
    [6] = VELO_TOK_STARSTAR,   /* POW */
    [7] = VELO_TOK_SHL,        /* SHL */
    [8] = VELO_TOK_SHR,        /* SHR */
    [9] = VELO_TOK_AMP,        /* BITAND */
    [10] = VELO_TOK_PIPE,      /* BITOR */
    [11] = VELO_TOK_CARET,     /* BITXOR */
    [12] = VELO_TOK_EQ,        /* EQ */
    [13] = VELO_TOK_NE,        /* NE */
    [14] = VELO_TOK_LT,        /* LT */
    [15] = VELO_TOK_LE,        /* LE */
    [16] = VELO_TOK_GT,        /* GT */
    [17] = VELO_TOK_GE,        /* GE */
    [18] = VELO_TOK_KW_AND,    /* AND */
    [19] = VELO_TOK_KW_OR,     /* OR */
    [20] = VELO_TOK_KW_IN,     /* IN */
};
#define VELO_ASTVAL_BINOP_COUNT (sizeof(g_binop_tok) / sizeof(g_binop_tok[0]))

static const velo_token_kind_t g_unop_tok[] = {
    [0] = VELO_TOK_MINUS,  /* NEG */
    [1] = VELO_TOK_TILDE,  /* INVERT */
    [2] = VELO_TOK_KW_NOT, /* NOT */
    [3] = VELO_TOK_PLUS    /* POS */
};
#define VELO_ASTVAL_UNOP_COUNT (sizeof(g_unop_tok) / sizeof(g_unop_tok[0]))

/* Returns the BinOp ordinal for `op`, or -1 if `op` is not a curated binary
 * operator (the caller falls back to Opaque). */
int64_t
astval_binop_from_token(velo_token_kind_t op)
{
    for (size_t i = 0; i < VELO_ASTVAL_BINOP_COUNT; i++) {
        if (g_binop_tok[i] == op) {
            return (int64_t)i;
        }
    }
    return -1;
}

int64_t
astval_unop_from_token(velo_token_kind_t op)
{
    for (size_t i = 0; i < VELO_ASTVAL_UNOP_COUNT; i++) {
        if (g_unop_tok[i] == op) {
            return (int64_t)i;
        }
    }
    return -1;
}

velo_token_kind_t
astval_token_from_binop(int64_t ordinal)
{
    if (ordinal < 0 || (size_t)ordinal >= VELO_ASTVAL_BINOP_COUNT) {
        return VELO_TOK_PLUS; /* defensive fallback; decls_collect + the
                               * struct tag already guarantee a valid
                               * ordinal for a value this module minted */
    }
    return g_binop_tok[(size_t)ordinal];
}

velo_token_kind_t
astval_token_from_unop(int64_t ordinal)
{
    if (ordinal < 0 || (size_t)ordinal >= VELO_ASTVAL_UNOP_COUNT) {
        return VELO_TOK_MINUS;
    }
    return g_unop_tok[(size_t)ordinal];
}

/* AssignOp: SET=0 ('='), ADD=1 ('+='), SUB=2 ('-='), MUL=3 ('*='), DIV=4
 * ('/='), FLOORDIV=5 ('//='), MOD=6 ('%='), POW=7 ('**='), SHL=8 ('<<='),
 * SHR=9 ('>>='), BITAND=10 ('&='), BITOR=11 ('|='), BITXOR=12 ('^=') --
 * ast.velo's member order. */
static const velo_token_kind_t g_assignop_tok[] = {
    [0] = VELO_TOK_ASSIGN,    [1] = VELO_TOK_PLUSEQ,
    [2] = VELO_TOK_MINUSEQ,   [3] = VELO_TOK_STAREQ,
    [4] = VELO_TOK_SLASHEQ,   [5] = VELO_TOK_SLASHSLASHEQ,
    [6] = VELO_TOK_PERCENTEQ, [7] = VELO_TOK_STARSTAREQ,
    [8] = VELO_TOK_SHLEQ,     [9] = VELO_TOK_SHREQ,
    [10] = VELO_TOK_AMPEQ,    [11] = VELO_TOK_PIPEEQ,
    [12] = VELO_TOK_CARETEQ,
};

velo_token_kind_t
astval_token_from_assignop(int64_t ordinal)
{
    if (ordinal < 0 ||
        (size_t)ordinal >= sizeof g_assignop_tok / sizeof g_assignop_tok[0]) {
        return VELO_TOK_ASSIGN;
    }
    return g_assignop_tok[(size_t)ordinal];
}

int64_t
astval_assignop_from_token(velo_token_kind_t op)
{
    for (size_t i = 1; i < sizeof g_assignop_tok / sizeof g_assignop_tok[0];
         i++) {
        if (g_assignop_tok[i] == op) {
            return (int64_t)i;
        }
    }
    return 0; /* VELO_TOK_ASSIGN, or anything else parser.c ever allows */
}

/* The "raw source text, quotes/prefix included, no escape/unescape pass"
 * literal group (CHAR/BYTES/DURATION join the
 * INT/FLOAT/STRING trio) -- one pair of lookups shared by
 * reflect_expr's and reify_expr_impl's own merged switch arms, so the two
 * directions cannot drift apart on which kinds belong to the group. */
velo_astvalue_kind_t
astval_text_literal_astval(velo_ast_kind_t k)
{
    switch (k) {
    case VELO_AST_INT:
        return VELO_ASTVAL_INT;
    case VELO_AST_FLOAT:
        return VELO_ASTVAL_FLOAT;
    case VELO_AST_STRING:
        return VELO_ASTVAL_STR;
    case VELO_AST_CHAR:
        return VELO_ASTVAL_CHAR;
    case VELO_AST_BYTES:
        return VELO_ASTVAL_BYTES;
    default:
        return VELO_ASTVAL_DURATION; /* only reached for VELO_AST_DURATION,
                                      * the switch's last case label */
    }
}

velo_ast_kind_t
astval_ast_kind_from_text_literal(velo_astvalue_kind_t k)
{
    switch (k) {
    case VELO_ASTVAL_INT:
        return VELO_AST_INT;
    case VELO_ASTVAL_FLOAT:
        return VELO_AST_FLOAT;
    case VELO_ASTVAL_STR:
        return VELO_AST_STRING;
    case VELO_ASTVAL_CHAR:
        return VELO_AST_CHAR;
    case VELO_ASTVAL_BYTES:
        return VELO_AST_BYTES;
    default:
        return VELO_AST_DURATION; /* only reached for VELO_ASTVAL_DURATION */
    }
}

/* ---------------------------------------------------------------------- *
 * Small builders shared by reflect.
 * ---------------------------------------------------------------------- */

/* THE BRIDGE READS AND WRITES BY STATIC KIND (docs/vm-debox-design.md §R10):
 * every curated `ast` struct's layout is TYPED (velo_astvalue_decls_collect),
 * so a field is read and written through the accessor its declared type names
 * -- a `str` a string pointer, an `int` / enum an integer, a `bool` a bool, a
 * `List[...]` a list pointer, a `Type` / `Pattern` (a curated struct) a struct
 * pointer, None the NULL pointer -- and only an `Expr` / `Stmt` field (a SUM)
 * is a cell. Each accessor asserts the layout's kind in a Debug build
 * (astval_check_kind), so a read or write by the wrong kind aborts there
 * instead of decoding a slot as something it is not. A sum cell is dispatched
 * by its PAYLOAD's struct decl (astval_sum_struct; the NULL payload is None),
 * never by its tag. */
#ifndef NDEBUG
static void
astval_check_kind(const struct velo_lang_struct *s, size_t i,
                  velo_lang_type_kind_t want, const char *what)
{
    velo_lang_type_kind_t k = velo_lang_struct_layout_of(s)->kinds[i];
    bool ok = want == VELO_LT_INT   ? (k == VELO_LT_INT || k == VELO_LT_ENUM)
              : want == VELO_LT_SUM ? velo_lang_slot_is_cell(k)
                                    : k == want;
    if (!ok) {
        const velo_ast_node_t *d = velo_lang_struct_decl(s);
        velo_text_printf(
            stderr,
            "velo: internal error: astvalue %s of field %zu of '%.*s', "
            "whose layout kind is %d (gitea #635)\n",
            what, i, d != NULL ? (int)d->text_len : 0, d != NULL ? d->text : "",
            (int)k);
        abort();
    }
}
#define ASTVAL_CHECK(s, i, want, what)                                         \
    astval_check_kind((s), (i), (want), (what))
#else
#define ASTVAL_CHECK(s, i, want, what) ((void)0)
#endif

struct velo_lang_string *
astval_fget_str(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_STRING, "str read");
    return velo_lang_struct_get(s, i).as.str;
}

int64_t
astval_fget_int(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_INT, "int read");
    return velo_lang_struct_get(s, i).as.i;
}

bool
astval_fget_bool(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_BOOL, "bool read");
    return velo_lang_struct_get(s, i).as.b;
}

struct velo_lang_list *
astval_fget_list(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_LIST, "list read");
    return velo_lang_struct_get(s, i).as.list;
}

struct velo_lang_struct *
astval_fget_struct(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_STRUCT, "struct read");
    return velo_lang_struct_get(s, i).as.strct;
}

velo_lang_cell_t
astval_fget_sum(const struct velo_lang_struct *s, size_t i)
{
    ASTVAL_CHECK(s, i, VELO_LT_SUM, "sum read");
    return velo_lang_struct_get_cell(s, i);
}

void
astval_fset_str(struct velo_lang_struct *s, size_t i,
                struct velo_lang_string *v)
{
    ASTVAL_CHECK(s, i, VELO_LT_STRING, "str write");
    velo_lang_struct_set(s, i, velo_lang_string_value(v));
}

void
astval_fset_int(struct velo_lang_struct *s, size_t i, int64_t v)
{
    ASTVAL_CHECK(s, i, VELO_LT_INT, "int write");
    velo_lang_struct_set(s, i, velo_lang_int(v));
}

void
astval_fset_bool(struct velo_lang_struct *s, size_t i, bool v)
{
    ASTVAL_CHECK(s, i, VELO_LT_BOOL, "bool write");
    velo_lang_struct_set(s, i, velo_lang_bool(v));
}

void
astval_fset_list(struct velo_lang_struct *s, size_t i, struct velo_lang_list *v)
{
    ASTVAL_CHECK(s, i, VELO_LT_LIST, "list write");
    velo_lang_struct_set(s, i, velo_lang_list_value(v));
}

void
astval_fset_struct(struct velo_lang_struct *s, size_t i,
                   struct velo_lang_struct *v)
{
    ASTVAL_CHECK(s, i, VELO_LT_STRUCT, "struct write");
    velo_lang_struct_set(s, i, velo_lang_struct_value(v));
}

void
astval_fset_sum(struct velo_lang_struct *s, size_t i, velo_lang_cell_t v)
{
    ASTVAL_CHECK(s, i, VELO_LT_SUM, "sum write");
    velo_lang_struct_set_cell(s, i, v);
}

/* A curated SUM member (an `Expr` / `Stmt` struct) as the sum's cell: the
 * WIDEN of a bare struct pointer by its kind (slot.h velo_lang_cell_of, the
 * VM's WIDEN), so the tag is written from the static kind, never chosen. */
velo_lang_cell_t
astval_sum_of(struct velo_lang_struct *s)
{
    return velo_lang_cell_of(VELO_LT_STRUCT, velo_lang_struct_value(s));
}

/* The member struct a SUM cell holds, or NULL for None: every `Expr` /
 * `Stmt` member is a curated struct, so the payload IS the struct pointer
 * (the obj is the test, never the tag -- the sum's NULL is None). */
struct velo_lang_struct *
astval_sum_struct(velo_lang_cell_t c)
{
    return velo_lang_cell_payload(c).as.strct;
}

/* Element @p i of a curated list of STRUCTS (`List[Type]`, `List[Param]`,
 * ...): the bare pointer by the list's stamp. A list a macro built from an
 * unconstrained `[]` carries the ANY stamp (a cell per element, slot.h); its
 * element's static type is still the field's, so the payload is the struct
 * pointer either way. */
struct velo_lang_struct *
astval_list_struct_at(const struct velo_lang_list *l, size_t i)
{
    return velo_lang_slot_is_cell(velo_lang_list_slot_kind(l, i))
               ? velo_lang_cell_payload(velo_lang_list_get_cell(l, i)).as.strct
               : velo_lang_list_get(l, i).as.strct;
}

/* Mint the curated struct @p kind of @p decls with its own TYPED layout
 * (the decls interned one per decl at collect time). The
 * caller's @p nfields is the count it is about to write (0..nfields-1) --
 * asserted against the decl's, so astvalue.c and ast.velo drifting apart is
 * loud here rather than an out-of-bounds field_set. */
bool
astval_mk_struct_value(struct velo_lang_struct_pool *spool,
                       const velo_astvalue_decls_t *decls,
                       velo_astvalue_kind_t kind, size_t nfields,
                       struct velo_lang_struct **out)
{
    const velo_lang_struct_layout_t *layout = decls->layout[kind];
    assert(layout != NULL && layout->nfields == nfields);
    (void)nfields;
    struct velo_lang_struct *s = velo_lang_struct_new(spool, layout);
    if (s == NULL) {
        return false;
    }
    *out = s;
    return true;
}

bool
astval_mk_str_value(struct velo_lang_string_pool *strpool, const char *bytes,
                    size_t len, struct velo_lang_string **out)
{
    struct velo_lang_string *s = velo_lang_string_new(strpool, bytes, len);
    if (s == NULL) {
        return false;
    }
    *out = s;
    return true;
}

/* An empty `List[T]` value (T's stamp @p elem_kind) -- the reflect side's
 * stand-in for a NULL `velo_ast_node_t*` body (an `if`/`while`/`for` with no
 * statement list at all), the same way `ExprNil()`/`StmtNil()` once did
 * before JL-S4. */
bool
astval_mk_empty_list_value(struct velo_lang_list_pool *lpool,
                           velo_lang_type_kind_t elem_kind,
                           struct velo_lang_list **out)
{
    struct velo_lang_list *list = velo_lang_list_new(lpool, 0, elem_kind);
    if (list == NULL) {
        return false;
    }
    *out = list;
    return true;
}

/* ---------------------------------------------------------------------- *
 * Positions: every curated Expr/Stmt member's own TRAILING
 * `pos: List[SourcePos]` field (ast.velo) -- zero elements for a node a
 * macro built from nothing (no original anchor, reify keeps falling back to
 * the invocation's position exactly as before this field existed), one
 * element for a node reflect_* actually read off a real `velo_ast_node_t`.
 * ---------------------------------------------------------------------- */

/* Resolves `mod_id` to its module's own source path via `ctx->owner_program`
 * -- "" (never NULL: it becomes a real, empty `str` value) for
 * the main module (0), for a ctx whose caller never set owner_program (every
 * node then reflects as if it were module 0), or for a mod_id the table
 * does not cover (defensive; cannot happen for a mod_id a real node carries
 * in the SAME program this ctx was pointed at). Mirrors ast.h's own
 * `mod_paths`/`nmod_paths` doc: "0 is the main module ... a program that
 * never went through the loader has every node at 0". */
static const char *
mod_path_of(const velo_astvalue_ctx_t *ctx, uint16_t mod_id)
{
    if (mod_id == 0 || ctx->owner_program == NULL ||
        ctx->owner_program->mod_paths == NULL ||
        (size_t)mod_id >= ctx->owner_program->nmod_paths) {
        return "";
    }
    const char *p = ctx->owner_program->mod_paths[mod_id];
    return p != NULL ? p : "";
}

/* The reverse of mod_path_of, read by reify: the mod_id whose
 * `owner_program->mod_paths` entry matches `path` byte-for-byte, or 0 (the
 * main module) for an empty path or no match -- an empty `SourcePos.path`
 * means module 0 by the same convention mod_path_of uses to PRODUCE one, and
 * a path with no match is defensive (every real `SourcePos.path` this
 * module ever hands back was itself read out of this SAME table by
 * mod_path_of, so a genuine miss would mean the two sides disagree about
 * which program table is in play -- never silently wrong, just the safest
 * available fallback: the main module, same as an unset position already
 * defaults to). */
uint16_t
astval_mod_id_from_path(const velo_ast_node_t *owner_program, const char *path,
                        size_t len)
{
    if (len == 0 || owner_program == NULL || owner_program->mod_paths == NULL) {
        return 0;
    }
    for (size_t i = 0; i < owner_program->nmod_paths; i++) {
        const char *p = owner_program->mod_paths[i];
        if (p != NULL && strlen(p) == len && memcmp(p, path, len) == 0) {
            return (uint16_t)i;
        }
    }
    return 0;
}

/* Builds the one-or-zero-element `List[SourcePos]` every curated Expr/Stmt
 * member's reflect_* arm appends as its own LAST field --
 * empty for `node == NULL` or a node with no position at all (`line == 0`,
 * the same "unset" sentinel cg_fault_site_index already reads on the
 * BACKEND side of this exact question), one `SourcePos(path, line, col)`
 * otherwise, read straight off `node` itself except for `path`'s own
 * `mod_id`: the loader stamps `mod_id` on DECLARATIONS only (ast.h's own
 * doc), so an ordinary statement/expression node is NEVER individually
 * stamped and reads 0 regardless of which module it is actually in --
 * `node->mod_id != 0 ? node->mod_id : ctx->cur_mod` falls back to the
 * REFLECT CALLER's own notion of "which module am I processing right now"
 * (set by the caller to the decorated declaration's own, real, stamped
 * `mod_id` before reflecting it -- see `ctx->cur_mod`'s own doc) rather than
 * silently reading every such node as module 0 (the main module) even when
 * it is reached while reflecting an IMPORTED module's own declaration. */
bool
astval_reflect_pos(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                   struct velo_lang_struct_pool *spool,
                   struct velo_lang_list_pool *lpool,
                   struct velo_lang_string_pool *strpool,
                   const velo_ast_node_t *node, struct velo_lang_list **out)
{
    if (node == NULL || node->line == 0) {
        return astval_mk_empty_list_value(lpool, ASTVAL_LIST_OF_STRUCT, out);
    }
    uint16_t effective_mod = node->mod_id != 0 ? node->mod_id : ctx->cur_mod;
    const char *path = mod_path_of(ctx, effective_mod);
    struct velo_lang_string *path_val;
    if (!astval_mk_str_value(strpool, path, strlen(path), &path_val)) {
        return false;
    }
    struct velo_lang_struct *pos_val;
    if (!astval_mk_struct_value(spool, decls, VELO_ASTVAL_SOURCEPOS, 3,
                                &pos_val)) {
        return false;
    }
    astval_fset_str(pos_val, 0, path_val);
    astval_fset_int(pos_val, 1, (int64_t)node->line);
    astval_fset_int(pos_val, 2, (int64_t)node->col);
    struct velo_lang_list *list =
        velo_lang_list_new(lpool, 1, ASTVAL_LIST_OF_STRUCT);
    if (list == NULL) {
        return false;
    }
    velo_lang_list_set(list, 0, velo_lang_struct_value(pos_val));
    *out = list;
    return true;
}

/* astval_mk_struct_value, plus a trailing `pos` field: every reflect_*
 * arm below calls this exactly in place of astval_mk_struct_value, with
 * the SAME `nfields` -- the ordinary `field_set(*out, i, v)`
 * writes that follow are completely unaffected, addressing the identical
 * 0..nfields-1 range, since the new `pos` slot lives one
 * past them at index `nfields`. One allocation, not a resize: `nfields + 1`
 * is passed to astval_mk_struct_value up front. */
bool
astval_mk_struct_value_pos(
    velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
    struct velo_lang_struct_pool *spool, struct velo_lang_list_pool *lpool,
    struct velo_lang_string_pool *strpool, const velo_ast_node_t *node,
    velo_astvalue_kind_t kind, size_t nfields, struct velo_lang_struct **out)
{
    if (!astval_mk_struct_value(spool, decls, kind, nfields + 1, out)) {
        return false;
    }
    struct velo_lang_list *pos_val;
    if (!astval_reflect_pos(ctx, decls, spool, lpool, strpool, node,
                            &pos_val)) {
        return false;
    }
    astval_fset_list(*out, nfields, pos_val);
    return true;
}
