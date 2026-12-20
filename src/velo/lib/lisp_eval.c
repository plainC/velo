/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp_eval.c
 * @brief Cooperative Lisp evaluator implemented as a two-stack machine.
 *
 * Evaluation is reified onto the task's @c ctrl (work/continuations) and @c val
 * (operands) stacks; @ref velo_lisp_eval_run reduces one frame per step and
 * yields when the per-slice budget is exhausted. See docs/lisp/README.md.
 */

#include "velo/formats/lisp_eval.h"

#include <assert.h>
#include <string.h>

#include "velo/macros.h"
#include "velo/task.h"

/* Push helpers reach into the enclosing function's `task` and return FAILURE
 * on overflow (the stack macros embed the early return). Used only inside
 * functions whose return type is velo_task_status_t. */
#define CTRL_PUSH(FRAME) VELO_MULTI_STACK_PUSH(task, ctrl, (FRAME))
#define VAL_PUSH(VALUE) VELO_MULTI_STACK_PUSH(task, val, (VALUE))

/* ========================================================================== */
/* ENVIRONMENT                                                                */
/* ========================================================================== */

/*
 * An environment is a cons (bindings . parent), where `bindings` is an alist of
 * (symbol . value) pairs and `parent` is the enclosing environment or nil.
 * define mutates the bindings cell in place, so closures that captured the same
 * environment cons observe later top-level definitions (mutual recursion).
 */

static lisp_value_t
env_make(velo_lisp_task_t *task, lisp_value_t parent)
{
    return lisp_cons(task->heap, LISP_NIL, parent);
}

static void
env_define(velo_lisp_task_t *task, lisp_value_t env, lisp_value_t sym,
           lisp_value_t value)
{
    lisp_value_t binding = lisp_cons(task->heap, sym, value);
    lisp_cons_t *cell = LISP_UNTAG(lisp_cons_t, env);
    cell->car = lisp_cons(task->heap, binding, cell->car);
}

static bool
env_lookup(lisp_value_t env, lisp_value_t sym, lisp_value_t *out)
{
    for (lisp_value_t e = env; lisp_is_cons(e); e = lisp_cdr(e)) {
        for (lisp_value_t b = lisp_car(e); lisp_is_cons(b); b = lisp_cdr(b)) {
            lisp_value_t pair = lisp_car(b);
            if (lisp_car(pair) == sym) {
                *out = lisp_cdr(pair);
                return true;
            }
        }
    }
    return false;
}

/*
 * Assigns to an already-existing binding (set!), searching outward through the
 * environment chain and mutating the matching pair's value in place. Unlike
 * env_define it never creates a binding: returns false if sym is unbound.
 */
static bool
env_set(lisp_value_t env, lisp_value_t sym, lisp_value_t value)
{
    for (lisp_value_t e = env; lisp_is_cons(e); e = lisp_cdr(e)) {
        for (lisp_value_t b = lisp_car(e); lisp_is_cons(b); b = lisp_cdr(b)) {
            lisp_value_t pair = lisp_car(b);
            if (lisp_car(pair) == sym) {
                LISP_UNTAG(lisp_cons_t, pair)->cdr = value;
                return true;
            }
        }
    }
    return false;
}

/* ========================================================================== */
/* OBJECT TYPE HELPERS */
/* ========================================================================== */

static bool
obj_is(lisp_value_t v, lisp_obj_type_t type)
{
    return lisp_is_object(v) && LISP_UNTAG(lisp_obj_header_t, v)->type == type;
}

static bool
lisp_is_closure(lisp_value_t v)
{
    return obj_is(v, LISP_OBJ_CLOSURE);
}

static bool
lisp_is_builtin(lisp_value_t v)
{
    return obj_is(v, LISP_OBJ_BUILTIN);
}

/** A value is self-evaluating unless it is a symbol (looked up) or a list. */
static bool
lisp_self_evaluating(lisp_value_t v)
{
    lisp_tag_t tag = LISP_TAGOF(v);
    return tag == LISP_TAG_FIXNUM || tag == LISP_TAG_IMMEDIATE ||
           tag == LISP_TAG_OBJECT;
}

