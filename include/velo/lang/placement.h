/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file placement.h
 * @brief The checker's classification of every `spawn` site for the
 *        multi-core engine (docs/multicore-runtime-design.md
 *        §4.2): may this child be PLACED on another core, or is it PINNED
 *        to its spawner's?
 *
 * ONE predicate, read by BOTH backends — the VM's compiler bakes its answer
 * into the SPAWN operand (bytecode.h VELO_SPAWN_REMOTE_BIT), the C backend
 * emits the matching velo__nursery_spawn_on target from the same call — so
 * a program places its children identically whichever backend runs it, and
 * `--why-pinned` prints the verdict per site in the spirit of
 * `--why-not-native`.
 *
 * THE RULE (DEC-447-4 (b) + DEC-447-5 (a), user-ruled for 0.1.1):
 *
 *   - S1: a `parallel for` child (`spawn->pfor_spawn`, the DEC-79-14
 *     synchronous body over shared read-only inputs and a disjoint output
 *     slot, joined by the loop's own Domain) is REMOTE-SAFE on its marker,
 *     unless it captures a Chan: then the S2/S3 walk below decides (a body
 *     that receives pins, as any receiver does).
 *   - S2/S3: a user `spawn f(args) inside d` of a resolved, non-generic user
 *     TASK is REMOTE-SAFE when nothing MUTABLE is shared by pointer across
 *     the edge and the child can touch no cross-core-unsafe runtime state:
 *       (a) every PARAMETER type crosses safely — a word (int/float/bool/
 *           char/None/enum), an immutable `str`/`bytes`, a MOVED `Socket`/
 *           `File`, a `Chan` (since S3: a borrowed pointer to a spinlocked
 *           cell the minting scope outlives — velo/chan.h — UNLESS a value
 *           it carries holds an `@extern` handle or a Socket/File anywhere
 *           inside it, element or request reply: a sender could keep using
 *           what it sent to the receiver's core,
 *           `arg-chan-handle`), or a COPIED
 *           compound (List/Set/Dict/Tuple/struct/sum/protocol/Array/Tensor/
 *           error union) whose every element, key, field and variant
 *           crosses safely in turn (a protocol fans out to every struct that
 *           satisfies it); a function value, a `Future`, a range, an
 *           `@extern` opaque handle struct, a Socket/File NESTED in a
 *           container or field (only a whole parameter is moved), or an
 *           unrecorded type PINS;
 *       (b) the RESULT type crosses safely by the same walk (it rides the
 *           future to the awaiter's core; a `Chan` result still pins — a
 *           cell owned by the ending child's pool must not be adopted);
 *       (c) the child's REACHABLE BODY — the callee, every user task and
 *           method it calls (a protocol dispatch fans out to the satisfying
 *           structs' methods, a call through a function value to every
 *           task-as-value and lambda in the program, a constructor to its
 *           field defaults, every spawned grandchild's callee, and every
 *           DUNDER of a struct value the body holds — `print`/f-string/
 *           `==`/`for`/`with` dispatch those without a call node) —
 *           RECEIVES from no channel (`recv(ch)`, `for x in ch`: the
 *           awaiters of a channel's wake future must share one home,
 *           future.h "Scope", and DEC-447-5 (a) keeps every receiver of a
 *           channel on the program's core 0 — since every task that
 *           receives, and every task that spawns one, is pinned, a
 *           receiver can only ever run where `main` does) and reaches no
 *           `@extern` with an `Emit[T]` slot nor a coroutine extern (the
 *           Emit host is an unsynchronised process global). Sending,
 *           `len`, `close` and minting a channel are fine anywhere (S3).
 *   - everything else is PINNED, with the reason in the table below.
 *
 * What the rule does NOT need to forbid, and why: `sleep`, IO parks, TLS
 * natives, `spawn`/`with Domain`/`await`/`cancel` inside the body (the
 * grandchildren are classified at their own sites; a nursery is
 * owner-thread only), `print` (one atomic line, S4/S1n), the session cwd
 * (behind a lock since DEC-447-S1-4), plain `@extern` calls (the complex
 * tier admits a multi-core producer by design; a simple extern is the
 * user's C), a bounded `send` that parks (the send-side waiter is kept per
 * home, chan.h). The stdlib HTTP server's per-connection handlers —
 * `spawn _handle_conn(c, h, read_timeout, write_timeout) inside d`, a moved
 * Socket, a copied protocol value and two ints — are the S2 shape; a Domain
 * fan-out's `spawn work(seed, out) inside d` (the child SENDS its result,
 * the owner receives) and httpbench's one-shot clients are the S3 shape.
 *
 * WHERE THE VERDICT COMES FROM: the recording check's back pass
 * (typecheck_place.c tc_mark_spawn_placement) walks every spawn site after
 * every body and clone is checked and stamps `placement_checked` +
 * `pin_reason` on the node (ast.h); this predicate only READS them, so the
 * compiler and the emitter can ask at their own spawn arms without a side
 * table. A node the pass never saw is PINNED (`unchecked`).
 *
 * READERS (keep this list exact — CLAUDE.md's named-predicate rule):
 *   - compiler.c  the SPAWN arm: VELO_SPAWN_ARG's `is_remote` flag — S1
 *   - vm_ops_async.inc  VELO_OP_SPAWN: VELO_SPAWN_IS_REMOTE picks the
 *     velo__nursery_spawn_on target (velo_lang_cluster_place) — S1
 *   - placement.c  velo_lang_placement_trace (`--why-pinned`) — S1
 *   - tests/unit/test_lang_placement.c — S1
 *   - codegen_async_spawn.c  lower_native_async_spawn_call, the native spawn
 *     emitter: velo__nursery_spawn_on(..., velo_cg_place()) for a
 *     REMOTE_SAFE site, the plain spawn for a PINNED one, and a loud
 *     cg_fail for a placed spawn that would borrow its caller's handles
 *     (the sync-call hidden spawn, which passes no site) — S1n/S2
 *   - codegen_feature.c  node_has_placed_spawn -> native_has_placed_spawn, read
 * by codegen_program.c emit_native_program (the include latch,
 *     velo/lang/cg_engine.h) and codegen_render.c lower_native_print_stmt (the
 *     print line lock) — S1n
 *   - typecheck_place.c  the WRITER of the markers this predicate reads — S2
 *
 * Retired rows (`user-spawn` at S2, `arg-chan`/`body-chan` at S3) stay in
 * the enum and the table so no id renumbers; nothing stamps them.
 */

#ifndef VELO_LANG_PLACEMENT_H
#define VELO_LANG_PLACEMENT_H

#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"

/** The verdict for one `spawn` site. */
typedef enum velo_lang_placement {
    VELO_LANG_PLACE_PINNED = 0,  /**< runs on its spawner's scheduler */
    VELO_LANG_PLACE_REMOTE_SAFE, /**< may be queued on any ordinary core */
} velo_lang_placement_t;

/**
 * Why a site is pinned (NONE for a remote-safe one). A STABLE TABLE: a
 * widening adds a row (and its `--why-pinned` id/text in placement.c),
 * never renumbers one — the ids are what the system rows and the README
 * quote. Fits `uint8_t pin_reason` on the AST node.
 */
typedef enum velo_lang_pin_reason {
    VELO_LANG_PIN_NONE = 0,
    /** Retired as a verdict at S2 (every user spawn is now classified);
     *  kept so the table never renumbers. Never stamped. */
    VELO_LANG_PIN_USER_SPAWN,
    /** Not a spawn node at all (a caller asked about the wrong node). */
    VELO_LANG_PIN_NOT_A_SPAWN,
    /** The recording check's placement pass never saw this node (a check
     *  without recorded types): the conservative answer. */
    VELO_LANG_PIN_UNCHECKED,
    /** A coroutine `@extern` spawn (fire-and-serve over a channel). */
    VELO_LANG_PIN_COROUTINE_EXTERN,
    /** `spawn obj.method(...)`: the receiver's crossing is not classified. */
    VELO_LANG_PIN_METHOD_SPAWN,
    /** The callee is not a resolved, non-generic user task declaration. */
    VELO_LANG_PIN_UNRESOLVED_CALLEE,
    /** Retired as a verdict at S3 (a `Chan` parameter crosses: the ring is
     *  spinlocked); kept so the table never renumbers. Never stamped. */
    VELO_LANG_PIN_ARG_CHAN,
    /** A parameter (or a field/element of one) is a function value. */
    VELO_LANG_PIN_ARG_FUNC,
    /** A parameter (or a field/element of one) is a `Future`. */
    VELO_LANG_PIN_ARG_FUTURE,
    /** A parameter (or a field/element of one) is an `@extern` handle. */
    VELO_LANG_PIN_ARG_EXTERN_HANDLE,
    /** A parameter (or a field/element of one) has a type the walk does not
     *  classify (a range, an unrecorded or generic type). */
    VELO_LANG_PIN_ARG_UNKNOWN,
    /** The result type carries a Chan/function value/Future/handle. */
    VELO_LANG_PIN_RESULT_SHARED,
    /** Retired as a verdict at S3 (a channel may be minted, sent on, `len`'d
     *  and closed from any core; only a RECEIVE pins, BODY_CHAN_RECV); kept
     *  so the table never renumbers. Never stamped. */
    VELO_LANG_PIN_BODY_CHAN,
    /** The reachable body reaches an `@extern` with an `Emit[T]` slot or a
     *  coroutine extern (the Emit host is a process global). */
    VELO_LANG_PIN_BODY_EMIT,
    /** The reachable body calls a generic template or something the walk
     *  cannot resolve. */
    VELO_LANG_PIN_BODY_UNRESOLVED,
    /** The reachable body's call chain is too deep to walk. */
    VELO_LANG_PIN_BODY_DEPTH,
    /** The reachable body RECEIVES from a channel (`recv`, a `for` over
     *  one): every receiver of a channel shares one home (S3, DEC-447-5). */
    VELO_LANG_PIN_BODY_CHAN_RECV,
    /** A `Chan` parameter (or one in a field/element of a parameter) whose
     *  values carry an `@extern` handle or a Socket/File, anywhere inside
     *  them: a placed child could keep using a handle it sent
     *  to a receiver on another core. */
    VELO_LANG_PIN_ARG_CHAN_HANDLE,
    /** An argument is a Socket field the child BORROWS (`spawn f(p.stdout)
     *  inside d`, DEC-1573-1 (b)): it stays in the spawner's pool, shared
     *  until the Domain's join, so the child runs where the spawner does. */
    VELO_LANG_PIN_ARG_BORROW,
    VELO_LANG_PIN_REASON_COUNT,
} velo_lang_pin_reason_t;

/**
 * @brief Classify @p spawn (a VELO_AST_SPAWN node of a CHECKED program).
 *
 * Pure: reads the node's own markers (`pfor_spawn`, and S2's
 * `placement_checked` + `pin_reason` stamped by typecheck_place.c), nothing
 * it does not carry, so the compiler and the emitter can ask at their own
 * spawn arms without a side table. @p why, when non-NULL, receives the pin
 * reason (NONE when the result is REMOTE_SAFE). A NULL or non-spawn node is
 * PINNED (NOT_A_SPAWN), an unstamped one PINNED (UNCHECKED) — the
 * conservative answers.
 */
velo_lang_placement_t velo_lang_spawn_placement(const velo_ast_node_t *spawn,
                                                velo_lang_pin_reason_t *why);

/** The stable rule id of @p reason (e.g. "arg-chan"); never NULL. */
const char *velo_lang_pin_reason_id(velo_lang_pin_reason_t reason);

/** A one-line explanation of @p reason; never NULL. */
const char *velo_lang_pin_reason_text(velo_lang_pin_reason_t reason);

/**
 * @brief `--why-pinned`: print the verdict of every `spawn` site in
 *        @p program's declarations of module @p mod_id (0: the main
 *        module; tasks and struct/enum methods; generic templates are
 *        skipped, their checked clones traced; the `parallel for` desugar's
 *        synthesized spawn reports at the loop's own line).
 *
 * One line per site:
 *
 *     spawn: <decl>@<line>: remote-safe (parallel for child)
 *     spawn: <decl>@<line>: remote-safe (parking child)
 *     spawn: <decl>@<line>: pinned: <rule-id>: <rule text>
 *
 * @p program must have been through the recording check (the desugar and
 * the placement pass run there). Returns the number of sites printed.
 */
size_t velo_lang_placement_trace(const velo_ast_node_t *program,
                                 uint16_t mod_id, FILE *out);

#endif /* VELO_LANG_PLACEMENT_H */
