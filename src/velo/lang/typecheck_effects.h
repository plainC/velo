/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_effects.h
 * @brief Checker seam (typecheck_effects.c, typecheck_defer.c,
 * typecheck_dunder.c, typecheck_place.c, typecheck_rx.c, typecheck_tlsctx.c,
 * typecheck_handlemove.c): the effect summaries and the post-check
 * obligation passes.
 *
 * Private to the checker's TUs, like typecheck_internal.h (whose types every
 * declaration here uses); never included from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_EFFECTS_H
#define VELO_LANG_TYPECHECK_EFFECTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/type.h" /* velo_lang_type_t */
#include "velo/lang/typecheck_internal.h"

/* (typecheck_defer.c): reject a WAIT in a `defer:`/`errdefer:`
 * body, directly or through a call. Runs on the RECORDING check after every
 * body (and every monomorphized clone) has been checked; a no-op otherwise. */
void tc_check_defer_waits(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_defer.c): reject a WAIT in a generator body reached
 * THROUGH A CALL (or one gen_body_reject_parks's syntactic set does not name:
 * `for` over a channel, a bounded `send`, a timed socket write, a TLS park) —
 * the same transitive walk, the same recording-check-only discipline. */
void tc_check_generator_waits(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_defer.c): reject a WAIT in a no-wait dunder's body
 * (method_is_nowait_dunder: `__str__`/`__eq__`/`__hash__`), directly or
 * through a call — the generator rule's walk, the same discipline. The same
 * pass covers EVERY method of an enum (synchronous). */
void tc_check_dunder_waits(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_dunder.c): DUNDERS ARE READ-ONLY — reject a
 * read-only dunder (method_is_readonly_dunder) that declares a `mut`
 * parameter, mutates through one, or calls a method on one (or a field of
 * one) that can. Same recording-check-only discipline as the two above. */
void tc_check_dunder_readonly(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_dunder.c): does tc_check_dunder_readonly refuse parameter
 * @p i of read-only dunder @p m for being `mut` (`self`, or an operand
 * shared by reference)? */
bool tc_dunder_param_must_not_be_mut(const velo_ast_node_t *m, size_t i);
/* (typecheck_effects.c): FUNCTION EFFECTS -- compute the exact effect set
 * of every lambda and every task taken as a value from the recorded
 * bodies, and grow each node's fx_stamp to it. True when a stamp grew (a
 * type read during this check was then too small; @p grown names the first
 * such node). Recording check only,
 * after every body and clone is checked. */
bool tc_fx_settle(tc_t *tc, const velo_ast_node_t *program,
                  const velo_ast_node_t **grown);
/* (typecheck_effects.c): the SETTLING COPIES typecheck_impl checks before
 * the real check. tc_fx_needs_probe: may a USER module of @p program hold a
 * function value (syntactic, conservative; YES), or does a user declaration
 * invoke an item macro, whose generated tasks the scan can only see on a
 * copy checked through its synthesis (AFTER_SYNTH)? tc_fx_probe_copy /
 * tc_fx_probe_free: a PROGRAM whose items, metas and actions are deep copies
 * and whose pools are its own (NULL on OOM). The SEEDS are what the copies
 * settled, keyed by a LAMBDA's / TASK_DECL's source position (and a task's
 * name, a lambda's structural fingerprint: a macro template stamps one position
 * on every node it authors), so a monomorphized or macro-expanded copy of a
 * node, and a task an expansion generates anew, find theirs: tc_fx_seeds_carry
 * folds a checked copy's stamps in (false on OOM; *@p ntargets counts its
 * LAMBDA / TASK_DECL nodes), tc_fx_seed_of is what a check ORs into a node's
 * stamp before it types the value. */
typedef struct tc_fx_seed {
    const char *name; /* a TASK_DECL's name, NULL for a lambda */
    uint32_t shape;   /* a LAMBDA's fx_shape, 0 for a task */
    uint32_t name_len;
    uint32_t line;
    uint32_t col;
    uint16_t mod_id;
    uint8_t kind_is_task;
    uint8_t stamp;
} tc_fx_seed_t;
typedef struct tc_fx_seeds {
    tc_fx_seed_t *items;
    size_t n;
    size_t cap;
} tc_fx_seeds_t;
typedef enum {
    TC_FX_PROBE_NONE,
    TC_FX_PROBE_YES,
    TC_FX_PROBE_AFTER_SYNTH
} tc_fx_probe_t;
tc_fx_probe_t tc_fx_needs_probe(const velo_ast_node_t *program);
velo_ast_node_t *tc_fx_probe_copy(const velo_ast_node_t *program);
void tc_fx_probe_free(velo_ast_node_t *shell);
bool tc_fx_seeds_carry(tc_fx_seeds_t *seeds, const velo_ast_node_t *shell,
                       size_t *ntargets);