/* ========================================================================== */
/* FAULTS */
/* ========================================================================== */

/** Records a Lisp error on the task and returns the task-failure status. */
static velo_task_status_t
fault(velo_lisp_task_t *task, int32_t code, const char *msg)
{
    VELO_RAISE_EXCEPTION(&task->header, code, msg);
    task->faulted = true;
    return VELO_TASK_STATUS_FAILURE;
}

/** Builtin-side fault: records the error and returns a placeholder value. */
static lisp_value_t
bi_fault(velo_lisp_task_t *task, int32_t code, const char *msg)
{
    VELO_RAISE_EXCEPTION(&task->header, code, msg);
    task->faulted = true;
    return LISP_NIL;
}

/* ========================================================================== */
/* BUILTINS */
/* ========================================================================== */

static lisp_value_t
bi_cons(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 2) {
        return bi_fault(task, VELO_ERROR_LISP_BAD_ARITY, "cons: needs 2 args");
    }
    return lisp_cons(task->heap, args[0], args[1]);
}

static lisp_value_t
bi_car(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 1 || !lisp_is_cons(args[0])) {
        return bi_fault(task, VELO_ERROR_LISP_TYPE, "car: needs a cons");
    }
    return lisp_car(args[0]);
}

static lisp_value_t
bi_cdr(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 1 || !lisp_is_cons(args[0])) {
        return bi_fault(task, VELO_ERROR_LISP_TYPE, "cdr: needs a cons");
    }
    return lisp_cdr(args[0]);
}

static lisp_value_t
bi_list(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    lisp_value_t out = LISP_NIL;
    for (size_t i = argc; i-- > 0;) {
        out = lisp_cons(task->heap, args[i], out);
    }
    return out;
}

static lisp_value_t
bi_add(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    intptr_t sum = 0;
    for (size_t i = 0; i < argc; i++) {
        if (!lisp_is_fixnum(args[i])) {
            return bi_fault(task, VELO_ERROR_LISP_TYPE, "+: needs numbers");
        }
        sum += lisp_fixnum_value(args[i]);
    }
    return lisp_fixnum(sum);
}

static lisp_value_t
bi_sub(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc == 0) {
        return bi_fault(task, VELO_ERROR_LISP_BAD_ARITY, "-: needs an arg");
    }
    for (size_t i = 0; i < argc; i++) {
        if (!lisp_is_fixnum(args[i])) {
            return bi_fault(task, VELO_ERROR_LISP_TYPE, "-: needs numbers");
        }
    }
    intptr_t acc = lisp_fixnum_value(args[0]);
    if (argc == 1) {
        return lisp_fixnum(-acc);
    }
    for (size_t i = 1; i < argc; i++) {
        acc -= lisp_fixnum_value(args[i]);
    }
    return lisp_fixnum(acc);
}

static lisp_value_t
bi_mul(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    intptr_t product = 1;
    for (size_t i = 0; i < argc; i++) {
        if (!lisp_is_fixnum(args[i])) {
            return bi_fault(task, VELO_ERROR_LISP_TYPE, "*: needs numbers");
        }
        product *= lisp_fixnum_value(args[i]);
    }
    return lisp_fixnum(product);
}

static lisp_value_t
bi_lt(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 2 || !lisp_is_fixnum(args[0]) || !lisp_is_fixnum(args[1])) {
        return bi_fault(task, VELO_ERROR_LISP_TYPE, "<: needs 2 numbers");
    }
    return lisp_fixnum_value(args[0]) < lisp_fixnum_value(args[1]) ? LISP_T
                                                                   : LISP_NIL;
}

static lisp_value_t
bi_num_eq(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 2 || !lisp_is_fixnum(args[0]) || !lisp_is_fixnum(args[1])) {
        return bi_fault(task, VELO_ERROR_LISP_TYPE, "=: needs 2 numbers");
    }
    return lisp_fixnum_value(args[0]) == lisp_fixnum_value(args[1]) ? LISP_T
                                                                    : LISP_NIL;
}

