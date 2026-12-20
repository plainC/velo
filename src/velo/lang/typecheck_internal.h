/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_internal.h
 * @brief Private seam between the checker's translation units.
 *
 * Shared by the checker's TU family: typecheck.c (the two-pass driver) and
 * its split -- typecheck_record.c (the projection onto velo_lang_type_t and
 * the recorded-type arena), typecheck_audit.c (the Debug stamp audit),
 * typecheck_types.c (type algebra) with typecheck_types_diag.c
 * (spelling, diagnostics, assignability), typecheck_types_lookup.c
 * (declaration lookups) and typecheck_types_proto.c (hashability, protocol
 * satisfaction, join), typecheck_annot.c (annotations) with
 * typecheck_annot_reach.c (task-boundary reach walks) and
 * typecheck_annot_subst.c (generic type unification/substitution),
 * typecheck_sym.c (the per-task symbol table), typecheck_sig.c
 * (signature-driven calls: constants, constructors, @native calls) with
 * typecheck_sig_inst.c (generic instantiation records) and typecheck_sig_call.c
 * (task-signature call binding, method rewrites), typecheck_call.c
 * (check_call, with its tensor / method / builtin satellites),
 * typecheck_expr.c (expression checking, with its ops / literal satellites)
 * and typecheck_stmt.c (statement checking, with its assign / pattern / flow
 * satellites) -- plus typecheck_meta.c /
 * typecheck_meta_fold.c (the `@` meta expansion forms -- @typeof/@typename/
 * @has_field/@has_method/@if/@for), typecheck_macro.c (the macro system's
 * template tier S2 and entry points) with typecheck_macro_procedural.c (S3) and
 * typecheck_macro_item.c (S4), typecheck_decl.c (generic monomorphization) with
 * typecheck_decl_extern.c (@extern/@native/exported-task boundary rules),
 * typecheck_decl_task.c (task signatures, definite-return) and
 * typecheck_decl_struct.c (struct fields/alignment/methods), typecheck_derive.c
 * (`@derive` struct-method synthesis) with typecheck_derive_iter.c,
 * typecheck_derive_pfor.c and typecheck_derive_refine.c (`@derive[iter]`, the
 * parallel-for desugar, refinement-constructor synthesis),
 * and typecheck_flow.c (snapshots and every edge operation over the per-name
 * flow facts, whose table is typecheck_flow.h).
 * The decl, effects, derive and frozen families declare their cross-file
 * functions in typecheck_{decl,effects,derive,frozen}.h and the error-union
 * rules in typecheck_errunion.h, each of which includes this header.
 * Like core's sync.h/thread.h it lives in src/, is included as
 * "velo/lang/typecheck_internal.h", and must never appear in a public
 * header.
 */

#ifndef VELO_LANG_TYPECHECK_INTERNAL_H
#define VELO_LANG_TYPECHECK_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/crossing.h" /* velo_lang_cross_edge_t, velo_lang_cross_row_t */
#include "velo/lang/diag.h"
#include "velo/lang/dtype.h"
#include "velo/lang/lang_limits.h"
#include "velo/lang/lexer.h" /* VELO_LANG_MAX_INDENT (Domain-name stack bound) */
#include "velo/lang/native.h" /* velo_lang_native_t (check_native_call) */
#include "velo/lang/type.h"   /* velo_lang_type_kind_t (tc_project_kind) */
#include "velo/lang/typecheck.h" /* velo_lang_typeinfo_t (opaque, pointer fields only) */
#include "velo/lang/typecheck_flow.h" /* TC_FLOW_FACTS (sym_flow_t) */
#include "velo/lang/typecheck_index.h" /* tc_nameidx_t, tc_ptrmap_t, tc_alias_t */
#include "velo/lang/vm.h" /* velo_lang_program_t (tc_t's compiled macro subprogram) */
#include "velo/macros.h" /* VELO_THREAD_LOCAL (tc_fx_probing) */
#include "velo/types.h"  /* velo_error_code_t */

/* The language's value kinds, plus TY_ANY = "unknown / unchecked". */
typedef enum {
    TY_ANY,
    TY_INT,
    TY_FLOAT,
    TY_BOOL,
    TY_CHAR, /* a Unicode scalar value (code point); str stays UTF-8 bytes */
    TY_NONE,
    TY_LIST,
    TY_FUTURE,
    TY_STRUCT,
    TY_STRING,
    TY_PROTOCOL, /* an interface: any struct that structurally satisfies it */
    TY_SUM,      /* a nominal tagged union: one of a fixed set of variant
                    structs (`type X = A | B`); sdecl = its SUM_DECL node */
    TY_DICT,     /* a key->value map (hashable_key_ok keys) */
    TY_SET,      /* a set of unique hashable_key_ok elements */
    TY_ENUM,     /* a named set of int constants (a distinct type) */
    TY_CHAN,     /* a task-to-task channel (see chan_elem_boundary_ok) */
    TY_TUPLE,    /* a fixed-arity, immutable product type: one static type per
                    position (elems/nelems), heterogeneity welcome (VM runtime
                    = a tagged list; native = declines until its flat repr) */
    TY_RANGE,    /* a lazy immutable integer sequence (range(...)) */
    TY_FILE,     /* a cooperative read handle (open(...)/stdin()) */
    TY_SOCKET,   /* an AF_UNIX socket handle (connect(...)/listen(...)) */
    TY_FUNC,     /* an (opaque) function value: a lambda or a task-as-value */
    TY_VAR,      /* a generic type parameter (`T`); sdecl = its IDENT node */
    TY_ERRUNION, /* a fallible result (`T ! E1 | E2`, docs/lang/error-model.md):
                    elem = the ok type; sdecl = the error decl (the single
                    error STRUCT_DECL, or a synthesized anonymous SUM_DECL
                    over several). Appended last, the SUM/CHAR convention. */
    TY_ARRAY,    /* THE ARRAY/TENSOR FAMILY: a dense raw
                    storage block of rank >= 1. `dtype` is the STORAGE format,
                    `ndim`/`dims` the SHAPE. `Array[F32, 8]` is the rank-1
                    spelling of `Tensor[F32, [8]]` — one kind, one descriptor,
                    one runtime object. elem/key stay NULL — see the
                    descriptor's own note on why the value parameter is not
                    reusing them. */
    TY_BYTES,    /* an immutable byte string (`bytes`, docs/bytes-design.md
                    DEC-B-1): a str at run time, a distinct STATIC kind only
                    (the char precedent); str and bytes never convert. */
    TY_SHARED_DICT, /* shared Dict[K, V] (key, elem): typecheck_shared.c */
    TY_SHARED_SET,  /* shared Set[T] (elem) */
    TY_SHARED_LIST, /* shared List[T] (elem) */
    TY_OPTIONAL,    /* `T | None` over a by-value payload (elem = T,
                       docs/optional-design.md). A struct / sum / protocol
                       payload never mints one: `P | None` IS `P`. */
    TY_SERVED_DICT  /* served Dict[K, V] (key, elem): typecheck_served.c.
                       A DISTINCT kind, not a shared one (tc_kind_is_shared
                       is false). Appended last. */
} ty_kind_t;

/* A type: a base kind, plus — for the container kinds — its FULL element / key
 * types (recursive, so `List[List[int]]` / `List[Point]` /
 * `Dict[str,List[int]]` keep their nesting), or (for TY_STRUCT / TY_PROTOCOL /
 * TY_ENUM) the declaration. @c elem / @c key are pooled pointers (see
 * tc_t.type_pool); NULL means an untyped element/key (the permissive wildcard).
 */
typedef struct type_s type_t;
struct sig_s; /* function signature (defined below); TY_FUNC points at one */
struct type_s {
    /* Pointer members first, the two 4-byte members together at the end —
     * clang-analyzer's optimal padding for the 5-pointer + kind + nelems
     * layout (every constructor uses designated initializers, so member
     * order is behavior-neutral). */
    /* TY_LIST/TUPLE/SET/CHAN element, TY_DICT value; also a generic TY_STRUCT's
     * first type argument (`Box[int]`); NULL = untyped. */
    const type_t *elem;
    /* TY_DICT key; also a generic TY_STRUCT's second type argument
     * (`Pair[K, V]`); NULL = untyped. */
    const type_t *key;
    const velo_ast_node_t *sdecl; /* TY_STRUCT/PROTOCOL/ENUM decl; TY_VAR: the
                                     type parameter's IDENT node */
    /* A REFINEMENT's declaration (`type Pos = int where …`), or NULL
     * for every ordinary type.
     *
     * THE KIND STAYS THE BASE'S. A refinement is ERASED — it has its base's
     * representation and its base's `kind` — so every existing `case TY_INT:`
     * in both backends, every gate and every emitter goes on seeing an int and
     * needs no arm. Only the checker knows the difference, and only where it
     * asks: velo_lang_type_eq's twin here (nominal identity) and assignable()
     * (one-directional widening).
     *
     * A SEPARATE FIELD, not sdecl reused. sdecl is NULL for TY_INT and looks
     * free, but typecheck.c has ~198 sdecl reads and a single one that does not
     * establish the kind first would read a REFINE_DECL as a STRUCT_DECL. Eight
     * bytes in a compile-time-only struct buys that whole class away.
     *
     * The public descriptor carries it only as velo_lang_type_t.refine, which
     * the checker's struct-clone repoint pass alone reads (a Box[Pos] and a
     * Box[int] are two clones); velo_lang_type_eq ignores it and no backend
     * reads it, so the backends are still told `int`. */
    const velo_ast_node_t *refine;
    /* TY_FUNC: the function signature (param + return types). NULL = the opaque
     * `Func` (calls yield any) — the gradual-typing escape hatch. Borrowed: a
     * pooled sig (intern_sig) or a task's own sig table entry (task-as-value).
     */
    const struct sig_s *sig;
    /* TY_TUPLE: the per-position element types (fixed arity, nelems >= 1; a
     * pooled array, see tc_t.elems_pool). For a tuple, `elem` above holds THE
     * UNIFORM element — set only when every position is the same type, NULL
     * when heterogeneous — so the elem-reading seams (iteration, a variable
     * index, the list-shaped native lowering) keep working for uniform tuples
     * and see an explicit "no single element" for heterogeneous ones. A NULL
     * `elems` with nelems == 0 is the degraded/untyped tuple (error paths). */
    const type_t *const *elems;
    /* TY_ARRAY: the SHAPE — one extent per axis, or VELO_LT_ARRAY_DYNAMIC (-1)
     * at a rank-1 array's single axis (the `Array[T]` spelling). Only the first
     * `ndim` entries are meaningful. Its own slot — never `nelems`, never
     * `elem`/`key` — for the reason the public descriptor's twin field spells
     * out: elem/key are the slots a generic STRUCT's arguments already ride,
     * and the T1 census measured that reusing them is what makes a value
     * argument a descriptor rewrite.
     *
     * INLINE HERE and a pointer on the public descriptor, which is not an
     * inconsistency but the two sides' different constraints: this struct is
     * passed BY VALUE through several hundred checker signatures and lives in
     * the one TU that already includes the dtype leaf, so an inline vector
     * costs VELO_TENSOR_MAX_RANK words of stack and buys a pure `tensor_of`
     * with no pool and no OOM path; the public descriptor is heap-allocated
     * per node in a header fifteen files include, where the rank constant
     * would cost 861 preprocessed lines apiece (T2's measurement). */
    int64_t dims[VELO_TENSOR_MAX_RANK];
    /* TY_ARRAY, and only while a shape holds a VELO_LT_DIM_VAR extent:
     * the `[…]` parameter list those extents index, so a dimension
     * variable can be RENDERED BY ITS NAME. `Tensor[F32, [M, K]]` is the whole
     * point of the phase and a diagnostic that printed `Tensor[F32, [?, ?]]`
     * would throw away the only interesting half.
     *
     * CARRIED ON THE TYPE rather than looked up from a checker cursor because
     * `tn()` takes a type and nothing else, and the type outlives the scope
     * that made it (a signature's parameter types are read at every call site,
     * long after the declaration was resolved). NULL on every concrete type,
     * and cleared by subst_dims the moment the extents become constants — so a
     * non-NULL value here and a var-free shape cannot coexist. */
    const velo_ast_node_t *dimvars;
    ty_kind_t kind;
    uint32_t nelems;
    velo_dtype_t dtype; /* TY_ARRAY: the storage format. */
    /* TY_ARRAY: the rank, 1..VELO_TENSOR_MAX_RANK. Zero for every other kind,
     * so "is this an array type" never has to read `dims`. */
    uint8_t ndim;
    /* TY_ARRAY: WHERE THE BLOCK LIVES — a velo_lang_device_t id.
     * The inline twin of velo_lang_type_t's field, and it carries that
     * header's whole argument: HOST is 0, so every type_t literal in this file
     * (`{.kind = …}`, `scalar()`, `array_of`, `tensor_of`) already produces a
     * host type and only the two bracket resolvers ever write it. */
    uint8_t device;
    /* TY_FUTURE: spawned into a `Domain(isolate=True)`, so its child's fault
     * is contained and `await h ! TaskFault` may observe it. A join of two
     * futures ANDs it (type_join, flow_join_ty). Checker-only. */
    bool contained;
};

