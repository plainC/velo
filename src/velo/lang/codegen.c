/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's foundation: the call-shape and name-lookup helpers every
 * other codegen TU leans on (call_is, find_task_by_name, callee_task_decl,
 * method_of, ...), the user-name mangling (user_name_str,
 * member_cname_str, struct_index), the local-set collection
 * (collect_locals), and the source-comment and docstring emission.
 *
 * codegen.c is split by concern into this file,
 * codegen_classify.c (node / task classification: park kinds, channel ops,
 * async-ness, async call roots, awaits), codegen_types.c (generic
 * substitution, struct instantiation and mangling, native C types, binding
 * ctypes, closures), codegen_native.c, codegen_native_boundary.c and
 * codegen_native_graph.c (the per-declaration native gate; boundary-copy
 * admissibility; the struct-graph classification),
 * codegen_borrow.c (the read-only / borrow analysis of struct parameters,
 * struct_param_cross_mode; the alias analysis under them is
 * codegen_borrow_alias.c), codegen_decline.c (--why-not-native tracing,
 * the --decline-report JSON writer, velo_cg_decline and the whole-program
 * gate program_is_native), codegen_feature.c (the program-wide feature
 * latches), codegen_feature_spawn.c (the spawn graph), codegen_extern.c
 * (@extern wrapper emission), codegen_render.c (slot load / store, value
 * rendering, print)
 * and codegen_expr*.c (lower_native_expr). What one of them calls from
 * another is declared in the seam header of its area (the map is
 * codegen_internal.h's file comment). */

#include "velo/lang/codegen.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h"               /* velo_ast_import_c_path */
#include "velo/lang/codegen_feature_internal.h" /* call_is_print */
#include "velo/lang/codegen_gate_internal.h"    /* cg_comp_hoists */
#include "velo/lang/codegen_internal.h"         /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h"  /* velo_dtype_name (array helpers) */
#include "velo/lang/mangle.h" /* the joint every minted name is built on */
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/* The native program allocates by-pointer values (structs and/or lists), so the
 * arena is threaded through every native function. */
bool
native_uses_arena(const cg_t *cg)
{
    return cg->native_has_structs || cg->native_has_lists ||
           cg->native_has_strings || cg->native_has_sets ||
           cg->native_has_dicts || cg->native_has_dicts_ii ||
           cg->native_has_closures || cg->native_has_tuples ||
           cg->native_has_arrays;
}

/*
 * Bind the running task's error latch to the thread-local slot cgrt.h keeps
 * (emitted at every task run_fn entry), beside
 * velo_cgsite_reset() and for exactly its reason: the slot is per-THREAD, so a
 * task that inherited the previous task's binding would latch an arena OOM into
 * a `velo__status` that is not live.
 *
 * NULL is the INFALLIBLE task's binding, and it is not a no-op: the task still
 * allocates, and without the store it would inherit a live sibling's latch and
 * report a fault against a task that never faulted. What it costs the fault is
 * that velo_cgalloc has no channel to ride there and reports in place instead —
 * the "unbound" arm of its contract.
 *
 * Emitted only where cgrt.h is in scope: a fallible program includes it
 * directly, and an arena-using one gets it through cgobj.h. A task that is
 * neither cannot reach velo_cgalloc at all, so it needs no binding.
 *
 * Read by BOTH task emitters — the plain one here and the async one in
 * codegen_async.c — which is why it is a named function rather than two copies
 * of the condition (the drifted-duplicate class CLAUDE.md names).
 */
void
emit_err_bind(cg_t *cg, cx_node_t *fn)
{
    if (!cg->native_has_fallible && !native_uses_arena(cg)) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, cg->native_has_fallible
                            ? "velo_cgerr_bind(velo__err);\n"
                            : "velo_cgerr_bind(NULL);\n"));
}

/* Emit comment-body text, splitting a comment-closing star-slash so it stays
 * valid C. */
static void emit_comment_body(cg_t *cg, const char *text, uint32_t len);

/* True if @p node is a plain-name CALL the checker resolved to @p kind —
 * recorded on the CALL's aux (its callee is an IDENT). The checker already
 * resolved task-vs-struct-vs-builtin shadowing, so the tag is authoritative. */
bool
call_is(const velo_ast_node_t *node, velo_ast_call_kind_t kind)
{
    /* The callee guard is not decoration: every other predicate here checks it
     * (call_is_print does), and a CALL whose `a` is absent would be read blind.
     */
    return node != NULL && node->kind == VELO_AST_CALL && node->a != NULL &&
           node->a->kind == VELO_AST_IDENT && node->aux == (int32_t)kind;
}

/* True if @p n is an `Array[F32](n)` / `Array[F32, 8]()` construction.
 *
 * A PREDICATE OF ITS OWN, and call_is is exactly why: that helper requires an
 * IDENT callee — deliberately, since it reads the kind off a CALL whose callee
 * names something — and an Array construction's callee is the INDEX shell that
 * carries the storage format. `call_is(n, …_ARRAY_NEW)` therefore answers
 * FALSE for every Array construction there is, silently, which is the shape of
 * the dotted-call trap this file already carries a warning about.
 *
 * Read by the gate (native_expr_ok's CALL arm) and the emitter (the CALL
 * lowering), so the two cannot disagree about what a construction is. */
bool
call_is_array_new(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_INDEX &&
           n->aux == (int32_t)VELO_AST_CALL_BUILTIN_ARRAY_NEW;
}

/* Whether @p at's storage format widens to velo `float` (true) or `int`
 * (false) — dtype.h's velo_dtype_class rule, read at exactly this ONE site so
 * every reader of the class (array_accessor below, and binding_ctype's ARRAY
 * arm, which needs the bare bool rather than an accessor NAME) cannot
 * disagree. A NULL/degraded @p at answers false, the same safe integer
 * fallback array_accessor's own NULL case already used before this was
 * pulled out.
 *
 * PULLED OUT of array_accessor (review, ITER-ARRAY): binding_ctype's ARRAY
 * arm had re-derived this same `velo_dtype_class(...) ==
 * VELO_DTYPE_CLASS_FLOAT` test inline — a second copy on a second axis
 * (loop-var ctype vs. accessor name) that array_accessor's own doc comment
 * had already named as the defect class to avoid. Planting `false` there
 * unconditionally passed the WHOLE suite (no test distinguished a float loop
 * var typed CT_INT from the fractional/whole-number fixtures then in use) and
 * diverged natively on a fractional program — exactly the silent
 * native-vs-VM wrong answer this file's IWYU-style "one site" rule exists to
 * prevent. */
bool
array_is_float_class(const struct velo_lang_type *at)
{
    return at != NULL &&
           velo_dtype_class((velo_dtype_t)at->dtype) == VELO_DTYPE_CLASS_FLOAT;
}

/* THE accessor family an Array's element access uses natively: `_f64` for a
 * float-class storage format, `_i64` for an integer one.
 *
 * ONE site (array_is_float_class above) reads `velo_dtype_class`, exactly as
 * `velo_lang_array_get`/`_set` read it at one site in the VM and
 * `array_elem_type` reads it at one site in the checker. That is the whole of
 * the accessor-from-class rule: a float-class dtype cannot reach an integer
 * accessor because there is nowhere the two are named independently. Every
 * OTHER emitter site that needs the choice calls array_is_float_class (this
 * function, when it wants the ACCESSOR NAME rather than the bare bool) —
 * binding_ctype's ARRAY arm is the one other reader today — a second inline
 * copy on a second axis is the defect class this file carries warnings
 * about.
 *
 * A reserved id has no class; it cannot reach here (array_from_bracket refuses
 * it at the annotation), and the integer family is the safe answer if it ever
 * did — its accessors are total. */
const char *
array_accessor(const struct velo_lang_type *at, bool store)
{
    bool flt = array_is_float_class(at);
    if (store) {
        return flt ? "velo_cgarray_set_f64" : "velo_cgarray_set_i64";
    }
    return flt ? "velo_cgarray_get_f64" : "velo_cgarray_get_i64";
}

/* The `velo_dtype_t` enumerator naming @p at's storage format, spelled from
 * dtype.h's ONE table so the emitted C can never name a format the annotation
 * would not accept. "F64" for a NULL/degraded type — total, and unreachable
 * (the gate requires a recorded ARRAY type). */
const char *
array_dtype_name(const struct velo_lang_type *at)
{
    const char *n =
        at != NULL ? velo_dtype_name((velo_dtype_t)at->dtype) : NULL;
    return n != NULL ? n : "F64";
}

/* The `velo_tensor_unary_op_t` (tensorkern.h) enumerator @p call_kind selects
 * — one of the elementwise transcendental kernels — as
 * the C source spelling the emitted call to `velo_cgtensor_unaryfn` names.
 * @p call_kind must already satisfy `velo_ast_call_is_tensor_unaryfn`. */
const char *
tensor_unary_op_cname(int32_t call_kind)
{
    switch (call_kind) {
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG:
        return "VELO_TENSOR_UNARY_LOG";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGMOID:
        return "VELO_TENSOR_UNARY_SIGMOID";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TANH:
        return "VELO_TENSOR_UNARY_TANH";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ERF:
        return "VELO_TENSOR_UNARY_ERF";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU:
        return "VELO_TENSOR_UNARY_GELU";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU_TANH:
        return "VELO_TENSOR_UNARY_GELU_TANH";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQRT:
        return "VELO_TENSOR_UNARY_SQRT";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG2:
        return "VELO_TENSOR_UNARY_LOG2";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG10:
        return "VELO_TENSOR_UNARY_LOG10";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG1P:
        return "VELO_TENSOR_UNARY_LOG1P";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXPM1:
        return "VELO_TENSOR_UNARY_EXPM1";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP2:
        return "VELO_TENSOR_UNARY_EXP2";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIN:
        return "VELO_TENSOR_UNARY_SIN";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COS:
        return "VELO_TENSOR_UNARY_COS";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAN:
        return "VELO_TENSOR_UNARY_TAN";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ASIN:
        return "VELO_TENSOR_UNARY_ASIN";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ACOS:
        return "VELO_TENSOR_UNARY_ACOS";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ATAN:
        return "VELO_TENSOR_UNARY_ATAN";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SINH:
        return "VELO_TENSOR_UNARY_SINH";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COSH:
        return "VELO_TENSOR_UNARY_COSH";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_FLOOR:
        return "VELO_TENSOR_UNARY_FLOOR";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_CEIL:
        return "VELO_TENSOR_UNARY_CEIL";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRUNC:
        return "VELO_TENSOR_UNARY_TRUNC";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RSQRT:
        return "VELO_TENSOR_UNARY_RSQRT";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQUARE:
        return "VELO_TENSOR_UNARY_SQUARE";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGN:
        return "VELO_TENSOR_UNARY_SIGN";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ROUND:
        return "VELO_TENSOR_UNARY_ROUND";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SILU:
        return "VELO_TENSOR_UNARY_SILU";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTPLUS:
        return "VELO_TENSOR_UNARY_SOFTPLUS";
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP:
    default:
        return "VELO_TENSOR_UNARY_EXP";
    }
}

