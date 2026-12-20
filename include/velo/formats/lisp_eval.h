/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_eval.h
 * @brief Cooperative Lisp evaluator: an explicit stack machine as a Velo task.
 *
 * The evaluator runs on top of the value layer (@ref lisp.h) as a stackless
 * coroutine task. Instead of recursing on the C stack, it reifies evaluation
 * onto two embedded stacks and reduces one step at a time, yielding to the
 * scheduler every @c step_budget reductions. A long or runaway program is
 * therefore preemption-fair: it never monopolises a worker, and its depth is
 * bound by the control stack (a clean error on overflow, not a C-stack smash).
 * See docs/lisp/README.md.
 *
 * ### Ownership — caller-owned, NOT scheduler-ownable yet
 * @ref velo_lisp_task_init is an init-style entry point (no allocation): the
 * caller owns the @ref velo_lisp_task_t storage, the two stack buffers, and the
 * @ref lisp_heap_t. The task itself allocates nothing of its own to release, so
 * there is no matching destroy — free the heap and buffers when done.
 *
 * Because of this, the task must be driven by a manual run loop (call
 * @c run_fn directly, as below) and **must not** be handed to
 * @c velo_scheduler_queue_task: the scheduler's completion path calls
 * @c velo_task_destroy, which would @c free() this caller-owned (often stack or
 * static) storage. To run an evaluation *on* the engine, use
 * @ref velo_lisp_job_create (lisp_session.h): a refcounted task that borrows a
 * session's heap and is safe to queue.
 *
 * ### The two stacks (CESK-style)
 * | Prefix | Element            | Role                                       |
 * |--------|--------------------|--------------------------------------------|
 * | ctrl   | @ref lisp_frame_t  | Pending work / continuations to reduce.    |
 * | val    | @ref lisp_value_t  | Evaluated operands awaiting consumption.   |
 *
 * ### Usage
 * @code
 * static lisp_frame_t  ctrl_buf[256];
 * static lisp_value_t  val_buf[256];
 * lisp_heap_t heap;
 * velo_lisp_task_t task;
 * lisp_heap_init(&heap);
 * velo_lisp_task_init(&task, &heap, ctrl_buf, 256, val_buf, 256);
 *
 * lisp_value_t form;
 * lisp_read(&heap, "(+ 1 2)", NULL, &form);
 * velo_lisp_task_set_expr(&task, form);
 * while (task.header.run_fn(&task.header) == VELO_TASK_STATUS_YIELD) {
 *     // cooperative point: other tasks could run here
 * }
 * lisp_value_t result = velo_lisp_task_result(&task);  // => fixnum 3
 * @endcode
 */
#ifndef VELO_LISP_EVAL_H
#define VELO_LISP_EVAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/formats/lisp.h"
#include "velo/types.h"

/** @brief Task type discriminator for @ref velo_task_header.type. */
#define VELO_TASK_TYPE_LISP 0x4C /* 'L' */

/** @brief Task type discriminator for a spawned eval job (see lisp_session.h).
 */
#define VELO_TASK_TYPE_LISP_JOB 0x4A /* 'J' */

/** @brief Default reductions per scheduler slice before a forced yield. */
#define VELO_LISP_STEP_BUDGET 256

/** @brief Maximum operands (operator + arguments) in a single call form. */
#define VELO_LISP_MAX_CALL 32

/** @brief Default depth for an evaluator's ctrl and val work stacks. Shared by
 * the REPL entry points so they cannot silently drift apart. */
#define VELO_LISP_DEFAULT_STACK_DEPTH 1024

/** @brief Kind of a pending control-stack frame. */
typedef enum {
    LISP_K_EVAL,   /**< Evaluate @c a in @c env; push the result to val. */
    LISP_K_IF,     /**< Consume a test value; eval @c a (then) or @c b (else).*/
    LISP_K_DEFINE, /**< Consume a value; bind symbol @c a in @c env. */
    LISP_K_SET,  /**< Consume a value; assign existing binding @c a in @c env.*/
    LISP_K_COND, /**< Consume a clause test; eval its body @c a or retry @c b.*/
    LISP_K_SEQ,  /**< Evaluate the expression list @c a in order (begin). */
    LISP_K_DROP, /**< Discard one value (intermediate sequence result). */
    LISP_K_APPLY, /**< Consume @c argc operands (fn + args) and apply. */
} lisp_frame_kind_t;

/**
 * @brief One unit of pending work on the control stack.
 *
 * Field meaning depends on @c kind (see @ref lisp_frame_kind_t). Frames are
 * plain values copied by the stack macros; they hold no owned resources.
 */
typedef struct {
    uint8_t kind;     /**< @ref lisp_frame_kind_t. */
    uint32_t argc;    /**< Operand count, for @ref LISP_K_APPLY. */
    lisp_value_t a;   /**< Primary payload (expr / sym / then / exprs). */
    lisp_value_t b;   /**< Secondary payload (if-else branch). */
    lisp_value_t env; /**< Environment this frame evaluates against. */
} lisp_frame_t;

