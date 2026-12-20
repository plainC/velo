/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file touches.h
 * @brief The `touches` effect: what a call of a task, or an evaluation of an
 *        expression, can do that a concurrent copy of it could observe or
 *        disturb (docs/auto-parallel-design.md section 4).
 *
 * The set is the union of the members below, each with the first site that
 * added it. An EMPTY set is race-free: any number of copies may run at once,
 * on any cores, and each computes what it would alone. A fault and an
 * allocation are not members.
 *
 * WHAT IT SEES THROUGH: the reach walk (velo/lang/reach.h) from the root,
 * every callee transitively (recursion by its visited set), a protocol
 * dispatch over the closed set of satisfiers. A registry row (an `@native`
 * declaration's or a bare builtin's) says what it touches in its own column
 * (velo/lang/native.h VELO_NAT_TOUCHES_*; an unfilled row is `dynamic`); a
 * checker builtin's capability class (VELO_NAT_USES_*) maps onto `io` and
 * `clock`; an `@extern` is `extern`. A call through
 * a function value, and a callee the walk cannot follow, is `dynamic`.
 * `writes` is the root's own: a task's or method's `mut` parameter or
 * `mut self`, or, for an expression, a call in it that can write a binding
 * the expression did not create (a builtin handed a container, unless the
 * checker knows it pure; a `mut self` method; a method's or task's `mut`
 * parameter). A callee's `mut` parameter writes only what its
 * caller passed, which is the caller's own `writes`.
 *
 * Run it only on a fully checked tree (it reads resolved_decl and rtype).
 */
#ifndef VELO_LANG_TOUCHES_H
#define VELO_LANG_TOUCHES_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"

/** One member of the set, in printing order. */
typedef enum velo_lang_touch {
    VELO_LANG_TOUCH_IO,      /**< stdio, files, sockets, processes, env */
    VELO_LANG_TOUCH_CHAN,    /**< a channel operation or value */
    VELO_LANG_TOUCH_SHARED,  /**< a `shared` or `served` collection */
    VELO_LANG_TOUCH_TLS,     /**< a TLS connection (the `tls` natives) */
    VELO_LANG_TOUCH_EXTERN,  /**< foreign C code */
    VELO_LANG_TOUCH_CLOCK,   /**< the clock: the value depends on when */
    VELO_LANG_TOUCH_PARKS,   /**< it can suspend the running task */
    VELO_LANG_TOUCH_WRITES,  /**< it writes a binding it did not create */
    VELO_LANG_TOUCH_DYNAMIC, /**< a call the walk cannot see through */
    VELO_LANG_TOUCH_COUNT
} velo_lang_touch_t;

/** One root's set. */
typedef struct velo_lang_touches {
    /** Bit (1u << m) for each velo_lang_touch_t member m present. */
    unsigned members;
    /** Per member, the first node that added it (NULL when absent). */
    const velo_ast_node_t *site[VELO_LANG_TOUCH_COUNT];
    /** Per member, a fixed label for that site, or NULL when the site is a
     *  CALL, which is labelled by its callee. */
    const char *label[VELO_LANG_TOUCH_COUNT];
} velo_lang_touches_t;

/** One program's context: the reach walker and the park query, built once
 *  and shared by every question. */
typedef struct velo_lang_touches_ctx velo_lang_touches_ctx_t;

/** @brief A context over the checked @p program; NULL on OOM. */
velo_lang_touches_ctx_t *
velo_lang_touches_create(const velo_ast_node_t *program);

/** @brief Free @p c. NULL-safe. */
void velo_lang_touches_destroy(velo_lang_touches_ctx_t *c);

/**
 * @brief The set of @p decl, a task or method of the program.
 * @return false only for a NULL argument. Out of memory inside the walk
 *         comes back as `dynamic`.
 */
bool velo_lang_touches_of(velo_lang_touches_ctx_t *c,
                          const velo_ast_node_t *decl,
                          velo_lang_touches_t *out);

/**
 * @brief The set of evaluating @p expr, an expression of the program.
 * @return false only for a NULL argument.
 */
bool velo_lang_touches_of_expr(velo_lang_touches_ctx_t *c,
                               const velo_ast_node_t *expr,
                               velo_lang_touches_t *out);

/**
 * @brief Write @p t into @p buf (@p cap bytes, NUL-terminated) as
 *        `none` or `io (print at 14:5), clock (monotonic_ns at 18:9)`, in
 *        member order. A site the buffer cannot hold is cut at a member.
 */
void velo_lang_touches_format(const velo_lang_touches_t *t, char *buf,
                              size_t cap);

#endif /* VELO_LANG_TOUCHES_H */