/* True if @p n is a user-task call, flat OR dotted. call_is requires an IDENT
 * callee (it reads the call kind off the CALL node's aux), so it rejects a
 * dotted module call `m.f(x)` whose callee is a module-member ATTR — even
 * though the checker resolved it as a user-task call. This accepts both: a
 * dotted call lowers exactly as a flat one (callee_task_decl resolves either),
 * so every gate/emitter that asks "is this a user-task call?" must ask this. */
bool
call_is_user_task(const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_USER_TASK)) {
        return true;
    }
    /* A dotted call: the callee ATTR is tagged MODULE_MEMBER for BOTH a task
     * call and a struct ctor — the CALL's own kind (on n->aux) tells them
     * apart, so check it, or a dotted ctor would read as a task call. */
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_ATTR &&
           n->a->aux == VELO_AST_ATTR_MODULE_MEMBER &&
           n->aux == (int32_t)VELO_AST_CALL_USER_TASK;
}

/* True if @p n resolved to a USER declaration the name-matching builtin
 * predicates must not claim: a user task (flat or dotted) or a struct
 * constructor (flat; an aliased `from m import Pair as print` is an IDENT
 * callee tagged STRUCT_CTOR too). The checker already refused the builtin for
 * a shadowed name, and the VM follows it, so a backend matching the bare name
 * for such a call diverges (a one-field struct named
 * `set_priority` lowered to velo_task_set_priority). ONE copy for
 * call_is_unshadowed, chan_call_named, socket_call_named and
 * call_is_builtin_eu. */
bool
call_is_user_decl(const velo_ast_node_t *n)
{
    return call_is_user_task(n) || call_is(n, VELO_AST_CALL_STRUCT_CTOR);
}

/* True if @p node is a struct constructor call, flat OR dotted. Like
 * call_is_user_task, call_is rejects a dotted ctor (ATTR callee); a dotted
 * ctor is a MODULE_MEMBER callee with the CALL kind STRUCT_CTOR. */
static bool
is_dotted_module_member(const velo_ast_node_t *n, velo_ast_call_kind_t kind)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_ATTR &&
           n->a->aux == VELO_AST_ATTR_MODULE_MEMBER && n->aux == (int32_t)kind;
}

/* True if @p node is one of the string builtins whose arguments are ALL native
 * strings (i.e. every string builtin the C backend lowers EXCEPT `chr`, whose
 * one argument is an int code). The result type varies (str/int/bool) and is
 * gated by ct_is_native(ctype_of) at the call site. */
bool
call_is_str_builtin(const velo_ast_node_t *node)
{
    return call_is(node, VELO_AST_CALL_BUILTIN_UPPER) ||
           call_is(node, VELO_AST_CALL_BUILTIN_LOWER) ||
           call_is(node, VELO_AST_CALL_BUILTIN_STRIP) ||
           call_is(node, VELO_AST_CALL_BUILTIN_LSTRIP) ||
           call_is(node, VELO_AST_CALL_BUILTIN_RSTRIP) ||
           call_is(node, VELO_AST_CALL_BUILTIN_REMOVEPREFIX) ||
           call_is(node, VELO_AST_CALL_BUILTIN_REMOVESUFFIX) ||
           call_is(node, VELO_AST_CALL_BUILTIN_TITLE) ||
           call_is(node, VELO_AST_CALL_BUILTIN_CAPITALIZE) ||
           call_is(node, VELO_AST_CALL_BUILTIN_SWAPCASE) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISLOWER) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISUPPER) ||
           call_is(node, VELO_AST_CALL_BUILTIN_LJUST) ||
           call_is(node, VELO_AST_CALL_BUILTIN_RJUST) ||
           call_is(node, VELO_AST_CALL_BUILTIN_CENTER) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ZFILL) ||
           call_is(node, VELO_AST_CALL_BUILTIN_RFIND) ||
           call_is(node, VELO_AST_CALL_BUILTIN_COUNT) ||
           call_is(node, VELO_AST_CALL_BUILTIN_INDEX) ||
           call_is(node, VELO_AST_CALL_BUILTIN_RINDEX) ||
           call_is(node, VELO_AST_CALL_BUILTIN_FIND) ||
           call_is(node, VELO_AST_CALL_BUILTIN_CONTAINS) ||
           call_is(node, VELO_AST_CALL_BUILTIN_REPLACE) ||
           call_is(node, VELO_AST_CALL_BUILTIN_JOIN) ||
           call_is(node, VELO_AST_CALL_BUILTIN_STARTSWITH) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ENDSWITH) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISDIGIT) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISALPHA) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISALNUM) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ISSPACE) ||
           call_is(node, VELO_AST_CALL_BUILTIN_ORD);
}

/* True for a float->int rounding builtin. Only round() is left: it lowers to
 * velo_cgfround (cgrt.h -> velo_lang_fround, float_ops.h: rint, half-to-even,
 * matching nat_round, then the fit test that faults on nan/inf/out-of-range).
 * The gate, call_is_native_math and the emitter read it only as this
 * predicate.
 * floor/ceil moved to the `math` stdlib module, where they are velo wrappers
 * over an @extern binding and so reach this backend as ordinary task calls. */
bool
call_is_round(const velo_ast_node_t *node)
{
    return call_is(node, VELO_AST_CALL_BUILTIN_ROUND);
}

/* True if @p node is an arithmetic builtin the C backend lowers with libm
 * (needs <math.h>).
 *
 * This is NOT the only thing that pulls math.h in, nor the only
 * thing that CAN: the `**` and `//` OPERATORS lower to pow()/floor() with no
 * builtin involved (node_has_math has its own arm for them), an @extern binding
 * names its own header, and cgrt.h — emitted for a fallible or range program
 * too — includes <math.h> itself. Since this flag also gates cgrt.h, the direct
 * `#include <math.h>` it drives is belt-and-braces today: a program whose
 * detector wrongly said false would still COMPILE. So don't test this by
 * compiling — test_codegen_native_method_uses_math asserts the emitted TEXT. */
bool
call_is_native_math(const velo_ast_node_t *node)
{
    return call_is_round(node) || call_is(node, VELO_AST_CALL_BUILTIN_ABS) ||
           call_is(node, VELO_AST_CALL_BUILTIN_MIN) ||
           call_is(node, VELO_AST_CALL_BUILTIN_MAX);
}

/* True if @p node is a struct construction `Name(field0, …)`. Its value is
 * built with statements, so it hoists. (A same-named user task is tagged
 * USER_TASK by the checker, not a ctor — shadowing is already resolved.) */
bool
is_struct_ctor(const cg_t *cg, const velo_ast_node_t *node)
{
    (void)cg;
    return call_is(node, VELO_AST_CALL_STRUCT_CTOR) ||
           is_dotted_module_member(node, VELO_AST_CALL_STRUCT_CTOR);
}

/* Record the first unsupported/failed construct and stop. */
void
cg_fail(cg_t *cg, const velo_ast_node_t *at, velo_error_code_t code,
        const char *msg)
{
    if (cg->failed) {
        return;
    }
    cg->failed = true;
    cg->error = code;
    if (cg->diag != NULL) {
        cg->diag->error = code;
        cg->diag->line = at != NULL ? at->line : 0;
        cg->diag->col = at != NULL ? at->col : 0;
        snprintf(cg->diag->msg, sizeof cg->diag->msg, "%s", msg);
    }
}

/* Contract in codegen_internal.h: cg_fail's const-safe twin. The cast is the
 * one this function exists to own -- cg_fail's mutation is a global
 * "compilation has failed, stop" signal, not part of the read-only contract
 * a `const cg_t *` gate/classifier keeps with everything else it touches. */
void
cg_fail_const(const cg_t *cg, const velo_ast_node_t *at, velo_error_code_t code,
              const char *msg)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    cg_fail((cg_t *)cg, at, code, msg);
}

static void
emit_indent(cg_t *cg)
{
    for (int i = 0; i < cg->indent; i++) {
        fputs("    ", cg->out);
    }
}

/* The import naming module @p mod, or NULL for the main module (0).
 *
 * An IMPORT node is the only place a module's NAME survives the merge:
 * merge_program keeps every module's DECLARATIONS, not the modules, and a decl
 * carries only its numeric mod_id. Every non-main module in a merged program
 * was imported by someone — that is how it got merged — and the import naming
 * it rides in `items` (its writer in mod_id, its target in import_from), so a
 * transitively-imported module is found here too.
 *
 * Any import of that module will do, because all of them spell the same module
 * name: `import_from` is the loader's identity for the FILE, so two importers
 * naming the same module wrote the same word. */
static const velo_ast_node_t *
mod_import_of(const cg_t *cg, uint16_t mod)
{
    if (mod == 0) {
        return NULL;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_IMPORT && d->import_from == mod) {
            return d;
        }
    }
    return NULL;
}

/* The name a USER declaration contributes to the generated program, as an
 * optional MODULE qualifier (@p mod / @p modlen — NULL for the main module's)
 * plus the name the programmer wrote (@p name / @p len).
 *
 * THE DECISION, factored out because it has two consumers that cannot share an
 * output mechanism — one streams to the file, the other builds into a caller's
 * buffer. The answer depends on the declaring MODULE, and both consumers pick
 * it up by not moving at all. A concept with two spellings invites a sweep
 * that moves one of them while the other keeps minting a forgeable name.
 *
 * The qualifier is a property of the DECL, never of the caller naming it: two
 * modules may now both declare `floor`, and which one a call means is the
 * lookup's question (velo_ast_visible_from) — but once a decl is in hand, its C
 * symbol is settled by who declared it.
 *
 * The joint is the MODULE family's (mangle.h), which owns why it is safe. Do
 * not re-derive that here: "no source identifier may hold the joint" is not
 * enough, since forgery by a source identifier is not the only way two names
 * meet; a minted name is an operand too. mangle.h states the two properties
 * that actually hold, and the test asserts them.
 *
 * The MAIN module is deliberately bare, and not as a special case for its own
 * sake. It is the one module nobody can import, so the only names it can
 * collide with are imports — and those all carry a qualifier. Leaving it
 * unqualified keeps `main` spelled `main`, which the VM requires (it finds the
 * entry task by strcmp against a C string it is handed) and which
 * tests/system/codegen_driver.c hardcodes; and it keeps a program with no
 * imports emitting byte-identical C, which is what makes "nothing changed"
 * provable rather than merely likely. */