static lisp_value_t
bi_eq(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 2) {
        return bi_fault(task, VELO_ERROR_LISP_BAD_ARITY, "eq: needs 2 args");
    }
    return args[0] == args[1] ? LISP_T : LISP_NIL;
}

static lisp_value_t
bi_null(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 1) {
        return bi_fault(task, VELO_ERROR_LISP_BAD_ARITY, "null: needs 1 arg");
    }
    return lisp_is_nil(args[0]) ? LISP_T : LISP_NIL;
}

static lisp_value_t
bi_not(velo_lisp_task_t *task, lisp_value_t *args, size_t argc)
{
    if (argc != 1) {
        return bi_fault(task, VELO_ERROR_LISP_BAD_ARITY, "not: needs 1 arg");
    }
    return lisp_truthy(args[0]) ? LISP_NIL : LISP_T;
}

static void
register_builtin(velo_lisp_task_t *task, const char *name, lisp_builtin_fn fn)
{
    lisp_value_t sym = lisp_intern(task->heap, name, strlen(name));
    /* fn and name are not lisp values, so the builtin has no GC references. */
    lisp_value_t obj = lisp_alloc_object(task->heap, sizeof(lisp_builtin_t),
                                         LISP_OBJ_BUILTIN, 0);
    if (lisp_is_nil(obj)) {
        return; /* OOM latched on the heap; surfaced at first allocation use. */
    }
    lisp_builtin_t *b = LISP_UNTAG(lisp_builtin_t, obj);
    b->fn = fn;
    b->name = name;
    env_define(task, task->global_env, sym, obj);
}

/* ========================================================================== */
/* CLOSURES */
/* ========================================================================== */

static lisp_value_t
make_closure(velo_lisp_task_t *task, lisp_value_t params, lisp_value_t body,
             lisp_value_t env)
{
    /* params, body and env are the closure's 3 leading lisp_value_t fields, so
     * the GC traces them via n_refs = 3 (keep them first in lisp_closure_t). */
    lisp_value_t obj = lisp_alloc_object(task->heap, sizeof(lisp_closure_t),
                                         LISP_OBJ_CLOSURE, 3);
    if (lisp_is_nil(obj)) {
        return LISP_NIL;
    }
    lisp_closure_t *c = LISP_UNTAG(lisp_closure_t, obj);
    c->params = params;
    c->body = body;
    c->env = env;
    return obj;
}

/* ========================================================================== */
/* SPECIAL FORMS (multi-clause)                                               */
/* ========================================================================== */

/**
 * Begins reducing a @c cond form. @p clauses is the list of @c (test body...)
 * clauses. Evaluates the first clause's test, deferring the truthiness decision
 * to @ref LISP_K_COND; an @c else clause runs its body unconditionally. With no
 * clauses (or none matching, handled in lisp_step) the form yields nil.
 */
static velo_task_status_t
step_cond(velo_lisp_task_t *task, lisp_value_t clauses, lisp_value_t env)
{
    if (!lisp_is_cons(clauses)) {
        VAL_PUSH(LISP_NIL);
        return VELO_TASK_STATUS_READY;
    }
    lisp_value_t clause = lisp_car(clauses);
    lisp_value_t test = lisp_car(clause);
    lisp_value_t body = lisp_cdr(clause);
    lisp_value_t rest = lisp_cdr(clauses);

    if (test == task->sym_else) {
        lisp_frame_t seq = {.kind = LISP_K_SEQ, .a = body, .env = env};
        CTRL_PUSH(seq);
        return VELO_TASK_STATUS_READY;
    }
    /* a = this clause's body, b = remaining clauses to retry if the test fails.
     */
    lisp_frame_t k = {.kind = LISP_K_COND, .a = body, .b = rest, .env = env};
    CTRL_PUSH(k);
    lisp_frame_t e = {.kind = LISP_K_EVAL, .a = test, .env = env};
    CTRL_PUSH(e);
    return VELO_TASK_STATUS_READY;
}

