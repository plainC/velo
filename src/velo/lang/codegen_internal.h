/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_internal.h
 * @brief The C backend's CORE seam: what (nearly) every codegen TU needs.
 *
 * The C backend's private declarations are split by AREA into seam headers,
 * and each codegen*.c includes exactly the seams it uses. A declaration lives
 * in the seam of the TU family that DEFINES it (a header-only type or macro
 * in the seam of the code that owns it), so the seam named after an area is
 * that area's import list:
 *
 *   codegen_internal.h          cg_t and the types it embeds, cg_ctype_t,
 *                               decline tracing (CG_DECLINE), cg_fail, the
 *                               C-expression AST (codegen_cx.c), name
 *                               allocation (codegen_alloc.c) and codegen.c's
 *                               own helpers (call shapes, user-name mangling,
 *                               locals, comments), codegen_borrow.c,
 *                               codegen_borrow_alias.c and codegen_decline.c
 *                               (program_is_native)
 *   codegen_types_internal.h    codegen_types.c, codegen_types_ctype.c,
 *                               codegen_types_closure.c,
 *                               codegen_types_frame.c, codegen_ctype.c,
 *                               codegen_eq.c, codegen_eq_nest.c,
 *                               codegen_eq_tuple.c
 *   codegen_classify_internal.h codegen_classify.c, codegen_classify_call.c,
 *                               codegen_classify_await.c
 *   codegen_copy_internal.h     codegen_native.c, codegen_native_boundary.c,
 *                               codegen_native_graph.c, codegen_copy.c,
 *                               codegen_cross.c (the crossing table),
 *                               codegen_refusal_walk.c
 *   codegen_refusal_walk_internal.h codegen_native_boundary.c <->
 *                               codegen_refusal_walk.c (the refusal mode)
 *   codegen_feature_internal.h  codegen_feature.c, codegen_feature_spawn.c,
 *                               codegen_extern.c
 *   codegen_expr_internal.h     codegen_expr*.c, codegen_render.c,
 *                               codegen_render_desc.c, codegen_seq.c
 *   codegen_expr_arms_internal.h codegen_expr*.c
 *   codegen_gate_internal.h     codegen_gate*.c
 *   codegen_async_internal.h    codegen_async*.c, codegen_gen_trace.c
 *   codegen_stmt_internal.h     codegen_stmt.c, codegen_stmt_match.c,
 *                               codegen_stmt_exit.c, codegen_stmt_lower.c,
 *                               codegen_stmt_fuse.c,
 *                               codegen_task.c, codegen_struct.c,
 *                               codegen_struct_keyed.c,
 *                               codegen_struct_closure.c,
 *                               codegen_struct_proto.c,
 *                               codegen_export.c, codegen_export_convert.c,
 *                               codegen_export_wrap.c, codegen_module.c,
 *                               codegen_program.c
 *   codegen_plan_internal.h     the exit-plan readers (codegen_stmt.c,
 *                               codegen_stmt_exit.c)
 *   codegen_export_internal.h   codegen_export*.c (the `--emit-lib` records)
 *
 * Every seam includes this one. Like core's sync.h/thread.h these live in
 * src/, are included as "velo/lang/<seam>.h", and must never appear in a
 * public header.
 */

#ifndef VELO_LANG_CODEGEN_INTERNAL_H
#define VELO_LANG_CODEGEN_INTERNAL_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h" /* the native cancel chain */
#include "velo/lang/lang_limits.h"
#include "velo/lang/mangle.h" /* CG_FOR_TEMP_* buffer sizing */
#include "velo/lang/value.h"
#include "velo/types.h"

/* Bytes for a loop temp's full C name: for_temp_base's base (clamped to
 * CG_FOR_TEMP_BASE_MAX - 1 chars), plus the joint, plus the longest role, plus
 * the NUL — which the base's own bound already carries a slot for.
 *
 * Every term is NAMED, and VELO_MANGLE_ROLE_MAX is the point. Spelled as a bare
 * `8` this was right only because mangle.h's cap happened to be 8 too, with
 * nothing making them agree — this change's own defect class, in miniature, in
 * the code arguing against it. Worse, the static assert INVITES the break: add
 * a longer role, be told to bump the cap, bump it, watch the assert go green
 * while these buffers stay put and every temp in the loop truncates onto one
 * name. Derived, it is an identity: the names fit iff role <= ROLE_MAX, which
 * is what the assert says. */
#define CG_FOR_TEMP_BASE_MAX 160
#define CG_FOR_TEMP_NAME_MAX                                                   \
    (CG_FOR_TEMP_BASE_MAX + VELO_MANGLE_JOINT_INTERNAL_LEN +                   \
     VELO_MANGLE_ROLE_MAX)

/* Reported when the program uses a construct this backend cannot lower yet; a
 * distinct code from a genuine runtime fault, so `--emit-c` can tell them
 * apart. */
#define VELO_CG_UNSUPPORTED VELO_ERROR_LANG_UNSUPPORTED
#define CG_DECLINE(task, reason)                                               \
    velo_cg_decline((task), (reason), __FILE__, __LINE__, __func__)

/* A gate row whose condition the CHECKER already refuses (the park-count
 * pattern): reaching it means a compile ran without the checker, or the checker
 * rule drifted. `return CG_CHECKER_BELT(node, why);` asserts FIRST (Debug
 * aborts, so a drifted rule cannot hide behind the decline) and THEN declines
 * (Release / NDEBUG: a clean decline, never a mislowering). The assert comes
 * first on purpose: written the other way round it would be dead. `why` must be
 * a string literal. */
#define CG_CHECKER_BELT(task, why)                                             \
    (assert(false && "checker rule drifted: " why), CG_DECLINE((task), (why)))

/* The native defer stack: the checker's limit, plus the one transaction a
 * body may arm (its body holds no defer and no nested transaction). */
#define VELO_CG_MAX_EU_DEFERS 33
_Static_assert(VELO_CG_MAX_EU_DEFERS == VELO_LANG_LIMIT_DEFERS + 1,
               "the native defer stack is the checker's limit plus a txn");

/* A de-duplicated set of names — a function's params + every local its body
 * binds — gathered so they can all be declared once (function-scoped). Bounded;
 * grows as needed. */
typedef struct {
    char **names;
    size_t count;
    size_t cap;
} local_set_t;

/* Deepest `with Domain()` nesting one native task may have. Bounds both the
 * emitter's open-scope stack and the emitted struct's nursery array.
 *
 * Small on purpose, and it can be: natively the nesting is purely LEXICAL — a
 * sync call to an async task lowers to an implicit spawn, a task of its own, so
 * a called helper's Domain does NOT deepen its caller. That is what lets this
 * be a static per-task fact rather than the VM's dynamic, recursion-unbounded
 * one (VELO_VM_MAX_DOMAIN_DEPTH is 64 for exactly that reason). Hand-written
 * lexical nesting past this is a gate DECLINE, never an overrun. */
#define VELO_CG_MAX_DOMAIN_DEPTH 8

/* Upper bound on distinct angle-bracket `#include` headers cg_sys_header_seen
 * (codegen_extern.c) will register for one program. UNLIKE this file's other
 * closed-set registries, this one is
 * fed by UNBOUNDED user input: emit_native_program's own fixed pushes are a
 * closed set of 8 (stdbool/stdint/math/ctype/errno/stdio/stdlib/string.h),
 * but emit_extern_includes registers every DISTINCT
 * `@extern[header="<...>"]` a program declares, and nothing caps how many
 * distinct C headers a program's FFI surface names. 64 is the fixed 8 plus
 * headroom for that — a GI-binding-style program (many distinct C library
 * headers across its bound surface) is the realistic upper end, not the
 * shipped examples/modules corpus (which never exceeds 2). Overrunning it
 * is a DECLINE, never a silent drop: past this many DISTINCT headers,
 * cg_sys_header_seen cannot recall whether a header was already
 * registered, so a later independent request for the SAME header would
 * duplicate it — the exact defect this registry exists to prevent,
 * reappearing at the cap instead of below it. NO `assert` guards this
 * check (unlike the old fixed fault-site cap): a real
 * program can legitimately reach this cap, so the check is a plain bounds
 * test with a real cg_fail diagnostic — the VELO_CG_MAX_INSTS/
 * VELO_CG_MAX_PROTO_IMPLS posture, not the "should be unreachable, abort
 * loudly if it isn't" one. See cg_sys_header_seen's own doc comment. */
#define VELO_CG_MAX_SYS_HEADERS 64

struct velo_lang_type;
/* The SYNC backend's own per-loop label chain (defined in
 * codegen_stmt_internal.h). See its doc comment for why it is
 * not the async walker's loop_ctx_t reused. */
struct sync_loop_ctx;
struct velo_lang_gen_plan; /* gen_plan.h: the RESUME STATES row */

/* A native C type. The three scalars lower to a plain C register value;
 * CT_STRUCT and CT_LIST_I64 are native but by-reference (arena-allocated
 * pointers). CT_LIST_I64 is a `List[T]` for ANY slot-storable element
 * (ct_slot_storable): int/bool/enum stored directly, a by-pointer native
 * (struct/str/...) as its pointer, a float bit-reinterpreted into the slot —
 * one shared velo_list_i64 storage. Only a non-slot-storable element falls
 * to CT_OTHER, which boxes the whole program. (This comment once claimed
 * List[int] was the only native list — long stale; the claim cost velofmt
 * slice 1 a design detour. See docs/velofmt-gaps.md.) */
typedef enum {
    CT_INT,
    CT_FLOAT,
    CT_BOOL,
    CT_STRUCT,
    CT_LIST_I64,
    CT_STRING,
    CT_ENUM,
    CT_RANGE,
    CT_SET_I64,
    CT_SET_STR,    /* set[str]: velo_cgstr * pointers in the same velo_list_i64
                      slots, deduplicated by string VALUE (velo_cgset_str_*) —
                      the CT_DICT_SI/CT_DICT_II precedent of one ctype per
                      shape. A Set[str | None] too, its None the NULL slot
                      (keyed_arg_ctype). */
    CT_SET_STRUCT, /* set[Struct]: struct pointers in the same velo_list_i64
                      slots, deduplicated BY VALUE through the element struct's
                      generated __hash__/__eq__ via a per-struct
                      velo_cgset_<S>___I___* helper over the SHARED keyed probe
                      (velo/lang/cgkeyed.h, cached hashes + an
                      O(1) index, the VM's own). The struct must have __eq__
                      and __hash__ (the checker's gate); hand-written and
                      @derive'd pairs take the same probe. A COMPOSITE
                      element (a tuple of keys) rides this ctype too, its
                      helpers named by the tuple (keyed_composite_type). */
    CT_DICT_SI,
    CT_DICT_II,
    CT_DICT_STRUCT, /* dict[Struct, V]: velo_cgdict_ii STORAGE (struct
                       pointers in the int64 key slots), keyed BY VALUE
                       through the key struct's generated
                       __hash__/__eq__ via per-struct velo_cgdict_<S>___I___*
                       helpers over the SHARED keyed probe — the
                       CT_SET_STRUCT precedent, key-side. The key struct
                       must have __eq__ and __hash__ (the checker's
                       hashable_key_ok). A composite key rides it too
                       (keyed_composite_type). */
    CT_PROTOCOL,
    CT_FILE,
    CT_SOCKET,
    CT_CHAN,
    CT_SHARED, /* a shared Dict / Set / List handle: `velo_lang_shared_t *`
                  (velo/lang/shared_coll.h), owned by the minting task's
                  channel pool, shared by pointer like a Chan */
    CT_SERVED, /* a served Dict handle: `velo_lang_served_t *`
                  (velo/lang/served.h), owned like a shared one */
    CT_FUNC,
    CT_SUM,
    CT_ERRUNION, /* a fallible result `T ! E` (docs/lang/error-model.md): a
                    per-instantiation BY-VALUE struct velo_cgeu_<n>_<err>_<ok>
                    { int32_t velo__is_err; <okT> velo__ok; velo_cgproto
                    velo__err; } — flat, not a C union (ISO-clean). The error
                    half rides the cgproto {tag, obj} the sum machinery
                    already emits (the checker's synthesized error sum is a
                    real SUM_DECL in program->items). Slice 1: the ok half is
                    a scalar/str/struct; containers decline. */
    /* REPRESENTATION, NOT ARITY. `== CT_TUPLE` answers "does this lower as the
       per-shape by-value struct" — it does NOT answer "is this more than one
       value", and the difference is not academic: a UNIFORM tuple
       (`Tuple[int, int]`) is runtime-identical to a list and lands on
       CT_LIST_I64 instead, so reading this as arity said ONE for two values
       and an `@extern` returning an i32 beside an `Out[i32]` silently dropped
       its C result. For arity ask velo_lang_type_value_count (type.h). */
    CT_ARRAY,    /* `Array[T]` / `Array[T, N]`: a by-reference
                    arena-allocated `velo_cgarray *` (cgarray.h) whose elements
                    are RAW dtype-format bytes — the first ctype in this table
                    whose storage is not a 64-bit slot per element. It IS
                    ct_slot_storable, and the apparent
                    tension is only apparent: what lives in the slot is the
                    `velo_cgarray *` DESCRIPTOR, one pointer like every other
                    ct_is_ptr member, and the block hangs off it. The slot
                    contract never has to answer for an element width that is not
                    8 — the only thing that does is the per-element crossing dup,
                    which is written for arrays (velo_cglist_array_dup and the two
                    dict twins). Positions: a struct FIELD, a spawn ARGUMENT, a
                    spawned RESULT, the OK HALF of a fallible
                    `-> Array[T] ! E` and a List element / Dict value (C1b). Every
                    one deep-copies through velo_cgarray_copy, and
                    type_crosses_by_aligned_copy is the one predicate that admits
                    it. Still refused: a Set element, a Dict KEY (neither __eq__
                    nor __hash__ exists for an array, so a set could only dedup by
                    identity), a Chan element, a tuple position, a generic
                    struct's type argument and a refinement base. */
    CT_TUPLE,    /* a HETEROGENEOUS fixed-arity tuple (`Tuple[int, str]`): a
                    per-shape BY-VALUE struct velo_cgtup_<t0>_<t1> { <T0>
                    velo__p0; <T1> velo__p1; ... } — the second by-value
                    per-instantiation tag after CT_ERRUNION, and it follows that
                    machinery throughout (typedef emitted per program from a
                    usage scan; ct_zero's "{0}" is initializer-only; sync
                    params/returns/locals need no call-path special-casing).
                    A UNIFORM tuple keeps lowering as CT_LIST_I64 — this tag is
                    only minted when the checker left `elem` NULL (positions
                    differ) and every position is representable. Covers:
                    literal, constant index, len, ==, match destructure, sync
                    calls, futures, STRUCT FIELDS (the shape typedefs are
                    emitted before the struct defs and the collection walks
                    field annotations), print (list-style per-position
                    render), and CONTAINER elements / dict values (the slot
                    holds an arena-minted pointer — velo_cgtup*___I___new on store,
                    a deref on read; immutability makes the shared copy
                    unobservable); crossings of tuple-bearing structs or
                    containers decline. A POSITION may itself be a
                    leaf-element List / Set / Dict or a uniform tuple
                    (tuple_container_position_ok): a
                    container pointer the record SHARES, the VM's reference,
                    deep-copied only by a crossing (`___I___copy`). */
    CT_OPTIONAL, /* `T | None` over a by-value scalar payload
                    (docs/optional-design.md DEC-OPT-4 (b)): the
                    per-payload BY-VALUE record velo_cgopt_<token> {
                    bool velo__present; <T> velo__value; }, the third
                    family after CT_ERRUNION / CT_TUPLE (named from the
                    same token table, typedef emitted from a usage scan;
                    ct_zero's "{0}" -- absent -- is initializer-only).
                    REPRESENTATION, NOT ARITY, as CT_TUPLE says. */
    CT_VOID, /* a task that returns nothing (None): no result value. A run_fn
                still returns velo_task_status_t; a helper is a `void` C fn. */
    CT_OTHER
} cg_ctype_t;