void
user_name_parts(const cg_t *cg, const velo_ast_node_t *decl, const char **mod,
                uint32_t *modlen, const char **name, uint32_t *len)
{
    /* A monomorphized clone's name was minted by the checker WITH its
     * declaring module's qualifier already in it (typecheck_decl.c's
     * mono_base_name); qualifying it again would only double it. */
    const velo_ast_node_t *imp =
        decl->mono_clone ? NULL : mod_import_of(cg, decl->mod_id);
    *mod = NULL;
    *modlen = 0;
    if (imp != NULL) {
        /* A package path's C spelling (`gpu___P___cuda`): a '.' cannot sit
         * in a C identifier. */
        velo_ast_import_c_path(imp, mod, modlen);
    }
    *name = decl->text;
    *len = decl->text_len;
}

void
user_name_parts_dotted(const cg_t *cg, const velo_ast_node_t *decl,
                       const char **mod, uint32_t *modlen, const char **name,
                       uint32_t *len)
{
    const velo_ast_node_t *imp =
        decl->mono_clone ? NULL : mod_import_of(cg, decl->mod_id);
    *mod = imp == NULL ? NULL : imp->text;
    *modlen = imp == NULL ? 0 : imp->text_len;
    *name = decl->text;
    *len = decl->text_len;
}

/* Resolve the unit's user-symbol prefix into @p buf (@p cap bytes) — the
 * module's `@abi[prefix=…]` plus the separator, or VELO_MANGLE_USER_PREFIX
 * when it declared none.
 *
 * THE SEPARATOR IS THE BACKEND'S, not the author's: `@abi[prefix="myns"]`
 * gives `myns_helper`, so a user writes the namespace and not the punctuation.
 * That is `cx_export_cname`'s rule for `--emit-lib`'s stem prefix (`"%s_%.*s"`)
 * applied to the other prefix in the same file, rather than a second
 * convention for the same idea.
 *
 * THE VALIDATION HERE IS A BELT, and deliberately not the primary one. The
 * checker refuses a bad prefix (velo_lang_meta_check → check_module_abi), which
 * is what makes the VM and the C backend agree on which programs compile; this
 * arm can only fire if a caller hands the backend an AST no checker saw. It
 * fails rather than silently falling back to the default, because a unit whose
 * symbols quietly do not carry the prefix its source asked for is the drift
 * this whole feature exists to remove. */
velo_error_code_t
resolve_user_prefix(const velo_ast_node_t *program, char *buf, size_t cap,
                    velo_lang_eval_diag_t *diag)
{
    uint32_t len = 0;
    const char *given = velo_lang_meta_abi_prefix(program, &len);
    if (given == NULL) {
        (void)snprintf(buf, cap, "%s", VELO_MANGLE_USER_PREFIX);
        return VELO_SUCCESS;
    }
    const char *why = velo_mangle_user_prefix_reason(given, len);
    if (why != NULL) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_LANG_TYPE;
            snprintf(diag->msg, sizeof(diag->msg),
                     "'@abi' prefix %s (got \"%.*s\")", why, (int)len, given);
        }
        return VELO_ERROR_LANG_TYPE;
    }
    /* Cannot truncate: the reason function caps `len` at
     * VELO_MANGLE_USER_PREFIX_MAX and the caller sizes buf at MAX + 2 (the
     * separator and the NUL). */
    (void)snprintf(buf, cap, "%.*s_", (int)len, given);
    return VELO_SUCCESS;
}

/* Emit a USER declaration's C name: @p pfx (`cg->user_prefix` / `velo_new_` /
 * `velo_dispatch_` / `velo_gen_`) followed by the name the programmer
 * wrote. A MEMBER of a type's scope (a method, an enum member) is this
 * plus the reserved member joint — cx_member_cname / member_cname_str,
 * which route through here for the owner half.
 *
 * THE FIRST OF THOSE FOUR IS NOT A LITERAL, and that is what this
 * function being one place buys. `cg->user_prefix` is the unit's — the
 * default `velo_user_` or whatever `@abi[prefix=…]` set — so making the
 * namespace user-given was replacing an argument at the call sites, not
 * finding thirty `fputs`es. The other three stay literal on purpose: they name
 * compiler-generated helpers ABOUT a declaration, all of them `static` in
 * every emit mode (measured with `nm` over every example: the emitted C's only
 * externally-defined user symbols are the `cg->user_prefix` family), so they
 * can never meet another unit's and have nothing to be renamed away from.
 *
 * THE ONE PLACE the generated program's user namespace is spelled. It was ~30
 * places — every one an `fputs("velo_user_")` beside an `fwrite(d->text)` — and
 * they did not agree: a since-deleted second mangler (emit_task_cname,
 * `velo_method_` + `_`) disagreed with the live one — "two manglers for one
 * concept" — and that undercounts by an order of magnitude. A namespace owned
 * at 30 sites is not owned, it is spelled; a module cannot join it until it
 * is one place. This is that place. Adding a
 * module here reaches every emitted name at once instead of thirty times, each
 * of which could be missed.
 *
 * Takes the DECL, not its text, because the module that will qualify the name
 * is a property of the declaration — never of the caller that names it. */
void
emit_user_name(cg_t *cg, const char *pfx, const velo_ast_node_t *decl)
{
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts(cg, decl, &mod, &modlen, &name, &namelen);
    cg_check_c_ident(cg, name, namelen);
    if (mod != NULL) {
        cg_check_c_ident(cg, mod, modlen);
    }
    if (cg->failed) {
        return;
    }
    fputs(pfx, cg->out);
    if (mod != NULL) {
        fwrite(mod, 1, modlen, cg->out);
        fputs(VELO_MANGLE_JOINT_MODULE, cg->out);
    }
    fwrite(name, 1, namelen, cg->out);
}

/* Buffered form of emit_user_name, into @p buf (@p cap bytes) — for a name a
 * caller assembles rather than streams (a container-slot cast). Truncates,
 * where the streaming form does not; they share the DECISION and not the
 * mechanism, exactly as mangle_ctype_parts's two consumers do, and for the same
 * reason: two copies of the answer is how the last sweep produced a forgeable
 * name. */
void
user_name_str(char *buf, size_t cap, cg_t *cg, const char *pfx,
              const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        /* A caller that could not resolve the decl (a struct set's element
         * type, say) — refuse rather than deref, so a bad program declines
         * cleanly instead of segfaulting the backend. */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a declaration could not be named natively (no decl)");
        if (cap > 0) {
            buf[0] = '\0';
        }
        return;
    }
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts(cg, decl, &mod, &modlen, &name, &namelen);
    cg_check_c_ident(cg, name, namelen);
    if (mod != NULL) {
        cg_check_c_ident(cg, mod, modlen);
    }
    int w = snprintf(
        buf, cap, "%s%.*s%s%.*s", pfx, (int)modlen, mod == NULL ? "" : mod,
        mod == NULL ? "" : VELO_MANGLE_JOINT_MODULE, (int)namelen, name);
    /* A user name has no length bound, so this cap is a margin, not a fit —
     * and a truncated name is one that does not match its definition. Refuse
     * instead: the streaming twin (emit_user_name) is unbounded and never has
     * to. */
    if (w < 0 || (size_t)w >= cap) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a declaration's mangled name is too long to lower natively");
    }
}

/* Does @p decl's buffered C name (user_name_str's `<prefix><mod>___M___<Name>`
 * under this unit's prefix) fit a CG_CNAME_BUF_MAX buffer? THE GATE for the
 * buffered namers, which refuse truncation with cg_fail inside an emitter:
 * program_is_native declines a set-element or dict-key struct, or one with a
 * shared @derive'd table, that answers false, so the keyed emitters
 * (codegen_struct_keyed.c, set_struct_helper_call, dict_struct_helper_call and
 * their call sites) and the derived ones (emit_native_struct_derived_ops,
 * lower_shared_derived_body) never meet a name past it. */
bool
user_name_fits(const cg_t *cg, const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts(cg, decl, &mod, &modlen, &name, &namelen);
    size_t need =
        cg->user_prefix_len + (size_t)namelen +
        (mod == NULL ? 0 : (size_t)modlen + VELO_MANGLE_JOINT_MODULE_LEN);
    return need < CG_CNAME_BUF_MAX;
}

/* Buffered twin of cx_member_cname (`<pfx><Owner>___S___<member>` into
 * @p buf) — for the set-helper sites that assemble the __eq__ fn's name
 * into a scratch buffer. Shares the DECISION (one joint, one shape) with
 * the streaming form, not the mechanism, like user_name_str above. */
void
member_cname_str(char *buf, size_t cap, cg_t *cg, const char *pfx,
                 const velo_ast_node_t *owner, const char *member)
{
    user_name_str(buf, cap, cg, pfx, owner);
    size_t off = strlen(buf);
    int w = snprintf(buf + off, cap > off ? cap - off : 0, "%s%s",
                     VELO_MANGLE_JOINT_MEMBER, member);
    /* Refuse truncation exactly as user_name_str does — a truncated name no
     * longer matches its definition. Unreachable through today's callers
     * only because their sn[CG_CNAME_BUF_MAX] fill fails first; that fence is
     * in a DIFFERENT call on a different buffer, and a future caller inherits
     * none of it. */
    if (w < 0 || off + (size_t)w >= cap) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a member's mangled name is too long to lower natively");
    }
}