/* A solved type-parameter binding (its IDENT node -> concrete type).
 * Defined here (rather than down with the rest of generic-parameter
 * unification/substitution) because tc_t's binding-scratch pool
 * needs it by value, and tc_t is defined well before that section. */
typedef struct {
    const velo_ast_node_t *var;
    type_t bound;
} tvar_binding_t;

/* How deeply refinements may nest while RESOLVING one. A legitimate chain is
 * shallow (refining a refinement is rejected outright), so this only has to be
 * comfortably above "a refinement inside a container inside a refinement"; it
 * exists to bound the in-progress stack, not to express a language limit. */
#define VELO_TC_MAX_REFINE_DEPTH 32

/* The one refusal of an unannotated `__next__`, read where the method is
 * checked and where a `for` reaches it first. */
#define TC_NEXT_NEEDS_RETURN                                                   \
    "__next__ must declare its return type: `-> T` never ends, `-> T | "       \
    "None` ends on None"

#define TC_MAX_PARAMS 16
/* A tuple's maximum arity. Currently rides TC_MAX_PARAMS (the per-position
 * stack buffers are sized by it); a distinct name so the two limits are
 * separate decisions, not one constant worn twice. */
#define TC_MAX_TUPLE_ARITY TC_MAX_PARAMS

/* The tensor kernel methods, as the two "no such method" messages list them
 * (typecheck_call.c, typecheck_call_method.c): one list, so a new kernel is
 * named in both. */
#define TC_TENSOR_KERNEL_NAMES                                                 \
    "`matmul(b)`, `matmul_accel(b)`, `relu()`, `abs()`, `sum()`, `mean()`, "   \
    "`exp()`, "                                                                \
    "`log()`, `sigmoid()`, `tanh()`, `erf()`, `gelu()`, `softmax()`, "         \
    "`sqrt()`, `log2()`, `log10()`, `log1p()`, `expm1()`, `exp2()`, `sin()`, " \
    "`cos()`, `tan()`, `asin()`, `acos()`, `atan()`, `sinh()`, `cosh()`, "     \
    "`floor()`, `ceil()`, `trunc()`, `rsqrt()`, `square()`, `sign()`, "        \
    "`round()`, "                                                              \
    "`silu()`, `softplus()`, `layer_norm(g, b)`, `rms_norm(g)`, "              \
    "`take(ids)`, `max()`, `maximum(u)`, `minimum(u)`, "                       \
    "`argmax()`, "                                                             \
    "`top_k(k)`, `normalize()` and `tolist()`"

/* ONE occurrence of a dimension VARIABLE in a call's argument shapes: "the
 * `[…]` parameter at position @c var was seen as extent @c val, in axis
 * @c axis of task parameter @c param". Pure data — recorded by the argument
 * loop, DECIDED by resolve_value_gargs, which is the only place that sees them
 * all at once and therefore the only place that can name both sides of a
 * disagreement. Defined here (rather than down with check_task_sig_call)
 * because tc_t's dimocc-scratch pool needs it by value. */
typedef struct {
    int var;
    int64_t val;
    int param;
    uint8_t axis;
    const velo_ast_node_t *at; /* the argument expression, for the report */
} tc_dimocc_t;

/* TWO PER `[…]` POSITION, which is everything the resolver can read: the
 * occurrence that BINDS a variable, and the first that DISAGREES with it. A
 * third would report nothing a reader is not already told, and this buffer
 * must not sit directly in check_task_sig_call's frame, which is on the
 * recursive expression-checking path — the full (parameters x rank) bound
 * would add 4 KB to every nested call. It rides tc_t's
 * dimocc-scratch pool instead, for the same reason. */
#define TC_MAX_DIM_OCC (TC_MAX_PARAMS * 2)

/* Initial depth of tc_t's scratch pools: a `tvar_binding_t
 * [TC_MAX_PARAMS]` table is over 2 KiB (type_t alone is ~136 B, mostly the
 * inline `dims[VELO_TENSOR_MAX_RANK]` shape), so as a plain local it single-
 * handedly put every one of its ~10 call sites over the checker's per-frame
 * budget no matter how the rest of the function was split. tc_bindings_push/
 * _pop (defined by tvar_binding_t below) hand out one table at a time from a
 * pool owned by the check (typecheck_run; levels lazy), so the table
 * never rides the C stack at all. The level TABLE GROWS (doubling from this
 * size) on a push past its end: a call nested in a call's argument takes one
 * level per call, so a fixed 64 refused `f(f(...f(1)...))` 65 deep with a
 * false "out of memory". What bounds the depth is what bounds
 * the C stack -- the parser's nesting limit (VELO_LANG_MAX_NESTING) and the
 * recursion backstops of this file -- so a push now fails only on a real
 * allocation failure. */
#define TC_SCRATCH_INIT_DEPTH 64

/* Length of each tc_t.nodeptr_scratch pool entry -- matches
 * both VELO_LANG_MACRO_PURITY_MAX_VISITED and VELO_LANG_MACRO_REACHABLE_MAX
 * (256, defined later with the macro system), which is why this is a
 * plain literal rather than derived from either: it must be at least the
 * larger of the two, and MUST be checked (a static_assert lives beside
 * both #defines) if either ever grows past it. */
#define TC_NODEPTR_SCRATCH_LEN 256

/* The most distinct concrete instantiations one generic may be specialized
 * into — a generic TASK (the front-end clone cap; the post-pass in
 * typecheck_impl rejects more, or none) and, despite the name, a METHODLESS
 * generic STRUCT (record_struct_inst's count cap — those are not cloned; the
 * backends monomorphize them against tables sized by codegen's
 * VELO_CG_MAX_INSTS, which MUST equal this). The struct count is STRUCTURAL
 * (inst_type_same) — a conservative over-approximation of the backends'
 * native-ctype identity (arg_differs erases builtin containers), so a program
 * whose 65+ structural instantiations erase to fewer native specializations
 * is rejected here even though codegen could lower it; nothing that PASSES
 * can fail to emit, which is the direction that matters. */
#define TC_MAX_TASK_INSTS 64
/* How deep a type may nest at an instantiation — a BACKSTOP, and it is blunt:
 * it cannot tell a generic that recurses at an ever-bigger type (which never
 * stops) from an honest program that simply nests deeply. The corpus already
 * reaches 18 (17 nested lists, from 17 independent call sites), so this must
 * stay clear of what a real program plausibly writes, and its message must not
 * accuse a terminating program of looping. The SHARP discriminator is the
 * growth chain below; this stays as defense in depth. */
#define TC_MAX_INST_DEPTH 32
/* The sharp polymorphic-recursion discriminator: how many times one decl may
 * be re-instantiated at a STRICTLY BIGGER type along a single instantiation
 * ANCESTRY (the chain of clones whose checking led here). Runaway recursion —
 * f(x) calling f([x]) — grows by one step EVERY round and hits this fast; an
 * honest deep nesting from independent call sites has chain length 0, and a
 * deliberate `@if`-guarded growth (wrap(x) -> wrap([x]) whose bigger clone
 * takes the non-recursive arm) uses 1. NOT 1 or 2, because bounded multi-step
 * growth is legal — the cap only has to be small enough that a runaway fails
 * as itself, not as a baffling depth/count overflow 30 clones later. */
#define TC_MAX_GROWTH_STEPS 8
/* How deeply for/while loops may nest while checking one body — bounds
 * tc_t::loops[]. The language limit VELO_LANG_LIMIT_LOOP_DEPTH, the cap the
 * VM compiler's co->loops[] array uses too (asserted below). */
#define TC_MAX_LOOP_DEPTH 32
_Static_assert(TC_MAX_LOOP_DEPTH == VELO_LANG_LIMIT_LOOP_DEPTH &&
                   TC_MAX_PARAMS == VELO_LANG_LIMIT_TASK_PARAMS,
               "the checker's tables are the language limits");
/* A monomorphized clone's name: the source name plus a mangled type per type
 * parameter. Generous — a deep nested type spells out. */
#define TC_MONO_NAME_MAX 256

/* A reference into the mono tables — a task clone (monos) or a struct clone
 * (struct_monos); idx < 0 = none. Chains instantiation ANCESTRY: every
 * recorded instantiation remembers which clone's body was being checked when
 * it was first seen (none for concrete user code), and every clone inherits
 * its instantiation's parent — so "who instantiated whom" is walkable, across
 * task and struct clones alike. The growth check reads it. */
typedef struct {
    int idx;
    bool is_struct;
} tc_mono_ref_t;

/* ONE generic argument a task instantiation binds: a TYPE (the ordinary type
 * parameter's binding, inferred from the call's arguments) or a compile-time
 * INT VALUE (a const-generic value parameter's, `N: int`, spelled explicitly at
 * the call).
 *
 * One slot rather than two parallel arrays, because the tuple's POSITIONS are
 * load-bearing: they index the decl's `[T, N: int, …]` list, and
 * subst_tparams walks that list against this tuple. A parallel value array
 * would put the correspondence in two places and let a mixed `[N: int, T]`
 * (values first) substitute the wrong parameter — measured on paper before it
 * was written, and it is exactly the two-copies-on-two-axes class.
 *
 * ONE comparator (garg_same) and ONE mangle spelling (mangle_garg) read it. A
 * struct's tuple stays plain `type_t`: a struct may not take a value parameter
 * in T1 (see docs/tensor-design.md), and its arguments ride
 * the PUBLIC descriptor's elem/key, which has no slot for a value. */
typedef struct {
    type_t ty;     /* the bound type — meaningless when is_value */
    int64_t val;   /* the folded int — meaningless unless is_value */
    bool is_value; /* which of the two this is */
} tc_garg_t;

/* Where a generic task or struct was first instantiated: the call's (or a
 * struct's annotation's) position, kept by value (the node may be rewritten)
 * with the module it sits in. */
typedef struct {
    uint32_t line;
    uint32_t col;
    uint16_t mod;
} tc_site_t;

/* One recorded concrete instantiation of a generic task: the decl plus the
 * tuple of argument bindings (in the decl's `[T, …]` order), gathered at
 * each concrete call/spawn site. Deduped by STRUCTURAL identity (garg_same) so
 * the count is the number of DISTINCT specializations. */
typedef struct {
    const velo_ast_node_t *decl;
    tc_garg_t tuple[TC_MAX_PARAMS];
    int ntuple;
    tc_mono_ref_t parent; /* the clone being checked when first recorded */
    tc_site_t site;       /* the call that first recorded it */
} tc_task_inst_t;