/* The name-allocation subsystem: one C variable per
 * (velo name, declared C identity) pair. The machinery lives in
 * codegen_alloc.c; the lowering TU walks cg->alloc_head to hoist
 * declarations and holds savepoints by value, so the record types are
 * shared. */
typedef struct cg_alloc {
    const char *name; /* the velo name (AST-owned bytes) */
    uint32_t len;
    int ordinal; /* 1-based per name; 1 = the plain spelling */
    int ct;      /* the declared identity: a cg_ctype_t (kept int with the cx
                    node's ct) */
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type *ltype;
    bool is_param; /* declared by the signature, not hoisted */
    struct cg_alloc *next;
} cg_alloc_t;

/* The path-current allocation of one name. */
typedef struct cg_alloc_cur {
    const char *name;
    uint32_t len;
    cg_alloc_t *cur;
} cg_alloc_cur_t;

/* A savepoint of the path-current map (arena-copied around branch arms). */
typedef struct {
    cg_alloc_cur_t *entries;
    int count;
} cg_alloc_save_t;

/* Ceiling on awaits in ONE expression statement (the multi-await widening).
 * Each await is a park (a resume state) and each but the last a persisted
 * slot; the gate declines past the cap with a named row rather than growing
 * the subst seam unboundedly. */
#define VELO_CG_MAX_EXPR_AWAITS 4

/* The identity the EMITTER declares a local from: emit_native_type spells a
 * CT_STRUCT as `struct <sdecl> *` and a CT_ENUM as `enum <sdecl>`, and every
 * other ctype from the ctype alone. The FIRST binding types the one C variable
 * a name gets, so the question is DIRECTIONAL: can the declaration the first
 * binding produces represent a later binding's value?
 *
 * Comparing the ctype ALONE is not enough and was the first attempt's bug:
 * cg_ctype_t collapses every struct to CT_STRUCT, so `for n in List[P]` then
 * `mut n: Q = …` compared equal and still emitted
 * `n = velo_new_Q(...)` into a `struct velo_user_P *n`.
 *
 * A methodless generic struct's instances share one sdecl but are distinct
 * C structs, so its identity also compares the instance arguments
 * STRUCTURALLY (struct_insts_differ). Structurally, not by pointer: the
 * annotation's type node and a call's return type node are different
 * pointers for one type (`mut b: Box[int] = Box(1)` then `b = mk(7)`). */
struct local_ident {
    cg_ctype_t ct;
    const velo_ast_node_t *sdecl;
    bool capture; /* a match-pattern capture, not a binding statement */
    const struct velo_lang_type *ltype; /* per-shape kinds compare SHAPES */
};

/* The most comprehensions one expression builds ahead of itself
 * (cg_comp_hoists), and how deep those builds nest (an element's own hoists
 * inside a hoisted comprehension): the gate's and the emitter's stacks. */
#define CG_MAX_COMP_HOISTS 8
#define CG_COMP_HOIST_STACK (4 * CG_MAX_COMP_HOISTS)

/* The scope-trace request of velo_lang_codegen_scope_trace: the stream the
 * trace goes to, and whether the emission reached the point that writes it. */
typedef struct {
    FILE *out;
    bool done;
} cg_scope_trace_t;

/* A borrowed name: @p len bytes at @p text, not NUL-terminated. */
typedef struct {
    const char *text;
    uint32_t len;
} cg_name_slice_t;

