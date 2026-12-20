/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lisp_eval.c
 * @brief Unit tests for the cooperative Lisp evaluator (the stack machine).
 *
 * The task is driven directly (no engine): its run_fn is called in a loop until
 * it stops yielding, which exercises the budget/yield resume path the scheduler
 * would otherwise drive.
 */

#include <stdint.h>
#include <string.h>

#include "velo/formats/lisp_eval.h"
#include "velo/task.h"
#include "velo/types.h"

#include "unity.h"

#define CTRL_CAP 512
#define VAL_CAP 512

static lisp_heap_t g_heap;
static velo_lisp_task_t g_task;
static lisp_frame_t g_ctrl[CTRL_CAP];
static lisp_value_t g_val[VAL_CAP];

void
setUp(void)
{
    lisp_heap_init(&g_heap);
    velo_lisp_task_init(&g_task, &g_heap, g_ctrl, CTRL_CAP, g_val, VAL_CAP);
}

void
tearDown(void)
{
    lisp_heap_destroy(&g_heap);
}

/* Drives the task to completion, returning the terminal status and counting
 * how many times it yielded along the way. */
static velo_task_status_t
drive_counting(int *yields_out)
{
    int yields = 0;
    velo_task_status_t st;
    for (;;) {
        st = g_task.header.run_fn(&g_task.header);
        if (st != VELO_TASK_STATUS_YIELD) {
            break;
        }
        yields++;
        if (yields > 1000000) {
            TEST_FAIL_MESSAGE("evaluator did not terminate");
        }
    }
    if (yields_out != NULL) {
        *yields_out = yields;
    }
    return st;
}

/* Reads and evaluates one form, asserting success; returns the result. */
static lisp_value_t
eval(const char *src)
{
    lisp_value_t form;
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, src, NULL, &form));
    velo_lisp_task_set_expr(&g_task, form);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive_counting(NULL));
    return velo_lisp_task_result(&g_task);
}

/* Evaluates @p src and asserts the printed result equals @p expected. */
static void
assert_eval(const char *src, const char *expected)
{
    char buf[256];
    lisp_format(buf, sizeof(buf), eval(src));
    TEST_ASSERT_EQUAL_STRING(expected, buf);
}

/* Evaluates a whole program (sequence of forms), returning the last result. */
static lisp_value_t
eval_program(const char *src)
{
    const char *p = src;
    lisp_value_t form;
    lisp_value_t result = LISP_NIL;
    for (;;) {
        lisp_status_t rs = lisp_read(&g_heap, p, &p, &form);
        if (rs == LISP_END) {
            break;
        }
        TEST_ASSERT_EQUAL_INT(LISP_OK, rs);
        velo_lisp_task_set_expr(&g_task, form);
        TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive_counting(NULL));
        result = velo_lisp_task_result(&g_task);
    }
    return result;
}

/* ========================================================================== */
/* Atoms and self-evaluation                                                  */
/* ========================================================================== */

void
test_eval_self_evaluating(void)
{
    assert_eval("42", "42");
    assert_eval("-7", "-7");
    assert_eval("nil", "nil");
    assert_eval("t", "t");
    assert_eval("\"hi\"", "\"hi\"");
}

void
test_eval_quote(void)
{
    assert_eval("'foo", "foo");
    assert_eval("'(1 2 3)", "(1 2 3)");
}

/* ========================================================================== */
/* Builtins                                                                   */
/* ========================================================================== */

void
test_eval_arithmetic(void)
{
    assert_eval("(+ 1 2 3)", "6");
    assert_eval("(- 10 3 2)", "5");
    assert_eval("(- 5)", "-5");
    assert_eval("(* 2 3 4)", "24");
    assert_eval("(+ (* 2 3) (- 10 4))", "12");
}