/* One CALL to a generic task, and the instantiation it binds. Recorded so that
 * monomorphization can RETARGET it: after the clones exist, `max(1, 2)` must
 * name the clone (`max__int`), not the generic it came from. The rewrite cannot
 * happen when the call is checked — the clone does not exist yet, and a
 * re-check would then fail to resolve the new name — so it is deferred to the
 * end. */
typedef struct {
    velo_ast_node_t *call; /* the CALL node (its `a` is the callee IDENT, or the
                              INDEX shell of an explicit instantiation —
                              retarget_calls collapses that to the IDENT) */
    const velo_ast_node_t *decl;
    tc_garg_t tuple[TC_MAX_PARAMS];
    int ntuple;
} tc_call_site_t;

/* One monomorphized clone: the generic it came from, the type arguments it was
 * instantiated at, the concrete task that resulted, and the INDEX of the
 * clone's signature in the sig table — held by index (the table reallocs; the
 * index is stable) so checking the clone never re-finds its own sig by NAME,
 * where a collision would silently hand back the wrong one. */
typedef struct {
    const velo_ast_node_t *from;
    velo_ast_node_t *clone;
    tc_garg_t tuple[TC_MAX_PARAMS];
    int ntuple;
    int sig_idx;
    tc_mono_ref_t parent; /* inherited from the instantiation it was made for
                             (see tc_mono_ref_t) */
    tc_site_t site;       /* inherited likewise: the instantiating call */
} tc_mono_t;

/* One recorded concrete instantiation of ANY generic struct. A methodful one
 * (struct_is_monomorphized) is what the front end clones; a METHODLESS one is
 * recorded too — never cloned (its fields project per instance through the
 * recorded type's elem/key, which the backends monomorphize themselves), but
 * its distinct count must still hit the same cap the backends' specialization
 * tables are sized to. The tuple is in the decl's `[T, …]` order; a struct
 * takes at most 2 type parameters (elem/key). */
typedef struct {
    const velo_ast_node_t *decl;
    type_t tuple[2];
    int ntuple;
    tc_mono_ref_t parent; /* the clone being checked when first recorded */
    tc_site_t site;       /* the use that first recorded it */
    bool chan_checked; /* its channels passed tc_refuse_struct_chan_binding */
    int next_of_decl;  /* the next-newer row of the same decl, -1 ends */
} tc_struct_inst_t;

/* Where a deferred reach question (tc_defer_reach) was asked: the site picks
 * the leaf and the refusal text (tc_reach_fail). */
typedef enum {
    TC_REACH_SPAWN_RESULT,   /* a spawned task's result: Chan or TlsConn */
    TC_REACH_CHAN_ELEM,      /* a channel element: TlsConn */
    TC_REACH_CHAN_FUNC,      /* a channel element: a function value */
    TC_REACH_AWAIT,          /* an awaited result: Chan */
    TC_REACH_LAMBDA_CAPTURE, /* a lambda's captured local: anything no task
                              * boundary copies */
    TC_REACH_COPY,           /* a `.copy()` receiver: a `@nocopy` struct */
    TC_REACH_CROSS,          /* a crossing edge's member refusal (the edge is
                              * tc_deferred_reach_t.edge) */
} tc_reach_site_t;

typedef struct {
    tc_reach_site_t site;
    type_t t;     /* the type walked */
    type_t shown; /* the type the refusal names */
    const velo_ast_node_t *at;
    velo_lang_cross_edge_t edge; /* TC_REACH_CROSS only */
    uint16_t mod; /* tc->cur_mod where it was asked (the diagnostic's file) */
} tc_deferred_reach_t;

/* One USE of such an instantiation, recorded so monomorphization can rewrite
 * it at the clone it binds: a constructor CALL (`Box(7)` must name
 * `Box__int`) or a type ANNOTATION (`Box[int]` must become the plain name
 * `Box__int`). Eager, tc-side recording — at the two points where the type is
 * FORMED — is what solves the ordering trap: instantiations are known without
 * re-walking recorded rtypes, so the rewrite can run once, after ALL checking,
 * and nothing checks (or records) after it. */
typedef struct {
    velo_ast_node_t *node; /* the CALL (its `a` is the callee IDENT), the
                              TYPE annotation node itself, or a struct
                              PATTERN */
    const velo_ast_node_t *decl;
    type_t tuple[2];
    int ntuple;
    bool ctor;    /* CALL retarget vs annotation rewrite */
    bool pattern; /* a PAT_STRUCT: rename only, its sub-patterns stay */
} tc_struct_use_t;

/* One monomorphized struct clone: the generic it came from, the type
 * arguments, and the concrete STRUCT_DECL that resulted. `tuple` stays in
 * ORIGINAL form (naming the generic decls) for the whole pass — every record,
 * dedup and retarget lookup compares against it. `norm_tuple` is the same
 * tuple in CLONE form (each monomorphized struct inside it replaced by its
 * clone, arguments dropped), filled once after the fixpoint: it is what a
 * recorded type descriptor looks like AFTER the repoint walk has rewritten
 * its children, so the rtype matcher compares against this one. */
typedef struct {
    const velo_ast_node_t *from;
    velo_ast_node_t *clone;
    type_t tuple[2];
    type_t norm_tuple[2];
    int ntuple;
    tc_mono_ref_t parent; /* inherited from the instantiation it was made for
                             (see tc_mono_ref_t) */
    tc_site_t site;       /* inherited likewise: the instantiating use */
} tc_struct_mono_t;

typedef struct sig_s {
    const char *name;
    uint32_t name_len;
    type_t ret;
    type_t params[TC_MAX_PARAMS];
    int nparams;
    const velo_ast_node_t
        *decl; /* the task decl, for arg binding (param names
                  + defaults). NULL for an annotation-derived
                  or lambda function type (positional-only). */
    /* An `@extern` with `Out[T]` parameters: `ret` above is the REWRITTEN
     * velo-facing shape (the C result and the outs together), so the C
     * function's OWN return type is kept here. Two readers need it and would
     * otherwise re-derive it from the annotation: the boundary-type check
     * (which must judge what actually crosses, not what velo hands back), and
     * both backends, which emit a call returning it. */
    type_t extern_c_ret;
    bool extern_has_outs;
    /* (DEC-802-8 (a)): the `mut` parameter positions, bit i =
     * params[i] is `mut` (a task's `mut xs`, a `(mut T) -> R` annotation, a
     * lambda typed by one). Part of a function TYPE: a value whose bit is
     * set never fits a slot whose bit is clear (assignable), and a call
     * through it is door D3 at that position. Checker-only: erased from
     * the public descriptor, like a refinement (no ABI, no closure name). */
    uint32_t mut_params;
    /* The function type's EFFECT SET (VELO_LANG_FX_PARKS | _MUTATES,
     * docs/function-effects-design.md): pure <= {parks} <= {parks,
     * mutates}. Part of the TYPE (assignable compares it, tn renders it)
     * but, like mut_params, not of the monomorphization identity. An
     * annotation's is the words it writes (`(T) parks -> R`); a lambda's
     * and a task's come from the node's fx_stamp, which the back pass
     * tc_fx_settle makes exact (typecheck_effects.c). */
    uint8_t effects;
} tc_sig_t;

/* The BORROW REACH of a value (docs/mutability-design.md DEC-802-4 (b)):
 * which ROOTS of the callable being checked it may reach, one bit per root
 * slot. A slot is a parameter's position (`self` is 0 in a method; a slot
 * past TC_REACH_SLOT_LAST shares that bit) or TC_REACH_OUTSIDE, a value
 * from outside the callable (a lambda's capture, the result of a call
 * through a function value whose body is not known). `own_*`: the value's
 * own object may be the root's own object (`exact`) or an object below it
 * (`deep`); `below_*`: an object below the value's own one may. */
typedef struct {
    uint32_t own_exact;
    uint32_t own_deep;
    uint32_t below_exact;
    uint32_t below_deep;
} tc_reach_t;

/* The last parameter slot of tc_reach_t; a later parameter shares it. */
#define TC_REACH_SLOT_LAST 30
/* The slot of a value from outside the callable (tc_reach_t). */
#define TC_REACH_OUTSIDE 31

/* The FLOW part of a local binding: every fact the checker tracks per name
 * along a control-flow path. GENERATED from TC_FLOW_FACTS (typecheck_flow.h,
 * which documents each fact and its rule for every edge), so a fact cannot
 * be added without a rule for every edge. Every edge
 * operation lives in typecheck_flow.c. */
#define TC_FLOW_MEMBER(c_type, field, ...) c_type field;
typedef struct {
    TC_FLOW_FACTS(TC_FLOW_MEMBER)
} sym_flow_t;
#undef TC_FLOW_MEMBER

/* What a match capture's SUBJECT is rooted in (check_pattern), read by the
 * mutation diagnostic: a capture has no `mut` spelling, so the message offers
 * a copy and, where one exists, the `mut` place to change instead. A rebind
 * of the name clears it. */
typedef enum {
    TC_CAPTURE_NONE = 0,   /* not a match capture */
    TC_CAPTURE_OF_MUT,     /* the subject's root is a `mut` name */
    TC_CAPTURE_OF_MUT_SUM, /* ... and the capture is a variant of a sum:
                              its fields are not writable through it */
    TC_CAPTURE_OF_CALL,    /* the subject is a call (at any depth) */
    TC_CAPTURE_OF_OTHER    /* an immutable name, a capture: only a copy */
} tc_capture_root_t;

/* One local binding: its IDENTITY (the name; the scope is its index in
 * tc->syms) beside its flow facts. */
typedef struct {
    const char *name;
    uint32_t len;
    tc_capture_root_t capture;
    sym_flow_t flow;
} sym_t;

/* One answer of tc_expr_frozen (typecheck_frozen.c). The flags lead, so
 * the struct packs (it is a local in several deep checker frames). */
typedef struct {
    bool frozen; /* owned by an immutable binding */
    /* Frozen as a member of an interior-frozen binding: the value may hold
     * the origin's object rather than be it (the message says "holds"). */
    bool holds;
    bool borrowed; /* reached from a `mut` parameter / `mut self` */
    bool view;     /* reached through a binding (not a fresh value) */
    /* Not frozen itself, but a member at some depth below is (valid at the
     * binding sites: tc_bind_frozen, tc_expr_frozen_member). */
    bool interior;
    /* DEC-802-9: another binding may reach the value's own object / an
     * object below it (tc_note_shares). */
    bool shared;
    bool members_shared;
    /* D11: it may share an object a binding not frozen by this task can
     * change (the `key_changeable` flow fact). */
    bool key_changeable;
    const velo_ast_node_t *origin; /* that binding (valid iff frozen) */
    const velo_ast_node_t *interior_origin;
    /* Frozen through a non-owned origin, it may instead hold what an
     * immutable local owns: that origin (the `owned_below` flow fact). */
    const velo_ast_node_t *owned_below;
    /* DEC-802-4 (b): the roots the value may reach (a binding site records
     * it on the new binding) and, for a function value, the lambda or task
     * it is known to be (NULL: unknown). */
    tc_reach_t reach;
    const velo_ast_node_t *fn_src;
} tc_frozen_t;