// one cg_t per emit on the stack; field order groups by concern
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
    FILE *out;                   /* where the C text is written */
    int indent;                  /* current indentation depth */
    const velo_ast_node_t *prog; /* the PROGRAM, for task-name resolution */

    /* THE UNIT'S USER-SYMBOL PREFIX — `VELO_MANGLE_USER_PREFIX` unless the
     * module wrote `@abi[prefix="myns"]`, in which case it is that value plus
     * the `_` the backend appends (`myns_`). Trailing separator INCLUDED, so
     * this is a drop-in for the `"velo_user_"` literal, spelled once rather
     * than typed at each of the thirty-odd call sites feeding emit_user_name.
     *
     * NEVER read the length with strlen at a use site: `user_prefix_len` is
     * here because two places SKIP the prefix off a freshly minted name to
     * recover the bare user half (the per-struct set/dict helper infixes), and
     * both must spell the skip as the prefix length, not the constant `10`: a
     * user-given prefix of any other width would read past — or into the
     * middle of — the name.
     *
     * It is a property of the UNIT, so it lives beside lib_mode/module_mode
     * rather than being threaded through the name-minting calls: every one of
     * those already takes `cg`. It is derived from the AST (the attribute
     * rides the source), which is what lets velo_lang_codegen_c stay
     * self-sufficient with only a PROGRAM node — there is no prefix parameter
     * on any of the three public entries and there must not be one, or the
     * CLI and the source could disagree about a unit's namespace. */
    const char *user_prefix;
    size_t user_prefix_len;

    /* The C symbols the unit's `@extern`s name (each identifier of `name=`)
     * and the stems of its struct fields' names, each sorted, the text
     * borrowed from the AST and the arrays in cx_arena; filled by
     * cg_collect_extern_syms before any C is written, so cg_ident_escape
     * keeps a user name off a C function the unit calls by name and leaves
     * a field's spelling to the unit-independent rule. */
    cg_name_slice_t *extern_syms;
    size_t extern_sym_count;
    cg_name_slice_t *field_stems;
    size_t field_stem_count;

    /* LIBRARY MODE (`--emit-lib`, EMB1). The same emitter, minus the driver
     * `main`, plus an exported wrapper per `@export` task and the generated
     * header that declares them.
     *
     * `lib_hdr` is where that header is written, `lib_prefix` is the C symbol
     * prefix every exported name carries (the source file's stem, so `add` in
     * `mathx.velo` is `mathx_add`), and `lib_hdr_name` is the BASENAME the
     * emitted unit `#include`s. The last is a separate field rather than
     * `<lib_prefix>.h` because the driver may relocate AND rename the header
     * (`--emit-lib-header`), and a unit including a name nobody wrote is a
     * missing-file error in the HOST's build. All are NULL/absent outside
     * library mode, and `lib_mode` is the ONE thing the emitter branches on —
     * a second "am I in library mode?" test derived from `lib_hdr != NULL`
     * would be a duplicate of one fact on two axes. */
    bool lib_mode;
    FILE *lib_hdr;
    const char *lib_prefix;
    const char *lib_hdr_name;

    /* MODULE MODE (`--emit-module`, EMB3). Deliberately NOT a variant of
     * library mode: `--emit-lib` SUBTRACTS the entry task (a sync `@export`
     * lowers to a plain C function the host's own thread runs), while this
     * mode KEEPS it and adds a `velo_module_task_t` factory that mints it —
     * the emitted unit is `--emit-c`'s, byte for byte, plus the module
     * surface at the tail. That is why the two modes share no field: they
     * agree on nothing except that neither emits a driver, and the driver was
     * never in the emitted unit to begin with (codegen_driver.c is appended by
     * the harness).
     *
     * `module_name` is the module's registry name AND the `VELO_MODULE(sym,
     * ...)` suffix, so the manifest is `velo_module_<module_name>` — the very
     * symbol src/CMakeLists.txt's generated registration unit declares for a
     * statically-linked module. NULL outside module mode; `module_mode` is the
     * one thing the emitter branches on, for the reason lib_mode's comment
     * gives. */
    bool module_mode;
    const char *module_name;
    const local_set_t *locals; /* the current function's names (temp clashes) */

    /* The names of the current ASYNC task's by-ref await/select/recv bindings
     * whose adopted region lives in a per-binding SLOT (`<name>___I___brgn`,
     * reclaimed at each re-adopt) instead of the velo__regions pool — the
     * escape-gated set from collect_region_slot_bindings. Set (like `locals`)
     * only while emit_native_async_run emits a body; NULL elsewhere, and the
     * adopt sites fall back to the pool for any name not in it. */
    const local_set_t *region_slots;

    /* The names of the current ASYNC task whose received channel lives in a
     * per-binding pool HOLD (`<name>___I___bchn`, the hold's index): each
     * adopt into the name releases the channel it held before
     * (collect_chan_hold_bindings, chan_bind_plan.h). Set and cleared with
     * region_slots; a name not in it keeps the plain pool hold. */
    const local_set_t *chan_holds;

    /* The FRAME whose body is currently being emitted:
     * the ASYNC task while emit_native_async_run builds its run_fn, the
     * lazy GENERATOR while its step (or close) function is built -- NULL
     * everywhere else, including a SYNC body (whose own engine is
     * cg->alloc_active) and the struct-declaration passes (which call
     * cg_frame_collect_idents with their own decl). Read by
     * cg_frame_spelling's callers: cg_alloc_bind's frame mode and
     * cg_alloc_use_typed (codegen_alloc.c's cg_alloc_in_frame is the one
     * test) and cg_frame_bind_spelling -- a frame name may have more than
     * one member (struct cg_frame_idents). */
    const velo_ast_node_t *frame_decl;
    /* The module @p frame_decl was emitted for -- set together with it,
     * same lifetime. Needed alongside it (rather than reading
     * frame_decl->mod_id) because native_local_type's own `mod` parameter
     * is the caller's chosen module context, not necessarily the decl's
     * own -- emit_native_async_struct/_run already receive it as a separate
     * argument from their callers for that reason, and this mirrors it. */
    uint16_t frame_mod;
    /* the member collection of each name of the frame being
     * emitted, memoized (cg_frame_idents_of) -- every write, read and
     * persist site asks it, and the pure collection walks the whole body
     * per question. Keyed on (frame_memo_decl, frame_memo_mod): a question
     * about any other frame resets it. Lives in cx_arena (codegen_types.c
     * owns the entry type). */
    struct cg_frame_memo *frame_memo;
    int n_frame_memo;
    int frame_memo_cap;
    const velo_ast_node_t *frame_memo_decl;
    uint16_t frame_memo_mod;
    /* While emit_native_async_run builds a run_fn: the pools its task
     * struct declares that a loop pass may rewind (cg_async_scope_pools, the
     * term the struct emitter declares the mark fields under); 0 otherwise.
     * Same lifetime as frame_decl; read only by emit_async_loop,
     * emit_async_chan_for, emit_async_file_for and emit_async_recv_loop,
     * which ask cg_loop_rewinds whether a loop's rewind covers them. */
    unsigned async_scope_pools;

    /* True while a lazy generator's STEP function body is being emitted
     * (emit_native_gen_machinery): a bare `return` there is exhaustion —
     * `return VELO_GEN_DONE;` — not the collect-fn's `return velo__gen_acc;`.
     * The same statement emitters serve both drivers; this flag is the split.
     */
    bool in_gen_step;
    /* True while the step function being emitted belongs to a FALLIBLE
     * generator (cg_gen_is_fallible of the generator emit_native_gen_machinery
     * is on). Set and cleared with `in_gen_step`, and read at exactly THREE
     * sites: the two ERROR-EXIT arms in codegen_stmt*.c that a step shares with
     * every other driver — the `fail` arm and lower_eu_propagate_proto, which
     * would otherwise emit `return <union>;`, not the step's C return type —
     * and the step SIGNATURE in codegen_async_gen.c, which is where the
     * `velo__gerr` out-parameter those two write is declared. Armed `defer`
     * bodies do NOT read it: they are emitted ahead of both arms
     * unconditionally, by the exit edge rather than by this flag. */
    bool in_gen_step_fallible;
    /* True while emitting an EAGERLY-COLLECTED generator's own body
     * (emit_native_task_one, task->is_generator; native_has_fallible is
     * implied, program_has_generator). This generator's OWN
     * velo_gen_depth_enter() (one persistent level held for the whole
     * eager collection) has already succeeded by the time this is true,
     * so EVERY exit the body can take from here on — a per-statement
     * guard bail (lower_native_error_bail), an explicit `fail`
     * (VELO_AST_FAIL), or a bare `return` (VELO_AST_RETURN) — must leave
     * through the SAME `goto velo__gen_leave;` label
     * (emit_native_task_one) that runs velo_gen_depth_leave() exactly
     * once before the real return, rather than returning directly: the
     * depth counter is THREAD-local with no per-task reset, so a leaked
     * level here silently overcounts every LATER generator pull on the
     * same OS thread, not merely something scoped to this task. False
     * for the entry guard (before enter() runs — nothing to leave yet)
     * and for the enter() check's own failure bail (also nothing to
     * leave); both are emitted with this flag still false. */
    bool in_gen_eager;
    /* `--emit-c --trace-gen`: emit the generator
     * trace hooks (cg_trace_gen_requested, copied once at the emit's start).
     * Every hook site tests THIS, so the unit without the flag is
     * byte-identical to a build that has no trace at all. */
    bool trace_gen;
    velo_lang_eval_diag_t *diag; /* filled on the first failure (may be NULL) */
    bool failed;                 /* stop emitting once set */
    bool park_hoist;   /* run cg_park_hoist_apply before anything is written */
    bool park_hoisted; /* it rewrote the tree: re-check, and lower again */
    /* velo_lang_codegen_scope_trace: when set, a program that lowers natively
     * has its scope trace written to ->out on the final unit, and nothing is
     * emitted. NULL in every emission. */
    cg_scope_trace_t *scope_trace;
    /* The program's region roots, installed once the park hoist has left the
     * tree final (emit_program) and destroyed with the emit. */
    struct velo_lang_region_roots *region_roots;
    /* The unit's items by name (cg_names_create), built once per emit; NULL
     * (out of memory) makes each lookup scan. */
    struct cg_names *names;
    velo_error_code_t error; /* the first failure's code */

    /* True while emitting a suspending task's body: `return e` writes the task
     * struct's result field and jumps to the terminate label instead of a plain
     * C return, and a stray `sleep` (not a top-level statement) is rejected. */
    bool in_suspending_task;

    /* True while emitting the native `main` task's body: a `return e` stores
     * `e` in the task struct's (native-scalar) result field and jumps to
     * terminate (a helper function's `return` stays a plain C return). */
    bool in_native_main_task;
    /* Non-NULL while emitting an IMPLICIT owner's body (the
     * sync-call-to-async shape): the interned `velo__<task>_implicit_end`
     * label a plain `return` jumps to, so the end-of-body drain-join +
     * future-pool free + nursery fini run before terminate (a straight
     * `goto velo__terminate` skipped them — a review-caught leak). Fault
     * paths still go straight to terminate, the WITH owner's semantics. */
    const char *implicit_end_label;

    /* The task/method whose body is currently being emitted — so an error
     * exit (a fail / propagating `!` / the latch bail) knows the return
     * type to leave with. */
    const velo_ast_node_t *cur_native_task;
    /** Set while emit_native_task writes a `__str__`'s render symbol
     *  (str_render_reply_only): its `reply` is the no-call-owed fault. */
    bool reply_render;

    /* True when the native program declares at least one struct, so every
     * native function threads a `velo_arena_t *velo__arena` (structs are
     * arena-allocated by-pointer values). A struct-free native program keeps
     * the plain hand-written shape (no arena param). Set in
     * emit_native_program.
     */
    bool native_has_structs;

    /* True when the native program uses a native list (List[int]), which — like
     * a struct — is an arena-allocated by-pointer value. Either flag means the
     * arena is threaded through every native function. Set in
     * emit_native_program. */
    bool native_has_arrays; /* `Array[T]` storage blocks. */
    bool native_has_lists;
    /** A per-shape heterogeneous TUPLE typedef was emitted. Its `___I___new`
     * mints the shape into the arena, so the program needs velo/arena.h even
     * when nothing else by-pointer appears — see native_uses_arena. */
    bool native_has_tuples;

    /* True when the native program uses a Set[int] (reuses the velo_list_i64
     * storage + the set helpers). */
    bool native_has_sets;

    /* True when the native program uses a Dict[str,int] (velo_cgdict, which
     * needs the string helpers for its keys). */
    bool native_has_dicts;

    /* True when the native program uses a Dict[int,int] (velo_cgdict_ii, int
     * keys — no string dependency). */
    bool native_has_dicts_ii;

    /* True when the program declares a protocol — protocol values are a
     * {tag, obj} velo_cgproto fat pointer with tag-dispatched methods. */
    bool native_has_protocols;
    /* Any fallible task/method (`-> T ! E`) in the program: gates the
     * cgproto typedef (the error half rides it) and the velo_cgeu_*
     * union typedefs. */
    bool native_has_errunions;
    /* Armed defer/errdefer bodies of the task being emitted (both the sync
     * path and the async walkers: emit_async_branch is a defer scope that
     * marks/pops this stack per block). Bodies re-emit at every exit edge,
     * LIFO; errdefer only on the error exits. */
    const struct velo_ast_node *eu_defers[VELO_CG_MAX_EU_DEFERS];
    bool eu_defer_err[VELO_CG_MAX_EU_DEFERS];
    int n_eu_defers;
    /* THE EDGE BEING EMITTED, for the exit plan's S0 recorder (exit_plan.h):
     * the escaping statement / `!` whose obligations
     * lower_eu_defer_bodies_down_to is emitting, a BLOCK at its own
     * fall-through, or NULL. Set by cg_exit_rec_enter / cg_exit_rec_stmt at
     * the statement walkers and the `!` edges. Read to NOTE what was
     * emitted, and by cg_plan_exit to key a RETURN arm's stack copy (the
     * `bare` / `eval` shapes) on its original — never to decide
     * WHAT is emitted, so the C is the same with or without a recorder. */
    const struct velo_ast_node *exit_rec_key;
    /* The innermost loop context of the generator step walker being run
     * (emit_gen_branch's @c lctx; NULL outside one) — read only by the S0
     * recorder (cg_exit_rec_stmt) to note the lazy levels a frame-ending
     * edge leaves, never to decide what is emitted. */
    const struct loop_ctx *rec_lctx;
    /* THE EXIT PLANS (exit_plan.h) of the bodies emitted so
     * far, one per TASK_DECL, built on first read by cg_plan_exit and
     * released by cg_exit_plans_fini. Every escape on BOTH native sides
     * (return, fail, `!`, a fallible lazy pull, break, continue; sync S2,
     * async S3 with its Domain joins) reads its defers (and rewinds, sync)
     * from its plan entry, not from n_eu_defers' marks. */
    struct velo_lang_exit_plan **xplans;
    size_t n_xplans;
    size_t xplans_cap;
    /* THE FAULT PLANS (fault_plan.h) of the bodies emitted
     * so far, one per TASK_DECL, built on first read by cg_plan_site and
     * released with the exit plans. Every fault-site cursor write on both
     * native walkers interns the plan's answer (cg_fault_site_index), the
     * head stamps the HEAD's row (lower_native_head_cond / _site). */
    struct velo_lang_fault_plan **fplans;
    size_t n_fplans;
    size_t fplans_cap;
    /* Nesting depth INSIDE a defer body being re-emitted at an exit edge
     * (0 = not in one). Read by lower_native_stmt to pick the fault model:
     * a statement in a defer body SKIPS on a latched fault, it does not
     * JUMP.
     *
     * It also keeps the fault edge's re-lowering of the armed bodies
     * (lower_fault_defers) from recursing: no statement inside a body takes
     * that edge. And a JUMP from inside a body is a `return` emitted
     * mid-chain, dropping everything the edge had left to emit (pinned by
     * `with_close_before_exit`).
     *
     * The defer_relower_open / _close pair around lower_one_defer
     * (codegen_stmt_exit.c) is the ONE place that lowers a defer body's
     * statements -- the mark-based lower_eu_defer_bodies_down_to (block /
     * task fall-through, the cancel landing) and the plan-based
     * lower_exit_defers_range (every escape) both go through it -- so the
     * counter is maintained there and nowhere else. */
    int in_eu_defer_body;
    /* THE NATIVE CANCEL CHAIN of the async task being emitted
     * (docs/defer-on-cancel-design.md §4.4). `cplan` is that task's
     * cancel plan, built only when it has a chain — a `defer`, or a sync
     * call to a parking callee, whose CALL_JOIN adopts the callee's fault
     * (NULL otherwise — and then nothing below is touched, so such a program
     * emits no cancel machinery). `cancel_head[state]` is the chain
     * head the park that STORES `user_state = state` runs on a cancel (an index
     * into cplan->obs; -1 = nothing to run; -2 = not noted yet), written by
     * cg_cancel_note / cg_cancel_note_none at every resume-label site, each
     * passing the park's own (node, joining scope) — never read off the
     * emitter's live defer / Domain stacks (§4.3). A landing's defer body
     * stamps its fault site without jumping, like every defer body
     * (lower_native_stmt). The cache answers
     * task_has_cancel_chain for a CALLEE without rebuilding its plan per
     * spawn site. */
    velo_lang_cancel_plan_t *cplan;
    /* The park census the hidden-spawn belt asks
     * (velo_lang_call_hides_spawn), made at its first ask; freed by
     * cg_cancel_fini. */
    struct velo_lang_waits *hspawn_waits;
    int32_t *cancel_head;
    int cancel_head_cap;
    /* the generator plan of the async task being emitted, for
     * its RESUME STATES row (gen_plan.h) -- every park's resume-state
     * number is read from it (cg_resume_state), built for every async task
     * at the top of its run_fn emission and released at the next / at
     * cg_cancel_fini. */
    struct velo_lang_gen_plan *rplan;
    /* The resume state RESERVED for each SCOPE_JOIN /
     * CALL_JOIN obligation's cancel-join landing (indexed like cplan->obs; -1 =
     * no landing — the obligation is on no chain, or is not a scope/call join),
     * allocated by cg_cancel_reserve_joins after the body walk and before
     * the resume dispatch is filled, read by emit_cancel_chain. */
    int *cancel_join_state;
    size_t cancel_join_cap;
    /* for each CALL_JOIN obligation, the persisted local
     * naming the result FUTURE of the sync call's implicit spawn (indexed
     * like cplan->obs; NULL = none noted), recorded by the call park's note
     * (emit_await_park_prologue) and read by its cancel-join landing, which
     * adopts a fault the callee's own cancel chain raised. Interned, so it
     * outlives the note. */
    const char **cancel_call_fut;
    size_t cancel_call_fut_cap;
    struct cg_cchain_memo {
        const struct velo_ast_node *decl;
        bool has;
    } *cchain_memo;
    size_t n_cchain_memo;
    size_t cchain_memo_cap;
    /* The C LOOP DEPTH (sync_loop_chain's own `depth` + 1, 0 if the chain is
     * NULL) as it stood the moment the CURRENT defer_relower_open (the
     * mark-based or the plan-based defer run) began re-lowering a defer
     * body's statements — the checker-less-path mirror of the VM's
     * defer_emit_n_loops
     * (compiler.c). Meaningful only while `in_eu_defer_body > 0`; both are
     * maintained together, saved/restored around the same loop, in the one
     * place that lowers a defer body's statements. A break/continue found
     * while re-lowering a defer body and resolving to a target AT OR
     * SHALLOWER than this depth is leaving that very defer body's own
     * governing scope — re-emitting its exit edge would re-enter the
     * defer-body lowering already on the stack, without bound (the emitter
     * crash). The checker already bans this on every path it sees
     * (tc->defer_loop_depth); this is the backstop for a compile that
     * skipped it — there is no PUBLIC entry point that does, which is why
     * this is lower-priority than the VM's own guard, but `--emit-c` is not
     * the only way into codegen's internals, so refusing loudly here still
     * beats an unbounded C-stack recursion. A loop the defer body opens
     * ITSELF is strictly DEEPER than this floor and stays exempt — see
     * break_in_defer_own_loop_ok (tests/lang_cases/typecheck.velo). */
    int eu_defer_entry_loop_depth;
    /* the SYNC backend's own per-loop label chain,
     * innermost first — pushed/popped around every WHILE/FOR. A
     * break/continue resolves against it, to tell a same-level target (still
     * a literal C break;/continue;) from a genuinely multi-level one (a goto
     * to the target frame's own lazily-computed label), and walks it for the
     * rewinds the exit plan names. NULL outside any loop, and reset at each
     * function's own entry. */
    const struct sync_loop_ctx *sync_loop_chain;
    /* THE WALKER LOOPS AROUND A SYNC-LOWERED STATEMENT. A
     * walker (emit_async_branch_plain_stmt, the generator step walker's
     * yield-free fall-back) hands a park-free statement to the sync
     * lowerer; a labelled break/continue in it whose plan target is not on
     * sync_loop_chain targets one of these goto-machine loops instead, and
     * the sync BREAK / CONTINUE arm emits that jump (lower_walker_outer_jump):
     * the plan's defers, the rewinds of every sync level and of each walker
     * level it leaves, the coop charge, the goto. @c sync_outer_task names
     * the async task (its labels are `velo__<task><suffix>`), NULL for a
     * generator step (`velo__<suffix>`). Both NULL outside such a hand-off;
     * saved and restored around it. */
    const struct loop_ctx *sync_outer_lctx;
    const velo_ast_node_t *sync_outer_task;
    /* Monotonic counter minting each labeled loop's unique C label ids
     * (velo__loopN_brk / _cont) — program-wide like match_seq, so two
     * sibling loops (not one enclosing the other, hence free under
     * DEC-63-6 to share a source label) never collide in the emitted C. */
    unsigned sync_loop_seq;
    /* The OPEN `with Domain()` scopes of the task being emitted:
     * n_domain_marks is the current nesting depth (0 = outside any Domain);
     * the scope's nursery slot index IS its depth.
     *
     * A STACK, not the single mark this was through slice 4b. An ESCAPE leaving
     * K scopes emits K drain-joins, innermost first, each preceded by that
     * scope's own defers — the fall-through edge's order, repeated per level.
     * The single mark emitted exactly ONE join, which on the VM half was the
     * slice-4b Blocker: the un-joined outer scope fell to the unwind path and
     * was CANCELLED, so a `return` silently killed the outer block's children
     * instead of waiting for them.
     *
     * Pushed by emit_async_domain_block around its body walk (saved/restored,
     * since a Domain in a loop body opens more than once). An ESCAPE
     * reads its defers and joins from the exit plan
     * (emit_async_exit_edge): the depth is read for the slot
     * (cg_current_nursery_slot, the loop contexts' domain_depth) and to
     * cross-check the plan's verdict (async_exit_leaves_domain, the join's
     * open-scope test). The per-scope armed-defer marks that sat beside it
     * went with S4 (read by nothing since S3). */
    int n_domain_marks;

    /* The nursery a parking call outside every Domain rides, in the task
     * being emitted (task_implicit_nursery_slot). */
    int implicit_nursery_slot;

    /* True when the native program uses a native string (str), another
     * arena-allocated by-pointer value. */
    bool native_has_strings;

    /* True when the native program uses a math builtin (needs <math.h> + the
     * min/max/abs helpers). */
    bool native_has_math;

    /* True when the native program tests `@flags` enum membership (`f in x`)
     * — its velo_cg_flags_in helper lives in cgrt.h, so the include is
     * pulled in even for an otherwise infallible program. */
    bool native_has_flags_in;

    /* True when the native program compares `(x & C) == C2` / `(x | C) !=
     * C2` — a literal constant as one operand of a bitwise `&`/`|` that is
     * itself an immediate operand of `==`/`!=`. GCC's
     * `-Wtautological-compare` pattern-matches that exact syntactic shape
     * (the bitwise op's constant bounds the possible result, which the
     * comparison's own constant then falls outside or always inside of) and
     * is fatal in tools/codegen_parity.cflags on purpose — it is the same
     * flag that catches an emitter bug collapsing two identities onto one C
     * variable (the self-comparison form). A legal velo program can
     * genuinely write this shape, so the emitter breaks the syntactic match
     * with velo_cgbitcmp_opaque (cgrt.h) rather than demoting the warning
     * class. Pulls cgrt.h in even for an otherwise infallible program, same
     * as native_has_flags_in just above. */
    bool native_has_bitcmp_guard;

    /* True when the native program compares a PURE expression against an
     * identical copy of itself (`a == a`, `(x & y) == (x & y)`)
     * on any of `==`/`!=`/`<`/`<=`/`>`/`>=` — the SELF-comparison shape
     * `-Wtautological-compare` also flags, kept apart from
     * native_has_bitcmp_guard just above because neither side here needs to
     * be a literal (node_is_pure_dup's own doc explains why that is the
     * right split: `(x & y) == (x & y)` is exactly the shape
     * binop_is_literal_bitand_or must stay blind to, so the two guards
     * cannot be merged into one predicate without losing what
     * the other keeps catching). Breaks the same syntactic match with the
     * same helper, velo_cgbitcmp_opaque (cgrt.h), so it pulls the header in
     * for the same reason. */
    bool native_has_selfcmp_guard;

    /* True when the native program compares a `bool` with an `int`
     * (binop_is_bool_int_cmp): the bool side is passed through the same
     * velo_cgbitcmp_opaque (cgrt.h) to defeat `-Wbool-compare`, so it pulls
     * the header in for the same reason as the two guards above. */
    bool native_has_boolcmp_guard;

    /* True when the native program holds a range VALUE (r[i]/len(r)) — needs
     * the velo_cgrange type + helpers. A `for i in range(...)` inlines its loop
     * and does NOT create a value, so it does not set this. */
    bool native_has_range;

    /* True when the native program calls hash() on an int-represented scalar
     * (int/bool/char/enum) — the emitter uses velo_lang_hash_i64 (int_ops.h),
     * which cgrt.h supplies. A hash() of a str uses velo_cghash_str (cgobj.h),
     * already forced by native_has_strings (the arg is a string). */
    bool native_has_hash;

    /* True when the native program calls format() —
     * pulls in velo/lang/formatlang.h, which declares the three
     * velo_cg_format_* wrappers the bespoke VELO_AST_CALL_BUILTIN_FORMAT arm
     * emits. Also implies native_has_fallible (a malformed spec faults). */
    bool native_has_format;

    /* True when the native program holds ANY value whose static type is
     * FLOAT — an over-approximation of "the program renders a
     * float via the default print()/f-string path", which is what actually
     * needs velo_lang_float_shortest_repr (formatlang.h): a bare `print(x)`
     * reaches it through render.h's walker (which includes formatlang.h
     * itself),
     * while str(x)'s conversion (cgobj.h's velo_cgstr_from_f64) calls the
     * same function but is always reached alongside native_has_strings,
     * which already forces cgobj.h's own `#include "velo/lang/
     * formatlang.h"`. Over-latching costs a spare #include, never a wrong
     * program (the cgrt.h/cgobj.h precedent above). */
    bool native_has_floats;

    /* True when the native program contains a fallible op (`/ // % ** << >>`,
     * or a list index — which can fault on a zero divisor / bad exponent /
     * shift or index out of range), so every native function threads a
     * `velo_error_code_t *velo__err` latch and the entry task carries a
     * `velo__status`. A fault-free native program threads no latch. Set in
     * emit_native_program. */
    bool native_has_fallible;
    /* The recursion guard's FATAL form: an infallible program that can
     * recurse, with nothing a fault would unwind (no spawn, defer or `with`
     * block, no lambda), refuses a too-deep call by printing the fault line and
     * ending the process (velo_lang_call_depth_end) instead of threading a
     * latch for it. Any other program that can recurse is made fallible. Set in
     * emit_native_program; read by cg_call_needs_depth_guard and the call
     * emitter. */
    bool native_depth_fatal;
    /* The module of cur_fault_node's statement, for the fatal guard's file: a
     * call written elsewhere (an imported default) is blamed on it. Set beside
     * cur_fault_node in the fatal form. */
    uint16_t cur_fault_mod;
    /* THE RECURSION PLAN (velo/lang/recursion_plan.h): the guard points,
     * built at emit_program's start, freed with the exit plans
     * (cg_exit_plans_fini). Read by cg_call_needs_depth_guard. */
    struct velo_lang_recursion_plan *recursion;
    /* How many FILE PARK SITES (velo/lang/file_park_plan.h) the program's
     * nodes are stamped with: under the file latch a File operation parks
     * only at one (cg_file_site). 0 under the pipe latch. */
    size_t n_file_sites;
    /* The offload row's CALL whose statement emit_async_io_park is lowering
     * after the park: lower_expr_call emits its finish, not the row. */
    const velo_ast_node_t *offload_finish;
    /* The served Dict op whose statement emit_async_served_park lowers
     * after its park: lower_call_served reads its answer. */
    const velo_ast_node_t *served_finish;
    /* The program DECLARES a runtime="noreturn" @extern (S7a): the
     * velo_extnrt_ wrappers + their trampolines are emitted and the
     * emitted C includes velo/extern_pool.h. A CALL to one additionally
     * latches native_has_fallible (the dispatch can fail — pool empty is
     * the no-inline-fallback error); a mere declaration does not, per
     * the latch-domain discipline. Set in emit_native_program. */
    bool native_has_extern_rt;
    /* The program CALLS an `@extern` a World refuses (not a coroutine, not
     * contained=True): each such call first asks
     * velo_lang_extern_world_refused, the program threads the fault latch, and
     * the emitted C includes velo/lang/simlang.h. Set in emit_native_program.
     */
    bool native_has_refusable_extern;
    /* THE RECORDED @extern PLAN (extern_plan.h): built once
     * per emit in codegen_emit_untimed (after the prune and its re-check),
     * read through cg_extplan by every extern wrapper emitter, wrapper-shape
     * predicate, gate and call site -- none of them classifies an `@extern`
     * annotation or looks a struct up by name on its own. */
    struct velo_lang_extern_plan *extplan;
    /* The program CONTAINS a close(ch): send/recv/close lower close-aware
     * (checked send, recv's closed-and-drained fault, the double-close
     * fault). A close-free program keeps its byte-identical emission. */
    bool native_has_chan_close;
    /* The program binds a `Chan()` mint to a name whose previous channel it
     * releases (node_has_chan_mint_hold): velo_cgchan_rebind_mint is
     * cgrt.h's, so the header is included. */
    bool native_has_chan_mint_hold;
    /* The program CONTAINS a total `match`: its dead edge calls
     * velo_cgmatch_unreachable (cgrt.h), so the header is included. */
    bool native_has_total_match;
    /* The program CONTAINS a bounded mint (Chan(cap)): every send becomes a
     * PARK point (full -> await the send-side wake future). A bounded-free
     * program's sends stay plain statements — byte-identical emission. */
    bool native_has_chan_cap;
    /* The program mints a pipe (`pipe()`): print, write and the File reads
     * can meet a full or empty pipe and park. stmt_is_io_park reads it. */
    bool native_has_pipe;
    /* Some task or method borrows a struct it writes through a hidden
     * spawn, so it works in its caller's frame (task_borrows_caller_frame):
     * an owner then carries the region pool its borrowers adopt into. */
    bool native_has_frame_borrow;
    /* Some task or method borrows any of its caller's objects, read-only
     * included (task_borrows_caller_memory): an owner then carries
     * `velo__frame_leak`, the give-up report folded into velo__joined. */
    bool native_has_memory_borrow;
    /* The program names set_stdin/set_stdout/set_stderr, or binds an @extern
     * of its own that may, so a parking callee's stream table comes back to
     * its caller (velo_stdio_call_return). */
    bool native_has_set_stdio;
    /* Set while emit_async_io_park lowers its statement: the one place a
     * write may leave bytes pending, with a drain right behind it. */
    bool io_park_stmt;
    /* The print and write calls the VM runs WITHOUT parking under the pipe
     * latch (cg_io_no_park). */
    struct velo_lang_nopark_plan *nopark;
    /* Set while a no-park print site lowers its call to the print helper. */
    bool nopark_print_site;
    /* The program uses a REQUEST channel's call machinery (an ask, a reply,
     * or a recv on a `Chan[Req, Resp]`): every async task
     * struct carries a velo_lang_reqstate_t (its in-flight ask + owed
     * replies), settled at terminate, and the emitted C includes
     * velo/lang/reqchan.h. A request-free program's emission is
     * byte-identical. */
    bool native_has_reqchan;
    /* The send statement being lowered RIGHT NOW follows a bounded-send park
     * that RESERVED its slot (codegen_async_park.c's park
     * emitter sets it around the one lower_native_stmt it guards): the send
     * lowers to the velo_*_reserved twins, which consume the reservation on the
     * push and give it back on every arm that does not push. Never set
     * across a park; never set for a send in expression position. */
    bool chan_send_reserved;

    /* True when the native program calls print(). A print line renders
     * through render.h's walker by each argument's descriptor (no boxing)
     * and is written once — to the program's print stream
     * (velo_lang_print_stream(): stdout unless a host installed one), or to a
     * File via velo_cg_put. Also gates the emitted print_stream.h / render.h
     * includes and the print helper (emit_render_print_decl). Set in
     * emit_native_program. */
    bool native_has_print;

    /* True when the native program has a `print(…, file=f)` statement. Gates
     * the velo_cg_put byte sink (which writes rendered bytes to a File through
     * the core File API). Set in emit_native_program. */
    bool native_has_print_file;

    /* True when the native program does File I/O (stdin/open/lines/read/write).
     * A velo_lang_file_pool_t is threaded through native functions (like the
     * arena) to mint handles, and lines() reads through the core File API into
     * a native List[str]. Set in emit_native_program. */
    bool native_has_files;

    /* True when the program calls open() — the write-side helpers
     * (velo_cg_open/ write, which can fault) are emitted only then, so a
     * stdin/lines-only (non-fallible) program never references velo_cgfault.
     * open() is fallible, so a program with open threads the latch. Set in
     * emit_native_program. */
    bool native_has_open;

    /* Function values (closures) — a lambda or a task-as-value, lowered to
     * a POINTER to the per-signature record velo_cgclosure_<m> {owner,
     * layout, fn} (the record of
     * closure.h; fn_type_native decides which signatures). `lambdas` holds each
     * LAMBDA node in program order (its index names velo_cglambda_<i>);
     * `lambda_tasks` the task each is nested in (for resolving capture types).
     * `value_tasks` holds tasks used as a first-class value (each gets a
     * velo_cgthunk_<name>). Set in emit_native_program; native_has_closures
     * gates the closure typedef + helpers. GROWABLE, no program cap:
     * `lambdas` / `lambda_tasks` are parallel and share
     * `lambdas_cap`; register_closures resets the counts and keeps the
     * storage, cg_closure_registry_fini frees it. */
    bool native_has_closures;
    /* THE CAPTURE PLAN (capture_plan.h): every lambda's
     * captured locals, built once per program by codegen_emit (after the
     * prune and its re-check) and read through cg_lambda_caps -- the gate's
     * LAMBDA arm, emit_closure_helpers and the LAMBDA emit site keep no
     * collector of their own. */
    struct velo_lang_capture_plan *capplan;
    const velo_ast_node_t **lambdas;
    const velo_ast_node_t **lambda_tasks;
    int nlambdas;
    int lambdas_cap;
    const velo_ast_node_t **value_tasks;
    /* Parallel to `value_tasks`: the function TYPE of the read that first
     * registered each (its IDENT / ATTR `rtype`), which names the thunk's
     * typed prototype (`static velo_cgfn_<m> velo_cgthunk_<t>;`)
     * -- the C compiler then checks the thunk's head against it. */
    const struct velo_lang_type **value_task_types;
    int nvalue_tasks;
    int value_tasks_cap;
    /* THE FUNCTION-SIGNATURE REGISTRY (design §3.2): every
     * distinct native function type the program reaches, interned by its
     * mangle (fn_sig_mangle). One `velo_cgfn_<m>` function typedef, one
     * `velo_cgclosure_<m>` {owner, layout, fn} record header and one
     * `velo_cgcall_<m>` call helper per entry (emit_fn_forward_typedefs +
     * emit_fn_typedefs);
     * a function type the registry does not know cannot be spelled
     * (emit_native_type cg_fails) and fn_type_native declines it, so a gate
     * and the emitter agree by construction. Built unbound by
     * register_closures (the generic-template rule: a signature with a free
     * type variable is not native and is never registered). */
    struct cg_fnsig *fnsigs;
    int nfnsigs;
    int fnsigs_cap;

    /* THE FAULT-SITE TABLE (T2b): every `path:line:col` a fault can be
     * reported from, interned as each statement's fault edge emits and written
     * out as a `velo__sites[]` array once the whole program has been lowered.
     *
     * Index 0 is reserved for "unknown" and is never handed out, so the
     * emitted `velo__fault_site` slot's zero-initialised value means exactly
     * that. Rows 1.. are the interned sites; `nfault_sites` counts the ROWS
     * INCLUDING row 0, so it is the emitted array's length.
     *
     * Paths are BORROWED from the PROGRAM's mod_paths (or NULL for the main
     * file, which the emitter fills in from its own path argument). */
    struct velo_cg_fault_site {
        const char *path;
        uint32_t line;
        uint32_t col;
    } *fault_sites; /* heap, grown by cg_fault_site_index */
    int nfault_sites;
    int fault_sites_cap;
    /* THE STATEMENT BEING LOWERED, as a row index — the site every fault edge
     * emitted beneath it reports. Set (saved/restored) by lower_native_stmt and
     * by the async walker's two statement loops; read by that same fault edge
     * and by emit_fault_bail_goto, which is the async side's ONE mandatory
     * leave. A cursor rather than a parameter because the ~20 async bail call
     * sites are handed the TASK declaration, never the statement. 0 = no site
     * (nothing to emit). */
    int cur_fault_site;
    /* The NODE cur_fault_site was taken from, saved and restored with it:
     * a fault edge asks the fault plan what it runs (lower_fault_defers). */
    const velo_ast_node_t *cur_fault_node;
    /* While fault_owed_on: what a fault bail owes instead of
     * cur_fault_node's armed head — an exit obligation's fault_next (the
     * DEFER / WITH to run first, NULL = nothing). Set only around
     * lower_owed_fault_bail and the join bails of an edge. */
    const velo_ast_node_t *fault_owed;
    bool fault_owed_on;
    /* Emitting a cancel chain's landings: their defer bodies take no fault
     * bail of their own (the chain runs each in turn). */
    bool in_cancel_landing;
    /* Lowering a generator's close-time defer (lower_gen_close_defer). */
    bool in_gen_close_defer;
    /* The async run whose faults enter its cancel chain (cg_fault_chain_on),
     * and which obligations some fault site heads at (cg_fault_note; indexed
     * like cplan->obs). */
    const velo_ast_node_t *fchain_task;
    bool *fault_live;
    size_t fault_live_cap;

    /* Monotonic counter for unique match subject temps / fall-through labels
     * (velo__matchN / velo__matchN_end), bumped as each match statement emits.
     */
    unsigned match_seq;
    /* monotonic counter minting each SYNC loop-iteration
     * scope's C-local arena mark (`velo__amarkN`) — program-wide like
     * match_seq, bumped only when a loop rewinds, so a program with no
     * rewinding loop emits byte-identically. */
    unsigned scope_mark_seq;
    /* Monotonic counter naming one carried rewind's C temps
     * (velo__cyokN, velo__cyN_k: codegen_stmt.c lower_carried_rewind). */
    unsigned carry_seq;
    /* The sync function being emitted is an eligible CALL scope (the exit
     * plan's call_rewinds): its entry declares the C local `velo__cmark`
     * and every normal exit rewinds to it (codegen_stmt.c lower_call_rewind);
     * call_carries: its `str` / `bytes` result is carried across. Set by
     * emit_native_task_one only; false for every async frame. */
    bool call_rewinds;
    bool call_carries;
    /* The sync function being emitted has a PER-CALL long-lived region (the
     * exit plan's ll_per_call): its body is the static `velo_llb_` function
     * taking `velo__ll`, which its wrapper borrows and adopts (codegen_task.c
     * emit_ll_call_wrapper); a CALL scope adopts it before its rewind
     * (lower_call_rewind). Set by emit_native_task_one only. */
    bool ll_per_call;
    /* lower_native_signature writes the task's `velo_lld_` entry (MM v4
     * slice C): its own signature with a `velo_arena_t *velo__dst<i>` after
     * `velo__arena` per destination parameter. Set around that call only. */
    bool sig_lld;
    /* lower_native_signature writes a parallel comprehension chunk's
     * `velo_par_` entry (codegen_par.c). Set around that call only. */
    bool sig_par;
    /* while emit_async_recv_loop lowers a REWINDING recv
     * loop, the persisted-field expression holding its loop-entry arena mark
     * (`velo__t->velo__scopeN_amark`) — read once, by
     * emit_async_recv_park_into's back edge, and cleared there; NULL
     * otherwise (a standalone recv, a declined loop). */
    const char *recv_loop_amark;
    /* Beside recv_loop_amark when the pass also rewinds the region pool
     * (CG_SCOPE_REWIND_REGIONS): `velo__t->velo__scopeN_rmark`; else NULL. */
    const char *recv_loop_rmark;
    /* The recv loop recv_loop_amark marks (its carried bindings). */
    const velo_ast_node_t *recv_loop_node;
    /* Monotonic counter for a discarded hoisted call's anonymous result temp
     * (velo__discardN, a bare `f(...)` statement calling a
     * parking velo task) — same discipline as match_seq (build order equals
     * serialize order), so two discarded calls in sequence get distinct
     * names. */
    unsigned discard_seq;
    /* Monotonic counter for the ELEMENTWISE FUSION pass's per-statement temps
     * (velo__fzN, the fused result block, and velo__fiN, its loop index) —
     * Same discipline as match_seq: build order equals
     * serialize order, so a nested fused statement cannot reuse a name. */
    unsigned fuse_seq;
    /* Nested-comprehension element temps (XG2): velo__icomp<N> names the
     * per-iteration inner list a comp-in-element-position builds before
     * the outer append; monotonic like match_seq (build order equals
     * serialize order). */
    unsigned icomp_seq;

    /* THE AWAIT SUBSTITUTION SEAM (the await-in-expression widening, grown
     * to MULTI-await by the persisted-temp slices): while
     * emit_async_await_expr_stmt lowers a statement whose expression holds
     * admitted awaits, these map each AWAIT node to the C name its value
     * was read into (the last await's stack transient; every earlier one a
     * typed restore from its persisted velo__xaw_slots entry — see the
     * emitter). lower_native_expr's AWAIT arm emits the mapped name and
     * fails loudly for an unmapped await. Count 0 outside the window. */
    const struct velo_ast_node *await_subst_nodes[VELO_CG_MAX_EXPR_AWAITS];
    const char *await_subst_names[VELO_CG_MAX_EXPR_AWAITS];
    int n_await_subst;

    /* THE HOISTED-CALL SEAM: while emit_async_call_subst_open's
     * caller lowers an `if` whose CONDITION or a `return` whose VALUE is a sync
     * call to a parking task (hoisted_async_call_ok), the call has already been
     * spawned and awaited into a temp; lower_native_expr emits @c
     * call_subst_name for exactly the node @c call_subst_node. NULL outside the
     * window. */
    const struct velo_ast_node *call_subst_node;
    const char *call_subst_name;

    /* THE CHAIN SEAM: while lower_native_chain_flat lowers a long operator
     * chain one spine node at a time, the spine node below the one lowering
     * has already been assigned to the temp @c chain_subst_name;
     * lower_native_expr emits that name for exactly @c chain_subst_node, and
     * cg_seq_group never hoists it again. NULL outside the window. */
    const struct velo_ast_node *chain_subst_node;
    const char *chain_subst_name;
    /* Whether the spine node lowering above @c chain_subst_node is a
     * constant subtree (velo_ast_fold_int folds it): answered once for the
     * whole spine, since a per-node fold would cost a walk of the chain. */
    bool chain_subst_folds;
    /* The containers of the flat chain's `in` spine nodes, each already
     * assigned to the temp beside it (the VM evaluates a container before
     * its key, so before everything below its `in` on the spine);
     * lower_native_expr emits the name for exactly the node. */
    const struct velo_ast_node **chain_pre_nodes;
    const char **chain_pre_names;
    size_t n_chain_pre;
    /* THE COMPARISON-CHAIN SEAM: while lower_expr_chain lowers one of a
     * VELO_AST_CHAIN's links, a VELO_AST_CHAIN_REF k there lowers to
     * @c cmp_chain_names[k] (the operand's temp), or, when that is NULL, to
     * operand k lowered again (a plain read, see lower_expr_chain). NULL
     * outside a link. */
    const struct velo_ast_node *cmp_chain;
    const char *const *cmp_chain_names;

    /* THE NESTED-`!` SEAM: lower_native_stmt hoists the one
     * `!` stmt_nested_tryprop finds in its statement's value ahead of the
     * statement (lower_eu_tryprop_preamble), and lower_native_expr emits @c
     * tryprop_subst_name (`velo__eu<k>.velo__ok`) for exactly the node @c
     * tryprop_subst_node. NULL outside the statement. */
    const struct velo_ast_node *tryprop_subst_node;
    const char *tryprop_subst_name;

    /* THE COMPREHENSION HOIST SEAM: a comprehension used
     * DIRECTLY as a `for`'s iterable or a bare `return`'s value has no
     * single-expression native form — building it needs a full loop, not
     * one C expression, so lower_native_expr cannot lower it in place. It is
     * instead hoisted into a fresh statement-scoped temp immediately before
     * the enclosing statement, exactly like a bound `zs = [...]` already
     * lowers (lower_native_comprehension); this ONE slot then maps that
     * SAME comprehension node (matched by pointer identity, the
     * await-subst seam's own convention above) to the temp's C name, so
     * whichever downstream helper the enclosing statement's own lowering
     * eventually calls (lower_native_expr_to / lower_eu_return_value / the
     * for-loop's own container read) reads the temp back in exactly the
     * shape it already expects for a plain bound name — no second copy of
     * the errunion-wrap / for-container dispatch is needed. One slot, not
     * an array: each of the two call sites covers exactly one comprehension
     * position per statement (the position IS the whole iterable/value, per
     * the gate's own admission — a comprehension nested inside a larger
     * expression rides comp_subst_* below). NULL outside the window. */
    const struct velo_ast_node *comp_hoist_node;
    const char *comp_hoist_name;
    unsigned comp_hoist_seq;
    /* The comprehensions nested in a print() argument or a comprehension's
     * element (cg_comp_hoists), each built into its temp ahead of the
     * expression that reads it (hoist_comprehensions_open/_close); live for
     * that expression's lowering, a stack so an element's own hoists nest. */
    const struct velo_ast_node *comp_subst_nodes[CG_COMP_HOIST_STACK];
    const char *comp_subst_names[CG_COMP_HOIST_STACK];
    int n_comp_subst;

    /* THE ARG-SEQUENCING SEAM (native call-arg left-to-right order). While a
     * statement lowers, a general call whose args have side effects hoists
     * each non-constant arg into a temp assigned via the comma operator in
     * SOURCE ORDER at the call site; the temp's declaration is recorded here
     * and emitted by lower_native_stmt before the statement. `n_arg_temps` is
     * the count PENDING for the statement currently lowering (saved/restored
     * so a nested statement's temps do not leak to its parent — see
     * lower_native_stmt); `arg_temp_seq` is a program-monotonic name counter,
     * so a declared temp name is globally unique and never collides across
     * statements or functions. Only the declaration is hoisted — the
     * assignment stays at the call site, so a conditionally-evaluated arm (a
     * ternary, a short-circuit) is still evaluated only when reached. */
    struct velo_cg_arg_temp {
        const char *name;
        const struct velo_ast_node *sdecl;
        const struct velo_lang_type *ltype;
        int ct;
    } *arg_temps;
    int n_arg_temps;
    int arg_temps_cap; /* allocated entries (cg_arg_temp_new grows it) */
    unsigned arg_temp_seq;
    /* The counter that names each Domain-deadline local apart
     * (cg_ddl_declare). */
    unsigned ddl_seq;
    /* True only while a statement is lowering through lower_native_stmt, which
     * is the one place that emits the pending temps' declarations. A call
     * lowered OUTSIDE that window — a spawn's arguments, which the async
     * walker marshals through its own region hand-off — must NOT sequence:
     * its temp declaration would never be emitted (an undeclared-identifier
     * compile error). Gating on the window keeps sequencing to exactly the
     * statement-context calls whose declarations lower_native_stmt owns. */
    int arg_seq_active;
    /* THE MUTATOR GUARD (cg_seq_guard_begin/_end in codegen_seq.c): while
     * set, cg_seq_group also hoists operands that MAY FAULT into temps and
     * records it in seq_guard_hit, so a statement-level mutator can skip its
     * call once an operand latched a fault. */
    bool seq_guard;
    bool seq_guard_hit;
    /* THE FUNCTION-SCOPE SEQUENCING WINDOW of a state-machine body
     * (cg_fn_seq_open/_drain/_close in codegen_seq.c, whose doxygen
     * lists every site it covers). The async run_fn walker, the lazy
     * generator's step-fn walker and a lambda's expression body
     * (emit_closure_helpers) lower heads, conditions and values into
     * the function body directly, outside any lower_native_stmt window; this
     * window declares the temps those expressions reserve at FUNCTION
     * scope, into `fn_seq_sink` (a placeholder before the resume dispatch).
     * `arg_seq_depth` counts the per-statement / per-spawn windows open
     * INSIDE it: a drain runs only at `fn_seq_depth`, so it never steals an
     * inner window's pending reservations. NULL sink = no window. */
    struct cx_node *fn_seq_sink;
    int fn_seq_base;
    int fn_seq_depth;
    int fn_seq_indent;
    uint16_t fn_seq_mod;
    int arg_seq_depth;

    /* True when the program uses an `any` value (an untyped parameter), carried
     * as a velo_cgproto {tag, obj} — so that typedef is emitted even without
     * protocols. Set in emit_native_program. */
    bool native_has_any;

    /* True when the native program contains an async task — one that suspends
     * (`sleep`) or drives structured concurrency (`with Domain()` / `spawn`).
     * Such a task lowers to a Velo state-machine run_fn (not a plain function):
     * `main` becomes a messaging-tier Domain owner embedding a velo_nursery_t,
     * and a spawned task becomes a suspending child. Pulls the
     * task/timer/nursery headers into the generated TU. Set in
     * emit_native_program. */
    bool native_has_async;

    /* True when an async program binds/awaits a future (`x = await a`, `a =
     * spawn …`), so the owner threads a velo_lang_future_pool_t and each child
     * carries a result future it fulfills on completion. Pulls the future
     * headers in. Implies native_has_async. Set in emit_native_program. */
    bool native_has_futures;

    /* True when the program spawns a task whose parameter takes a by-reference
     * argument snapshotted into a velo_region_t at the spawn call (see
     * param_needs_arg_region). Widens the region.h include gate — a bare spawn
     * (no future) with a by-ref arg emits velo_region_* without any await, so
     * it cannot ride on native_has_futures. Set in emit_native_program. */
    bool native_has_arg_regions;
    /* Any task sends or receives a BY-REFERENCE channel element (region +
     * envelope). Widens the region include gate and pulls in cgchan.h. */
    bool native_has_byref_chan;

    /* True when an async program uses a Socket (listen/connect/accept/
     * sock_recv/sock_send/close over velo_ipc_*). Each such suspending task
     * threads a velo_lang_socket_pool_t; accept/sock_recv park on the fd
     * (VELO_TASK_IO_WAIT). Pulls socket.h/ipc.h/io.h in. Set in
     * emit_native_program. */
    bool native_has_sockets;

    /* True when an async program uses a channel (Chan()/send/recv). The task
     * that mints channels (Chan()) threads a velo_chan_pool_t; recv parks
     * on the channel's wake future. Pulls chan.h in. Set in
     * emit_native_program. */
    bool native_has_channels;
    /* A shared Dict / shared Set value appears: includes cgshared.h. Its pool
     * is velo__chans, so native_has_channels is set with it. */
    bool native_has_shared;
    /* A served Dict appears: includes cgserved.h; its pool is velo__chans
     * too. */
    bool native_has_served;
    /* Any `@extern` declaration with an `Emit[T]` callback slot (GI 7a):
     * the program boots ONE chan host in main's prologue, mints run-
     * lifetime envelopes from the arena at each registration call, and
     * terminates the host at main's terminate. Set in
     * emit_native_program. */
    bool native_has_emit;
    /* Any `with Domain(<deadline>)` in the program: the emitted owner
     * carries a per-scope deadline array and every wait on a child parks with
     * the remaining budget instead of flat. Gated so an unbounded program emits
     * exactly what it did before the feature. */
    bool native_has_domain_deadline;
    /* Any `spawn` site the checker classifies REMOTE-SAFE (*
     * velo/lang/placement.h): the spawn emitter names velo_cg_place() there.
     * READER: codegen_program.c emit_native_program (the include latch:
     * velo/lang/cg_engine.h). (Every native print line is
     * ONE fwrite, atomic under stdio's own lock.) Gated like the deadline
     * above, so a program with no placed spawn emits exactly what it did
     * before. */
    bool native_has_placed_spawn;

    /* True when the emitted C contains a call that can reach
     * tensoraccel.o's CBLAS delegate: cgarray.h's `velo_cgtensor_binop` or
     * `velo_cgtensor_matmul` — the ONLY two tensorkern.h kernels that call a
     * `velo_tensor_accel_*` entry point at all (`velo_tensor_relu` and
     * `velo_tensor_sum_f`/`_sum_i` call none — verified by reading
     * tensorkern.h). A relu-only or sum-only program therefore does NOT set
     * this bit, and must not: it never reaches the delegate, so telling its
     * link line to carry `-lopenblas` would be exactly the over-linking
     * DEC-T6-4-2 measured and this refinement exists to remove. Set DIRECTLY
     * at the emission sites in lower_native_expr (the binop arm always; the
     * shared matmul/relu/sum arm only in its matmul branch), not by a second
     * AST walk that could drift from what actually got emitted — the
     * one-copy rule. `--link-libs`'s runtime CBLAS row (DEC-T6-5(a)
     * refinement, main_emit.c's run_link_libs) reads it back through
     * velo_lang_codegen_used_tensor_kernel() after a throwaway codegen run.
     * Not part of the "widens the include/gate" family above: it changes
     * nothing about what gets emitted, only what a caller later learns about
     * what was. */
    bool native_has_tensor_kernel;

    /* Backing store for the C-expression AST: every cx_node_t
     * and its text/kids arrays are bump-allocated here and freed wholesale by
     * velo_lang_codegen_c — no per-node ownership. */
    velo_arena_t cx_arena;

    /* WHOLE-PROGRAM MEMOS: facts about the unit that a per-decl loop would
     * otherwise re-derive with a whole-program walk. A cg_t is built once per
     * codegen run over one unit that is never edited afterwards, so a filled
     * slot is current: the park hoist edits the tree on the same cg_t but
     * emission stops there, and its only later read (the used-TLS record)
     * is unchanged by it; the zero-initialised cg_t is "unknown". Filled on
     * first ask by the predicates that own a slot (program_has_tls,
     * program_has_chan_of_container_of_struct, program_deepcopies_container_of,
     * program_uses_struct_set_of / _dict_of). */
    uint8_t memo_has_tls; /* 0 unknown, 1 no, 2 yes */
    bool memo_chan_hits_done;
    struct cg_chan_container_hit *memo_chan_hits; /* in cx_arena */
    /* The `.deepcopy()` receivers' (container ctype, element struct) pairs
     * (codegen_struct.c) and the structs that are a Set element / a Dict key
     * (codegen_struct_keyed.c); lists in cx_arena. */
    bool memo_deepcopy_done;
    struct cg_container_hit *memo_deepcopy_hits;
    bool memo_keyed_done;
    struct cg_sdecl_hit *memo_set_elems;
    struct cg_sdecl_hit *memo_dict_keys;

    /* THE NATIVE RENDER DESCRIPTORS (codegen_render_desc.c):
     * one `static const velo_lang_render_desc_t` interned per distinct type
     * a `print` renders (cg_render_desc_intern, called by
     * lower_native_print_stmt) and the `__str__` / enum-form dispatcher keys
     * they reference; written after the bodies by emit_render_tables. Both
     * lists live in cx_arena, in intern order. */
    struct cg_render_desc *render_descs;
    struct cg_render_desc *render_descs_tail;
    uint32_t n_render_descs;
    struct cg_render_key *render_keys;
    struct cg_render_key *render_keys_tail;
    uint32_t n_render_keys;
    /* Which container columns the interned descriptors reach:
     * emit_render_tables' body op gets one arm per kind present, so it
     * never names a container type the unit does not define. Set by the
     * interner (rd_intern) alone. */
    bool render_has_list;     /* a LIST or SET descriptor (velo_list_i64) */
    bool render_has_dict_str; /* a str/bytes-keyed DICT (velo_cgdict) */
    bool render_has_dict_int; /* any other DICT (velo_cgdict_ii) */
    bool render_has_tuple;    /* a by-value TUPLE record */
    /* emit_render_print_decl declared velo__render_print ahead of the
     * bodies: emit_render_tables must then define it (even with no
     * descriptor), or the unit calls an undefined static. */
    bool render_print_declared;
    /* A print site called it (cg_render_print_call). A declared helper no
     * site calls (a user task shadows `print`) is defined `static inline`, so
     * an unused definition is no -Wunused-function warning. */
    bool render_print_called;
    /* main returns `T ! E`: its error line renders through
     * the walker (velo__render_main_error), so the unit
     * includes render.h and emits the helper. Latched with the other
     * native_has_* flags, before the #include block. */
    bool native_has_main_error;
    /* The program renders a List / Set / Dict through str() (an f-string
     * hole included): its text is the print walker's, by one helper
     * (velo__render_str, codegen_render_desc.c). Latched with the other
     * native_has_* flags; the helper is declared ahead of the bodies when
     * set and defined `static inline` unless a site calls it. */
    bool native_has_str_render;
    bool render_str_declared;
    bool render_str_called;
    /* emit_render_main_error_decl declared velo__render_main_error ahead
     * of the bodies: emit_render_tables must then define it. */
    bool render_main_error_declared;

    /* String literals too long for a C string literal (cg_str_lit): the
     * program has source text that long (latched with the native_has_*
     * flags), velo__long_lit was declared ahead of the bodies, and the
     * decoded bytes of each distinct one, in cx_arena, that the unit
     * defines after the bodies (emit_long_lit_table). */
    bool native_has_long_lits;
    bool long_lit_declared;
    struct cg_long_lit *long_lits;
    struct cg_long_lit *long_lits_tail;
    uint32_t n_long_lits;

    /* THE SPAWN GRAPH (structural-queue item c): one computed classification
     * over every task decl and struct method, built once at emit_program
     * entry (cg_spawn_graph_build) from a single walk per body, replacing
     * the four O(N^2-and-worse) recursive axis walks
     * (node_calls_task_async, task_is_child_shape's scans, spawns_reach,
     * and program_spawns_byref_arg's scan-of-scans). Lives in cx_arena, so
     * it is freed wholesale with everything else. Read through the public
     * predicates only (task_is_child_shape, task_needs_async_lowering,
     * program_spawns_byref_arg, the reachability check) — the graph's edge
     * semantics are the predicates' contract, documented at the builder. */
    struct cg_spawn_graph *spawn_graph;

    /* The copy generator's program-level candidates (codegen_copy.c,
     * cg_copy_shapes_build): every `.deepcopy()` receiver, capture, async
     * signature and channel-typed node, recorded once after the spawn graph
     * so a "which shapes does the program mint" query iterates a list
     * instead of re-walking every body. In cx_arena; NULL before the build
     * (the query then walks). */
    struct cg_copy_shapes *copy_shapes;

    /* THE HELPER GC (codegen_gc.c): an `--emit-lib` / `--emit-module` unit is
     * written into a capture with its helper spans marked, and only the
     * helpers something names reach the caller's stream. NULL otherwise. */
    struct cg_gc *gc;

    /* NAME ALLOCATION for the current SYNC function body (task_one /
     * main_task). velo lets one name hold different C
     * types over its lifetime; each incompatible re-binding mints a fresh C
     * variable (`x`, `x___R___2`, …), and uses resolve to the path-current
     * allocation during the linear body build, with save/restore around
     * mutually-exclusive arms (the checker's branch discipline guarantees
     * every accepted use sees exactly one type). Inactive (alloc_active
     * false) in async bodies — the rebind gate still declines those. */
    struct cg_alloc *alloc_head; /* every allocation, mint order */
    struct cg_alloc *alloc_tail;
    struct cg_alloc_cur *alloc_cur; /* path-current allocation per name */
    int n_alloc_cur;
    int alloc_cur_cap;
    bool alloc_active;

    /* ONE-COPY GUARD for the angle-bracket SYSTEM headers this emitter ever
     * pushes by itself: four
     * uncoordinated `#include <stdlib.h>` sites in emit_native_program each
     * decided FOR THEIR OWN FEATURE whether the program needs it (strings,
     * `@extern` runtime glue, async, and a module's factory calloc), and
     * more than one can be true for the same program. A second, CROSS-
     * BOUNDARY case widens the same defect: emit_extern_includes emits a
     * user's own `@extern[header="<ctype.h>"]` (etc.) as a completely
     * separate pass, so a program that ALSO needs that header for a
     * built-in feature got it twice from two passes neither one alone
     * would call redundant (measured: examples/extern_bool.velo duplicated
     * <ctype.h> and <string.h>, examples/extern_out.velo duplicated
     * <stdlib.h>, after the first, narrower fix). A duplicate `#include`
     * line is legal, header-guarded C, but nothing dedups it at check-in time
     * (clang-format does not), so an un-deduped program ships the duplicate
     * verbatim. `sys_headers_seen` is the ONE registry both
     * emit_native_program's fixed pushes AND emit_extern_includes consult
     * — see cg_sys_header_seen (codegen_extern.c) and its thin
     * `emit_stdlib_once` wrapper. Sized to VELO_CG_MAX_SYS_HEADERS, NOT to this
     * file's own closed 8-header census: emit_extern_includes feeds the same
     * array with a program's UNBOUNDED `@extern[header="<...>"]` rows, so the
     * cap has to reflect user input, and overrunning it is a loud
     * cg_fail (see VELO_CG_MAX_SYS_HEADERS' own doc comment) rather than
     * a silent drop that would let a later request re-duplicate a header
     * this registry could not recall. The LENGTH rides beside each
     * pointer rather than a strlen() at compare time: an extern row's
     * entry borrows a slice into the source buffer (the bytes between
     * `<`/`>`), which is NOT NUL-terminated there — strlen() on it would
     * run into whatever source text follows. */
    const char *sys_headers_seen[VELO_CG_MAX_SYS_HEADERS];
    size_t sys_headers_seen_len[VELO_CG_MAX_SYS_HEADERS];
    size_t n_sys_headers_seen;
} cg_t;