/* The BARE user half of a name user_name_str just minted: @p cname with this
 * unit's prefix skipped, so `velo_user_Point` gives `Point` and (under
 * `@abi[prefix="myns"]`) `myns_Point` gives `Point` too.
 *
 * ONE COPY OF THE SKIP, and the reason is not tidiness. All four readers used
 * to spell it `sn + 10` — the literal width of `"velo_user_"` — which was
 * correct only while the prefix was a compile-time constant. A prefix of any
 * other width would have made every per-struct set/dict helper name read from
 * the middle of the struct's name (a shorter prefix) or past its end (a
 * longer one): four helper definitions and their four call sites, minted from
 * two different offsets into the same buffer, producing C that does not
 * compile in the lucky case and one that calls the wrong helper in the
 * unlucky one.
 *
 * READ BY: set_struct_helper_call, dict_struct_helper_call,
 * emit_native_struct_set_helpers, emit_native_struct_dict_helpers — the
 * definition/call pair on each side, which is exactly why the offset may not
 * be spelled twice.
 *
 * A name SHORTER than the prefix cannot come from user_name_str except after
 * it has already failed (it empties the buffer and calls cg_fail); answer ""
 * rather than walking off the end, so the decline reports the real cause. */
const char *
user_name_bare(const cg_t *cg, const char *cname)
{
    return strlen(cname) >= cg->user_prefix_len ? cname + cg->user_prefix_len
                                                : "";
}

/* The infix of the keyed helper family for key / element type @p kt, into
 * @p buf: a struct's bare user name, a composite key's tuple name
 * (keyed_composite_name; docs/composite-keys-design.md). False (buf "") when
 * the name does not fit. */
bool
keyed_helper_infix(const cg_t *cg, const struct velo_lang_type *kt, char *buf,
                   size_t cap)
{
    buf[0] = '\0';
    if (keyed_composite_type(kt)) {
        char *tn = keyed_composite_name(cg, kt);
        int w = tn != NULL ? snprintf(buf, cap, "%s", tn) : -1;
        free(tn);
        if (w < 0 || (size_t)w >= cap) {
            buf[0] = '\0';
            return false;
        }
        return true;
    }
    char sn[CG_CNAME_BUF_MAX];
    user_name_str(sn, sizeof sn, (cg_t *)cg, cg->user_prefix,
                  kt != NULL ? kt->sdecl : NULL);
    int w = snprintf(buf, cap, "%s", user_name_bare(cg, sn));
    return w >= 0 && (size_t)w < cap;
}

/* The per-struct set-helper name `velo_cgset_<S>___I___<op>` for a
 * CT_SET_STRUCT value @p set_node, into @p buf — <S> is the element struct's
 * mangled name (velo_user_<S> minus the prefix), matching
 * emit_native_struct_set_helpers. A trailing '(' is included so the call site
 * appends its arguments. */
void
set_struct_helper_call(char *buf, size_t cap, cg_t *cg,
                       const velo_ast_node_t *set_node, const char *op)
{
    const struct velo_lang_type *st = tsubst_resolve(set_node->rtype);
    const struct velo_lang_type *et =
        st != NULL ? tsubst_resolve(st->elem) : NULL;
    char sfx[CG_CNAME_BUF_MAX];
    bool named = keyed_helper_infix(cg, et, sfx, sizeof sfx);
    int w = snprintf(buf, cap, "velo_cgset_%s" VELO_MANGLE_JOINT_INTERNAL "%s(",
                     sfx, op);
    if (!named || w < 0 || (size_t)w >= cap) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a struct set's helper name is too long to lower natively");
    }
}

/* The per-struct dict-helper name `velo_cgdict_<S>___I___<op>` for a
 * CT_DICT_STRUCT value @p dict_node, into @p buf — <S> is the KEY struct's
 * mangled name, matching emit_native_struct_dict_helpers
 * (set_struct_helper_call's key-side twin; the type's key, not its elem). A
 * trailing '(' is included so the call site appends its arguments. */
void
dict_struct_helper_call(char *buf, size_t cap, cg_t *cg,
                        const velo_ast_node_t *dict_node, const char *op)
{
    const struct velo_lang_type *dt = tsubst_resolve(dict_node->rtype);
    const struct velo_lang_type *kt =
        dt != NULL ? tsubst_resolve(dt->key) : NULL;
    char sfx[CG_CNAME_BUF_MAX];
    bool named = keyed_helper_infix(cg, kt, sfx, sizeof sfx);
    int w = snprintf(
        buf, cap, "velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "%s(", sfx, op);
    if (!named || w < 0 || (size_t)w >= cap) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a struct-keyed dict's helper name is too long to lower "
                "natively");
    }
}

/* The pool ALIASES a per-struct set/dict helper CALL threads between
 * velo__arena and velo__err — pool_prefix_strings's xargs spelling exactly
 * (files → chans → sockets, each latched name with a trailing ", "), for the
 * helpers' EXTERNAL call sites. The two must stay in lockstep, or a latched
 * program's helper calls do not match the emitted signatures. */
void
pool_args_string(const cg_t *cg, char *buf, size_t cap)
{
    buf[0] = '\0';
    const char *nm[] = {
        cg->native_has_files ? "velo__files" : NULL,
        cg->native_has_channels ? "velo__chans" : NULL,
        cg->native_has_sockets ? "velo__sockets" : NULL,
    };
    for (size_t i = 0; i < sizeof nm / sizeof nm[0]; i++) {
        if (nm[i] == NULL) {
            continue;
        }
        size_t l = strlen(buf);
        (void)snprintf(buf + l, cap - l, "%s, ", nm[i]);
    }
}

/* Emit an enum's C type name `velo_user_<Name>` — the `enum ` keyword is the
 * caller's, since a definition and a reference want it placed differently. The
 * struct side has had emit_struct_cname all along; the enum side had nothing,
 * so each of its three sites spelled the namespace itself. */
void
emit_enum_cname(cg_t *cg, const velo_ast_node_t *edecl)
{
    emit_user_name(cg, cg->user_prefix, edecl);
}

/* The @p idx-th struct declaration in program order (the checker's method-call
 * annotation records the receiver struct by this index). */
static const velo_ast_node_t *
struct_by_index(const cg_t *cg, int32_t idx)
{
    int32_t seen = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL) {
            if (seen == idx) {
                return d;
            }
            seen++;
        }
    }
    return NULL;
}

/* The declaration-order index of struct @p sdecl (the inverse of
 * struct_by_index) — used as the runtime tag of a protocol value. Exported
 * (codegen_internal.h): the async emitter's error-union arm tests need the
 * variant tag. */
int32_t
struct_index(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    int32_t seen = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL) {
            if (d == sdecl) {
                return seen;
            }
            seen++;
        }
    }
    return -1;
}

/* A CACHE for find_task_by_name's (mod, name) -> decl resolution: the
 * function below otherwise scans
 * EVERY declaration in the merged program (calling velo_ast_reachable_as on
 * each) per call, and it is invoked once per call-SITE reference from
 * node_has_async_call's recursive call-graph walk, which itself re-walks a
 * callee's whole body from scratch for every caller that asks "is this
 * async" (no memo of its own either) — so a program merging several large
 * stdlib modules multiplies both costs together. MEASURED:
 * examples/classifier_serve.velo (six merged modules) took ~10.7s to
 * --emit-c, ~100x classifier_train.velo's 2.9s for a smaller merge, with
 * gdb sampling landing 6/6 times inside this scan; caching the resolution
 * below took it back to the same class as every other example (see the
 * function's own final paragraph for the after number).
 *
 * FILE-STATIC, not a cg_t field, and that is deliberate: find_task_by_name's
 * callers on the GATE side (codegen_gate.c) take `const cg_t *` by design —
 * the gate must not mutate compile state — so a cache field on cg_t would
 * need to break that constness on every gate call site. cg_decline_scope_
 * push/pop and g_cg_last_used_tensor_kernel already keep THEIR mutable state
 * outside cg_t for the identical reason; this follows the same shape, INCLUDING
 * that one's own posture on threading: process-wide, written once per
 * codegen_emit call — the compile path is single-threaded per program, so a
 * plain static needs no synchronisation (g_cg_last_used_tensor_kernel's own
 * comment, in codegen_decline.c).
 *
 * RESOLUTION IS A PURE FUNCTION of (the merged program, mod, name) once the
 * program is merged (it cannot change mid-compile), so caching it is sound
 * — but the cache must not survive PAST one compile: a single process (this
 * unit-test binary, in particular) compiles many different, unrelated
 * programs in sequence, each freed before the next, and a pointer-identity
 * check on the cached PROGRAM would risk a false hit if a new AST happened
 * to reuse a freed one's address. cg_ftbn_reset() is called once at the top
 * of emit_program (the one place every codegen_emit entry point funnels
 * through, mirroring where cg_spawn_graph_build's own once-per-compile
 * artifact is built) and unconditionally WIPES the cache before any lookup
 * can run against the new program, side-stepping the address-reuse question
 * entirely rather than trying to detect it. Entries store the query's `name`
 * POINTER, not a copy: it points into the live AST's interned text, which
 * outlives the whole compile the cache is scoped to. */
#define VELO_CG_FTBN_BUCKETS 256

typedef struct cg_ftbn_entry {
    uint16_t mod;
    uint32_t len;
    const char *name;
    const velo_ast_node_t *result; /* NULL is a legitimate "not found" */
    struct cg_ftbn_entry *next;
} cg_ftbn_entry_t;

static cg_ftbn_entry_t *g_cg_ftbn_buckets[VELO_CG_FTBN_BUCKETS];

static unsigned
cg_ftbn_hash(uint16_t mod, const char *name, uint32_t len)
{
    /* FNV-1a over the name bytes, seeded with `mod` so two modules'
     * same-named declarations land in different buckets on average — a
     * locality nicety, not a correctness requirement (the chain's own
     * mod/len/memcmp compare is what actually disambiguates a collision). */
    unsigned h = 2166136261u ^ (unsigned)mod;
    for (uint32_t i = 0; i < len; i++) {
        h ^= (unsigned char)name[i];
        h *= 16777619u;
    }
    return h;
}

/* Wipe the cache — see the block comment above for why this must run before
 * any lookup against a NEWLY merged program, unconditionally. */
void
cg_ftbn_reset(void)
{
    for (size_t i = 0; i < VELO_CG_FTBN_BUCKETS; i++) {
        cg_ftbn_entry_t *e = g_cg_ftbn_buckets[i];
        while (e != NULL) {
            cg_ftbn_entry_t *next = e->next;
            free(e);
            e = next;
        }
        g_cg_ftbn_buckets[i] = NULL;
    }
}