/* One MACRO EXPANSION (docs/macros-design.md DEC-MACRO-6 option
 * b): every node macro_expand / macro_expand_procedural produces from a
 * `@macro` invocation is tagged (velo_ast_stamp_expansion) with a pointer to
 * one of these, so a diagnostic raised on that node can name the invocation
 * it came from — the template tier ALSO restores the node's own @c line/@c
 * col to the call site right after tagging (velo_ast_stamp_position, exactly
 * the ordinary behaviour), because every OTHER consumer of a node's position
 * — the codegen fault-site table, the VM's position table, `--why-not-
 * native`, meta.c's deprecation warnings — needs the call site, not a line
 * number from a macro library. The template's own position survives
 * separately, in the tagged node's own @c tmpl_line/@c tmpl_col.
 *
 * Chained through `parent` for a NESTED expansion (a macro's template
 * invoking another `@macro`): the inner call site is itself a node from the
 * outer expansion, so `macro_push_expansion_frame` reads that node's own
 * (already-set) `expanded_from` as the new frame's parent. Walking the chain
 * from the innermost frame outward is exactly "innermost expansion first",
 * the order a reader wants — the deepest note is the template that actually
 * misbehaved, the outermost is the line the programmer themselves wrote.
 *
 * `call_mod`/`macro_mod` answer two DIFFERENT questions and must not be
 * conflated: `call_mod` is which file the INVOCATION (`@name(...)`) is
 * written in — for reporting THIS frame's own note — while `macro_mod` is
 * which file the invoked macro's BODY is written in — used by node_fail_mod
 * to attribute a node INSIDE that body (this expansion's own tagged nodes)
 * to the right file, since such a node's own @c mod_id is never stamped (the
 * loader only stamps declarations, per module_path's doc).
 *
 * OWNERSHIP: a frame is minted once, by
 * macro_push_expansion_frame, and pooled on the PROGRAM node itself
 * (velo_ast_pool_macro_frame) rather than on this translation unit's tc_t —
 * a tc_t is stack-local to ONE typecheck_impl call, but a tagged node's
 * `expanded_from` must stay valid across a LATER, separate call over the
 * same tree (velo_lang_run_vm then velo_lang_codegen_c, the pattern every
 * codegen-parity case runs). Freed only via velo_ast_free_expansions /
 * velo_ast_free, alongside owned_texts and size_pins. */
struct velo_macro_expansion {
    uint32_t call_line; /* the `@name(...)` call's own line/col */
    uint32_t call_col;
    uint16_t call_mod;      /* which file that call is written in */
    const char *macro_name; /* borrowed: the `@macro` task's own text */
    uint32_t macro_name_len;
    /* which file the expansion's node positions are in: the macro's body
     * for a template, the call's for a procedural macro */
    uint16_t macro_mod;
    const struct velo_macro_expansion *parent; /* NULL at the outermost */
};

/* An argument the call being checked has already typed (tc_arm_checked_arg):
 * its next check returns @c type without walking it. */
typedef struct {
    const velo_ast_node_t *node; /* NULL once answered */
    type_t type;
} tc_armed_arg_t;

struct tc_field_memo; /* typecheck_frozen_door.c */