/* ==================== C-expression AST =====================
 *
 * The expression family lowers to this small arena-allocated tree and is
 * serialized AFTER the whole expression is built, instead of streaming C text
 * as the walk proceeds. Nodes that reproduce an existing streaming spelling
 * (an identifier, a C string literal, an unconverted sub-expression) DELEGATE
 * to that emitter at write time rather than pre-rendering into a buffer — so
 * no streaming/buffered twin pair is created (a known defect class).
 *
 * Builders + the serializer live in codegen_cx.c; a builder never returns
 * NULL (on arena exhaustion cg_fail latches and a shared empty node comes
 * back), so callers chain without checking.
 */

struct cx_node;
typedef void (*cx_emit_fn)(cg_t *cg, const struct cx_node *self);

typedef enum {
    CX_TEXT,     /* a literal C snippet: text/text_len, written verbatim */
    CX_SEQ,      /* the concatenation of its kids, in order */
    CX_IDENT,    /* a velo identifier -> its C spelling (emit_ident) */
    CX_CSTR,     /* raw bytes -> an escaped C string literal (emit_c_string) */
    CX_DELEGATE, /* an existing streaming helper, via fn */
} cx_kind_t;

typedef struct cx_node {
    cx_kind_t kind;
    const char *text; /* CX_TEXT/CX_IDENT (borrowed or arena) /
                       * CX_CSTR (arena-copied raw bytes) */
    uint32_t text_len;
    struct cx_node **kids; /* CX_SEQ children (arena array) */
    uint32_t nkids;
    uint32_t kids_cap;
    const velo_ast_node_t *ast;        /* CX_DELEGATE payload */
    uint16_t mod;                      /* CX_DELEGATE module context */
    cx_emit_fn fn;                     /* CX_DELEGATE writer */
    const struct velo_lang_type *type; /* CX_DELEGATE type payload */
    int ct; /* CX_DELEGATE cg_ctype_t payload (int since before the enum
               lived in this header; both stay int together) */
    const void *aux; /* CX_DELEGATE extra payload — ARENA-copied if the
                      * source is stack-local; the write happens after the
                      * building frame has returned */
    struct cx_node *paren_inner; /* CX_SEQ built by cx_paren: the node
                                  * between its `(` and `)` */
} cx_node_t;
/* How a struct parameter — a method's receiver or any struct parameter —
 * crosses the sync-call-to-async spawn boundary: the mode
 * struct_param_cross_mode (codegen.c, beside param_is_read_only) computes, and
 * the ONE predicate both the admission (async_call_inputs_alias_free,
 * call_to_async_ok_ex) and the emitter (lower_native_async_spawn_call,
 * codegen_async_spawn.c) read, so the two cannot drift on which mode a given
 * parameter takes. CG_RECV_COPY is a deep copy of a provably read-only,
 * boundary-copyable struct; CG_RECV_BORROW is the caller's own pointer, no
 * region, no copy — sound because the caller is blocked on the spawned child's
 * future for the whole call, exactly the premise the Socket/File
 * borrow rests on; CG_RECV_DECLINE means the parameter may not cross at all. */