/* The top-level task declaration named @p name AS SEEN FROM module @p mod, or
 * NULL — reads a callee's parameter types at a call site (for
 * struct->protocol coercion).
 *
 * Scoped, like the VM's fn_lookup: two modules may each declare the name. The
 * rule itself is velo_ast_visible_from's: this file does not get a
 * second opinion about what a name means.
 *
 * MEMOIZED (see the block comment above `cg_ftbn_reset`): a cache hit skips
 * the scan below entirely. MEASURED, 32-thread desktop, Debug build, three
 * runs each: classifier_serve.velo's --emit-c 10.70s -> 0.94-0.97s (~11x);
 * classifier_train.velo (a smaller merge, not this finding's own target)
 * 2.51-2.91s -> 0.53s, confirming the win is the resolution itself, not
 * anything specific to one file. `tools/perf_smoke.sh`'s full 200-example
 * sweep dropped from EMITTER KILLED (the 10s cage) to a clean 24.7s TOTAL
 * (ceiling 90s), slowest three classifier_serve.velo 1.01s /
 * classifier_train.velo 0.61s / ack.velo 0.51s — no other file's timing
 * moved outside noise, and `tools/count_native.sh` reads 200/200 again. */
const velo_ast_node_t *
find_task_by_name(const cg_t *cg, uint16_t mod, const char *name, uint32_t len)
{
    unsigned bucket = cg_ftbn_hash(mod, name, len) % VELO_CG_FTBN_BUCKETS;
    for (cg_ftbn_entry_t *e = g_cg_ftbn_buckets[bucket]; e != NULL;
         e = e->next) {
        if (e->mod == mod && e->len == len && memcmp(e->name, name, len) == 0) {
            return e->result;
        }
    }
    const velo_ast_node_t *result =
        cg_names_find(cg, VELO_AST_TASK_DECL, mod, name, len);
    cg_ftbn_entry_t *e = malloc(sizeof *e);
    if (e != NULL) {
        /* Allocation failure here is NOT fatal to correctness — a NULL `e`
         * just means this one resolution is not cached and the next
         * identical query re-scans, same as before this change existed. */
        e->mod = mod;
        e->len = len;
        e->name = name;
        e->result = result;
        e->next = g_cg_ftbn_buckets[bucket];
        g_cg_ftbn_buckets[bucket] = e;
    }
    return result;
}

/* The module id a dotted base `base` names from module @p mod — the module
 * brought in with `import base` (or `import X as base`; the alias is the
 * qualifier, velo_ast_import_qualifier owns the choice), or -1. The ONE
 * resolver find_module_task and enum_member_edecl share, so an alias resolves
 * for tasks and enums alike, matching the checker's module_lookup and the VM's
 * dotted_base_module. mod_import_of is unaffected — it keys on the module id
 * and the mangled prefix reads the import's C path (velo_ast_import_c_path,
 * the real module name's C spelling). */
static int
cg_dotted_base_module(const cg_t *cg, uint16_t mod, const char *base,
                      uint32_t blen)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *imp = cg->prog->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag || imp->mod_id != mod) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        if (qlen == blen && memcmp(q, base, blen) == 0) {
            return (int)imp->import_from;
        }
    }
    return -1;
}

/* The task a dotted call `base.member` names: `base` is a module
 * the current module @p mod brought in with `import base` (a flagged IMPORT),
 * `member` a task in THAT module. NULL if not resolvable.
 *
 * Not scoped by velo_ast_visible_from — a dotted member is not flat-visible;
 * the module id is the filter, so the answer matches the checker's
 * module_member_sig and the VM's module_fn_lookup. Returned decl carries its
 * own mod_id, so emit_user_name qualifies it (`velo_user_math___M___sqrt`) with
 * no extra work. */
static const velo_ast_node_t *
find_module_task(const cg_t *cg, uint16_t mod, const char *base, uint32_t blen,
                 const char *member, uint32_t mlen)
{
    int from = cg_dotted_base_module(cg, mod, base, blen);
    if (from < 0) {
        return NULL;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->mod_id == from &&
            d->text_len == mlen && memcmp(d->text, member, mlen) == 0) {
            return d;
        }
    }
    return NULL;
}

/* The task a CALL @p call names, whether flat (`f(x)`, callee an IDENT) or
 * dotted (`m.f(x)`, callee a module-member ATTR the checker tagged). NULL for a
 * method/func-value/ctor callee. The ONE place the gate and the emitter agree
 * on which task a call resolves to — a flat and a dotted call are the same call
 * with a different callee spelling, and the two lower identically.
 *
 * reads the checker's own stamp (call->resolved_decl, set by
 * check_task_sig_call — see its own doc in ast.h) FIRST, rather than
 * re-deriving the callee by a fresh name lookup, which would resolve a LOCAL
 * function value shadowing a same-named task/`@extern` by NAME ALONE (no
 * shadow check) while the checker had already bound the call to the local
 * closure: a silent miscompile (a local shadowing a plain `@extern` task: the
 * checker types the call as a func-value call, so handing back the extern's
 * decl regardless would be wrong; hence call_is_user_task is asked first).
 *
 * call_is_user_task(call) is the exact gate: true only when the checker's
 * recorded call kind IS VELO_AST_CALL_USER_TASK (flat or dotted alike), so a
 * shadowed call — which the checker resolves through check_func_value_call,
 * never through check_task_sig_call — reads NULL here, same as a method or
 * ctor callee always has. */
const velo_ast_node_t *
callee_task_decl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    if (!call_is_user_task(call)) {
        return NULL;
    }
    if (call->resolved_decl != NULL) {
        return call->resolved_decl;
    }
    /* Defensive fallback only: every USER_TASK call is stamped at
     * check_task_sig_call's one site, which runs whenever the recording
     * check does — and codegen_emit's velo_lang_typecheck_types recording
     * check always runs before this function is ever reached in production
     * (see codegen_program.c's `codegen_emit`). Kept for a hypothetical
     * checker-less caller that hand-tagged @c aux without running the
     * checker; every ctest case and --why-not-native exercise the stamped
     * path above. */
    const velo_ast_node_t *c = call->a;
    if (c->kind == VELO_AST_ATTR && c->aux == VELO_AST_ATTR_MODULE_MEMBER) {
        return find_module_task(cg, mod, c->a->text, c->a->text_len, c->text,
                                c->text_len);
    }
    if (c->kind == VELO_AST_IDENT) {
        return find_task_by_name(cg, mod, c->text, c->text_len);
    }
    return NULL;
}

/* The task a bare IDENT @p n names when used as a VALUE (`f = triple`,
 * `apply(triple, 7)`) — never a CALL's callee, which is callee_task_decl's
 * job. NULL when @p n resolves to a local/param/const (a closure), which
 * must never be read back as a task value.
 *
 * the ONE place native_expr_ok (the gate), register_closures_walk
 * (which decides whether to mint a value-task closure thunk) and the
 * emitter's plain-IDENT arm agree: none calls find_task_by_name DIRECTLY, by
 * name, with no shadow check, since a local closure shadowing a same-named
 * task (`_cabs: (int) -> int = lambda x: x + 1000; _cabs(-5)`) could mint a
 * thunk for the wrong declaration, or have the emitter reference a thunk
 * register_closures_walk never minted at all (an undeclared-symbol native
 * compile error — exit 4 from tools/parity.sh, not merely a decline). Reads
 * n->resolved_decl (set by
 * typecheck.c's plain IDENT arm, ast.h's own doc) whenever the recording
 * check ran (n->rtype is then always non-NULL, since check_expr records a
 * type for every expression it visits); falls back to a name lookup only
 * when it did not (unreached in production, same as callee_task_decl's own
 * fallback). */
const velo_ast_node_t *
ident_value_task_decl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_IDENT) {
        return NULL;
    }
    if (n->rtype != NULL) {
        return n->resolved_decl;
    }
    return find_task_by_name(cg, mod, n->text, n->text_len);
}

/* The task a module-function VALUE `m.f` names — `m.f` used as a first-class
 * value, not as a call's callee: a MODULE_MEMBER ATTR (tagged by the checker)
 * whose base is a module IDENT and whose member is a task in that module. NULL
 * otherwise. The ONE place the closure registry, the gate, and the emitter
 * agree which task a module-function value resolves to (the value twin of
 * callee_task_decl). A dotted CALL's callee is this same ATTR shape but lives
 * inside a CALL node, so it never reaches here as a bare value.
 *
 * prefers n->resolved_decl (stamped alongside the aux tag at the
 * checker's ATTR-module-value site — ast.h's own doc), falling back to a
 * name lookup only when unset (the same defensive-only fallback
 * callee_task_decl documents). The aux tag is itself only ever set past a
 * local-shadow check, so this was already shadow-safe; the stamp removes the
 * remaining by-name re-derivation. */
const velo_ast_node_t *
module_value_task_decl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_ATTR || n->aux != VELO_AST_ATTR_MODULE_MEMBER ||
        n->a == NULL || n->a->kind != VELO_AST_IDENT) {
        return NULL;
    }
    if (n->resolved_decl != NULL) {
        return n->resolved_decl;
    }
    return find_module_task(cg, mod, n->a->text, n->a->text_len, n->text,
                            n->text_len);
}

/* A task used as a first-class value -> a capture-less closure over its thunk.
 * The thunk name is module-qualified through emit_user_name (the ONE speller of
 * the user namespace), so two modules' same-named tasks-as-values cannot
 * collide on velo_cgthunk_ — the slice-1 ownership rule applied to the thunk
 * symbol. */
void
emit_task_closure_value(cg_t *cg, const velo_ast_node_t *decl,
                        const struct velo_lang_type *type)
{
    /* `(&velo_cgthunk_<t>_rec)` -- the task's STATIC record (a capture-less
     * value is never minted, closure.h), defined in the
     * prototype block through the type the thunk was registered with; the
     * READ's type is the same signature (fn_value_fits_slot / the checker's
     * invariance), so the pointer types agree. */
    (void)type;
    fputs("(&", cg->out);
    emit_user_name(cg, "velo_cgthunk_", decl);
    fputs(VELO_MANGLE_JOINT_INTERNAL "rec)", cg->out);
}

/* The struct declaration named @p name as seen from module @p mod, or NULL.
 * Declared in codegen_internal.h — the region-slot escape gate
 * (codegen_gate_escape.c) shares this lookup for its sum-dispatch arm. */
const velo_ast_node_t *
find_struct_by_name(const cg_t *cg, uint16_t mod, const char *name,
                    uint32_t len)
{
    return cg_names_find(cg, VELO_AST_STRUCT_DECL, mod, name, len);
}