/* ~40 padding bytes, and deliberately so: this is allocated ONCE per compile,
 * on the stack. Reordering the fields to reclaim them would buy nothing and
 * would fight the grouping that makes the struct readable. */
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
    /* The PROGRAM being checked. Held for the meta layer's EXPANSIONS, which
     * synthesize lexemes that exist in no source file (a `@typename(x)` becomes
     * a STRING node) and own them on the program — see velo_ast_own_text. */
    const velo_ast_node_t *program;
    /* The function effects the settling copies carried back
     * (typecheck_effects.c tc_fx_seed_of); NULL when there are none. */
    const struct tc_fx_seeds *fx_seeds;
    /* The parallel verdicts a settling copy carried back
     * (typecheck_derive_par.c tc_par_seed_eligible); NULL in the copy itself
     * and when no binding has the shape. */
    const struct tc_par_seeds *par_seeds;
    /* Sticky first error. */
    bool failed;
    velo_error_code_t error;
    uint32_t line;
    uint32_t col;
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    /* Where warnings and notes accumulate (an error is not a diagnostic the
     * check survives, so it stays in the sticky slots above). Borrowed from the
     * caller and NULL when it wants none — velo_lang_diag_add drops them. */
    velo_lang_diag_list_t *diags;
    /* Task signatures (collected in pass 1). An array of POINTERS to
     * individually allocated tc_sig_t — the same shape as sig_pool — and the
     * pointer-ness is load-bearing, not style: type_t.sig records these
     * pointers, remember_mono keeps them in recorded instantiation tuples,
     * and the table GROWS (monomorphization adds a task per clone). When this
     * was an array of VALUES, the realloc moved every sig out from under the
     * recorded tuples and clone_for read freed memory on the next
     * instantiation of the same generic, a silent wrong answer
     * (inst_type_same answering from garbage collapses two instantiations
     * onto one clone) before it is a crash. */
    tc_sig_t **sigs;
    int nsigs;
    int sigs_cap;
    /* Struct declarations (collected first, so field/param types resolve).
     * GROWS: monomorphization appends a struct per clone, so a clone's own
     * annotations resolve like any other struct's. */
    const velo_ast_node_t **structs;
    int nstructs;
    int structs_cap;
    /* The name indexes over `structs` and `sigs`, one entry per
     * table row in table order, kept in step by every append / rollback
     * (struct_table_append, build_task_sig, the typecheck_annot rollbacks) so
     * struct_lookup / sig_lookup(_any) do not scan the declarations. And the
     * `from X import y as z` rows of the program, which let a lookup by an
     * ALIAS reach the real name's chain. See tc_nameidx_t. */
    tc_nameidx_t struct_idx;
    tc_nameidx_t sig_idx;
    /* The same index over `protocols`, `enums`, `sums`, `refines` and `consts`
     * (filled once, beside them): every annotation resolves through these,
     * and each row's scope test scans the imports, so a lookup must examine
     * O(1) rows. */
    tc_nameidx_t protocol_idx;
    tc_nameidx_t enum_idx;
    tc_nameidx_t sum_idx;
    tc_nameidx_t refine_idx;
    tc_nameidx_t const_idx;
    tc_alias_t *aliases;
    size_t naliases;
    /* `aliases` by ALIAS name, one entry per row in row order: a scoped
     * lookup asks only the rows spelled like the name it resolves. */
    tc_nameidx_t alias_idx;
    /* The program's items by name, live within one pass (tc_items_idx_sync). */
    tc_nameidx_t item_idx;
    /* The program's IMPORT nodes, once (tc_aliases_build): the collision rules
     * walk these, not every declaration. */
    const velo_ast_node_t **imports;
    size_t nimports;
    /* Rows of `sigs` / `mrets` by declaration identity (sig_of_decl,
     * method_ret_type, mret_widen); see tc_ptrmap_t. */
    tc_ptrmap_t sig_by_decl;
    tc_ptrmap_t mret_by_method;
    /* Derived structs (`struct D = B where ...`) by BASE: @c derived_of maps a
     * base decl to the newest derived row of `structs`, @c derived_prev chains
     * to the next-older one (-1 ends). Extended lazily up to @c derived_seen
     * rows (derived_pairs_sync, typecheck_derive_refine.c). */
    tc_ptrmap_t derived_of;
    int *derived_prev;
    int derived_prev_cap;
    int derived_seen;
    /* Does a top-level item bind the name `fault` (tc_fault_is_builtin_in)?
     * Answered for items [0, fault_seen), extended lazily; @c fault_last is
     * item fault_seen - 1, so a filter below the mark rescans (the
     * derived_seen shape). */
    size_t fault_seen;
    const velo_ast_node_t *fault_last;
    bool fault_top_bound;
    /* Protocol (interface) declarations, collected alongside structs. */
    const velo_ast_node_t **protocols;
    int nprotocols;
    /* Enum declarations, collected alongside structs. */
    const velo_ast_node_t **enums;
    int nenums;
    /* Sum-type (`type X = A | B`) declarations, collected alongside structs. */
    const velo_ast_node_t **sums;
    int nsums;
    /* `type X = B where <pred>`. Kept in its own array beside the
     * other nominal type decls rather than folded into `sums`: a refinement is
     * a different KIND of type (a newtype over a base, not a tagged union) and
     * every sum consumer would otherwise have to ask which it was holding. */
    const velo_ast_node_t **refines;
    int nrefines;
    /* The module of the node tc_fail last reported on — see tc_fail. */
    uint16_t fail_mod;
    /* the expansion chain (innermost first) tc_fail's node was
     * inside, or NULL for an ordinary source failure — copied from the
     * failing node's own @c expanded_from, so it survives past whatever
     * later re-checking touches the tree. Read once, at the end of the
     * check, to append one "in expansion of" note per frame. */
    const struct velo_macro_expansion *fail_expanded_from;
    /* Set when the failure came from a generic's clone body and was moved to
     * the instantiating use (a call or an annotation): where the body failed,
     * and the generic. */
    const velo_ast_node_t *fail_generic;
    const velo_ast_node_t *fail_method; /* a struct clone's method, or NULL */
    tc_site_t fail_body;
    /* The refinements currently being RESOLVED, innermost last.
     *
     * Termination cannot be decided by looking at the base's spelling: a base
     * that merely CONTAINS a refinement recurses through its element. MEASURED
     * (a reviewer, on the first version of this): `type A = List[A] where True`
     * and the Dict/Set/mutual variants each blew the C stack and SEGFAULTED the
     * compiler — the shallow name test saw "List", not A. Re-entering the same
     * declaration is the only reliable signal, so the arm records what it is
     * inside. */
    const velo_ast_node_t *refine_active[VELO_TC_MAX_REFINE_DEPTH];
    int nrefine_active;
    /* The CONSTRUCTORS minted this check, and whether any call site actually
     * resolved to one — a refinement's `.of` and an
     * invariant struct's checked constructor (slice 4b), in ONE table because
     * they share the whole trade below.
     *
     * The mint is a SCOPE-BLIND pre-scan, so it can mint for a `.of` that
     * turns out to be a method on a local of the same name, or one inside an
     * `@if` arm the checker later drops. A constructor nobody calls is not
     * merely dead: its body is a `match` on the refinement's base, and a
     * `match` on a float or a struct scrutinee DOES NOT LOWER NATIVELY — so an
     * unpruned dead mint turns a program that lowered into one that declines,
     * exactly the over-decline class `examples_lower_natively` exists to
     * catch. drop_unused_refine_ctors removes them after the body pass, the
     * way drop_generics removes an uninstantiated generic.
     *
     * The invariant family has a second, routine way to go unused: a
     * construction whose arguments all FOLD is decided at compile time and
     * left raw, so a program whose only construction is `Range(3, 9)` mints a
     * constructor nothing calls and gets it (and the ambient `RefineError`)
     * pruned again. */
    struct tc_refine_ctor {
        /* What it constructs: a REFINE_DECL, or a STRUCT_DECL carrying an
         * invariant. Only ever compared by identity, so the two kinds share
         * the slot without either having to be told apart from the other. */
        const velo_ast_node_t *ref;
        const velo_ast_node_t *task; /* the minted declaration */
        bool used;                   /* a call site resolved to it */
    } *refine_ctors;
    int nrefine_ctors;
    /* Rows of refine_ctors by their `ref` / `task` (tc_refine_ctor_find). */
    tc_ptrmap_t refine_by_ref;
    tc_ptrmap_t refine_by_task;
    /* The member walks' field types, by FIELD node (walk_field_type), for
     * this check only: freed by tc_field_memo_free. */
    struct tc_field_memo *field_memos;
    int nfield_memos;
    int field_memos_cap;
    tc_ptrmap_t field_memo_by_node;
    /* Does an item mint_ctor_pass found already hold a constructor an
     * earlier check of this tree minted (mint_leftovers_scan)? Only then do
     * the mints look for their name among the items. */
    bool mint_leftovers;
    /* Each protocol's satisfying struct rows (tc_protocol_satisfiers), once
     * no struct's methods change any more (satisfiers_live, from Pass 1.5). */
    struct tc_satisfiers **satisfiers; /* each its own allocation */
    int nsatisfiers;
    int satisfiers_cap;
    tc_ptrmap_t satisfiers_by_proto;
    bool satisfiers_live;
    /* The methods of the first method_seen rows of `structs`, by name:
     * entry e is a method of row method_row[e] (tc_protocol_satisfiers). */
    tc_nameidx_t method_idx;
    int *method_row;
    int method_row_cap;
    int method_seen;
    /* THE PENDING MUTATION CHECK: set by
     * check_assign_target when the statement it just checked wrote a field of
     * an invariant-carrying struct, consumed by check_block, which is the only
     * place that can splice a statement AFTER another one.
     *
     * A one-statement handoff rather than a second quiet check of the target's
     * base in check_block: the types are decided in exactly one place, and the
     * splice cannot disagree with the rule that asked for it. Cleared before
     * every assignment statement, read immediately after it. */
    const velo_ast_node_t *pending_inv_sdecl; /* whose invariant */
    const velo_ast_node_t *pending_inv_base;  /* the object written through */
    /* The field stores of the destructuring or chained assignment being
     * checked whose invariant re-tests wait for its last store
     * (tc_unpack_inv_t); NULL outside one. */
    struct tc_unpack_inv *unpack_inv;
    /* THE VALUE-FIRST STORE (tc_order_value_first): the next temporary's
     * number, and the value its LET just bound, which the store's frozen
     * doors judge in place of the temporary's name. */
    unsigned order_seq;
    const velo_ast_node_t *order_let;
    /* The next `assert` operand temporary's number (tc_assert_render). */
    unsigned assert_seq;
    /* refine_ctors' ALLOCATION, which is what the mints check against. It is
     * calloc'd once at the declaration count and never grown, so the bound is
     * its own — `structs_cap` is not it, and would have been a lie the moment
     * monomorphization doubled that array. */
    int refine_ctors_cap;
    /* `const NAME: T = <literal>` declarations, collected alongside structs.
     * Only the check ever needs them: a reference is folded into the literal
     * here, so no backend resolves one. */
    const velo_ast_node_t **consts;
    int nconsts;
    /* Pool of nested container element/key types (individually allocated so
     * pointers stay stable; freed wholesale at the end of the check). */
    type_t **type_pool;
    size_t ntypes;
    size_t type_cap;
    /* Per-site counter for the multi-target for-loop's minted element temp
     * (`funpack___I___<n>`); the REWRITE happens once (the tree is shared
     * by later re-checks, which see an ordinary single-target FOR). */
    unsigned funpack_seq;
    /* Per-site counter for the parallel-for desugar's minted child task name
     * (`__pfor___I___<n>`); the REWRITE happens once, in the real
     * pass, and the tree is shared by later re-checks (which see the ordinary
     * Domain/spawn desugar and never re-enter it — the `is_parallel` marker is
     * consumed by the splice). */
    unsigned pfor_seq;
    /* Per-site counter for an Array comprehension's minted locals
     * (`acbuf___I___<n>`, typecheck_derive_acomp.c); rewritten once, like
     * the parallel-for desugar. */
    unsigned acomp_seq;
    /* A `for` over a `__next__` struct (check_for_stmt): the loop just
     * checked, for check_block to desugar into its `while`, and whether its
     * `__next__` ends on None; @c next_seq numbers the minted locals. */
    const velo_ast_node_t *next_for;
    bool next_for_ends;
    unsigned next_seq;
    /* One value per macro EXPANSION (docs/macros-design.md, macro system S2):
     * every binder a `@quote` template introduces is renamed
     * `<name>___X___<macro_expand_seq>` before its holes are filled
     * (DEC-MACRO-5), so two invocations of the same macro never mint the same
     * name — and, since it also counts total expansions PROGRAM-WIDE, it is
     * the DEC-MACRO-7 COUNT bound (default 100 000; S2 uses a smaller
     * VELO_LANG_MACRO_MAX_EXPANSIONS since the template tier has no fuel to
     * spend between expansions). It is NOT a depth bound — see
     * macro_expand_depth, below, for why the two are not interchangeable. */
    unsigned macro_expand_seq;
    /* THE DEC-MACRO-7 DEPTH bound (default 64), a SEPARATE counter from
     * macro_expand_seq above — expand_macro_expr re-enters check_expr on the
     * spliced result (a C call, not a loop), so an EXPRESSION macro that
     * expands into an invocation of itself recurses ONE C STACK FRAME per
     * expansion; the 10 000-deep COUNT bound is reached only after the
     * default 8 MB stack is long gone (measured: SIGSEGV, no diagnostic,
     * caught in review). Incremented/decremented around that one re-entry
     * (expand_macro_expr only — try_expand_macro_stmt SPLICES and lets
     * check_block's ordinary loop iterate, so the statement path never grows
     * the C stack and needs no depth counter of its own). */
    unsigned macro_expand_depth;
    /* Macro system S3's lazily-built, program-wide state (docs/macros-
     * design.md DEC-MACRO-3/7/8): built ONCE per outer typecheck run, on the
     * FIRST procedural `@macro` invocation this tc meets, and reused for
     * every later one (macro_ensure_subprogram). `macro_subprogram` is a
     * private CLONE of every top-level declaration in `program` — NEVER
     * `program`'s own nodes, which this tc is still checking: two `tc_t`s
     * annotating (rtype, monomorphization, retargeted call sites) the SAME
     * AST is the aliasing hazard the design's open question 2 names, and a
     * full private clone is what closes it (at the cost of checking/
     * compiling the program a second time — see the S3 commit message for
     * the argument). `macro_subprogram_built` distinguishes "never
     * attempted" from "attempted and failed", so a second invocation after
     * a failed build reports the SAME diagnostic rather than re-building
     * (and re-diagnosing) it; `macro_subprogram_ok` is meaningless before
     * `macro_subprogram_built` is set. */
    velo_ast_node_t *macro_subprogram;
    velo_lang_typeinfo_t *macro_sub_types;  /* the clone's OWN type arena */
    velo_lang_program_t macro_sub_compiled; /* valid iff subprogram != NULL */
    velo_astvalue_decls_t macro_sub_decls;  /* the `ast` module, in the clone */
    /* The bytes every macro expansion of this check has reified so far,
     * held to the macro memory budget as a whole (macro_reify_limit). */
    size_t macro_output_bytes;
    bool macro_subprogram_built;
    bool macro_subprogram_ok;
    /* "Type.method, ..." the sub-program build left out of a clone because
     * the method reaches an unresolvable `@` invocation; NUL-terminated,
     * cut at the last whole name that fits. */
    char macro_left_out[64];
    /* Pool of tuple per-position arrays (each a malloc'd array of pooled
     * type_t pointers; freed wholesale like type_pool). */
    const type_t ***elems_pool;
    size_t nelems_pool;
    size_t elems_pool_cap;
    /* Pool of function signatures for annotation-derived / lambda function
     * types (task-as-value reuses the `sigs` table instead — stable since it
     * became an array of pointers; as an array of values its reallocs were
     * exactly what a use-after-free dangled from). Freed with the type
     * pool at the end of the check. */
    tc_sig_t **sig_pool;
    size_t nsig_pool;
    size_t sig_pool_cap;
    /* Per-task symbol table + the current task's declared return type. */
    sym_t *syms;
    int nsyms;
    int syms_cap;
    /* sym_find sees only the entries at or above this index. Checking a
     * parameter's DEFAULT raises it to nsyms (tc_default_scope_enter): the
     * default is the callee's expression, evaluated in its declaration
     * scope, so no caller local may shadow a name it reads. */
    int sym_floor;
    type_t cur_ret;
    /* GENERATOR body context (`-> yields T`, decl->is_generator): the yielded
     * element type each `yield e` checks against, and the flag the park
     * rejections key on. A generator's cur_ret stays the rewritten List[T]
     * (a collecting use types as the list); a BARE return inside one is
     * exhaustion, not a List value. Reset per task/method. */
    type_t gen_elem;
    bool in_generator;
    /* A comprehension's two facts (check_comprehension, which saves and
     * restores both around each one): its iterable calls a user generator,
     * which Python pulls one element at a time; its element or filter can run
     * user code or print (tc_comp_note_call). Both at once would reorder the
     * two sides' effects, since a generator call outside a `for` collects
     * every element first. */
    bool comp_src_gen;
    bool comp_runs_user;
    /* The generator takes a `mut` argument it may change between steps, so
     * even a pure element may read a value Python would see earlier. */
    bool comp_src_mut;
    /* The generator decl being checked (a task or a method), or NULL: the
     * summary key its `yield`s note D10's fact under (tc_note_return). */
    const velo_ast_node_t *cur_generator;
    /* Inside a DUNDER method's body (`__str__`, `__eq__`, `__hash__`, …): the
     * decl, or NULL. The VM runs these in a NESTED SUB-VM (vm_call_dunder,
     * vm_str_struct, vm_render_struct) with no task identity of its own, so
     * set_priority() cannot work there on EITHER backend — which is what makes
     * refusing it right, rather than the fact that it lowers to a plain C
     * function (every method does that, and a plain method is simply declined
     * natively). Keyed on the real dunder set, not on a `__` prefix: `__bump`
     * is an ordinary private method that runs in its caller's task. */
    const velo_ast_node_t *cur_dunder;
    /* Inside a `defer:` / `errdefer:` body: return / fail / `!` are banned
     * there — a defer body runs AT an exit edge, so an exit inside one is
     * circular (and would recurse the VM compiler's exit emission). */
    bool in_defer;
    /* tc->n_loops as the innermost `defer:` body was ENTERED. A bare
     * break/continue below this targets a loop OUTSIDE the defer, which is the
     * same circularity the return/fail/`!` ban covers; one at or above it
     * targets a loop the defer body opened itself and is fine. A NAMED
     * break/continue generalizes this: legal only when the
     * resolved TARGET's own nesting depth is strictly greater than this —
     * i.e. the named loop, too, was opened inside the running defer body.
     * Meaningless unless in_defer. */
    int defer_loop_depth;
    /* how many check_block frames are open; a defer pin (sym_t's
     * defer_line) belongs to the block it was declared in. */
    int block_depth;
    /* inside a defer body, the symbol-table size at its entry
     * (every entry below it is an OUTER local, which the body runs after
     * the code that follows it) and the defer's source line. Meaningless
     * unless in_defer. */
    int defer_nsyms;
    uint32_t defer_decl_line;
    /* Inside a LAMBDA body: `!` is banned — cur_ret is the enclosing TASK's
     * return, but OP_RETURN would return from the LAMBDA, so a propagated
     * error would escape typed as the lambda's result (the static-typing
     * invariant broken by construction). */
    bool in_lambda;
    /* The symbol-table size at the INNERMOST open lambda's entry (its
     * parameters are defined above it): an IDENT inside the body that
     * resolves BELOW it is a CAPTURE of an enclosing local or an outer
     * lambda's parameter -- the one place the checker sees a capture, where
     * lambda_capture_crosses_ok refuses a handle / conduit.
     * Meaningless unless in_lambda. */
    int lambda_nsyms;
    /* The base IDENT of the field read being checked when that field is
     * not one its binding lends (sym_flow_t.lent): the one use of a
     * lending name tc_lend_use_blocked lets through. NULL otherwise. */
    const velo_ast_node_t *lend_field_read;
    /* Inside a parameter/field DEFAULT VALUE expression: `!` is banned
     * — a default has no call site to propagate an error TO
     * (it runs before any caller exists to receive one), which is a
     * property of being a default, not of whether the enclosing task
     * happens to be fallible. Checked ahead of the fallible-context test
     * below so the diagnostic is the SAME one regardless: `tc->cur_ret` is
     * still the enclosing task's (defaults are checked inside check_task /
     * check_field_defaults, which set it), so without this flag a default
     * inside a fallible task would silently pass this check and fall through
     * to the codegen gate's unconditional decline instead of a checker
     * error. */
    bool in_default;
    /* Set while a call site re-checks a GENERIC callee's omitted default
     * whose declared parameter type mentions a type variable:
     * that one default node serves every instantiation (each
     * monomorphized clone deep-copies it), so nothing an instantiation
     * decides may be WRITTEN onto it -- the clone's own check decides it on
     * the clone's copy. Read by: a lambda there does not ADOPT a
     * per-instantiation return (check_lambda_impl, lambda_ret_adopts); an
     * empty `{}` against a Set[T] is typed as the set without the kind
     * rewrite (check_expr_expected; the rewrite stuck
     * and the next instantiation's Dict saw a Set). The sticky int->float
     * widen mark is instead cleared on each clone (clear_widen_stamps):
     * mark_widen has some thirty sites, none of which sees this flag. */
    bool shared_generic_default;
    /* The EXPECTED type of one generic-struct construction:
     * check_expr_expected sets it for the CALL node it is about to check
     * against a `Name[...]` expectation, and check_struct_ctor reads it only
     * when the node it constructs IS @c ctor_expect_node, binding a type
     * parameter no argument fixed from the expectation's argument (`o:
     * Only[int] = Only([])`). Keyed on the node, so a construction nested in
     * that call's arguments never sees its parent's expectation. */
    const velo_ast_node_t *ctor_expect_node;
    type_t ctor_expect;
    /* Accumulated join of every `return <value>` type in the task/method body,
     * for INFERRING an unannotated task's return type (which the checker would
     * otherwise leave as TY_ANY). Persisted onto the decl node's rtype so the C
     * backend can emit a native return type. Reset per task/method. */
    type_t ret_acc;
    bool ret_seen;
    /* How a statement `fault(msg)` counts for definite assignment: set per
     * task/method (tc_set_fault_rule). BY_NAME where the name is provably the
     * builtin (as the missing-return rule requires), else only a call stamped
     * as the builtin diverts, so a task that binds `fault` elsewhere can still
     * be accepted here where the missing-return rule stays conservative. */
    velo_ast_fault_rule_t fault_rule;
    /* True only while an unannotated task's body is checked the FIRST time —
     * before its return type is inferred and propagated into its signature. In
     * that provisional pass a self-call still resolves to the not-yet-known
     * TY_ANY return (it is re-checked with the concrete type afterwards), so
     * the fully-static ANY gate in check_expr must not fire on it. See
     * check_task. */
    bool infer_pass;
    /* True during the return-inference fixpoint pre-pass (before Pass 2 checks
     * bodies for real). It suppresses all diagnostics — tc_fail is a no-op — so
     * a not-yet-resolved forward reference does not error mid-inference, and it
     * makes an unresolved (TY_ANY) return contribute nothing to the inferred
     * return type (ret_unresolved records that one was seen). Every task's body
     * is re-checked for real in Pass 2 with all signatures concrete. */
    bool quiet;
    /* Arguments already typed by the call being checked, each answered once
     * by its next check (tc_arm_checked_arg); check_call drops the ones it
     * armed when it returns. */
    tc_armed_arg_t *armed; /* grown on demand; freed by typecheck_run */
    size_t narmed;
    /* The next `tolist` comprehension binder number: a rewrite takes one, so
     * no two share a spelling (a node's position is not unique: an f-string
     * stamps its own on every node it holds). */
    uint32_t tolist_seq;
    size_t armed_cap;
    /* Expression checks this run made (velo_lang_typecheck_expr_checks). */
    size_t expr_checks;
    /* True while RE-checking a loop body under the back-edge-merged state
     * (every pass after the first, flow_loop_fixpoint): errors still fire
     * -- the poison-use error is that pass's purpose -- but NOTES are
     * suppressed, or every in-body lint note would double-emit and break
     * tc_note's visits-once contract (tc_note_once is the exception). */
    bool suppress_notes;
    /* re-check passes the current loop nest has spent
     * (flow_loop_fixpoint; TC_LOOP_PASS_BUDGET). */
    int loop_passes;
    int fix_depth; /* >0 inside a flow_loop_fixpoint re-check pass: a loop met
                      there is not the outermost of its nest */
    /* Set when the quiet pre-pass skipped an as-yet-unresolved (TY_ANY) return.
     * Distinguishes "no returns" (a void task -> None) from "every return was
     * unresolved" (keep TY_ANY so a later fixpoint iteration retries). */
    bool ret_unresolved;
    /* A compile-time fold could not decide, because a type it needed is not
     * known YET (a forward-referenced return, mid-fixpoint). Distinct from an
     * error: the provisional pass uses it to decline to guess (check_block),
     * where the real pass reports. Reset at each fold. */
    bool meta_undecidable;
    /* Nonzero while checking a `@typeof`/`@typename` operand: typed, never
     * evaluated, so a bare body-less task name there builds no value (gitea
     * tc_reject_bodyless_task_value stands down). */
    int meta_operand_depth;
    /* Set by check_task's return-propagation whenever it widens a task's
     * inferred return type; the inference fixpoint (Pass 1.5) loops while it
     * stays true. */
    bool sig_changed;
    /* Inferred return types for UNANNOTATED METHODS (m->a == NULL) — the
     * method analogue of sig->ret for the Pass 1.5 fixpoint. A side table
     * (keyed by the method node), NOT rows in sigs[]: sig_lookup_any
     * resolves flat NAMES, and a method named like a task must never
     * shadow it. Read through the ONE spelling method_ret_type; widened by
     * check_method's propagation exactly as check_task widens sig->ret.
     * Methods of a GENERIC struct are excluded (their clones are checked
     * during monomorphization, after this fixpoint) and keep requiring an
     * annotation, as do the dunders (whose contract checks validate the
     * annotation itself). Grown on demand; freed at the end of the check. */
    struct tc_mret {
        const velo_ast_node_t *m;
        type_t ret;
    } *mrets;
    int nmrets;
    int mrets_cap;
    /* THE LOOP STACK: one entry per enclosing `for`/`while` loop
     * being checked, innermost LAST — the checker-side name-tagged analogue
     * of the VM compiler's co->loops[] (compiler.c), mirrored in SPIRIT only
     * (not layout: the VM's frame also carries codegen state — jump targets,
     * defer floors — this checker has no use for). Replaces the old bare
     * loop_depth counter: n_loops alone still IS that depth (>0 while inside
     * a for/while body — the defer-escape comparisons below are unchanged
     * for a BARE break/continue), and a NAMED one additionally walks this
     * stack for a matching label (innermost first — a label is visible to
     * its whole lexical reach below, never outward). A loop's `label` is
     * NULL when it has no `as name` clause; never a binding (no sym-table
     * entry), so it cannot collide with a same-named variable. */
    struct {
        const char *label;
        uint32_t label_len;
        /* this loop is a `parallel for`/`parallel while`. Read by
         * check_mutation_root (the "mutate only what you create inside"
         * rule keys on the parallel entry's @c boundary) and by the
         * break/continue check (a jump resolving to a parallel loop is
         * rejected — DEC-79-11). At most one parallel entry is ever on the
         * stack: a parallel loop's body may not contain another (the
         * synchronous-body fence). */
        bool is_parallel;
        /* Parallel entries only: @c tc->nsyms at the moment the body began, so
         * a mutation whose root symbol sits BELOW this index was created
         * outside the loop and is rejected. */
        int boundary;
        /* where a `break`/`continue` resolving to THIS loop
         * folds the symbol state it leaves with (the continue fold feeds the
         * loop head, the break fold the code after the loop). Owned by the
         * FOR/WHILE arm checking the loop (typecheck_stmt.c); the folds are
         * typecheck_flow.c's. Never NULL for a pushed loop. */
        struct tc_loop_edges *edges;
    } loops[TC_MAX_LOOP_DEPTH];
    int n_loops; /* >0 while inside a `for`/`while` body (break/continue) */
    /* the armed defers of every open check_block
     * frame, innermost frame first (tc_defer_scope_t, owned by check_block
     * on its C stack). Every exit edge folds its state into the
     * accumulators of the defers it runs (flow_exit). NULL outside a body. */
    struct tc_defer_scope *defer_scope;
    /* the TASK_DECL (a task or a method) whose body is being
     * checked -- the plan tc_check_cancel_moves builds for a pending CANCEL
     * exit is that body's. NULL outside a body. */
    const velo_ast_node_t *cur_body;
    /* the struct METHOD whose body is being checked and whose
     * `self` (tc->syms[0]) is immutable because it is not declared `mut
     * self`, or NULL (a task, a `mut self` method, an enum method, a
     * dunder). Read only by check_mutation_root, to turn "cannot mutate
     * 'self'" into the `def m(mut self)` advice (door D4d). */
    const velo_ast_node_t *cur_immut_self_method;
    /* The struct method whose body is being checked (door D4's "mutates
     * below self" summary key), or NULL. */
    const velo_ast_node_t *cur_method;
    /* the READ-ONLY dunder (method_is_readonly_dunder) whose body is being
     * checked, or NULL. Its `self` stays a mutable binding (so a direct
     * mutation is left to tc_check_dunder_readonly, which names its shape)
     * but holds a frozen object, so a `mut` alias of it is refused here
     * (tc_sym_is_ro_dunder_self). */
    const velo_ast_node_t *cur_ro_dunder;
    /* the MATCH subject whose arm's pattern is being checked
     * (set right before each check_pattern) and how deep below it the
     * pattern being bound sits (check_pattern counts its nesting), so a
     * capture inherits the subject's answer at its own depth (design 1.3):
     * `case (a, k):` over `(ys, n)` binds an element of a fresh tuple whose
     * member `ys` may be frozen. */
    const velo_ast_node_t *match_subject;
    /* the match subject's type is a sum: a capture of a variant cannot write
     * its fields (the mutation diagnostic's advice) */
    bool match_subject_sum;
    int match_depth;
    /* A VALUE sub-pattern on an optional (`case P(None):`) becomes a capture
     * of a minted name plus a guard (tc_opt_value_capture): opt_guard_ok says
     * the arm being checked may take one (its guard is spliced after its
     * pattern), opt_guard collects the guard, optpat_seq numbers the names. */
    bool opt_guard_ok;
    /* The pattern being checked is an arm of the ERROR half of a fallible
     * match whose error is ONE struct: `case Bad as b:` names that struct
     * though the subject is no sum (variant_pattern_rewrite). The arm's
     * top-level pattern only: a nested sub-pattern is not the error. */
    bool err_variant_arm;
    velo_ast_node_t *opt_guard;
    unsigned optpat_seq;
    /* the CANCEL exits whose state would run an armed defer on a
     * moved handle (flow_exit's TC_EXIT_CANCEL arm), each resolved against
     * the shared cancel plan after the check (tc_check_cancel_moves). */
    struct tc_cancel_pending *cancel_pending;
    size_t n_cancel_pending;
    size_t cancel_pending_cap;
    /* The fallible-spawn bindings of the bodies checked so far, read once
     * the whole program is folded (tc_check_spawn_handles). */
    struct tc_spawn_handle *spawn_handles;
    size_t n_spawn_handles;
    size_t spawn_handles_cap;
    /* names WRITTEN after their declaration in the task being
     * checked (a rebinding, an assignment). Lives on tc, NOT in the symbol
     * table, so no snapshot restore can forget a write (a diverging arm's
     * state reaches its loop's merges; this list stays the
     * belt that needs no merge to be right): sym_flow_t.has_conc
     * (typecheck_flow.h) is honoured only for a name absent here
     * (tc_conc_usable). Overflow turns the whole feature off for the task
     * (conc_dead_all; the 16 counts every written name, a counter included --
     * precision only). Reset per task. */
    const char *conc_dead[16];
    uint32_t conc_dead_len[16];
    int n_conc_dead;
    bool conc_dead_all;
    int conc_off; /* >0 while checking a `while` CONDITION, which re-runs after
                     the body: no held type is trusted there */
    /* The generic type parameters (`[T, …]`) in scope while checking a generic
     * task/struct or building its signature/field types: the decl's @c c
     * container node (its items are the type-param IDENTs), or NULL. An
     * annotation naming one resolves to a TY_VAR. */
    const velo_ast_node_t *tparam_scope;
    /* WHERE A DIMENSION VARIABLE IS LEGAL: the `[…]` list whose
     * const-generic VALUE parameters may appear as symbolic extents in a
     * `Tensor[…]` / `Array[…]` shape, or NULL — which it is everywhere but one
     * place.
     *
     * A SEPARATE CURSOR FROM @c tparam_scope, and that is the fence. Both are
     * set to a task's `[…]`, but tparam_scope is also live while the task's
     * BODY is checked, where an annotation's shape must fold to constants (in a
     * clone it does — subst_tparams has already spliced the literals). Only
     * collect_sig sets this one, around the parameter and return annotations,
     * which is exactly the surface T4b widens: a dimension variable in a local
     * annotation, a struct field or a non-generic task's signature is refused
     * with a message naming where the feature lives. */
    const velo_ast_node_t *dimvar_scope;
    /* WHICH MODULE's code is being checked (its `mod_id`) — the scope a name is
     * looked up FROM. Saved/restored around each declaration the same way
     * @c tparam_scope is, because an imported module's bodies are checked here
     * too and must resolve in THEIR module's scope, not the importer's: that is
     * what lets a module call its own helper the importer never imported.
     * 0 (the main module) for a program the loader never merged. */
    uint16_t cur_mod;
    /* The module a type annotation being SPELLED (type_to_annotation) will be
     * resolved in, when that is not the module being checked: monomorphization
     * splices the caller's type arguments into a clone whose body lives in the
     * GENERIC's module. A nominal declared in the main module is
     * bare to main, but must be module-qualified there. 0 outside a splice. */
    uint16_t spell_dest_mod;
    /* When non-NULL (the velo_lang_typecheck_types entry), each checked
     * expression's resolved type is projected + recorded onto node->rtype for
     * a backend that reads static types (the C code generator). All three
     * backends now type-check through this recording entry; NULL only for a
     * caller that wants the accept/reject decision without the type arena. */
    velo_lang_typeinfo_t *types;
    /* Distinct concrete instantiations of each generic task, gathered at every
     * concrete call/spawn site during the recording pass. A post-pass rejects a
     * generic task with 0 (uninstantiated) or more than TC_MAX_TASK_INSTS
     * instantiations — neither is specializable by the monomorphizing backends.
     * Grown on demand; freed at the end of the check. */
    tc_task_inst_t *task_insts;
    int ntask_insts;
    int task_insts_cap;
    tc_call_site_t *call_sites;
    int ncall_sites;
    int call_sites_cap;
    /* The clones monomorphization made: which generic, at which type arguments.
     * Keyed on to avoid cloning the same instantiation twice, and to retarget a
     * call at the clone it binds. */
    tc_mono_t *monos;
    int nmonos;
    int monos_cap;
    bool
        task_insts_oom; /* a recording realloc failed; skip the reject post-pass
                           rather than under-count and falsely reject */
    /* The struct-side mirrors of the task records above: distinct concrete
     * instantiations of each generic-struct-with-methods, every use site to
     * rewrite, and the clones made. Grown on demand; freed at the end. */
    tc_struct_inst_t *struct_insts;
    int nstruct_insts;
    int struct_insts_cap;
    bool struct_insts_oom; /* skip the uninstantiated-struct reject post-pass */
    /* A decl's rows of struct_insts, oldest first: its oldest and newest row
     * by decl; each row's next_of_decl links to the next. Read through
     * tc_struct_inst_first. */
    tc_ptrmap_t struct_inst_first;
    tc_ptrmap_t struct_inst_last;
    /* Why the last reach walk gave up rather than met a leaf (NULL
     * otherwise), and the sum variant it names, if any: tc_reach_gave_up. */
    const char *cross_any_why;
    const velo_ast_node_t *cross_any_node;
    /* Does the program declare a `@nocopy` struct (0 not yet asked, 1 no,
     * 2 yes)? Without one no `.copy()` can reach one, so
     * tc_type_reaches_nocopy answers false without walking. */
    int nocopy_any;
    /* A channel-element check is in progress (chan_elem_boundary_ok): a
     * `Chan[X]` its reach walks resolve (a field of a struct they walk)
     * answers true without a check of its own; every such annotation is
     * checked where it is declared, outside any walk. */
    bool chan_elem_checking;
    /* An instance's channel walk is in progress
     * (tc_refuse_struct_chan_binding): an instance a field annotation it
     * resolves forms is checked where that annotation is declared. */
    bool chan_inst_checking;
    /* Reach questions the first check could not finish (tc_defer_reach),
     * asked again after the fixpoint by tc_check_deferred_reach. */
    tc_deferred_reach_t *deferred_reach;
    int ndeferred_reach;
    int deferred_reach_cap;
    tc_struct_use_t *struct_uses;
    int nstruct_uses;
    int struct_uses_cap;
    bool struct_uses_oom; /* a use could not be recorded: rewriting would MISS
                             it, so monomorphizing at all would mis-compile */
    tc_struct_mono_t *struct_monos;
    int nstruct_monos;
    int struct_monos_cap;
    /* The clone whose body monomorphize is currently checking (idx < 0
     * outside the clone-check loops). Every instantiation recorded while it is
     * set descends from it — the ancestry the growth check walks. */
    tc_mono_ref_t cur_mono;
    /* The generic task whose body is being checked — non-NULL only during the
     * QUIET return-inference pre-pass (Pass 2 skips generic bodies; a clone
     * has no type parameters). Its one reader is fail_if_generic: a `@typeof`
     * met mid-inference must DECLINE to fold (T is abstract there), and the
     * clone folds it concretely later. */
    const velo_ast_node_t *cur_generic_task;
    /* True while check_task / check_method checks a MONOMORPHIZED CLONE's
     * body (the decl's mono_clone) — on the first check AND on a backend's
     * re-check, where cur_mono is unset. Read by check_pattern:
     * an arm dead for this instantiation may be live for another. */
    bool in_mono_clone;
    /* Set only while checking the call directly under a `spawn`: a coroutine
     * `@extern` is spawn-only, so a call to one is rejected UNLESS this is set
     * (the spawn site sets it around check_call). */
    bool in_extern_spawn;
    /* Set only while checking the call directly under a `spawn` (the spawn
     * site sets it around check_call, check_task_sig_call consumes it): the
     * spawned task's arguments meet the E1 member column, asked of each
     * INSTANTIATED parameter type (a generic `a: T` is only a
     * type variable until the call binds it). */
    bool in_spawn_call;
    /* Set only for the IMMEDIATE expression of a bare statement (VELO_AST_EXPR_
     * STMT): a coroutine spawn is fire-and-serve (typed None), allowed only as
     * a statement, so its result cannot be bound / awaited / passed.
     * check_expr_ impl consumes it (one-shot) so a coroutine spawn nested in a
     * larger expression is rejected. */
    bool coro_spawn_stmt_ok;
    /* A method-call RECEIVER already checked, with its type:
     * check_call_method answers this one node from here instead of checking
     * it again. Set only around the check of the call that receives it
     * (check_dunder_call_chain, check_binary_spine), so a chain of calls each
     * nested in the next's receiver is checked by a loop, not by recursion. */
    const velo_ast_node_t *checked_recv;
    type_t checked_recv_type;
    /* The comparison chain whose links are being checked (check_chain): a
     * VELO_AST_CHAIN_REF in a link reads its operand's type from here. */
    const struct tc_chain_ctx *chain_ctx;
    /* THE OPEN-DOMAIN NAME STACK: one entry per enclosing
     * `with Domain() as d:` being checked, innermost LAST — the checker-side
     * mirror of the VM compiler's co->domains, and the ONE copy both
     * backends now agree through: velo_lang_codegen_c runs only this
     * checker. What this buys is DIAGNOSTIC agreement and one home for
     * the rule: before it, the VM reported the real NAME error while the
     * native path refused the same programs through the codegen gate's
     * blanket decline (domain_names_bind_innermost) — same
     * acceptance, two rule copies, two very different messages. The VM
     * compiler's and gate's arms are now defence-in-depth. Only the
     * INNERMOST name is addressable (shadowing), matching the VM. Sized
     * to the lexer's indentation cap — the ONE definition (lexer.h) the
     * VM's VELO_LANG_MAX_DOMAIN_DEPTH also derives from, so the three
     * former spellings of 64 cannot drift apart; the overflow arm below
     * still FAILS loudly rather than trusting the lexer to refuse
     * first. */
    struct tc_domain_scope {
        const char *name;
        uint32_t len;
        bool isolate; /* `Domain(isolate=True)`: its spawns are contained */
        /* What a LENDING spawn (mark_moved_spawn_args) asks: the symbol
         * table size as the block was entered (a lent field's root must be
         * bound below it), its body's block_depth (the lend's scope) and
         * n_loops (a lend in a loop inside the body is refused). */
        int nsyms;
        int body_depth;
        int n_loops;
        /* The body BLOCK (a `defer` in it runs before the join). */
        const velo_ast_node_t *body;
    } domains[VELO_LANG_MAX_INDENT];
    int n_domains;
    const velo_ast_node_t *txn; /* the open block (tc_check_transaction) */
    /* (docs/parallel-for.md §10.1): while check_block is
     * checking a parallel loop's body (pass 1 only — the divergent back-edge
     * re-check already runs under @c suppress_notes, which alone silences
     * everything below), this is the exact VELO_AST_EXPR_STMT node identified
     * as the body's TAIL slot-value expression (or NULL). VELO_AST_EXPR_STMT's
     * check_stmt case tests pointer identity against it to (1) skip the
     * ordinary "this expression statement has no effect" note — the value is
     * not discarded, it fills the loop's result slot — and (2) record its
     * checked type into @c parallel_tail_type, since the result element type
     * is not known until the tail expression has actually been type-checked. */
    const velo_ast_node_t *parallel_tail_marker;
    type_t parallel_tail_type;
    /* The binding-scratch pool (see TC_SCRATCH_INIT_DEPTH): a
     * growable table of LEVELS, each a TC_MAX_PARAMS-element
     * tvar_binding_t array handed out by tc_bindings_push/_pop below, so the
     * ~10 recursive call sites that need one never carry it as a local.
     *
     * EVERY POOL HERE IS LEVEL-LAZY: the first push allocates
     * the level table, which doubles on demand; a level's array
     * is calloc'd by the first push that reaches that depth and kept (not
     * re-zeroed, never moved) until the check ends.
     * Allocating all levels up front cost ~700 KiB (~50 us) per check, which
     * glibc served by mmap or a heap it trimmed again at the end of the check:
     * a page fault per 4 KiB, every check, for levels a real program never
     * reaches (a check rarely nests past a handful). NULL (cap and depth 0) is
     * the empty pool every check starts from; a table or level that fails to
     * allocate refuses the push (VELO_ERROR_OUT_OF_MEMORY). */
    void **binding_scratch;
    int binding_cap; /* levels in binding_scratch (grows) */
    int binding_depth;
    /* The SAME pool idiom, for tc_garg_t[TC_MAX_PARAMS] tables
     * -- tc_garg_t is ~152 B, so this table is over 2 KiB too. Independent
     * stack from binding_scratch (a garg table and a binding table can be
     * concurrently in progress at one call site, e.g. check_task_sig_call's
     * `b` and check_task_sig_call_record_inst's `tuple`), so it needs its
     * own depth counter, not a shared one. */
    void **garg_scratch; /* level table, lazy (see binding_scratch) */
    int garg_cap;        /* levels in garg_scratch (grows) */
    int garg_depth;
    /* Two more pools of the same shape: tc_dimocc_t[
     * TC_MAX_DIM_OCC] (check_task_sig_call's dimension-occurrence buffer,
     * ~1 KiB) and velo_bind_result_t (check_task_sig_call's argument-bind
     * result, ~800 B -- one per push, not an array of them). Both were
     * plain locals in check_task_sig_call, which is on the recursive
     * expression-checking path, so both needed the same pool treatment
     * the tvar_binding_t/tc_garg_t tables got. */
    void **dimocc_scratch; /* level table, lazy (see binding_scratch) */
    int dimocc_cap;        /* levels in dimocc_scratch (grows) */
    int dimocc_depth;
    void **bindres_scratch; /* level table, lazy (see binding_scratch) */
    int bindres_cap;        /* levels in bindres_scratch (grows) */
    int bindres_depth;
    /* tc_sig_t itself is the biggest of these: `type_t
     * params[TC_MAX_PARAMS]` plus `ret`/`extern_c_ret` is over 2.5 KiB, so a
     * plain `tc_sig_t x = {0};` local -- a shape several functions build to
     * pass to inst_type_same or hold a lambda's inferred signature -- is over
     * budget by itself. One per push, like bindres_scratch. */
    void **sig_scratch; /* level table, lazy (see binding_scratch) */
    int sig_cap;        /* levels in sig_scratch (grows) */
    int sig_depth;
    /* A pool of `const velo_ast_node_t *[VELO_NODEPTR_SCRATCH_LEN]` arrays:
     * two macro-system functions each held a 256-pointer
     * (2 KiB) array as a plain local -- over budget by itself, same shape
     * as the other pools above. */
    void **nodeptr_scratch; /* level table, lazy (see binding_scratch) */
    int nodeptr_cap;        /* levels in nodeptr_scratch (grows) */
    int nodeptr_depth;
    /* The arguments of the calls being bound through which a callee may
     * alias one `mut` argument into another (tc_call_alias_begin): a stack,
     * a call nested in an argument pushes above its caller's. Grows. */
    struct tc_alias_pos *alias_pos;
    size_t n_alias_pos;
    size_t alias_pos_cap;
    /* The borrowing return (docs/mutability-design.md DEC-802-4 (b),
     * typecheck_frozen_borrow.c): the reach the current callable's `return` /
     * `yield` / `fail` values fold into, the LAMBDA being checked (its
     * parameters' slots), the summaries and call records (an opaque table),
     * and whether a summary grew (the Pass 1.5 fixpoint loops on it). */
    tc_reach_t ret_reach;
    const velo_ast_node_t *cur_lambda;
    struct tc_borrow_state *borrow;
    bool borrow_changed;
    /* Nodes a desugar unlinked mid-check (tc_retire_node): flow facts may
     * still name one as a frozen origin, which D10 reads, so each is freed
     * with the checker, not where it was unlinked. */
    velo_ast_node_t **retired;
    size_t nretired;
    size_t retired_cap;
} tc_t;

