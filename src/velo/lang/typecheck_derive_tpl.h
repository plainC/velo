/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_tpl.h
 * @brief Checker seam: the source template a format derive (`@derive[json]`)
 *        writes its minted tasks in, and the call-site rewrite of its front
 *        doors.
 *
 * THE BODIES ARE WRITTEN AS VELO SOURCE AND PARSED. A decoder is a dozen
 * statements per container field (a loop, an index, a path per element), and
 * the parser is the one producer of statement trees; the template reads as the
 * code it produces. A derive writes its tasks into a dtpl_t, naming each
 * minted task through a placeholder (dtpl_ph); dtpl_finish parses the source
 * and grafts it, each task onto the PROGRAM, a method into the derived type,
 * as an ordinary derived declaration: stamped with the type's position and
 * module, its tokens in the PROGRAM's aux_tokens (freed by velo_ast_free, or
 * by velo_lang_loaded_free for a merged program), its minted names (which no
 * lexer accepts: `___`) patched in for the placeholders.
 * The format's own file keeps what is the format's: which field types it
 * admits, the decoder and encoder bodies, and its door checks. The derive's
 * target name is its module's name, so one string (`derive`) names both in
 * every diagnostic. docs/settings-design.md section 4.5.
 */

#ifndef VELO_LANG_TYPECHECK_DERIVE_TPL_H
#define VELO_LANG_TYPECHECK_DERIVE_TPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h"

/* The placeholder prefix a template spells a minted name with. */
#define DTPL_PH "djPH"
#define DTPL_PH_LEN (sizeof DTPL_PH - 1)
/* The placeholder prefix a template spells a cloned expression with. */
#define DTPL_EX "djEX"
#define DTPL_EX_LEN (sizeof DTPL_EX - 1)

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *decl; /* the derived struct, enum or sum */
    const char *derive;          /* "json": the derive and its module */
    char *buf;                   /* the template */
    size_t len;
    size_t cap;
    bool oom;
    const char *mq; /* the module's qualifier in the type's module */
    uint32_t mq_len;
    int tmp;         /* fresh-local counter */
    const char **ph; /* placeholder index -> minted lexeme (grown) */
    int nph;
    int cap_ph;
    const velo_ast_node_t **ex; /* expression placeholders (grown) */
    int nex;
    int cap_ex;
    bool str_enum; /* an enum's text is each member's declared string */
} dtpl_t;

/* Append printf-formatted source to the template (out of memory marks it). */
void dtpl_put(dtpl_t *j, const char *fmt, ...);

/* Append @p depth levels of indentation. */
void dtpl_indent(dtpl_t *j, int depth);

/* A field access `<recv>.<f>` as a fresh string (a name has no length bound);
 * NULL, with @p j marked out of memory, when the allocation fails. */
char *dtpl_field_expr(dtpl_t *j, const char *recv, const velo_ast_node_t *f);

/* A placeholder for @p minted, as `djPH<n>`; -1 (and @p j marked out of
 * memory) when the table cannot grow. */
int dtpl_ph(dtpl_t *j, const char *minted);

/* A placeholder for a clone of expression @p e (a field's default), as
 * `djEX<n>` written where an expression stands; the graft puts the clone
 * there, in the derived type's module. The placeholder must stand directly in
 * a let, assignment, return, yield, for, if, while, match or expression
 * statement: that statement takes the clone's position, so a fault in it
 * reports the user's line. -1 (and @p j marked out of memory) when the table
 * cannot grow. */
int dtpl_expr(dtpl_t *j, const velo_ast_node_t *e);

/* Whether struct, enum or sum @p d carries the derive bit @p mask
 * (VELO_LANG_META_DERIVE_*). */
bool dtpl_derives(const velo_ast_node_t *d, uint32_t mask);

/* Write type annotation @p ann as source. */
void dtpl_type(dtpl_t *j, const velo_ast_node_t *ann);

/* Module @p module's qualifier in module @p mod: the alias (or name) of its
 * `import <module>`; false when @p mod does not import it. */
bool dtpl_module_qualifier(const tc_t *tc, uint16_t mod, const char *module,
                           const char **q, uint32_t *qlen);
/* What every derived type is checked for first: its name (none may start
 * with the template's local prefix @p prefix or a placeholder prefix,
 * DTPL_PH or DTPL_EX), and the derive's module imported into its module. Starts
 * @p j and fills its qualifier. */
bool dtpl_begin(tc_t *tc, dtpl_t *j, const velo_ast_node_t *decl,
                const char *derive, const char *prefix);

/* An enum member @p m's text in the template: its name as a string literal,
 * or a str enum's declared string (the spelling `str(v)` renders). */
void dtpl_member_text(dtpl_t *j, const velo_ast_node_t *m);

/* The struct sum variant @p v (an IDENT of sum @p sum) names, resolved in the
 * sum's module; a qualified variant (`mod.Name`) in the module it names. */
const velo_ast_node_t *dtpl_variant_decl(tc_t *tc, const velo_ast_node_t *sum,
                                         const velo_ast_node_t *v);

/* `case <variant>(` as written in the sum's own module: a qualified variant
 * keeps its module path. */
void dtpl_put_variant_case(dtpl_t *j, const velo_ast_node_t *v);

/* Graft the template @p j built when every name it needed was @p minted, then
 * free it and its placeholder tables. */
velo_error_code_t dtpl_finish(dtpl_t *j, bool minted);

/* The struct, enum or sum a type expression @p n names (`T` or `m.T`), or
 * NULL. */
const velo_ast_node_t *dtpl_named_type(tc_t *tc, const velo_ast_node_t *n);

/* Rewrite @p callee into the IDENT of minted task @p minted (its old subtree
 * handed to the PROGRAM, as every call-site splice here does) and check the
 * call; @p sd must carry derive @p derive (bit @p mask). */
type_t dtpl_call_minted(tc_t *tc, const velo_ast_node_t *node,
                        velo_ast_node_t *callee, const velo_ast_node_t *sd,
                        const char *minted, const char *what,
                        const char *derive, uint32_t mask);

/* Whether ATTR @p at is `<module>.<name>` (@p name of length @p nlen), the
 * module reached through the current module's import of it. */
bool dtpl_is_module_member(tc_t *tc, const velo_ast_node_t *at,
                           const char *module, const char *name, uint32_t nlen);

/* The type expression of door `<module>.<name>[T](...)` (callee @p callee,
 * an INDEX over that ATTR, @p name of length @p nlen), or NULL when the
 * callee is not that door. */
const velo_ast_node_t *dtpl_index_door(tc_t *tc, const velo_ast_node_t *callee,
                                       const char *module, const char *name,
                                       uint32_t nlen);

#endif /* VELO_LANG_TYPECHECK_DERIVE_TPL_H */