typedef enum {
    CG_RECV_DECLINE,
    CG_RECV_COPY,
    CG_RECV_BORROW,
} cg_receiver_mode_t;
/* The stack-buffer size every BUFFERED per-shape namer uses (eu_cname_buf /
 * tup_cname_buf callers): it IS the name-length cap for a type crossing an
 * async boundary — a longer name answers false and the shape declines. The
 * STREAMED namers are unbounded. */
#define CG_CNAME_BUF_MAX 128

/* Defined in codegen.c, codegen_borrow.c and codegen_decline.c. */

/* The driver's `--trace-gen` request for the C backend
 * (velo_lang_codegen_trace_gen; codegen.c). */
bool cg_trace_gen_requested(void);

/* Gate-decline tracing (`--why-not-native`, velo_lang_codegen_trace_declines).
 *
 * The gates are the part of this backend one interrogates most and which
 * answers least: a refusal surfaces as "the C backend cannot natively compile
 * this program", naming neither the declaration nor the rule. Learning either
 * would mean instrumenting a throwaway copy of the tree with fprintf and
 * bisecting.
 *
 * USE IT AT EVERY NEW `return false` IN A GATE:
 *
 *     if (task_has_domain(child)) {
 *         return CG_DECLINE(child, "spawn target opens its own Domain");
 *     }
 *
 * CG_DECLINE always evaluates to `false`, so it drops into a `return` without
 * changing control flow, and costs a single predictable branch when tracing is
 * off.
 * @p task may be NULL (a decline with no declaration in scope reports `?`).
 *
 * The reason is a SHORT rule, not a sentence: it is read in a list, and what a
 * reader needs is which rule fired.
 *
 * `__func__` now rides along as the STABLE half of the
 * machine-readable decline report (`--decline-report`,
 * velo_lang_codegen_decline_report_open/_set_stream): each record's `rule` ID
 * is derived from the enclosing C function's name plus a slug of the reason
 * text, NEVER from `__LINE__` — a gate file split (like this one) or an
 * inserted comment moves every line below it, but renames no function and
 * rewords no reason, so the ID survives exactly the kind of churn line
 * numbers do not. `__func__` costs nothing when neither the trace nor the
 * report is on (same "single predictable branch" as the rest of this
 * mechanism); see codegen.c's `velo_cg_decline` for the slug and the JSON
 * shape. */