/**
 * Reduces a @c let form by desugaring it to an immediately-applied lambda:
 * @c (let ((v e)...) body...) becomes @c ((lambda (v...) body...) e...). This
 * reuses the closure/apply path, giving parallel binding (all init expressions
 * evaluate in the outer @p env) and a fresh child environment for free.
 */
static velo_task_status_t
step_let(velo_lisp_task_t *task, lisp_value_t rest, lisp_value_t env)
{
    lisp_value_t bindings = lisp_car(rest);
    lisp_value_t body = lisp_cdr(rest);

    /* Split the bindings into a parameter-symbol list and an init-expr list,
     * preserving order. Both are built head-first then carried as cons chains.
     */
    lisp_value_t vars = LISP_NIL;
    lisp_value_t inits = LISP_NIL;
    for (lisp_value_t b = bindings; lisp_is_cons(b); b = lisp_cdr(b)) {
        lisp_value_t pair = lisp_car(b);
        vars = lisp_cons(task->heap, lisp_car(pair), vars);
        inits = lisp_cons(task->heap, lisp_car(lisp_cdr(pair)), inits);
    }
    /* Reverse both so they read in source order. */
    lisp_value_t ordered_vars = LISP_NIL;
    for (lisp_value_t v = vars; lisp_is_cons(v); v = lisp_cdr(v)) {
        ordered_vars = lisp_cons(task->heap, lisp_car(v), ordered_vars);
    }
    lisp_value_t ordered_inits = LISP_NIL;
    for (lisp_value_t i = inits; lisp_is_cons(i); i = lisp_cdr(i)) {
        ordered_inits = lisp_cons(task->heap, lisp_car(i), ordered_inits);
    }

    /* Build ((lambda (vars) . body) . inits) and evaluate it. */
    lisp_value_t lambda_form =
        lisp_cons(task->heap, task->sym_lambda,
                  lisp_cons(task->heap, ordered_vars, body));
    lisp_value_t call = lisp_cons(task->heap, lambda_form, ordered_inits);
    if (task->heap->oom) {
        return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    lisp_frame_t e = {.kind = LISP_K_EVAL, .a = call, .env = env};
    CTRL_PUSH(e);
    return VELO_TASK_STATUS_READY;
}

/* ========================================================================== */
/* REDUCTION STEP */
/* ========================================================================== */

/** Pops a value off the val stack into @p dst (caller guarantees non-empty). */
#define VAL_POP_INTO(dst)                                                      \
    do {                                                                       \
        VELO_MULTI_STACK_POP(task, val); /* guards underflow before read */    \
        (dst) = *task->val_top;                                                \
    } while (0)

/** Evaluates the head of a call form: special form dispatch, else application.
 */
static velo_task_status_t
step_combination(velo_lisp_task_t *task, lisp_value_t form, lisp_value_t env)
{
    lisp_value_t op = lisp_car(form);
    lisp_value_t rest = lisp_cdr(form);

    if (op == task->sym_quote) {
        VAL_PUSH(lisp_car(rest));
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_if) {
        lisp_value_t test = lisp_car(rest);
        lisp_value_t then = lisp_car(lisp_cdr(rest));
        lisp_value_t tail = lisp_cdr(lisp_cdr(rest));
        lisp_value_t els = lisp_is_cons(tail) ? lisp_car(tail) : LISP_NIL;
        lisp_frame_t k = {.kind = LISP_K_IF, .a = then, .b = els, .env = env};
        CTRL_PUSH(k);
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = test, .env = env};
        CTRL_PUSH(e);
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_define) {
        lisp_value_t sym = lisp_car(rest);
        lisp_value_t expr = lisp_car(lisp_cdr(rest));
        lisp_frame_t k = {.kind = LISP_K_DEFINE, .a = sym, .env = env};
        CTRL_PUSH(k);
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = expr, .env = env};
        CTRL_PUSH(e);
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_lambda) {
        lisp_value_t clo =
            make_closure(task, lisp_car(rest), lisp_cdr(rest), env);
        if (task->heap->oom) {
            return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        VAL_PUSH(clo);
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_begin) {
        lisp_frame_t k = {.kind = LISP_K_SEQ, .a = rest, .env = env};
        CTRL_PUSH(k);
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_set) {
        lisp_value_t sym = lisp_car(rest);
        lisp_value_t expr = lisp_car(lisp_cdr(rest));
        lisp_frame_t k = {.kind = LISP_K_SET, .a = sym, .env = env};
        CTRL_PUSH(k);
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = expr, .env = env};
        CTRL_PUSH(e);
        return VELO_TASK_STATUS_READY;
    }
    if (op == task->sym_cond) {
        return step_cond(task, rest, env);
    }
    if (op == task->sym_let) {
        return step_let(task, rest, env);
    }

    /* Application: gather operator + arguments, schedule their evaluation in
     * order, then an APPLY frame to consume them. */
    lisp_value_t items[VELO_LISP_MAX_CALL];
    uint32_t count = 0;
    items[count++] = op;
    for (lisp_value_t a = rest; lisp_is_cons(a); a = lisp_cdr(a)) {
        if (count >= VELO_LISP_MAX_CALL) {
            return fault(task, VELO_ERROR_LISP_BAD_ARITY, "too many arguments");
        }
        items[count++] = lisp_car(a);
    }

    lisp_frame_t apply = {.kind = LISP_K_APPLY, .argc = count, .env = env};
    CTRL_PUSH(apply);
    /* Push in reverse so the operator lands on top and evaluates first. */
    for (uint32_t i = count; i-- > 0;) {
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = items[i], .env = env};
        CTRL_PUSH(e);
    }
    return VELO_TASK_STATUS_READY;
}