/* What a struct's record looks like in the emitted C. */
typedef struct {
    int64_t size;    /* the record's size, rounded up to `align` */
    int64_t align;   /* what an instance is aligned to: max(natural, @align) */
    int64_t natural; /* the widest member's alignment, BEFORE any `@align` */
} struct_layout_t;

/* Why an int-valued constant expression folds, and how far.
 *
 * A compile-time condition may compare ORDINARY ARITHMETIC over int literals
 * (`@compile_assert(1 + 2 == 3, ...)`), not only `@`-forms. That is worth its
 * own evaluator for a reason beyond convenience: a REFINEMENT TYPE's predicate
 * must be checkable against a literal at compile time, and the
 * alternative -- a second evaluator living beside this one -- is the
 * silent-divergence class this project pays most for. ONE evaluator, reachable
 * from both, tested here.
 *
 * ARITHMETIC WRAPS, deliberately, because velo's int wraps at run time and the
 * whole value of folding here is that it AGREES with running the same
 * expression. Done in unsigned so the wrap is defined rather than C UB.
 *
 * `**` IS DELIBERATELY ABSENT: it is rare in a predicate and its overflow
 * behaviour would need its own agreement check against the runtime. Add it
 * when something wants it, with a measurement, not speculatively.
 *
 * THE ARITHMETIC ITSELF IS NOT WRITTEN HERE. `+ - * // % neg` come from
 * velo/lang/int_ops.h, which exists precisely so that "both backends agree
 * exactly because they call the same functions, not two copies" -- and a
 * folder that re-implemented them would be a THIRD copy, invisible when it
 * drifted, inside the tool whose entire rationale is preventing exactly that.
 * The INT64_MIN edge cases live there too (`b == -1` in ifloordiv/imod, the
 * unsigned round-trip in iadd/isub/imul/ineg), so this function has none.
 *
 * `@`-FORMS FOLD HERE TOO -- this really is the one evaluator, not the lower
 * of two layers. It briefly was two: this function folded literal arithmetic
 * and `fold_meta_int` added a bare-`@sizeof` arm on top, which left a seam
 * VISIBLE FROM THE LANGUAGE (`@sizeof(H) == 4 + 4` compiled while
 * `@sizeof(H) * 2 == 16` was rejected, because the `*` put the `@sizeof`
 * inside arithmetic this function could not see) and would have been inherited
 * by every refinement predicate that called it directly -- a rival
 * evaluator by accident, the exact thing this evaluator exists to prevent.
 * `fold_meta_int` is now a thin wrapper that adds only DIAGNOSTICS, so both
 * entry points see the identical set of foldable forms.
 *
 * THE PRICE, AND IT MATTERS: THIS FUNCTION IS NOT
 * SPECULATION-SAFE. It takes `tc` and a failing `@` form reports through it as
 * it folds, so a merely TRIAL fold can latch an error into the type check --
 * `1 // 0 == @sizeof(str)` reports whichever fault is evaluated first, which
 * is why the caller below folds its left operand fully before touching its
 * right. A caller that wants to TRY a fold and fall back to a runtime check
 * (which is what a refinement predicate over a non-literal argument must do)
 * cannot simply call this and ignore the result.
 *
 * The seam for such a caller is to SAVE AND RESTORE `tc->failed` around the
 * trial fold -- and ONLY that. `tc_fail` latches one error into `tc`, and
 * `tc.msg`/`error`/`line`/`col` are read only under `if (tc.failed)`, so
 * leaving them dirty is harmless.
 *
 * DO NOT REACH FOR `tc->quiet` HERE, even though it looks like the same thing
 * and the return-inference pre-pass uses it. Under `quiet` `tc_fail` is a
 * no-op, so `tc->failed` never latches -- and `meta_sizeof_arg_type` signals
 * failure by RETURNING `!tc->failed`. A `@sizeof` over an erroneous expression
 * therefore comes back CF_OK with a fabricated number: MEASURED by a reviewer,
 * `@compile_assert(@sizeof(g(1, 2)) == 8, ...)` on a zero-argument `g` folded
 * to 8 and the program COMPILED, exit 0, assertion silently satisfied, where
 * un-quieted it is "too many positional arguments". A quiet fold does not
 * suppress the report, it destroys the failure signal.
 *
 * If a future caller needs the `@` arm itself disabled rather than its
 * reporting, add an explicit `speculative` flag (and give
 * `meta_sizeof_arg_type` a real out-param instead of probing `tc->failed`);
 * do not reintroduce a second evaluator.
 *
 * NOT_CONST is not an error -- it means "this is a runtime expression", which a
 * caller may legitimately try and then fall through, SUBJECT TO the
 * speculation caveat above. DIV_ZERO and BAD_LITERAL
 * are real faults, kept separate from it AND from each other so each message
 * can say what actually happened instead of the generic "must fold at compile
 * time" -- BAD_LITERAL in particular would surface as "the other side must be
 * an int literal", which is false advice when the author DID write one and it
 * simply does not fit in an int64. */