/** @brief Signature of a native primitive callable from Lisp. */
typedef struct velo_lisp_task velo_lisp_task_t;
typedef lisp_value_t (*lisp_builtin_fn)(velo_lisp_task_t *task,
                                        lisp_value_t *args, size_t argc);

/** @brief A native primitive. Boxed as @ref LISP_OBJ_BUILTIN. */
typedef struct {
    lisp_obj_header_t
        obj; /**< First: LISP_UNTAG and the GC read the object through it. */
    lisp_builtin_fn fn; /**< The primitive; called with the evaluated args. */
    /** Borrowed, not copied: the string passed at registration (a static
     *  literal) must outlive the task. Not a Lisp value, so the object holds
     *  no GC references. */
    const char *name;
} lisp_builtin_t;

/** @brief A lambda closure. Boxed as @ref LISP_OBJ_CLOSURE. */
typedef struct {
    lisp_obj_header_t
        obj; /**< First: LISP_UNTAG and the GC read the object through it. */
    lisp_value_t params; /**< List of parameter symbols. */
    lisp_value_t body;   /**< List of body expressions (implicit begin). */
    lisp_value_t env;    /**< Captured lexical environment. */
} lisp_closure_t;

/**
 * @brief A cooperative Lisp evaluator task.
 *
 * Embeds @ref velo_task_header first (for @c VELO_CONTAINER_OF). All evaluation
 * state lives in the two embedded stacks and the environment, so the task can
 * yield and resume at any reduction boundary with no C-local state to preserve.
 */
struct velo_lisp_task {
    velo_task_header_t header; /**< MUST be first. */

    lisp_heap_t *heap;       /**< Backing heap (one heap per task). */
    lisp_value_t global_env; /**< Top-level environment (mutated by define). */
    lisp_value_t result;     /**< Final value, valid after SUCCESS. */

    uint32_t step_budget; /**< Reductions per slice (configurable). */
    uint32_t budget;      /**< Reductions remaining in the current slice. */
    bool faulted;         /**< Set when a builtin raised a Lisp error. */

    /* Cached interned special-form symbols (pointer-compared in the loop). */
    lisp_value_t sym_quote;
    lisp_value_t sym_if;
    lisp_value_t sym_define;
    lisp_value_t sym_set;
    lisp_value_t sym_cond;
    lisp_value_t sym_else;
    lisp_value_t sym_let;
    lisp_value_t sym_lambda;
    lisp_value_t sym_begin;

    /* STACK 1 (prefix: ctrl) — pending work / continuations. */
    lisp_frame_t *ctrl_base;
    lisp_frame_t *ctrl_top;
    lisp_frame_t *ctrl_max;

    /* STACK 2 (prefix: val) — evaluated operands. */
    lisp_value_t *val_base;
    lisp_value_t *val_top;
    lisp_value_t *val_max;
};

/**
 * @brief Initialises a Lisp task in place and registers the builtins.
 *
 * Wires the task header, points both stacks at caller-owned buffers, interns
 * the special-form symbols, creates the global environment, populates it with
 * the primitive procedures, and leaves the task in @ref VELO_TASK_STATUS_READY.
 * Load a form with @ref velo_lisp_task_set_expr before running.
 *
 * @param task     Task to initialise.
 * @param heap     Backing heap; must outlive the task and be already inited.
 * @param ctrl_buf Caller-owned control-stack buffer.
 * @param ctrl_cap Capacity of @p ctrl_buf in frames.
 * @param val_buf  Caller-owned value-stack buffer.
 * @param val_cap  Capacity of @p val_buf in values.
 */
void velo_lisp_task_init(velo_lisp_task_t *task, lisp_heap_t *heap,
                         lisp_frame_t *ctrl_buf, size_t ctrl_cap,
                         lisp_value_t *val_buf, size_t val_cap);

/**
 * @brief Loads @p expr as the next form to evaluate, resetting both stacks.
 *
 * The global environment (and thus prior @c define bindings) is preserved, so
 * a REPL can evaluate a sequence of forms by calling this between runs.
 */
void velo_lisp_task_set_expr(velo_lisp_task_t *task, lisp_value_t expr);

/**
 * @brief The task @c run_fn: drives the stack machine for one scheduler slice.
 *
 * Returns @ref VELO_TASK_STATUS_YIELD when the step budget is spent (more work
 * remains), @ref VELO_TASK_STATUS_SUCCESS when evaluation completes (result in
 * @ref velo_lisp_task_result), or @ref VELO_TASK_STATUS_FAILURE on a Lisp error
 * or stack overflow (details via @c velo_task_exception).
 */
velo_task_status_t velo_lisp_eval_run(velo_task_header_t *self);

/** @brief Returns the result produced by the last completed evaluation. */
lisp_value_t velo_lisp_task_result(const velo_lisp_task_t *task);

#endif /* VELO_LISP_EVAL_H */