/* The struct a dotted name `base.member` names (a sum variant from module
 * @p base, imported into @p mod) — the struct-side twin of find_module_task,
 * filtered by module id (a dotted member is not flat-visible). */
static const velo_ast_node_t *
find_module_struct(const cg_t *cg, uint16_t mod, const char *base,
                   uint32_t blen, const char *member, uint32_t mlen)
{
    int from = cg_dotted_base_module(cg, mod, base, blen);
    if (from < 0) {
        return NULL;
    }
    /* `find_struct_by_name`'s OWN viewing-module arg, passed @p from (the
     * member's declaring module) rather than @p mod: velo_ast_reachable_as
     * answers 'yes' immediately whenever the viewing module equals the
     * decl's own mod_id ("a module always sees its own declarations"), so
     * this is a (name, mod_id) identity lookup in every case that matters
     * here — the same idiom the sum-variant walks in codegen_native.c
     * use (sum_decl_boundary_copyable_rec and friends, `v->mod_id` as the
     * viewing module). */
    return find_struct_by_name(cg, (uint16_t)from, member, mlen);
}

/* The struct a match pattern names, whether flat (`Name(…)`, pat->text) or
 * dotted (`mod.Name(…)`, pat->a = the module IDENT — a sum variant from an
 * imported module). NULL if not resolvable. The ONE place the any-pattern GATE
 * and EMITTER agree on which struct a pattern names, so the emitter cannot walk
 * into a NULL the gate accepted (a segfault).
 *
 * reads the checker's own stamp (pat->resolved_decl, set by
 * check_pattern's VELO_AST_PAT_STRUCT case — see ast.h's resolved_decl doc)
 * first, rather than re-deriving the struct by a fresh by-name scan on every
 * call — the same shape as for CALL/IDENT/ATTR. Falls back to
 * the name lookup only when the recording check never ran (a hypothetical
 * checker-less caller, same defensive posture as callee_task_decl's own
 * fallback); unreached in production. */
const velo_ast_node_t *
pattern_struct_decl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat)
{
    if (pat->resolved_decl != NULL) {
        return pat->resolved_decl;
    }
    if (pat->a != NULL) {
        return find_module_struct(cg, mod, pat->a->text, pat->a->text_len,
                                  pat->text, pat->text_len);
    }
    return find_struct_by_name(cg, mod, pat->text, pat->text_len);
}

/* The program's ENTRY task, or NULL if it has none.
 *
 * THE ONE PLACE the entry is found, because "the entry" was asked five
 * different ways — `find_task_by_name(cg, 0, "main", 4)` twice, a bare
 * `memcmp(d->text, "main", 4)` in the native GATE, another in the call gate,
 * and is_main_task — and once an imported module could declare its own `main`
 * they stopped agreeing. The gate counted an imported `main` as the entry and
 * emitted C for a program whose entry wrapper the emitter then declined to
 * write: `--emit-c` exited 0, and the host driver failed to LINK, a phase away
 * from the cause.
 *
 * `find_task_by_name(cg, 0, …)` is not this, and that is the subtle part: it
 * asks what `main` MEANS in module 0, so `from alpha import main` answers with
 * ALPHA's — visible, imported, and not the entry. Entry-ness is a property of
 * the declaration (is_main_task), never of what a name resolves to. */
const velo_ast_node_t *
find_main_task(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_main_task(d)) {
            return d;
        }
    }
    return NULL;
}

/* The enum declaration named @p name as seen from module @p mod, or NULL.
 *
 * Needed because an enum MEMBER (`Color.RED`) names its enum at the USE site,
 * and a use is not a declaration: the base of that ATTR is an IDENT in the
 * READER's module, so asking it which module qualifies the name gets the
 * reader's answer instead of the enum's. `Color.GREEN` read from `main` but
 * declared in `colors` emitted `velo_user_Color_GREEN` against a definition
 * spelled `velo_user_colors___Color_GREEN` — a link error, and the same shape
 * as the call-site bug fixed in f64f2ee: a call site spells a name, the
 * declaration owns it. */
static const velo_ast_node_t *
find_enum_by_name(const cg_t *cg, uint16_t mod, const char *name, uint32_t len)
{
    return cg_names_find(cg, VELO_AST_ENUM_DECL, mod, name, len);
}

/* The enum an enum-member ATTR @p n names, whether flat (`Color.RED`, base an
 * IDENT) or dotted (`shapes.Dir.NORTH`, base `module.Enum` an ATTR). NULL if
 * not resolvable. The ONE place the enum-member gate and emitter agree, so a
 * dotted enum member cannot be accepted by one and mis-lowered by the other. */
const velo_ast_node_t *
enum_member_edecl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *base = n->a;
    /* The checker's stamp first: a folded module const's value (`E.Y` read as
     * `m.D`) names its enum from the const's module, not the reader's. */
    if (n->resolved_decl != NULL &&
        n->resolved_decl->kind == VELO_AST_ENUM_DECL) {
        return n->resolved_decl;
    }
    if (base->kind == VELO_AST_ATTR && base->a->kind == VELO_AST_IDENT) {
        /* `module.Enum.MEMBER` — resolve Enum in the module the inner base
         * names, by mod_id (a dotted enum is not flat-visible). */
        int from =
            cg_dotted_base_module(cg, mod, base->a->text, base->a->text_len);
        if (from < 0) {
            return NULL;
        }
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind == VELO_AST_ENUM_DECL && d->mod_id == from &&
                d->text_len == base->text_len &&
                memcmp(d->text, base->text, base->text_len) == 0) {
                return d;
            }
        }
        return NULL;
    }
    return find_enum_by_name(cg, mod, base->text, base->text_len);
}

/* The method (or protocol method signature) named @p name in @p decl's method
 * container (decl->b), or NULL. A struct providing the slot satisfies that slot
 * of a protocol; the returned node's params drive dispatch + arg coercion. */
const velo_ast_node_t *
method_of(const velo_ast_node_t *decl, const char *name, uint32_t len)
{
    if (decl == NULL || decl->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < decl->b->items.count; i++) {
        const velo_ast_node_t *m = decl->b->items.items[i];
        if (m->text_len == len && memcmp(m->text, name, len) == 0) {
            return m;
        }
    }
    return NULL;
}

/* The concrete-struct METHOD a CALL resolves to (`recv.m(args)` on a value
 * receiver), with its owner struct, or NULL. The sync-call-to-async family's
 * SIBLING of callee_task_decl — deliberately NOT a widening of it: every
 * method call would otherwise start resolving as a task and the sync call
 * path would change underneath (a known trap). Excludes a
 * module-member ATTR (a dotted task call, callee_task_decl's job), a
 * PROTOCOL receiver (its calls dispatch at runtime; a spawn target must be
 * one concrete body), and any call the checker did not annotate with a
 * receiver-struct index (aux < 0). A generic owner cannot reach here: the
 * front end monomorphized every generic struct WITH methods into concrete
 * clones, and the annotation names the clone. */
/* The struct-or-enum OWNER a method CALL's receiver resolves to (its `->b`
 * holds the method the call names), or NULL — the shared half of
 * callee_method_decl (which layers the method lookup on top) and of the
 * native CALL emitter (which needs the owner ITSELF, to mangle its C name,
 * not the method callee_method_decl would already look up for it: passing
 * the method where an owner is expected mangles `<method>___S___<method>`
 * instead of `<Owner>___S___<method>` — exactly the bug this split avoids
 * reintroducing). Excludes a module-member ATTR and a PROTOCOL receiver (its
 * calls dispatch at runtime, so it names no static owner). */
const velo_ast_node_t *
callee_method_owner_decl(const cg_t *cg, const velo_ast_node_t *call)
{
    if (call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->kind != VELO_AST_ATTR ||
        call->a->aux == VELO_AST_ATTR_MODULE_MEMBER) {
        return NULL;
    }
    const velo_ast_node_t *recv = call->a->a;
    if (recv == NULL || ctype_of(recv) == CT_PROTOCOL) {
        return NULL;
    }
    if (ctype_of(recv) == CT_ENUM) {
        /* An ENUM call is never annotated with a struct index —
         * the checker's annotate() loop is TY_STRUCT-only — and an enum is
         * never monomorphized, so its recorded type's decl pointer IS the
         * one true declaration; nominal_decl reads exactly that. */
        return recv->rtype != NULL ? nominal_decl(recv->rtype) : NULL;
    }
    return call->aux >= 0 ? struct_by_index(cg, call->aux) : NULL;
}

/* The concrete-struct METHOD a CALL resolves to (`recv.m(args)` on a value
 * receiver), with its owner struct, or NULL. The sync-call-to-async family's
 * SIBLING of callee_task_decl — deliberately NOT a widening of it: every
 * method call would otherwise start resolving as a task and the sync call
 * path would change underneath (a known trap). Excludes a
 * module-member ATTR (a dotted task call, callee_task_decl's job), a
 * PROTOCOL receiver (its calls dispatch at runtime; a spawn target must be
 * one concrete body), and any call the checker did not annotate with a
 * receiver-struct index (aux < 0) — UNLESS the receiver is an enum,
 * which is never annotated that way at all (see
 * callee_method_owner_decl). A generic owner cannot reach here: the front end
 * monomorphized every generic struct WITH methods into concrete clones, and
 * the annotation names the clone. */
const velo_ast_node_t *
callee_method_decl(const cg_t *cg, const velo_ast_node_t *call)
{
    const velo_ast_node_t *owner = callee_method_owner_decl(cg, call);
    return owner == NULL ? NULL
                         : method_of(owner, call->a->text, call->a->text_len);
}

/* Task OR method — the resolver the whole sync-call-to-async family shares
 * (shape test, admissibility ruling, and both lowering arms), so the gate and
 * the emitter cannot disagree about which declaration a call targets. */
const velo_ast_node_t *
callee_async_target_decl(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = callee_task_decl(cg, mod, call);
    return d != NULL ? d : callee_method_decl(cg, call);
}

/* Is this name already in the set? (a dedup check; also used to keep generated
 * loop temporaries from clashing with a user local). */
static bool
name_defined(const char *const *names, size_t count, const char *text,
             uint32_t len)
{
    for (size_t i = 0; i < count; i++) {
        if (strlen(names[i]) == len && memcmp(names[i], text, len) == 0) {
            return true;
        }
    }
    return false;
}

bool
local_seen(const local_set_t *s, const char *text, uint32_t len)
{
    return name_defined((const char *const *)s->names, s->count, text, len);
}

