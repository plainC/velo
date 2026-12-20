/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file placement.c
 * @brief The spawn-site placement classification; see
 *        placement.h for the rule, the contract and the reader list. The
 *        markers this reads are stamped by typecheck_place.c.
 */

#include "velo/lang/placement.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/lang/ast.h"

velo_lang_placement_t
velo_lang_spawn_placement(const velo_ast_node_t *spawn,
                          velo_lang_pin_reason_t *why)
{
    velo_lang_pin_reason_t reason = VELO_LANG_PIN_NONE;
    if (spawn == NULL || spawn->kind != VELO_AST_SPAWN) {
        reason = VELO_LANG_PIN_NOT_A_SPAWN;
    } else if (spawn->pfor_spawn && !spawn->placement_checked) {
        /* S1 (DEC-447-4 (a)): the parallel-for desugar's child. Its marker
         * carries the argument — a DEC-79-14 synchronous body, scalar/str/
         * shared-read-only-array arguments and the disjoint output slot
         * (ast.h) — so no walk is needed; the pass stamps the one exception
         * (a captured Chan, typecheck_place.c), which the arm below reads.
         * Every backend runs the recording check, so an unstamped pfor that
         * captures a Chan reaches only the type-free test entry. */
        reason = VELO_LANG_PIN_NONE;
    } else if (!spawn->placement_checked) {
        /* Never classified (a check that recorded no types, e.g. the
         * test-only velo_lang_typecheck): pin. */
        reason = VELO_LANG_PIN_UNCHECKED;
    } else {
        /* S2 (DEC-447-4 (b)): the pass's verdict, NONE for remote-safe. A
         * value outside the table is a stale or corrupt stamp: pin. */
        reason = spawn->pin_reason < (uint8_t)VELO_LANG_PIN_REASON_COUNT
                     ? (velo_lang_pin_reason_t)spawn->pin_reason
                     : VELO_LANG_PIN_UNCHECKED;
    }
    if (why != NULL) {
        *why = reason;
    }
    return reason == VELO_LANG_PIN_NONE ? VELO_LANG_PLACE_REMOTE_SAFE
                                        : VELO_LANG_PLACE_PINNED;
}

/* The stable rule table: id + one-line text per reason. Indexed by the
 * enum; a row a widening adds goes at ITS enum position. */
static const struct {
    const char *id;
    const char *text;
} g_rules[VELO_LANG_PIN_REASON_COUNT] = {
    [VELO_LANG_PIN_NONE] = {"none", "remote-safe"},
    [VELO_LANG_PIN_USER_SPAWN] =
        {"user-spawn", "only a `parallel for` child was placed on another core "
                       "before S2 (DEC-447-4 (a)); retired"},
    [VELO_LANG_PIN_NOT_A_SPAWN] = {"not-a-spawn", "not a spawn site"},
    [VELO_LANG_PIN_UNCHECKED] =
        {"unchecked", "the recording check's placement pass did not run over "
                      "this site, so it is pinned (the conservative answer)"},
    [VELO_LANG_PIN_COROUTINE_EXTERN] =
        {"coroutine-extern",
         "a coroutine `@extern` spawn is fire-and-serve over a channel "
         "through the Emit host, an unsynchronised process global"},
    [VELO_LANG_PIN_METHOD_SPAWN] =
        {"method-spawn", "a spawned METHOD's receiver crossing is not "
                         "classified; only a task spawn is placed"},
    [VELO_LANG_PIN_UNRESOLVED_CALLEE] =
        {"unresolved-callee",
         "the spawned callee is not a resolved, non-generic user task, so "
         "its parameters and body cannot be classified"},
    [VELO_LANG_PIN_ARG_CHAN] =
        {"arg-chan", "a parameter (or a field/element of one) was a `Chan` "
                     "before S3 made the channel ring cross-core (gitea "
                     "#447 S3); retired"},
    [VELO_LANG_PIN_ARG_FUNC] =
        {"arg-func", "a parameter (or a field/element of one) is a function "
                     "value; its captures are not classified, so the "
                     "placement stays conservative (the value is copied)"},
    [VELO_LANG_PIN_ARG_FUTURE] =
        {"arg-future", "a parameter (or a field/element of one) is a `Future`, "
                       "whose awaiters must share one home scheduler"},
    [VELO_LANG_PIN_ARG_EXTERN_HANDLE] =
        {"arg-extern-handle",
         "a parameter (or a field/element of one) is an `@extern` opaque "
         "handle, a raw C pointer whose thread-safety the checker cannot "
         "know"},
    [VELO_LANG_PIN_ARG_UNKNOWN] =
        {"arg-unknown", "a parameter (or a field/element of one) has a type "
                        "the placement walk does not classify (a range, an "
                        "unrecorded or generic type)"},
    [VELO_LANG_PIN_RESULT_SHARED] =
        {"result-shared", "the result type carries a Chan, a function value, "
                          "a Future or an `@extern` handle, which the future "
                          "would share across cores"},
    [VELO_LANG_PIN_BODY_CHAN] =
        {"body-chan", "the child's reachable body touched a channel before S3 "
                      "made the ring cross-core (gitea #447 S3); retired — "
                      "only a receive pins now (body-chan-recv)"},
    [VELO_LANG_PIN_BODY_EMIT] =
        {"body-emit", "the child's reachable body reaches an `@extern` with "
                      "an `Emit[T]` slot or a coroutine extern: the Emit host "
                      "is an unsynchronised process global"},
    [VELO_LANG_PIN_BODY_UNRESOLVED] =
        {"body-unresolved",
         "the child's reachable body calls a generic template or a callee "
         "the placement walk cannot resolve"},
    [VELO_LANG_PIN_BODY_DEPTH] =
        {"body-depth", "the child's reachable call chain is too deep for the "
                       "placement walk to prove"},
    [VELO_LANG_PIN_BODY_CHAN_RECV] =
        {"body-chan-recv",
         "the child's reachable body receives from a channel (`recv(ch)` or "
         "a `for` over one): every receiver of a channel shares one home "
         "(DEC-447-5), so a receiving child stays on its spawner's core; "
         "sending, len and close cross cores since S3"},
    [VELO_LANG_PIN_ARG_CHAN_HANDLE] =
        {"arg-chan-handle",
         "a parameter (or a field/element of one) is a `Chan` whose values "
         "carry an `@extern` handle or a Socket/File: a placed child could "
         "keep using a handle it sent to a receiver on another core (gitea "
         "#490)"},
    [VELO_LANG_PIN_ARG_BORROW] =
        {"arg-borrow",
         "an argument is a Socket field the child borrows (`spawn "
         "f(p.stdout) inside d`): the Socket stays in the spawner's pool, "
         "shared until the Domain's join, so the child runs on the "
         "spawner's core"},
};