uint8_t tc_fx_seed_of(const tc_t *tc, const velo_ast_node_t *n);
/* Take @p lambda's structural fingerprint into its fx_shape, once per node:
 * called as the check first reaches the lambda, before its body is checked
 * (and rewritten), so a copy of the tree and the tree agree on it. */
void tc_fx_shape_of(velo_ast_node_t *lambda);
void tc_fx_seeds_destroy(tc_fx_seeds_t *seeds);

/* (typecheck_effects.c): may a value of annotation @p ann, or of checked
 * type @p ty, hold a `mutates` function value -- the type itself, a
 * container element, a function type's parameter or result, a struct or
 * sum field, a refinement's base, any struct or sum a protocol could be?
 * Conservative: `any`/`Func` or a name the walk cannot resolve counts as
 * yes, and so does a function type that only TAKES such a value (it could
 * run nothing the holder did not hand it, but the walk does not tell). */
bool tc_ann_reaches_mutates(const tc_t *tc, const velo_ast_node_t *ann);
bool tc_type_reaches_mutates(const tc_t *tc, type_t ty);
struct velo_lang_waits;
struct velo_lang_capture_entry;
/* (typecheck_defer.c): does body @p d (a TASK_DECL or a LAMBDA) park,
 * directly or through a call? The defer rule's walk in CHECK mode with the
 * generator rule's leaves, a call through a function value answered by its
 * TYPE's effect set. @p w is a context used for nothing else (it memoises
 * the typed answers); @p oom reports an allocation failure. */
bool tc_fx_body_parks(struct velo_lang_waits *w, const velo_ast_node_t *d,
                      bool *oom);
/* (typecheck_dunder.c): may calling lambda @p lambda write state it
 * captured -- a capture (@p caps, @p ncaps) mutated, passed to a `mut`
 * parameter, the receiver of a method that mutates `self`, or a `mutates`
 * function value called or handed to a call that is not one of its own
 * parameters? Captures are matched BY NAME (conservative; an alias such as
 * a comprehension variable bound to a capture is not followed).
 * @p oom reports an allocation failure. */
bool tc_fx_lambda_mutates(tc_t *tc, const velo_ast_node_t *program,
                          const velo_ast_node_t *lambda,
                          const struct velo_lang_capture_entry *caps,
                          uint32_t ncaps, bool *oom);
/* (typecheck_place.c): the spawn-site PLACEMENT pass —
 * stamps every VELO_AST_SPAWN's `placement_checked` + `pin_reason` (ast.h)
 * for velo_lang_spawn_placement (placement.h, the ONE predicate both
 * backends read). Recording check only, after every body and clone is
 * checked: it reads `resolved_decl` / `rtype` and fans out exactly as the
 * defer rule does. Never fails the check — a site it cannot prove is
 * PINNED, the conservative verdict. */
void tc_mark_spawn_placement(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_rx.c): the RECEIVE SUMMARY — stamps every TASK_DECL's
 * `rx_params` and every `Chan()` mint's `rx_hold` (ast.h) for the
 * quiescence rule's exact pass. Recording check only, after every body and
 * clone is checked. Never fails the check — a receive it cannot track holds
 * every channel of the program. */
void tc_mark_rx_summary(tc_t *tc, const velo_ast_node_t *program);
/* DEC-460-1 (b) (typecheck_tlsctx.c): a TlsContext passed to a
 * parameter that FREES it (close_context, directly or onward) is MOVED -- a
 * later read of that binding is an error. Recording check only. */
void tc_check_tls_ctx_moves(tc_t *tc, const velo_ast_node_t *program);
/* (typecheck_handlemove.c): a task that spawns its own Socket /
 * File parameter (moving it) cannot be called without `spawn` -- the caller
 * keeps a handle the callee gave away. Recording check only. */
void tc_check_sync_handle_moves(tc_t *tc, const velo_ast_node_t *program);
/* Is the recorded type @p t a `tls.TlsContext` (`velo_tls_ctx_t *`)? */
bool tc_rtype_is_tls_ctx(const velo_lang_type_t *t);
/* (typecheck_tlsctx.c): may @p spawn's TlsContext argument for
 * parameter @p k cross to another core? True when the child's parameter only
 * BORROWS the context and @p owner (the spawning task or method) provably
 * keeps it alive until @p block -- the `with Domain` block the spawn is
 * `inside` -- has joined the child (borrow_ok_at spells the rule out). Read
 * by the placement pass; @p program is the whole checked program. */
bool tc_tls_ctx_spawn_borrow_ok(const velo_ast_node_t *program,
                                const velo_ast_node_t *owner,
                                const velo_ast_node_t *block,
                                const velo_ast_node_t *spawn, size_t k);

#endif /* VELO_LANG_TYPECHECK_EFFECTS_H */