/* Which DECLARATION the declines raised from here down belong to, for the
 * `--why-not-native` trace. A gate deep in a block walk is handed the failing
 * STATEMENT — the useful line, but no name, and there is no parent pointer — so
 * the trace fell back to `?` for the first question it exists to answer.
 *
 * Push returns the previous scope; pass it to pop. SAVE/RESTORE, not
 * set/clear: gating NESTS (a spawn's callee, a struct method, a generator's
 * body) and the inner walk must not rename the outer one's declines.
 *
 * The per-declaration gate entry does this for you. CALL IT YOURSELF ONLY WHEN
 * A WALK CROSSES INTO ANOTHER DECLARATION'S BODY — the lazy-generator gate
 * validates the GENERATOR's body during the CONSUMER's gate, and without a push
 * every decline in there is named after the consumer while carrying a line from
 * the generator. That is a WRONG name rather than a missing one, which is worse
 * than the `?` it replaced. The reliable tell for such a site is a `mod_id`
 * taken from a node other than the one being walked. */
const velo_ast_node_t *cg_decline_scope_push(const velo_ast_node_t *decl);
void cg_decline_scope_pop(const velo_ast_node_t *saved);
/* The declaration the gate is walking right now (the innermost push), or
 * NULL outside any gate walk. Read by cg_gate_plan_exit to
 * find the exit plan a GATE consults: the scope is pushed exactly where a
 * walk crosses into another declaration's body, so it names the body the
 * node being asked about belongs to. */