typedef enum {
    CF_OK,
    CF_NOT_CONST,
    CF_DIV_ZERO,
    CF_BAD_LITERAL,
    /* A `@` form was recognised and FAILED, reporting its own diagnostic
     * (e.g. `@sizeof` of a container).
     *
     * NOT to prevent a double message -- `tc_fail` latches the first error and
     * drops every later one, so a second report is already a no-op. What this
     * buys is that the CALLER STOPS: without it the result is
     * indistinguishable from NOT_CONST, so fold_meta_cond would fall through
     * into the `@sizeof`/`@typeof` arms and re-fold a form already known to
     * have failed. Do not "simplify" it away on the double-message premise. */
    CF_ERROR
} const_fold_t;

/** DEC-MACRO-7's own DEPTH bound (its default, 64), for the ONE place macro
 *  expansion recurses in C rather than looping: expand_macro_expr re-enters
 *  check_expr on the freshly spliced result, so a self-recursive EXPRESSION
 *  macro (`@macro task f(x) -> int: return @quote(@f(x))`) grows the C stack
 *  by one frame (check_expr -> check_meta_expr -> expand_macro_expr ->
 *  macro_expand -> check_expr, DEC-MACRO-7's whole reason to bound DEPTH
 *  separately from COUNT) per expansion. VELO_LANG_MACRO_MAX_EXPANSIONS
 *  (10 000) is far past what an 8 MB default stack survives — MEASURED:
 *  SIGSEGV, no diagnostic, before this bound existed. The statement path
 *  (try_expand_macro_stmt) never needs this: it SPLICES into the enclosing
 *  block and lets check_block's ordinary loop re-visit the result, which
 *  costs no C stack per expansion. */