void
local_add(local_set_t *s, const char *text, uint32_t len)
{
    if (local_seen(s, text, len)) {
        return;
    }
    if (s->count == s->cap) {
        size_t cap = s->cap == 0 ? 8 : s->cap * 2;
        char **grown = (char **)realloc((void *)s->names, cap * sizeof *grown);
        if (grown == NULL) {
            return; /* best-effort; a missed entry only re-declares a var */
        }
        s->names = grown;
        s->cap = cap;
    }
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, text, len);
    copy[len] = '\0';
    s->names[s->count++] = copy;
}

void
local_set_free(local_set_t *s)
{
    for (size_t i = 0; i < s->count; i++) {
        free(s->names[i]);
    }
    free((void *)s->names);
}

/* Collect the names a match pattern binds (a capture, or the captures nested in
 * a struct / sequence / mapping sub-pattern, or in an or-pattern's
 * alternatives, which all bind the same names) as function locals. */
static void
collect_pattern_captures(const velo_ast_node_t *pat, local_set_t *out)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_CAPTURE:
    case VELO_AST_PAT_STRUCT:
        if (pat->aux == VELO_AST_PAT_CAPTURE) {
            local_add(out, pat->text, pat->text_len);
        }
        /* STRUCT also binds its positional sub-patterns. */
        if (pat->aux == VELO_AST_PAT_STRUCT) {
            for (size_t i = 0; i < pat->items.count; i++) {
                collect_pattern_captures(pat->items.items[i], out);
            }
            /* a variant pattern's binding of the matched object */
            collect_pattern_captures(pat->b, out);
        }
        return;
    case VELO_AST_PAT_SEQUENCE:
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            collect_pattern_captures(pat->items.items[i], out);
        }
        return;
    case VELO_AST_PAT_MAPPING:
        /* items alternate key expr, value pattern; captures live in the values.
         */
        for (size_t i = 1; i < pat->items.count; i += 2) {
            collect_pattern_captures(pat->items.items[i], out);
        }
        return;
    default:
        return;
    }
}

/* The loop var(s) of comprehension @p root, its nested element chain's, and
 * those of every comprehension its element builds ahead (cg_comp_hoists):
 * each is a function local under its renamed spelling. */
static void
collect_comp_vars(local_set_t *out, const velo_ast_node_t *root)
{
    for (const velo_ast_node_t *c = cg_comp_of(root, NULL); c != NULL;
         c = cg_comp_of(c->a, NULL)) {
        local_add(out, c->text, c->text_len);
        if (cg_comp_of(c->a, NULL) == NULL) {
            const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
            int nh = cg_comp_elem_hoists(c, hs);
            for (int i = 0; i < nh; i++) {
                collect_comp_vars(out, hs[i]);
            }
        }
    }
}

/* Collect every name @p node's subtree binds into @p out (a COLLECTOR:
 * structured recursion into the children that carry function-scope bindings,
 * plus the comprehension-binder / WITH / MATCH / SELECT cases). The
 * binding-form set here is the same one the shared PREDICATE
 * `velo_ast_subtree_writes_name` (ast.h) walks — a new binding form must be
 * taught to both, or a mutation slips past the loop-var-immutability / coop-for
 * bound-stability checks, or a bound name is left undeclared. (The two
 * intentionally differ in RECURSION shape: the predicate descends the whole
 * tree; this collector stops at scope boundaries like a lambda body.) */
void
collect_locals(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node,
               local_set_t *out)
{
    if (node == NULL) {
        return;
    }
    switch (node->kind) {
    case VELO_AST_MATCH:
        /* Each arm binds its pattern's captures and runs a body block. */
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            collect_pattern_captures(arm->a, out);
            collect_locals(cg, mod, arm->c, out);
        }
        return;
    case VELO_AST_BLOCK:
        for (size_t i = 0; i < node->items.count; i++) {
            collect_locals(cg, mod, node->items.items[i], out);
        }
        return;
    case VELO_AST_DEFER:
        /* A defer body is a block context like every other one here, and its
         * locals are FUNCTION locals. Hoisting is not a preference: the body
         * re-lowers at EVERY exit edge, so a declaration emitted in place would
         * appear once per edge in the same C scope. Declaring once at the top
         * and assigning per edge is the only shape that works — which is why
         * the emitter already emits the bare `k = 5;` and depends on someone
         * else having declared `k`.
         *
         * PAIRED WITH visit_stmt_bindings' DEFER arm, which types what this
         * one names — see there for why splitting them is worse than having
         * neither. */
        collect_locals(cg, mod, node->b, out);
        return;
    case VELO_AST_LET:
        local_add(out, node->text, node->text_len);
        /* A comprehension's loop var LEAKS into the function scope (Python-2
         * style, matching the interpreter), so it is a function local too — not
         * block-scoped to the comprehension. A NESTED comp's var (XG2)
         * leaks IDENTICALLY — the VM shares ONE slot (review-verified:
         * `[[n for n in range(n)] …]` with n=3 yields lens 3,2,1 and a
         * final n==0), so every level of the element chain hoists; the
         * first cut block-scoped the inner var and shipped two silent
         * divergences and a UB read. */
        if (node->b != NULL && cg_comp_of(node->b, NULL) != NULL) {
            collect_comp_vars(out, node->b);
        }
        return;
    case VELO_AST_ASSIGN:
        if (node->a->kind == VELO_AST_IDENT) {
            local_add(out, node->a->text, node->a->text_len);
        }
        /* A comprehension's loop var is hoisted as a function local under its
         * renamed `w___C___<n>` spelling (so it is no other
         * local's, never a leak into the task's scope) — for a plain
         * `x = [… for w …]` ASSIGN as much as for a LET (below); the
         * nested chain hoists too (see the LET arm). */
        if (node->b != NULL && cg_comp_of(node->b, NULL) != NULL) {
            collect_comp_vars(out, node->b);
        }
        return;
    case VELO_AST_FOR:
        local_add(out, node->text, node->text_len);
        /* A multi-target `for k, v in d` binds its extra targets too. */
        for (size_t i = 0; i < node->items.count; i++) {
            local_add(out, node->items.items[i]->text,
                      node->items.items[i]->text_len);
        }
        /* an inline comprehension as the ITERABLE itself hoists
         * its own (renamed) loop var(s) as function locals too — the same
         * nested- chain walk the LET/ASSIGN arms above already do for a BOUND
         * comprehension, needed here for the same reason (the VM binds
         * the renamed var to a slot of its own the same way): the hoisted temp
         * this iterable now builds into (hoist_comprehension_stmt) still runs
         * the comprehension's own loop, whose var is otherwise never declared
         * anywhere. */
        if (node->b != NULL && cg_comp_of(node->b, NULL) != NULL) {
            collect_comp_vars(out, node->b);
        }
        /* A resumable `for`'s SYNTHETIC persisted temps (the K-role index of
         * an indexed loop, the STOP-role bound of a computed range) are NOT
         * collected here: this collector also serves the SYNC emitters, where
         * the same loop lowers as a plain C loop that never reads them, so a
         * declared temp was a fatal -Werror=unused-variable (a
         * send-only task counts as parking but lowers sync). The one minting
         * site is collect_resumable_loop_temps (codegen_async.c), keyed on
         * loop_lowers_resumable, called by collect_async_locals only. */
        collect_locals(cg, mod, node->c, out);
        return;
    case VELO_AST_IF:
        collect_locals(cg, mod, node->b, out);
        collect_locals(cg, mod, node->c, out);
        return;
    /* WHILE shares WITH's body below by coincidence of shape (b = the
     * one sub-block), not by copy-paste — the deleted TRY arm once sat
     * between them. */
    // NOLINTNEXTLINE(bugprone-branch-clone)
    case VELO_AST_WHILE:
        collect_locals(cg, mod, node->b, out);
        return;
    case VELO_AST_WITH:
        /* A Domain scope's binds are function locals like any other (the
         * checker's scope is flat). Missing this case was a native-lowering
         * HOLE: a name bound ONLY inside the Domain block never entered the
         * rebinding gate's name loop (task_inst_is_native probes the names
         * this function collects), so `x: int = await f1` then
         * `x: List[int] = await f2` was accepted and the emitter declared x
         * from the first binding — uncompilable C when x was used, and a
         * silent pointer-width copy that skipped the list deep-copy when it
         * was not. (The async emitter itself is unaffected: it gathers a
         * Domain block's binds in collect_async_locals, and a SYNC task
         * cannot contain a WITH.) */
        collect_locals(cg, mod, node->b, out);
        return;
    case VELO_AST_TRANSACTION:
        /* A transaction body's binds stay visible after it (§4.2 rule 2);
         * PAIRED WITH visit_stmt_bindings' TRANSACTION arm. */
        collect_locals(cg, mod, node->b, out);
        return;
    case VELO_AST_SELECT:
        /* Each case or recv arm binds its capture (a persisted local) and
         * runs a body block; a timeout arm has only the body. */
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            if ((arm->kind == VELO_AST_CASE ||
                 arm->kind == VELO_AST_RECV_ARM) &&
                arm->text_len > 0) {
                local_add(out, arm->text, arm->text_len);
            }
            collect_locals(cg, mod, arm->b, out);
        }
        return;
    case VELO_AST_RETURN:
        /* `return [comp]` — a bare RETURN otherwise binds
         * nothing (its value is just an expression), so this is the one
         * shape that needs a case here at all: the comprehension's own
         * loop var(s) are hoisted (renamed) exactly like a bound one's
         * (the LET/ASSIGN/FOR arms above), needed for the same reason —
         * the hoisted temp this return now builds into
         * (hoist_comprehension_stmt) still runs the comprehension's own
         * loop. */
        if (node->a != NULL && cg_comp_of(node->a, NULL) != NULL) {
            collect_comp_vars(out, node->a);
        }
        return;
    case VELO_AST_EXPR_STMT:
        /* A print() argument's comprehension built ahead (cg_comp_hoists). */
        if (node->a != NULL && call_is_print(cg, mod, node->a)) {
            const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
            int nh = cg_comp_hoists(
                (const velo_ast_node_t *const *)node->a->items.items,
                node->a->items.count, hs);
            for (int i = 0; i < nh; i++) {
                collect_comp_vars(out, hs[i]);
            }
        }
        /* A bulk call's comprehension source (stmt_hoisted_comp_src): its
         * loop var(s) hoist like a bound comprehension's. */
        if (node->a != NULL && node->a->kind == VELO_AST_CALL &&
            node->a->items.count == 2 &&
            cg_comp_of(node->a->items.items[1], NULL) != NULL) {
            collect_comp_vars(out, node->a->items.items[1]);
        }
        return;
    default:
        return;
    }
}