const velo_ast_node_t *cg_decline_scope_decl(void);

bool velo_cg_decline(const velo_ast_node_t *task, const char *reason,
                     const char *file, int line, const char *func);

/* Record the first unsupported/failed construct and stop. Defined in
 * codegen.c. */
void cg_fail(cg_t *cg, const velo_ast_node_t *at, velo_error_code_t code,
             const char *msg);
/* cg_fail's const-safe twin, for a genuinely INTERNAL defect ("should never
 * happen") discovered from inside a read-only gate/classifier -- the
 * native_*_ok family (and classify_async_stmt, codegen_gate_internal.h) takes
 * `const cg_t *`
 * BY CONVENTION, never mutating cg on the ordinary admit/decline path,
 * unlike cg_fail's usual non-const emitter/collector callers. The one cast
 * lives HERE, once, documented, rather than at each such call site: the
 * failure flag is a global "stop the whole compile" signal, not part of
 * any gate's read-only promise to leave cg's emission state alone. Defined
 * in codegen.c beside cg_fail. */
void cg_fail_const(const cg_t *cg, const velo_ast_node_t *at,
                   velo_error_code_t code, const char *msg);
/* The local-name set (params + bound locals, deduplicated). */
void collect_locals(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node,
                    local_set_t *out);
void local_add(local_set_t *s, const char *text, uint32_t len);
bool local_seen(const local_set_t *s, const char *text, uint32_t len);
void local_set_free(local_set_t *s);
/* These nine are defined in the codegen.c family (their natural homes:
 * user_name_parts and emit_enum_cname beside emit_user_name's own
 * name-emission machinery in codegen.c, user_name_parts_dotted beside it,
 * struct_is_multi and emit_struct_cname/_copy_cname beside struct
 * instantiation/mangling in codegen_types.c, struct_decl_crosses_boundary_ok
 * and protocol_decl_of_type beside the rest of the boundary-copyability /
 * protocol-dispatch machinery in codegen_native.c); declared here because
 * codegen_eq.c's per-shape typedef/token emitters need every one of them. */
void user_name_parts(const cg_t *cg, const velo_ast_node_t *decl,
                     const char **mod, uint32_t *modlen, const char **name,
                     uint32_t *len);
/* user_name_parts' module as SOURCE spells it (`gpu.cuda`), for prose, a
 * doc comment or a velo-name string: never a C identifier. */
void user_name_parts_dotted(const cg_t *cg, const velo_ast_node_t *decl,
                            const char **mod, uint32_t *modlen,
                            const char **name, uint32_t *len);
void emit_enum_cname(cg_t *cg, const velo_ast_node_t *edecl);
void emit_user_name(cg_t *cg, const char *pfx, const velo_ast_node_t *decl);

/* Name mangling / user-visible-name spelling — defined in codegen.c beside
 * the rest of the mangling machinery; codegen_task.c's task-signature
 * and codegen_struct*.c's struct/enum emitters need every one of them. */
velo_error_code_t resolve_user_prefix(const velo_ast_node_t *program, char *buf,
                                      size_t cap, velo_lang_eval_diag_t *diag);
void user_name_str(char *buf, size_t cap, cg_t *cg, const char *pfx,
                   const velo_ast_node_t *decl);
void member_cname_str(char *buf, size_t cap, cg_t *cg, const char *pfx,
                      const velo_ast_node_t *owner, const char *member);
const char *user_name_bare(const cg_t *cg, const char *cname);
bool user_name_fits(const cg_t *cg, const velo_ast_node_t *decl);
bool keyed_helper_infix(const cg_t *cg, const struct velo_lang_type *kt,
                        char *buf, size_t cap);
void set_struct_helper_call(char *buf, size_t cap, cg_t *cg,
                            const velo_ast_node_t *set_node, const char *op);
void dict_struct_helper_call(char *buf, size_t cap, cg_t *cg,
                             const velo_ast_node_t *dict_node, const char *op);
void pool_args_string(const cg_t *cg, char *buf, size_t cap);
void emit_decl_doc_label(cg_t *cg, const velo_ast_node_t *d, const char *what,
                         const char *why);
const velo_ast_node_t *find_main_task(const cg_t *cg);
const char *array_accessor(const struct velo_lang_type *at, bool store);
const char *array_dtype_name(const struct velo_lang_type *at);
const char *tensor_unary_op_cname(int32_t call_kind);
bool program_is_native(const cg_t *cg);

/* codegen_emit's (codegen_program.c) writer for the process-wide
 * "did the last emit use a tensor kernel" flag — see
 * velo_lang_codegen_used_tensor_kernel's own doc (codegen.c) for why this is
 * a setter rather than an `extern` on the global itself. */
void cg_record_used_tensor_kernel(bool used);
/* The same for program_has_tls: the writer of velo_lang_codegen_used_tls. */
void cg_record_used_tls(bool used);
void emit_doc_comment(cg_t *cg, const char *doc, uint32_t doc_len);
/* Emit a captured `#` comment span, one C comment line per source line (the
 * `#` and one following space stripped), at the current indent. */
void emit_source_comment(cg_t *cg, const char *text, uint32_t len);
bool native_uses_arena(const cg_t *cg);

/* Emit the task-entry binding of the running task's error latch — the full
 * contract is on the definition in codegen.c. Called by BOTH
 * task emitters (here and codegen_async.c) so the condition has one copy. */
void emit_err_bind(cg_t *cg, cx_node_t *fn);

/* Checker-resolved CALL classification (reads the CALL node's aux tag). */
bool call_is(const velo_ast_node_t *node, velo_ast_call_kind_t kind);
bool call_is_array_new(const velo_ast_node_t *n);
bool call_is_user_task(const velo_ast_node_t *n);
bool call_is_user_decl(const velo_ast_node_t *n);
bool call_is_str_builtin(const velo_ast_node_t *node);
bool is_struct_ctor(const cg_t *cg, const velo_ast_node_t *node);
cg_receiver_mode_t struct_param_cross_mode(const cg_t *cg,
                                           const velo_ast_node_t *decl,
                                           const velo_ast_node_t *prm);
/* True when a hidden sync-call-to-async spawn of @p task borrows a struct
 * the child may write, so the child allocates, adopts and opens in the
 * caller's frame (arena and pools). Read by the task-struct members, the
 * run_fn's aliases and the hidden spawn's stores — see the definition
 * (codegen_borrow.c) for why they must agree. */
bool task_borrows_caller_frame(const cg_t *cg, const velo_ast_node_t *task);
/* True when a hidden sync-call-to-async spawn of @p task hands it the
 * caller's CHANNEL POOL: a frame borrower, or a task whose result may hold a
 * pool handle (a Chan, a shared Dict / Set), so a handle it mints is the
 * caller's from birth, as on the VM, and outlives the call. Sound because the
 * caller is blocked for the whole call, the hidden child is pinned to its
 * scheduler, and a give-up keeps the pool's owner alive and reports to it
 * (task_borrows_caller_memory includes these tasks). Read by the task-struct
 * member `velo__borrow_chans`, the run_fn's `velo__chans` alias, the hidden
 * spawn's store, and the sync-call result admission of a handle
 * (cross_sync_async_result). */
bool task_borrows_caller_chans(const cg_t *cg, const velo_ast_node_t *task);
/* True when a hidden sync-call-to-async spawn of @p task hands it the
 * caller's OWED-REPLY table: its body, or a callee it calls (not spawns),
 * takes or answers a request-channel call (node_is_reqchan_obligation_op).
 * The VM runs a called callee as a frame of the caller's task, so an owed
 * reply is the task's, whichever frame took the call. Sound because the
 * caller is blocked for the whole call and the hidden child is pinned to its
 * scheduler; the child keeps the table's owner alive
 * (task_borrows_caller_memory includes these tasks) and never settles it.
 * In a chain, each borrower keeps its holder alive transitively (a give-up
 * keeps the keepalive to the last release).
 * Read by the task-struct member `velo__borrow_rq`, the run_fn's
 * `velo__owed` alias, the hidden spawn's store, and every owed-table site
 * (the request recv's owes / accept, the reply's take). */
bool task_borrows_caller_owed(const cg_t *cg, const velo_ast_node_t *task);
/* Does any task or method of the program borrow its caller's frame
 * (task_borrows_caller_frame)? Latched once as cg->native_has_frame_borrow
 * before emission: an owner's region pool and node_calls_frame_borrower. */
bool program_has_frame_borrow(const cg_t *cg);
/* Does any task or method of the program borrow its caller's memory
 * (task_borrows_caller_memory)? Latched once as cg->native_has_memory_borrow
 * before emission: an owner's `velo__frame_leak` member and its fold into
 * velo__joined. */
bool program_has_memory_borrow(const cg_t *cg);
/* Does a hidden spawn of @p task hand it ANY of the caller's own objects
 * (a struct or container parameter crossing by BORROW, read-only
 * included, or the channel pool, task_borrows_caller_chans)? Then the child
 * reads the caller's memory and must keep the memory's owner alive and
 * report a give-up to it. A superset of task_borrows_caller_frame, which also
 * hands the child the caller's arena and pools (a written borrow only). Its
 * readers must agree: the struct members `velo__borrow_leak` and
 * `velo__frame_keepalive` (emit_native_async_struct), the give-up report and
 * the keepalive drop (emit_native_async_run), the hidden spawn's leak store and
 * keepalive (lower_native_async_spawn_call), and program_has_memory_borrow. */
bool task_borrows_caller_memory(const cg_t *cg, const velo_ast_node_t *task);
/* Does @p node contain a call (direct, method or protocol-dispatched) to a
 * frame-borrowing callee? Such a callee mints Chans into the caller's pool,
 * which the caller's Domain drain-join free cannot see
 * (chan_pool_frees_at_join). */
bool node_calls_frame_borrower(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *node);
/* Does by-ref parameter @p prm of frame borrower @p task keep its
 * per-argument region past the child, handing it to the caller's region
 * pool? Only when the copy can hold a str, bytes or tuple (pointer-shared
 * values the overlap tests let through and the body may store through the
 * borrow); otherwise the region dies with the child as usual. Read by
 * velo_async_needs_regions and the terminate's region release. */
bool arg_region_joins_frame(const cg_t *cg, const velo_ast_node_t *task,
                            const velo_ast_node_t *prm);
bool call_is_round(const velo_ast_node_t *node);
/* Declaration resolvers (respect module visibility). */
const velo_ast_node_t *callee_task_decl(const cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *call);
/* The task a bare IDENT names when used as a VALUE — see its own doc in
 * codegen.c. Shared by native_expr_ok (codegen_gate.c),
 * register_closures_walk (codegen_types_closure.c) and the emitter's
 * plain-IDENT arm (codegen_expr.c), so the three cannot disagree about which
 * declaration a value-position name resolves to. */
const velo_ast_node_t *ident_value_task_decl(const cg_t *cg, uint16_t mod,
                                             const velo_ast_node_t *n);
const velo_ast_node_t *callee_method_decl(const cg_t *cg,
                                          const velo_ast_node_t *call);
const velo_ast_node_t *callee_async_target_decl(const cg_t *cg, uint16_t mod,
                                                const velo_ast_node_t *call);
const velo_ast_node_t *find_task_by_name(const cg_t *cg, uint16_t mod,
                                         const char *name, uint32_t len);
/* The struct declaration named @p name as seen from module @p mod, or NULL —
 * the struct-side twin of find_task_by_name. Exported for the region-slot
 * escape gate's sum-dispatch arm (codegen_gate_escape.c), which must resolve
 * each declared variant's struct the same way emission does (the sum render
 * descriptor, rd_sum) rather than keep a second lookup that could drift from
 * it. */
const velo_ast_node_t *find_struct_by_name(const cg_t *cg, uint16_t mod,
                                           const char *name, uint32_t len);
/* One emit's by-name index of a unit's items (codegen_names.c). */
typedef struct cg_names cg_names_t;

/* Index @p prog's items by their names and the import aliases of them, for
 * one emit; NULL when out of memory. The items must not change until
 * cg_names_destroy (a Debug build checks that there). */
cg_names_t *cg_names_create(const velo_ast_node_t *prog);

/* Free @p x; NULL-safe. */
void cg_names_destroy(cg_names_t *x);

/* The first item of @p kind that module @p mod reaches as @p name
 * (velo_ast_reachable_as), in item order, or NULL: through cg->names when it
 * indexes cg->prog, else by a scan. A Debug build checks an indexed answer
 * against the scan on units of up to 256 items. */
const velo_ast_node_t *cg_names_find(const cg_t *cg, velo_ast_kind_t kind,
                                     uint16_t mod, const char *name,
                                     uint32_t len);

/* Wipe find_task_by_name's memoization cache — called ONCE at the top of
 * emit_program, before any lookup can run against the newly merged program.
 * See find_task_by_name's own block comment in codegen.c for why the cache
 * must be reset per compile rather than invalidated lazily. */
void cg_ftbn_reset(void);
const velo_ast_node_t *module_value_task_decl(const cg_t *cg, uint16_t mod,
                                              const velo_ast_node_t *n);
const velo_ast_node_t *enum_member_edecl(const cg_t *cg, uint16_t mod,
                                         const velo_ast_node_t *n);
int32_t struct_index(const cg_t *cg, const velo_ast_node_t *sdecl);
const velo_ast_node_t *pattern_struct_decl(const cg_t *cg, uint16_t mod,
                                           const velo_ast_node_t *pat);
/* Struct @p decl's method named @p name, or NULL. */
const velo_ast_node_t *method_of(const velo_ast_node_t *decl, const char *name,
                                 uint32_t len);

/* Defined in codegen.c, codegen_borrow.c, codegen_borrow_alias.c and
 * codegen_decline.c. */