#define VELO_LANG_MACRO_MAX_DEPTH 64

/* The three outcomes of trying a block statement as a macro invocation
 * (try_expand_macro_stmt, below):
 *   NOT_MACRO — `st` was not `@name(...)`, or `name` is a known attribute, or
 *               it resolves to no visible `@macro` task; check_block should
 *               check `st` the ordinary way.
 *   SPLICED   — the invocation expanded and its statements now sit at `at`;
 *               check_block must NOT advance past `at` (the same convention
 *               expand_meta_if/_for use), or the fresh statements are never
 *               checked.
 *   SKIPPED   — `st` named a macro but nothing was spliced (the quiet
 *               provisional pass, or an error — tc->failed tells them
 *               apart); check_block advances past it normally. */
typedef enum {
    VELO_MACRO_STMT_NOT_MACRO = 0,
    VELO_MACRO_STMT_SPLICED,
    VELO_MACRO_STMT_SKIPPED,
} macro_stmt_outcome_t;

/* One free-variable CAPTURE a parallel-for body
 * reads from an enclosing scope -- name + resolved type, copied BY VALUE out
 * of `tc->syms` (which reallocs on a later sym_define, so a raw sym_t*
 * would not survive past the point it is gathered) so the synthesized
 * child can take it as an extra shared/by-value argument. Shared between
 * typecheck.c's check_block (which declares the `pfor_captures_t` a
 * `parallel for` statement fills) and typecheck_derive_pfor.c's collect/
 * desugar pair, which fill and consume it. */
typedef struct {
    const char *name;
    uint32_t len;
    type_t ty;
} pfor_capture_t;

/* Bounded by TC_MAX_PARAMS: a synthesized child's params are `out`, `i`,
 * then one per capture, so this leaves room for the fixed two. */
#define PFOR_MAX_CAPTURES (TC_MAX_PARAMS - 2)

typedef struct {
    pfor_capture_t items[PFOR_MAX_CAPTURES];
    int count;
    /* The first capture of a kind the desugar cannot lower (a char, enum,
     * optional, bytes, Tensor, …): non-NULL names it (bad_len and bad_ty are
     * valid only then) and the checker refuses the loop; `overflow` is
     * reported first. */
    const char *bad_name;
    uint32_t bad_len;
    type_t bad_ty;
    /* Set when a capture of a supported kind found the table full: more than
     * PFOR_MAX_CAPTURES of them. The checker refuses the loop. */
    bool overflow;
} pfor_captures_t;

/* One comprehension's parallel verdict, keyed by its module and position
 * (typecheck_derive_par.c): an Array binding's fill, or a List
 * comprehension with the kind of its element. */
typedef struct {
    uint16_t mod_id;
    uint32_t line;
    uint32_t col;
    bool eligible; /* every instance of the site was eligible */
    bool fill;     /* an Array binding's fill, else a List comprehension */
    velo_lang_type_kind_t elem; /* a List comprehension's element kind */
} tc_par_seed_t;
typedef struct tc_par_seeds {
    tc_par_seed_t *items;
    size_t n;
    size_t cap;
} tc_par_seeds_t;

/* The cross-TU function seam and the shared types declared beside it. */
#include "velo/lang/typecheck_seam_expr.h"
#include "velo/lang/typecheck_seam_types.h"

#endif /* VELO_LANG_TYPECHECK_INTERNAL_H */