void
test_eval_list_ops(void)
{
    assert_eval("(cons 1 2)", "(1 . 2)");
    assert_eval("(car '(1 2 3))", "1");
    assert_eval("(cdr '(1 2 3))", "(2 3)");
    assert_eval("(list 1 2 3)", "(1 2 3)");
}

void
test_eval_predicates(void)
{
    assert_eval("(< 1 2)", "t");
    assert_eval("(< 2 1)", "nil");
    assert_eval("(= 3 3)", "t");
    assert_eval("(eq 'a 'a)", "t");
    assert_eval("(eq 'a 'b)", "nil");
    assert_eval("(null nil)", "t");
    assert_eval("(null '(1))", "nil");
    assert_eval("(not nil)", "t");
}

/* ========================================================================== */
/* Special forms                                                              */
/* ========================================================================== */

void
test_eval_if(void)
{
    assert_eval("(if t 1 2)", "1");
    assert_eval("(if nil 1 2)", "2");
    assert_eval("(if (< 1 2) 'yes 'no)", "yes");
    assert_eval("(if nil 1)", "nil"); /* missing else => nil */
}

void
test_eval_begin_sequences(void)
{
    assert_eval("(begin 1 2 3)", "3");
    assert_eval("(begin)", "nil");
}

void
test_eval_define_and_lookup(void)
{
    lisp_value_t r = eval_program("(define x 10) (define y 32) (+ x y)");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("42", buf);
}

void
test_eval_lambda_application(void)
{
    assert_eval("((lambda (x) (* x x)) 9)", "81");
    assert_eval("((lambda (x y) (+ x y)) 3 4)", "7");
}

void
test_eval_closure_captures_environment(void)
{
    lisp_value_t r =
        eval_program("(define add (lambda (a) (lambda (b) (+ a b))))"
                     "((add 10) 5)");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("15", buf);
}

void
test_eval_recursion_factorial(void)
{
    lisp_value_t r = eval_program(
        "(define fact (lambda (n) (if (< n 2) 1 (* n (fact (- n 1))))))"
        "(fact 10)");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("3628800", buf);
}

/* ========================================================================== */
/* Cooperative yielding                                                       */
/* ========================================================================== */

void
test_long_computation_yields_then_completes(void)
{
    /* A tail-recursive countdown takes many reductions; with a tiny budget the
     * task must yield repeatedly yet still return the right answer. */
    lisp_value_t form;
    const char *prog = "(begin"
                       "  (define loop (lambda (n acc)"
                       "    (if (< n 1) acc (loop (- n 1) (+ acc 1)))))"
                       "  (loop 300 0))";
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, prog, NULL, &form));

    g_task.step_budget = 16; /* force frequent yields */
    velo_lisp_task_set_expr(&g_task, form);

    int yields = 0;
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, drive_counting(&yields));
    TEST_ASSERT_GREATER_THAN_INT(5, yields); /* genuinely cooperative */

    char buf[64];
    lisp_format(buf, sizeof(buf), velo_lisp_task_result(&g_task));
    TEST_ASSERT_EQUAL_STRING("300", buf);
}

void
test_result_is_independent_of_budget(void)
{
    /* The same computation must give the same answer regardless of slice size.
     */
    const char *prog =
        "(begin (define sum (lambda (n acc)"
        "  (if (< n 1) acc (sum (- n 1) (+ acc n))))) (sum 50 0))";

    g_task.step_budget = 1;
    lisp_value_t a = eval_program(prog);

    lisp_heap_destroy(&g_heap);
    lisp_heap_init(&g_heap);
    velo_lisp_task_init(&g_task, &g_heap, g_ctrl, CTRL_CAP, g_val, VAL_CAP);
    g_task.step_budget = 10000;
    lisp_value_t b = eval_program(prog);

    TEST_ASSERT_EQUAL_INT64(lisp_fixnum_value(a), lisp_fixnum_value(b));
    TEST_ASSERT_EQUAL_INT64(1275, lisp_fixnum_value(a)); /* 50*51/2 */
}