const char *
velo_lang_pin_reason_id(velo_lang_pin_reason_t reason)
{
    if ((unsigned)reason >= (unsigned)VELO_LANG_PIN_REASON_COUNT ||
        g_rules[reason].id == NULL) {
        return "unknown";
    }
    return g_rules[reason].id;
}

const char *
velo_lang_pin_reason_text(velo_lang_pin_reason_t reason)
{
    if ((unsigned)reason >= (unsigned)VELO_LANG_PIN_REASON_COUNT ||
        g_rules[reason].text == NULL) {
        return "unknown";
    }
    return g_rules[reason].text;
}

/* ---------------------------------------------------------- the trace --- */

static void
trace_spawns(const velo_ast_node_t *decl, const velo_ast_node_t *owner,
             const velo_ast_node_t *n, FILE *out, size_t *count)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_SPAWN) {
        velo_lang_pin_reason_t why;
        velo_lang_placement_t v = velo_lang_spawn_placement(n, &why);
        fprintf(out, "spawn: ");
        if (owner != NULL) {
            fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
        }
        /* A rewrite's worker is keyed by its source task. */
        const velo_ast_node_t *src = velo_ast_source_task(decl);
        fprintf(out, "%.*s@%u: ", (int)src->text_len, src->text, n->line);
        if (v == VELO_LANG_PLACE_REMOTE_SAFE) {
            fprintf(out, "remote-safe (%s)\n",
                    n->pfor_spawn ? "parallel for child" : "parking child");
        } else {
            fprintf(out, "pinned: %s: %s\n", velo_lang_pin_reason_id(why),
                    velo_lang_pin_reason_text(why));
        }
        (*count)++;
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop (a
         * report, so an allocation failure just ends the walk here). */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            trace_spawns(decl, owner, kids[i], out, count);
        }
        free((void *)kids);
        return;
    }
    trace_spawns(decl, owner, n->a, out, count);
    trace_spawns(decl, owner, n->b, out, count);
    trace_spawns(decl, owner, n->c, out, count);
    for (size_t i = 0; i < n->items.count; i++) {
        trace_spawns(decl, owner, n->items.items[i], out, count);
    }
}

/* A task declaration of module @p mod_id with a body that is not a generic
 * template (the same filter as escape.c's scope trace). */
static bool
traceable(const velo_ast_node_t *d, uint16_t mod_id)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == mod_id && !velo_ast_decl_is_generic(d);
}

size_t
velo_lang_placement_trace(const velo_ast_node_t *program, uint16_t mod_id,
                          FILE *out)
{
    size_t count = 0;
    if (program == NULL || out == NULL) {
        return 0;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (traceable(d, mod_id)) {
            trace_spawns(d, NULL, d->b, out, &count);
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == mod_id && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (traceable(m, mod_id)) {
                    trace_spawns(m, d, m->b, out, &count);
                }
            }
        }
    }
    return count;
}