/* Reject anything outside the v1 parameter shape (plain positional). */
static bool
params_supported(cg_t *cg, const velo_ast_node_t *task)
{
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->aux != VELO_AST_PARAM_NORMAL || p->op == VELO_TOK_STAR ||
            p->b != NULL) {
            cg_fail(cg, p, VELO_CG_UNSUPPORTED,
                    "only plain positional parameters are supported by the C "
                    "backend");
            return false;
        }
    }
    return true;
}

/* Write comment-body text, splitting BOTH C comment delimiters — source text is
 * arbitrary and a docstring may contain either. A star-slash would end the
 * generated comment early, which is broken C; a slash-star nests an opener
 * inside it, which is legal C but warns under -Wcomment, and generated code is
 * meant to compile as cleanly as hand-written code. The split is judged on
 * what was WRITTEN, so a run that overlaps (a glob's
 * slash-star-star-slash-star) cannot rejoin one.
 *
 * A LINE SPLICE could rejoin one too, before the comment is ever seen: a
 * compiler reads a lone CR as a line end and a backslash (or the trigraph
 * `??/`, live under -std=c11) before a line end as a splice, so `*\<CR>/`
 * is a star-slash and the rest of the line compiles as C. So a control byte
 * (a tab aside) is written as a space, a backslash with only blanks after it
 * likewise, and a `?` after a `?` is spaced off, so no trigraph forms. */
static void
emit_comment_body(cg_t *cg, const char *text, uint32_t len)
{
    char prev = '\0';
    for (uint32_t i = 0; i < len; i++) {
        unsigned char u = (unsigned char)text[i];
        char c = (char)((u < 0x20 && u != '\t') || u == 0x7f ? ' ' : u);
        if (c == '\\') {
            uint32_t j = i + 1;
            while (j < len && ((unsigned char)text[j] <= 0x20 ||
                               (unsigned char)text[j] == 0x7f)) {
                j++;
            }
            if (j == len) {
                c = ' ';
            }
        }
        if ((prev == '*' && c == '/') || (prev == '/' && c == '*') ||
            (prev == '?' && c == '?')) {
            fputc(' ', cg->out);
        }
        fputc(c, cg->out);
        prev = c;
    }
}

void
emit_source_comment(cg_t *cg, const char *text, uint32_t len)
{
    uint32_t i = 0;
    while (i < len) {
        /* Skip a line's leading indentation up to its `#`. */
        while (i < len && text[i] != '#' && text[i] != '\n') {
            i++;
        }
        if (i < len && text[i] == '#') {
            i++; /* the `#` */
            if (i < len && text[i] == ' ') {
                i++; /* one following space */
            }
            uint32_t start = i;
            while (i < len && text[i] != '\n') {
                i++;
            }
            emit_indent(cg);
            fputs("/* ", cg->out);
            emit_comment_body(cg, text + start, i - start);
            fputs(" */\n", cg->out);
        }
        if (i < len && text[i] == '\n') {
            i++;
        }
    }
}

/* Bounds of the next line of a docstring body, starting at @p *pos: [*ls, *le),
 * with the line's trailing whitespace already trimmed off. Advances @p *pos
 * past the newline, so a caller walks the body one line per call. */
static void
doc_line_bounds(const char *body, uint32_t len, uint32_t *pos, uint32_t *ls,
                uint32_t *le)
{
    *ls = *pos;
    while (*pos < len && body[*pos] != '\n') {
        (*pos)++;
    }
    uint32_t end = *pos;
    while (end > *ls && (body[end - 1] == ' ' || body[end - 1] == '\t' ||
                         body[end - 1] == '\r')) {
        end--;
    }
    *le = end;
    if (*pos < len) {
        (*pos)++; /* the newline */
    }
}

/* Emit a declaration's docstring (@p doc / @p doc_len: the source lexeme,
 * quotes included) as the C comment above whatever is emitted next — so what
 * the author wrote about a task or a struct survives into the generated code,
 * where it is the only documentation a reader of the C has.
 *
 * @p lead, when non-NULL, is a single line put FIRST inside the same comment,
 * naming what is being documented. It is for the declarations whose docstring
 * has nothing of its own to sit above — a `protocol` (whose C surface is a
 * group of dispatch helpers), a `type` sum and a `const` (which lower to no C
 * at all) — where a bare comment would read as documenting whatever happens to
 * follow it. A lead alone is not documentation: nothing is emitted for a
 * declaration with no docstring, lead or not.
 *
 * A multi-line `"""…"""` docstring is REFLOWED into the C block-comment shape
 * rather than pasted in: the continuation lines are dedented (their indentation
 * is an artefact of where the declaration sat in the .velo source, and is
 * nonsense at C's top level), blank lines at either end are dropped (a closing
 * `"""` on its own line leaves one), and each line gets its own ` * `. The
 * generated C then reads as though the comment had been written there by hand —
 * which is the whole point of this backend.
 *
 * Two passes over the text, so a docstring of any length is emitted whole: the
 * first measures (the common indent, and which lines are the first and last
 * with anything on them), the second writes. Nothing is emitted for a missing,
 * empty, or all-whitespace docstring. */
static void
emit_doc_comment_lead(cg_t *cg, const char *lead, const char *doc,
                      uint32_t doc_len)
{
    if (doc == NULL || doc_len <= 2) {
        return;
    }
    /* Strip the quotes. A docstring is ALWAYS triple-quoted — the parser
     * rejects any other form (see docstring_ok in parser.c), so this is not a
     * guess. */
    const uint32_t q = 3;
    if (doc_len <= 2 * q) {
        return;
    }
    const char *body = doc + q;
    uint32_t len = doc_len - 2 * q;

    uint32_t nlines = 1;
    for (uint32_t j = 0; j < len; j++) {
        if (body[j] == '\n') {
            nlines++;
        }
    }

    /* Pass 1 — measure. The first line starts right after the opening quotes,
     * so it carries no indentation and does not constrain the common indent. */
    uint32_t indent = UINT32_MAX;
    uint32_t first = 0;
    uint32_t last = 0;
    bool any = false;
    uint32_t pos = 0;
    for (uint32_t k = 0; k < nlines; k++) {
        uint32_t ls = 0;
        uint32_t le = 0;
        doc_line_bounds(body, len, &pos, &ls, &le);
        if (le == ls) {
            continue; /* blank: neither content nor indentation */
        }
        if (!any) {
            first = k;
            any = true;
        }
        last = k;
        if (k > 0) {
            uint32_t ws = ls; /* not `lead` — that is this function's parameter
                               */
            while (ws < le && (body[ws] == ' ' || body[ws] == '\t')) {
                ws++;
            }
            if (ws - ls < indent) {
                indent = ws - ls;
            }
        }
    }
    if (!any) {
        return; /* nothing but whitespace */
    }
    if (indent == UINT32_MAX) {
        indent = 0;
    }

    /* Pass 2 — write. The lead opens the comment when there is one, so the
     * docstring's own first line is then an ordinary ` * ` line and the
     * one-line shortcut below does not apply. */
    if (lead != NULL) {
        fputs("/* ", cg->out);
        emit_comment_body(cg, lead, (uint32_t)strlen(lead));
        fputs("\n *\n", cg->out);
    }
    pos = 0;
    for (uint32_t k = 0; k < nlines; k++) {
        uint32_t ls = 0;
        uint32_t le = 0;
        doc_line_bounds(body, len, &pos, &ls, &le);
        if (k < first || k > last) {
            continue;
        }
        uint32_t drop = k == 0 ? 0 : indent;
        if (drop > le - ls) {
            drop = le - ls;
        }
        const char *text = body + ls + drop;
        uint32_t tlen = le - ls - drop;
        if (first == last && lead == NULL) { /* one line stays one line */
            fputs("/* ", cg->out);
            emit_comment_body(cg, text, tlen);
            fputs(" */\n", cg->out);
            return;
        }
        fputs(k == first && lead == NULL ? "/* " : (tlen > 0 ? " * " : " *"),
              cg->out);
        emit_comment_body(cg, text, tlen);
        fputc('\n', cg->out);
    }
    fputs(" */\n", cg->out);
}

/* The common case: a docstring above the declaration it describes, with no
 * lead — see emit_doc_comment_lead. */
void
emit_doc_comment(cg_t *cg, const char *doc, uint32_t doc_len)
{
    emit_doc_comment_lead(cg, NULL, doc, doc_len);
}

/* The docstring of a declaration @p d that HAS no C declaration to sit above:
 * emitted under a lead line `<what> <module>.<name> (<why>)`, so the comment
 * says which declaration it documents — what FOLLOWS it is unrelated (a
 * prototype, a typedef, the next label), and a C block comment otherwise reads
 * as describing what comes next. @p what is the source keyword (`protocol`,
 * `type`, `const`) and @p why says in one clause what became of the
 * declaration in the C.
 *
 * The name is module-qualified exactly as an emitted C symbol is
 * (user_name_parts): two modules may each declare a `const LIMIT`, and two
 * identical labels would name neither. A name long enough to fill the buffer
 * truncates — the label is prose, and the docstring below it is the content.
 *
 * Nothing is emitted for an undocumented declaration: the lead is a label for
 * a docstring, not a note in its own right. (The early return only saves the
 * snprintf — the lead is written in emit_doc_comment_lead's second pass, after
 * its own guards, so it can never be left dangling without a comment body.) */
void
emit_decl_doc_label(cg_t *cg, const velo_ast_node_t *d, const char *what,
                    const char *why)
{
    if (d->doc == NULL) {
        return;
    }
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts_dotted(cg, d, &mod, &modlen, &name, &namelen);
    char lead[160];
    if (mod != NULL) {
        snprintf(lead, sizeof lead, "%s %.*s.%.*s (%s)", what, (int)modlen, mod,
                 (int)namelen, name, why);
    } else {
        snprintf(lead, sizeof lead, "%s %.*s (%s)", what, (int)namelen, name,
                 why);
    }
    emit_doc_comment_lead(cg, lead, d->doc, d->doc_len);
    /* A blank line after it, like every other top-level item this emitter
     * writes — without one the label runs into whatever is emitted next. */
    fputc('\n', cg->out);
}