void
test_deep_recursion_overflows_cleanly(void)
{
    /* The headline guarantee: unbounded (non-tail) recursion is bounded by the
     * control stack, failing with VELO_ERROR_STACK_OVERFLOW rather than
     * smashing the C stack. Use a small task-local stack so it trips quickly.
     */
    lisp_heap_t heap;
    velo_lisp_task_t task;
    lisp_frame_t ctrl[64];
    lisp_value_t val[64];
    lisp_heap_init(&heap);
    velo_lisp_task_init(&task, &heap, ctrl, 64, val, 64);

    lisp_value_t form;
    const char *prog =
        "(begin (define f (lambda (n) (if (< n 1) 0 (+ 1 (f (- n 1))))))"
        "       (f 1000))";
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&heap, prog, NULL, &form));
    velo_lisp_task_set_expr(&task, form);

    velo_task_status_t st = velo_task_drive(&task.header, 0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, st);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_STACK_OVERFLOW,
                          velo_task_exception(&task.header)->error_code);
    lisp_heap_destroy(&heap);
}

void
test_tail_recursion_is_flat(void)
{
    /* The companion guarantee to the overflow test: a *tail*-recursive loop
     * runs in constant control-stack space, so a deep iteration count that
     * dwarfs the stack still completes. The CESK machine gets this for free —
     * K_IF pushes only the chosen branch and is itself popped, so the caller's
     * continuation is fully consumed before the tail call's frames are pushed;
     * ctrl returns to depth 1 (and val to empty) every iteration. No separate
     * tail-call-elision pass is needed. (Heap still grows per iteration:
     * collection runs only in the REPL/session driver at eval boundaries, never
     * inside the eval task, so this directly-driven loop is never collected.)
     */
    lisp_heap_t heap;
    velo_lisp_task_t task;
    lisp_frame_t ctrl[64]; /* tiny: would overflow if frames accumulated */
    lisp_value_t val[64];
    lisp_heap_init(&heap);
    velo_lisp_task_init(&task, &heap, ctrl, 64, val, 64);

    lisp_value_t form;
    const char *prog =
        "(begin (define loop (lambda (n) (if (< n 1) 'done (loop (- n 1)))))"
        "       (loop 100000))"; /* 100000 >> 64-frame stack */
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&heap, prog, NULL, &form));
    velo_lisp_task_set_expr(&task, form);

    velo_task_status_t st = velo_task_drive(&task.header, 0);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    char buf[64];
    lisp_format(buf, sizeof(buf), velo_lisp_task_result(&task));
    TEST_ASSERT_EQUAL_STRING("done", buf);
    lisp_heap_destroy(&heap);
}

/* ========================================================================== */
/* Errors                                                                     */
/* ========================================================================== */

static velo_task_status_t
eval_status(const char *src)
{
    lisp_value_t form;
    TEST_ASSERT_EQUAL_INT(LISP_OK, lisp_read(&g_heap, src, NULL, &form));
    velo_lisp_task_set_expr(&g_task, form);
    return drive_counting(NULL);
}

void
test_eval_errors_fail_the_task(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          eval_status("undefined-var"));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, eval_status("(1 2 3)"));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, eval_status("(car 5)"));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          eval_status("((lambda (x) x) 1 2)"));
}

void
test_unbound_error_records_code(void)
{
    (void)eval_status("nope");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LISP_UNBOUND,
                          velo_task_exception(&g_task.header)->error_code);
}

/* ========================================================================== */
/* Special forms: set!, cond, let                                             */
/* ========================================================================== */

void
test_eval_set_mutates_binding(void)
{
    /* set! returns the assigned value and mutates the existing binding. */
    assert_eval("(begin (define x 1) (set! x 42) x)", "42");
    /* A closure captures the binding cell, so set! is visible through it. */
    lisp_value_t r = eval_program(
        "(define counter (lambda ()"
        "  (begin (define n 0) (lambda () (begin (set! n (+ n 1)) n)))))"
        "(define c (counter))"
        "(c) (c) (c)");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("3", buf);
}