bool array_is_float_class(const struct velo_lang_type *at);
bool call_is_native_math(const velo_ast_node_t *node);
void emit_task_closure_value(cg_t *cg, const velo_ast_node_t *decl,
                             const struct velo_lang_type *type);
const velo_ast_node_t *callee_method_owner_decl(const cg_t *cg,
                                                const velo_ast_node_t *call);
bool param_is_read_only(const cg_t *cg, const velo_ast_node_t *decl,
                        const velo_ast_node_t *prm);
/* May @p decl's body write through struct parameter @p prm under a frame
 * borrow? Yes unless a handle field of it moves into a further spawn, or
 * its result may share a value with it (param_result_may_alias: H1 of
 * docs/struct-borrow-crossing-design.md, the result crossing back by
 * copy). */
bool param_rw_borrow_ok(const cg_t *cg, const velo_ast_node_t *decl,
                        const velo_ast_node_t *prm);
/* Could @p decl's result share a by-reference value with parameter @p prm?
 * Only when the result type can (a type-level reach overlap) AND some value
 * the body returns, fails with or yields is not provably fresh (a
 * fail-closed walk, docs/struct-borrow-crossing-design.md §11). */
bool param_result_may_alias(const cg_t *cg, const velo_ast_node_t *decl,
                            const velo_ast_node_t *prm);
/* The bound on the by-reference parts one reach walk collects (and on the
 * struct decls a copy-shape walk keeps as its cycle guard):
 * codegen_borrow_alias.c and codegen_borrow.c. */
#define CG_REACH_MAX 64

/* May a value of type @p a and one of type @p b share a by-reference part,
 * judged over every type each can reach? True whenever either reach cannot
 * be bounded. The overlap test behind param_rw_borrow_ok and
 * copied_arg_aliases_borrow (codegen_borrow_alias.c). */
bool cg_types_may_alias(const cg_t *cg, const struct velo_lang_type *a,
                        const struct velo_lang_type *b);
bool param_is_borrowable_struct(const cg_t *cg, const velo_ast_node_t *prm);
bool decl_has_rw_borrow(const cg_t *cg, const velo_ast_node_t *decl);
/* Does every struct parameter @p decl writes through a borrow only read
 * immutable-shareable fields and directly write scalar/enum/str ones? Then a
 * copied argument beside the borrow can share nothing the callee touches,
 * and the H2 overlap test is skipped. */
bool decl_rw_borrows_direct(const cg_t *cg, const velo_ast_node_t *decl);
/* Is @p prm a List/Set/Dict parameter (the E2 CONTAINER class) that a
 * sync-call-to-async edge may borrow? */
bool param_is_borrowable_container(const cg_t *cg, const velo_ast_node_t *prm);
/* How List/Set/Dict parameter @p prm of @p decl crosses a sync-call-to-async
 * edge: COPY (the read-only cell, the ordinary deep copy), BORROW (written
 * through, or read-only beside a written borrow: the caller's own container
 * in the caller's frame, docs/struct-borrow-crossing-design.md), or DECLINE.
 * Read by the gate (async_call_inputs_alias_free) and the emitter's argument
 * loop (lower_native_async_spawn_call); answers COPY for any other class. */
cg_receiver_mode_t container_param_cross_mode(const cg_t *cg,
                                              const velo_ast_node_t *decl,
                                              const velo_ast_node_t *prm);

/* Defined in codegen_cx.c. */

/* A snippet BORROWING @p bytes — for a C literal or AST text that outlives
 * emission. */
cx_node_t *cx_text_n(cg_t *cg, const char *bytes, uint32_t len);
cx_node_t *cx_text(cg_t *cg, const char *s);
/* Arena-copy @p bytes into a node of kind @p kind (CX_TEXT for a snippet the
 * caller is about to free, CX_CSTR for raw string-literal bytes). */
cx_node_t *cx_copy_n(cg_t *cg, cx_kind_t kind, const char *bytes, uint32_t len);
/* Arena-copy @p len bytes, returning a render-lifetime pointer for a synthetic
 * name passed to a borrow-the-pointer emitter (cx_ident). NOT NUL-terminated.
 */
const char *cx_intern(cg_t *cg, const char *bytes, uint32_t len);
/* Line 1 of every generated file: the velo source's own SPDX line as a C
 * comment, or nothing when the source has none. No license of velo's is ever
 * written here: the output belongs to whoever owns the source. */
cx_node_t *cx_source_license(cg_t *cg);
/* A printf-formatted snippet rendered into the arena at build time. The
 * format attribute lets -Wformat check a faultmsg.h `_FMT` row pasted into
 * an emitter format. */
cx_node_t *cx_textf(cg_t *cg, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
/* A velo `int`-valued constant as C
 * source whose TYPE is int64_t: `((int64_t)N)`. A bare decimal
 * token is a C `int` whenever it fits one, so `100000 * 99999` was 32-bit
 * arithmetic in the emitted C — a -Werror=overflow compile failure when GCC
 * folds it, and a SILENT WRAP when it cannot (`(65536 if c else 1) * 65536`).
 * The cast is an integer constant expression (C11 6.6p6), so the spelling
 * stays valid in a case label, an array size or a _Static_assert. It is the
 * ONE spelling for every literal of velo type int (INT / CHAR / DURATION in
 * lower_native_expr, and a `Chan(N)` capacity), and it subsumes the
 * literal-`^` cast: a cast operand defeats GCC's -Wxor-used-as-pow. */
cx_node_t *cx_int64_literal(cg_t *cg, int64_t v);
cx_node_t *cx_seq(cg_t *cg);
void cx_push(cg_t *cg, cx_node_t *seq, cx_node_t *kid);
/* `(` @p inner `)`, remembering @p inner so a context that is itself
 * parenthesized can drop the pair (cx_unparen). */
cx_node_t *cx_paren(cg_t *cg, cx_node_t *inner);
/* @p n without the outer parentheses cx_paren gave it, else @p n. Only for a
 * whole C controlling expression (nothing glued on): clang's
 * -Wparentheses-equality (on by default) reads `if ((a == b))` as a guarded
 * `=` typo. */
cx_node_t *cx_unparen(cx_node_t *n);
cx_node_t *cx_ident(cg_t *cg, const char *text, uint32_t len);
cx_node_t *cx_delegate(cg_t *cg, cx_emit_fn fn, uint16_t mod,
                       const velo_ast_node_t *ast);
/* cx_delegate with the full payload, for helpers that also take a prefix
 * string, a resolved type, an emission category, or an opaque extra. */
cx_node_t *cx_delegate2(cg_t *cg, cx_emit_fn fn, uint16_t mod,
                        const velo_ast_node_t *ast, const char *text,
                        const struct velo_lang_type *type, int ct,
                        const void *aux);
/* Serialize @p n to cg->out (no-op once cg has failed). */
void cx_write(cg_t *cg, const cx_node_t *n);

/* Defined in codegen_gc.c: the helper GC (velo/lang/section_gc.h). */

/* Capture a library / module unit: cg->out becomes a scratch stream and
 * cg->gc records the spans. False when no stream can be made. */
bool cg_gc_open(cg_t *cg);
/* Run the GC over the capture and write what it keeps to @p out (only when
 * @p write), then restore and free. False when out of memory or the capture
 * could not be read back. */
bool cg_gc_close(cg_t *cg, FILE *out, bool write);
/* Open / close a span of droppable helpers at the current write position:
 * each `static` function written between the two is dropped unless something
 * outside it (or a kept helper) names it. A no-op when not capturing; spans
 * nest, and only the outermost counts. */
void cg_gc_begin(cg_t *cg);
void cg_gc_end(cg_t *cg);
/* cg_gc_begin / cg_gc_end as tree nodes, run when the tree is written. */
cx_node_t *cx_gc_begin(cg_t *cg);
cx_node_t *cx_gc_end(cg_t *cg);
/* A user identifier's C spelling (suffixed by cg_ident_escape if it is a
 * reserved C name) — what a CX_IDENT node writes, for an emitter that prints
 * directly. */
void emit_ident(cg_t *cg, const char *text, uint32_t len);
/* Is @p s (@p n bytes) a C identifier, [A-Za-z_][A-Za-z0-9_]* (also the
 * lexer's IDENT rule)? */
bool cg_c_ident_ok(const char *s, size_t n);
/* The emitter's belt behind the checker (a macro-minted name is one
 * identifier: astvalue_reify.c's reify_name_ok): a name about to be written
 * into the C as an identifier that is not one fails the unit (cg_fail, so no
 * C is produced) instead of being pasted into the program. Read by
 * emit_ident, emit_user_name and user_name_str. */
void cg_check_c_ident(cg_t *cg, const char *s, size_t n);
/* The same belt over a whole unit before any of it is emitted, for the
 * emitters that write a declaration's or a local's name directly: every name
 * a macro could have minted (a task, parameter, local, loop variable, keyword,
 * attribute, label) must be a C identifier, else the unit fails. Called by
 * codegen_emit_unit. */
void cg_check_unit_names(cg_t *cg, const velo_ast_node_t *unit);
/* Is @p s (@p n bytes) a reserved C name in every unit (a keyword, a runtime
 * or C library name, or a libc function emitted code calls bare; trailing
 * underscores ignored)? Defined in codegen_reserved.c with its table. */
bool is_c_reserved(const char *s, uint32_t n);
/* The suffix emit_ident writes after user identifier @p s (@p n bytes) in
 * @p cg's unit: c_reserved_escape's, else, unless the name is (by stem) a
 * struct field's of the unit, VELO_MANGLE_SEP for a name under the unit's own
 * `@abi` prefix and `_` for the C symbol an `@extern` of the unit calls
 * (cg->extern_syms); trailing underscores ignored as there. The `@export`
 * mirror comments a field it escapes. */
const char *cg_ident_escape(const cg_t *cg, const char *s, uint32_t n);
/* Fill cg->extern_syms and cg->field_stems from @p unit's declarations
 * (called by codegen_emit_unit beside cg_check_unit_names, before any C is
 * written). */
void cg_collect_extern_syms(cg_t *cg, const velo_ast_node_t *unit);
/* The suffix any unit writes after user identifier @p s (@p n bytes): ""
 * unless is_c_reserved, then `_` (one-to-one, since is_c_reserved ignores
 * trailing underscores), or VELO_MANGLE_SEP for a name in a prefix family
 * (the runtime's, C's own `_X`), where one more `_` stays in the family. */
const char *c_reserved_escape(const char *s, uint32_t n);
/* Is the reserved-name table strictly sorted, as its bsearch needs? Asked by
 * test_lang_codegen_reserved_names. */
bool cg_reserved_table_sorted(void);

/* Defined in codegen_alloc.c. */

void cg_alloc_reset(cg_t *cg);
void cg_alloc_off(cg_t *cg);
/* Bind @p name: reuse the newest representable allocation, else mint the next
 * ordinal's C variable. */
cg_alloc_t *cg_alloc_bind(cg_t *cg, const char *name, uint32_t len,
                          cg_ctype_t ct, const velo_ast_node_t *sdecl,
                          const struct velo_lang_type *lt);
void cg_alloc_seed_param(cg_t *cg, const char *name, uint32_t len,
                         cg_ctype_t ct, const velo_ast_node_t *sdecl,
                         const struct velo_lang_type *lt);
/* The path-current allocation a use of @p name resolves to. */
cg_alloc_t *cg_alloc_use(cg_t *cg, const char *name, uint32_t len);
/* The spelling of a READ of @p name whose own identity is @p want: the
 * path-current allocation in a SYNC body, the member @p want lives in
 * inside a FRAME (cg_frame_spelling), else the bare name. */
cx_node_t *cg_alloc_use_typed(cg_t *cg, const char *name, uint32_t len,
                              const struct local_ident *want);
/* cg_alloc_use_typed for the local IDENT @p ident, at its stamped type. */
cx_node_t *cg_alloc_use_ident(cg_t *cg, const velo_ast_node_t *ident);
/* The C spelling of allocation @p a (`x`, or `x___R___<ordinal>`). */
cx_node_t *cg_alloc_spelling(cg_t *cg, const cg_alloc_t *a, const char *name,
                             uint32_t len);
/* Save/restore/merge of the path-current map around mutually-exclusive arms
 * (mirrors the checker's branch merge). */
void cg_alloc_save(cg_t *cg, cg_alloc_save_t *sv);
void cg_alloc_restore(cg_t *cg, const cg_alloc_save_t *sv);
void cg_alloc_merge(cg_t *cg, const cg_alloc_save_t *other_exit,
                    const cg_alloc_save_t *entry);

/* The spine length past which an operator chain lowers flat, through a temp
 * a spine node (lower_native_chain_flat): a shorter one nests, as the C
 * reader expects, and costs the emitter that many frames. */
#define CG_CHAIN_FLAT_MIN 64

/* A RECURSIVE BOOL WALK OVER A FLAT OPERATOR CHAIN WITHOUT THE C STACK.
 * A walker that recurses into a BINARY node's `a` costs a frame a term on a
 * long chain. It keeps its recursion, packs its parameters into a context
 * @c c, and opens with
 *
 *     if (cg_spine_hit(&memo, n) && same(memo.key, &c)) {
 *         return memo.value;
 *     }
 *     if (velo_ast_is_chain(n) &&
 *         !(cg_spine_hit(&memo, n->a) && same(memo.key, &c))) {
 *         return cg_spine_eval(&memo, n, fn, &c);
 *     }
 *
 * cg_spine_eval answers the spine nodes bottom-up in a loop, each with the
 * answer for its `a` already in @p memo (with @c key = the context it ran
 * under), so the call into `a` returns at once and the depth is the chain's
 * nesting, not its length. The answer is the one the recursion gives,
 * provided the walk is a pure function of the node and its parameters (no
 * effect beyond a decline trace); a spine node whose parent's arm never reads
 * `a` is still evaluated. Each walker keeps its memo in a file static, as
 * the gates keep their other walk state: codegen runs on one thread. */
typedef struct {
    const velo_ast_node_t *node; /* a spine node whose answer is known */
    const void *key;             /* the context it was answered under */
    bool value;
} cg_spine_memo_t;

typedef bool (*cg_spine_fn)(const velo_ast_node_t *n, void *ctx);

/* True when @p memo holds the answer for @p n (under memo->key). */
static inline bool
cg_spine_hit(const cg_spine_memo_t *memo, const velo_ast_node_t *n)
{
    return n != NULL && n == memo->node;
}

/* Evaluates @p fn on the spine under @p top bottom-up and returns its answer
 * for @p top; @p memo is restored on return. Aborts when it cannot allocate
 * (a partial answer would be a wrong one). */
bool cg_spine_eval(cg_spine_memo_t *memo, const velo_ast_node_t *top,
                   cg_spine_fn fn, void *ctx);

#endif /* VELO_LANG_CODEGEN_INTERNAL_H */