/** Applies a function to @p argc already-evaluated arguments in @p args. */
static velo_task_status_t
step_apply(velo_lisp_task_t *task, lisp_value_t fn, lisp_value_t *args,
           uint32_t argc)
{
    if (lisp_is_builtin(fn)) {
        lisp_builtin_t *b = LISP_UNTAG(lisp_builtin_t, fn);
        lisp_value_t result = b->fn(task, args, argc);
        if (task->faulted) {
            return VELO_TASK_STATUS_FAILURE;
        }
        if (task->heap->oom) {
            return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        VAL_PUSH(result);
        return VELO_TASK_STATUS_READY;
    }

    if (lisp_is_closure(fn)) {
        lisp_closure_t *c = LISP_UNTAG(lisp_closure_t, fn);
        lisp_value_t callenv = env_make(task, c->env);
        uint32_t i = 0;
        lisp_value_t p = c->params;
        for (; lisp_is_cons(p); p = lisp_cdr(p), i++) {
            if (i >= argc) {
                return fault(task, VELO_ERROR_LISP_BAD_ARITY,
                             "too few arguments");
            }
            env_define(task, callenv, lisp_car(p), args[i]);
        }
        /* A non-nil parameter tail is a rest parameter: bind it to the leftover
         * arguments as a fresh list. This covers both a dotted list
         * (a b . rest) and a bare-symbol param list (lambda args ...), where
         * the loop above runs zero times and p is the whole symbol. A nil tail
         * is an ordinary fixed-arity lambda, which must match argc exactly. */
        if (lisp_is_symbol(p)) {
            lisp_value_t rest = LISP_NIL;
            for (uint32_t j = argc; j-- > i;) {
                rest = lisp_cons(task->heap, args[j], rest);
            }
            env_define(task, callenv, p, rest);
        } else if (i != argc) {
            return fault(task, VELO_ERROR_LISP_BAD_ARITY, "too many arguments");
        }
        if (task->heap->oom) {
            return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        lisp_frame_t seq = {.kind = LISP_K_SEQ, .a = c->body, .env = callenv};
        CTRL_PUSH(seq);
        return VELO_TASK_STATUS_READY;
    }

    return fault(task, VELO_ERROR_LISP_NOT_CALLABLE, "not a function");
}

/** Reduces exactly one control frame. Returns READY to continue, else FAILURE.
 */
static velo_task_status_t
lisp_step(velo_lisp_task_t *task)
{
    lisp_frame_t frame = *(task->ctrl_top - 1);
    VELO_MULTI_STACK_POP(task, ctrl);

    switch ((lisp_frame_kind_t)frame.kind) {
    case LISP_K_EVAL: {
        lisp_value_t v = frame.a;
        if (lisp_self_evaluating(v)) {
            VAL_PUSH(v);
            return VELO_TASK_STATUS_READY;
        }
        if (lisp_is_symbol(v)) {
            lisp_value_t bound;
            if (!env_lookup(frame.env, v, &bound)) {
                return fault(task, VELO_ERROR_LISP_UNBOUND, "unbound symbol");
            }
            VAL_PUSH(bound);
            return VELO_TASK_STATUS_READY;
        }
        return step_combination(task, v, frame.env);
    }

    case LISP_K_IF: {
        lisp_value_t test;
        VAL_POP_INTO(test);
        lisp_value_t branch = lisp_truthy(test) ? frame.a : frame.b;
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = branch, .env = frame.env};
        CTRL_PUSH(e);
        return VELO_TASK_STATUS_READY;
    }

    case LISP_K_DEFINE: {
        lisp_value_t value;
        VAL_POP_INTO(value);
        env_define(task, frame.env, frame.a, value);
        if (task->heap->oom) {
            return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        VAL_PUSH(frame.a); /* define evaluates to the defined symbol. */
        return VELO_TASK_STATUS_READY;
    }

    case LISP_K_SET: {
        lisp_value_t value;
        VAL_POP_INTO(value);
        if (!env_set(frame.env, frame.a, value)) {
            return fault(task, VELO_ERROR_LISP_UNBOUND, "set!: unbound symbol");
        }
        VAL_PUSH(value); /* set! evaluates to the assigned value. */
        return VELO_TASK_STATUS_READY;
    }

    case LISP_K_COND: {
        lisp_value_t test;
        VAL_POP_INTO(test);
        if (lisp_truthy(test)) {
            if (!lisp_is_cons(frame.a)) {
                VAL_PUSH(test); /* (cond (test)) yields the test value. */
                return VELO_TASK_STATUS_READY;
            }
            lisp_frame_t seq = {
                .kind = LISP_K_SEQ, .a = frame.a, .env = frame.env};
            CTRL_PUSH(seq);
            return VELO_TASK_STATUS_READY;
        }
        /* Test failed: re-enter cond on the remaining clauses. */
        return step_cond(task, frame.b, frame.env);
    }

    case LISP_K_SEQ: {
        lisp_value_t exprs = frame.a;
        if (!lisp_is_cons(exprs)) {
            VAL_PUSH(LISP_NIL); /* empty body. */
            return VELO_TASK_STATUS_READY;
        }
        lisp_value_t first = lisp_car(exprs);
        lisp_value_t rest = lisp_cdr(exprs);
        if (!lisp_is_cons(rest)) {
            lisp_frame_t e = {
                .kind = LISP_K_EVAL, .a = first, .env = frame.env};
            CTRL_PUSH(e); /* tail expression: its result is the value. */
            return VELO_TASK_STATUS_READY;
        }
        lisp_frame_t seq = {.kind = LISP_K_SEQ, .a = rest, .env = frame.env};
        CTRL_PUSH(seq);
        lisp_frame_t drop = {.kind = LISP_K_DROP};
        CTRL_PUSH(drop);
        lisp_frame_t e = {.kind = LISP_K_EVAL, .a = first, .env = frame.env};
        CTRL_PUSH(e);
        return VELO_TASK_STATUS_READY;
    }

    case LISP_K_DROP: {
        lisp_value_t discard;
        VAL_POP_INTO(discard);
        (void)discard;
        return VELO_TASK_STATUS_READY;
    }

    case LISP_K_APPLY: {
        /* argc always counts the operator plus its arguments (>= 1). */
        assert(frame.argc >= 1);
        lisp_value_t slots[VELO_LISP_MAX_CALL];
        for (uint32_t i = frame.argc; i-- > 0;) {
            VAL_POP_INTO(slots[i]);
        }
        return step_apply(task, slots[0], &slots[1], frame.argc - 1);
    }
    }

    return fault(task, VELO_ERROR_GENERIC, "bad control frame");
}

/* ========================================================================== */
/* TASK ENTRY POINTS */
/* ========================================================================== */

velo_task_status_t
velo_lisp_eval_run(velo_task_header_t *self)
{
    velo_lisp_task_t *task = VELO_CONTAINER_OF(self, velo_lisp_task_t, header);

    VELO_TASK_INFO(0, 1, 0, "lisp-eval", "Cooperative Lisp evaluator");
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    /* A heap that ran dry during init/set_expr (interning symbols, building the
     * global env, registering builtins) leaves the task half-built; fail
     * cleanly rather than mis-evaluating against missing bindings. */
    if (task->heap->oom) {
        return fault(task, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    task->budget = task->step_budget;
    while (!VELO_MULTI_STACK_IS_EMPTY(task, ctrl)) {
        if (task->budget == 0) {
            VELO_TASK_YIELD(self);
        }
        task->budget--;
        if (lisp_step(task) == VELO_TASK_STATUS_FAILURE) {
            return VELO_TASK_STATUS_FAILURE;
        }
    }
    task->result = VELO_MULTI_STACK_PEEK_VAL(task, val, LISP_NIL);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
velo_lisp_task_init(velo_lisp_task_t *task, lisp_heap_t *heap,
                    lisp_frame_t *ctrl_buf, size_t ctrl_cap,
                    lisp_value_t *val_buf, size_t val_cap)
{
    velo_task_header_init(&task->header, VELO_TASK_TYPE_LISP,
                          velo_lisp_eval_run);

    task->heap = heap;
    task->result = LISP_NIL;
    task->step_budget = VELO_LISP_STEP_BUDGET;
    task->budget = 0;
    task->faulted = false;

    task->ctrl_base = ctrl_buf;
    task->ctrl_top = ctrl_buf;
    task->ctrl_max = ctrl_buf + ctrl_cap;
    task->val_base = val_buf;
    task->val_top = val_buf;
    task->val_max = val_buf + val_cap;

    task->sym_quote = lisp_intern(heap, "quote", 5);
    task->sym_if = lisp_intern(heap, "if", 2);
    task->sym_define = lisp_intern(heap, "define", 6);
    task->sym_set = lisp_intern(heap, "set!", 4);
    task->sym_cond = lisp_intern(heap, "cond", 4);
    task->sym_else = lisp_intern(heap, "else", 4);
    task->sym_let = lisp_intern(heap, "let", 3);
    task->sym_lambda = lisp_intern(heap, "lambda", 6);
    task->sym_begin = lisp_intern(heap, "begin", 5);

    task->global_env = env_make(task, LISP_NIL);

    register_builtin(task, "cons", bi_cons);
    register_builtin(task, "car", bi_car);
    register_builtin(task, "cdr", bi_cdr);
    register_builtin(task, "list", bi_list);
    register_builtin(task, "+", bi_add);
    register_builtin(task, "-", bi_sub);
    register_builtin(task, "*", bi_mul);
    register_builtin(task, "<", bi_lt);
    register_builtin(task, "=", bi_num_eq);
    register_builtin(task, "eq", bi_eq);
    register_builtin(task, "null", bi_null);
    register_builtin(task, "not", bi_not);

    task->header.sched_state = VELO_TASK_STATUS_READY;
}

void
velo_lisp_task_set_expr(velo_lisp_task_t *task, lisp_value_t expr)
{
    task->ctrl_top = task->ctrl_base;
    task->val_top = task->val_base;
    task->faulted = false;
    task->result = LISP_NIL;
    task->header.sched_state = VELO_TASK_STATUS_READY;

    /* The control buffer always has room for the initial frame. */
    lisp_frame_t e = {.kind = LISP_K_EVAL, .a = expr, .env = task->global_env};
    *task->ctrl_top++ = e;
}

lisp_value_t
velo_lisp_task_result(const velo_lisp_task_t *task)
{
    return task->result;
}