void
test_eval_set_unbound_fails(void)
{
    velo_task_status_t st = eval_status("(set! never-defined 1)");
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, st);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LISP_UNBOUND,
                          velo_task_exception(&g_task.header)->error_code);
}

void
test_eval_cond(void)
{
    assert_eval("(cond (t 1) (t 2))", "1");       /* first match wins */
    assert_eval("(cond (nil 1) (t 2))", "2");     /* skip failed clause */
    assert_eval("(cond (nil 1) (nil 2))", "nil"); /* no clause matches */
    assert_eval("(cond (nil 1) (else 3))", "3");  /* else fallback */
    assert_eval("(cond ((< 2 1) 'a) ((< 1 2) 'b))", "b");
    assert_eval("(cond (7))", "7"); /* bodiless clause yields the test value */
    assert_eval("(cond)", "nil");   /* empty cond */
}

void
test_eval_let(void)
{
    assert_eval("(let ((x 2) (y 3)) (+ x y))", "5");
    assert_eval("(let () 7)", "7"); /* no bindings */
    /* Parallel binding: inits evaluate in the outer scope, not left-to-right.
     */
    lisp_value_t r = eval_program("(define x 10)"
                                  "(let ((x 1) (y x)) (+ x y))");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("11", buf); /* y sees outer x (10), not inner 1 */
}

void
test_eval_varargs_rest_param(void)
{
    /* (a b . rest): fixed params bind, the rest collects the leftovers. */
    assert_eval("((lambda (a b . rest) rest) 1 2 3 4)", "(3 4)");
    assert_eval("((lambda (a b . rest) rest) 1 2)", "nil"); /* empty rest */
    assert_eval("((lambda (a . rest) (cons a rest)) 1 2 3)", "(1 2 3)");
    /* Too few still faults: a fixed param has no argument. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          eval_status("((lambda (a b . rest) rest) 1)"));
}

void
test_eval_varargs_whole_list(void)
{
    /* A bare-symbol param list binds the whole argument list. */
    assert_eval("((lambda args args) 1 2 3)", "(1 2 3)");
    assert_eval("((lambda args args))", "nil"); /* no args */
    lisp_value_t r =
        eval_program("(define ls (lambda args args)) (ls 'a 'b 'c)");
    char buf[64];
    lisp_format(buf, sizeof(buf), r);
    TEST_ASSERT_EQUAL_STRING("(a b c)", buf);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_eval_self_evaluating);
    RUN_TEST(test_eval_quote);
    RUN_TEST(test_eval_arithmetic);
    RUN_TEST(test_eval_list_ops);
    RUN_TEST(test_eval_predicates);
    RUN_TEST(test_eval_if);
    RUN_TEST(test_eval_begin_sequences);
    RUN_TEST(test_eval_define_and_lookup);
    RUN_TEST(test_eval_lambda_application);
    RUN_TEST(test_eval_closure_captures_environment);
    RUN_TEST(test_eval_recursion_factorial);
    RUN_TEST(test_eval_set_mutates_binding);
    RUN_TEST(test_eval_set_unbound_fails);
    RUN_TEST(test_eval_cond);
    RUN_TEST(test_eval_let);
    RUN_TEST(test_eval_varargs_rest_param);
    RUN_TEST(test_eval_varargs_whole_list);
    RUN_TEST(test_long_computation_yields_then_completes);
    RUN_TEST(test_result_is_independent_of_budget);
    RUN_TEST(test_deep_recursion_overflows_cleanly);
    RUN_TEST(test_tail_recursion_is_flat);
    RUN_TEST(test_eval_errors_fail_the_task);
    RUN_TEST(test_unbound_error_records_code);
    return UNITY_END();
}
