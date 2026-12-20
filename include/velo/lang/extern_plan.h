/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file extern_plan.h
 * @brief The recorded `@extern` PLAN (design in
 *        docs/extern-marshalling-design.md §3.2, DEC-569-2 (a)): for every
 *        body-less `@extern` task of a checked program, what each of its C
 *        argument slots and its return IS at the C boundary.
 *
 * THE PROBLEM IT NAMES. What an `@extern` signature means at the C boundary
 * was derived once per reader: the VM's descriptor builder classified each
 * annotation (classify_extern_type) and found its struct BY NAME
 * (find_struct_decl), walking a C-slot cursor `ci` beside the declaration
 * cursor `p` because an `Emit[T]` or a counted buffer occupies two C slots;
 * the native backend's three wrapper emitters, its call site, its gates and
 * its wrapper-shape predicates each re-asked the annotation (`str`? a scalar
 * row? `List[...]`? a struct, found by the recorded type and then BY NAME),
 * and the coroutine spawn's argument kind was spelled twice (compiler.c and
 * codegen_async_spawn.c). This plan classifies each declaration ONCE, over
 * the CHECKED AST, and every one of those readers reads it -- the shape of
 * capture_plan.h / gen_plan.h / exit_plan.h.
 *
 * THE RULE. Per declared parameter, in declaration order (the first match):
 *   - `Emit[T]`            two C slots: EMIT_FN (consumes the velo argument,
 *                          the (Chan[T], T) pair), then EMIT_ENV (none)
 *   - `Out[T]`             one C slot, kind HANDLE (a C pointer to a scratch
 *                          slot), @c out set, consuming no velo argument;
 *                          @c out_kind is T's row (a row admitting
 *                          VELO_EXTERN_POS_OUT) or HANDLE for an opaque
 *                          handle T, whose decl is @c sdecl
 *   - `List[u8]` / `Array[U8]` with `array_len=`
 *                          two C slots: U8_ARRAY / U8_BUF (the velo
 *                          argument), then ARRAY_LEN (none)
 *   - `str`                STR
 *   - `List[str]`          STR_ARRAY
 *   - a scalar row name    that row (it must admit VELO_EXTERN_POS_ARG)
 *   - a struct             the CHECKER's resolution (the annotation's
 *                          recorded type, never a name lookup): an opaque
 *                          handle or view (`flag`) is HANDLE, a transparent
 *                          struct STRUCT_PTR with its modelled layout
 *                          (velo_lang_extern_struct_model; every field's row
 *                          must admit VELO_EXTERN_POS_FIELD -- a `float`
 *                          field models as its F64 row and passes, the
 *                          checker refusing it by NAME first, S3 / D3)
 * and the return: absent / `None` VOID, `str` STR, a row (admitting
 * VELO_EXTERN_POS_RET), a handle HANDLE, a transparent struct STRUCT_VAL with
 * its layout. A COROUTINE extern's parameters get a velo_module_arg_kind_t
 * each instead (`str` / `float` / `bool` / `Chan` by name, else int -- the
 * checker restricts them to those), and no C slots.
 *
 * FAILING CLOSED: a struct annotation without the checker's recorded type
 * (an UNCHECKED program), a struct the layout model cannot model, or a row in
 * a position its POS column does not admit refuses the whole plan; both
 * backends report it at the declaration it names (they never re-derive).
 *
 * READERS (keep this list exact -- CLAUDE.md's named-predicate rule):
 *   - compiler.c  compile_program_untimed builds one per program;
 *     build_extern_table copies each blocking declaration's slots into its
 *     descriptor (param_kinds / velo_args / out_mask / out_kinds / layouts /
 *     ret); build_coro_table reads the coroutine argument kinds and
 *     coro_index; compile_program_untimed keeps the plan alive for the
 *     whole compile and every task's compiler_t borrows it (extplan), read
 *     by coro_lookup (the coroutine spawn: coro_index); extern_view_field
 *     reads velo_lang_extern_view_model
 *   - codegen_extern.c  cg_extern_view_field_kind reads
 *     velo_lang_extern_view_model (for codegen_struct.c's
 *     emit_extern_handle_pins and codegen_expr.c's view read)
 *   - codegen_program.c  codegen_emit_untimed builds one per emit (after the
 *     prune and its re-check) into cg_t::extplan; codegen_extern.c cg_extplan
 *     (the one native accessor), read by emit_extern_wrappers /
 *     emit_extern_nrt_wrappers / emit_extern_cpx_wrappers, the wrapper-shape
 *     predicates (extern_needs_wrapper, extern_has_*_param,
 *     extern_returns_*), extern_struct_crosses / struct_is_extern_param,
 *     codegen_classify_call.c's complex_ / noreturn_extern_signature_ok and the
 *     complex call gate and stmt_is_complex_none_call, codegen_gate.c's
 *     noreturn call gate and its Emit-argument arm, codegen.c's
 *     out-parameter decline, codegen_feature.c's program_has_emit,
 *     codegen_expr_call.c's extern call site (casts, the Emit fan-out, the bool
 *     return) and codegen_async_spawn.c's coroutine spawn
 *   - extern_plan.c  velo_lang_extern_plan_print (`--dump-extern-plan`,
 *     main_lang.c)
 *   - tests/unit/test_lang_extern_abi.c (leg 3: the shape table, slot by
 *     slot, against the plan, the VM descriptor and the native recorder) and
 *     tests/unit/extern_plan_xcheck.c (the corpus recorder cross-check,
 *     linked into test_lang_exit_plan)
 *   - compiler.c / codegen_extern.c / codegen_expr_call.c  the Debug-only
 *     recorder notes (VELO_LANG_EXTERN_REC_*): they WRITE to the recorder
 */
#ifndef VELO_LANG_EXTERN_PLAN_H
#define VELO_LANG_EXTERN_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/extern_ffi.h" /* velo_extern_ctype_t, the layout model */
#include "velo/types.h"

/** One C argument slot of an `@extern` declaration. */
typedef struct velo_lang_extern_slot {
    /** The slot's ABI kind (a row or a shape; an `Out[T]` slot is HANDLE). */
    velo_extern_ctype_t kind;
    /** The declared parameter this slot lowers (an Emit / counted buffer's
     * second slot names the same parameter as its first). */
    uint8_t param;
    /** The velo argument it consumes, or -1 (an out, EMIT_ENV, ARRAY_LEN). */
    int8_t velo_arg;
    /** An `Out[T]` slot: the callee writes T through the pointer. */
    bool out;
    /** For an out, T's row, or HANDLE for an opaque handle T. */
    velo_extern_ctype_t out_kind;
    /** The annotation this slot was classified from (an out's: T). */
    const velo_ast_node_t *ann;
    /** The struct the checker resolved: a HANDLE's (an out's T too) or a
     * STRUCT_PTR's decl; NULL for a row or another shape. */
    const velo_ast_node_t *sdecl;
    /** A STRUCT_PTR's modelled C layout (owned by the plan); else NULL. */
    const velo_extern_struct_layout_t *layout;
} velo_lang_extern_slot_t;

/** The plan of one `@extern` declaration. */
typedef struct velo_lang_extern_decl_plan {
    const velo_ast_node_t *decl; /**< The body-less TASK_DECL (the key). */
    bool coroutine;              /**< A coroutine extern (a module spawn). */
    uint8_t runtime;             /**< velo_lang_extern_runtime_t. */
    uint8_t nparams;             /**< Declared parameters (velo arity). */
    uint8_t nslots;              /**< C arity: every slot below. */
    /** Per declared parameter: its FIRST C slot (blocking externs). */
    uint8_t first_slot[VELO_EXTERN_MAX_PARAMS];
    velo_lang_extern_slot_t slots[VELO_EXTERN_MAX_PARAMS];
    /** The return: kind VOID / a row / STR / HANDLE (@c sdecl the handle) /
     * STRUCT_VAL (@c sdecl and @c layout); @c param / @c velo_arg unused. */
    velo_lang_extern_slot_t ret;
    uint8_t nouts;      /**< `Out[T]` slots. */
    uint8_t nemits;     /**< EMIT_ENV slots. */
    uint8_t narraylens; /**< ARRAY_LEN slots. */
    /** Per declared parameter of a COROUTINE extern: its
     * velo_module_arg_kind_t. */
    uint8_t coro_kinds[VELO_EXTERN_MAX_PARAMS];
    /** A COROUTINE extern's index in the VM's coroutine table: its ordinal
     * among the program's coroutine externs, in declaration order
     * (build_coro_table fills that slot; the spawn site reads it through the
     * callee's resolved decl, no name scan). 0 for a
     * blocking extern. */
    uint32_t coro_index;
} velo_lang_extern_decl_plan_t;

/** The extern plan of one program: every `@extern` task (blocking and
 * coroutine; never a `@native`), in declaration order. */
typedef struct velo_lang_extern_plan {
    velo_lang_extern_decl_plan_t *decls;
    size_t n_decls;
    /** @c decls sorted by key, for @ref velo_lang_extern_plan_find. */
    const velo_lang_extern_decl_plan_t **by_key;
} velo_lang_extern_plan_t;

/**
 * @brief Build the extern plan of @p program, a CHECKED program (the
 * recording check ran: every struct annotation carries its `rtype`).
 *
 * @param[out] bad On a refusal, the declaration it names (NULL otherwise).
 *   May be NULL.
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_extern_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a NULL
 * @p program / @p out, or a struct annotation the checker never resolved (an
 * UNCHECKED program -- the plan fails closed rather than guess by name);
 * VELO_ERROR_LANG_TYPE for a row in a position it does not admit or a struct
 * the layout model cannot model (unreachable after the check);
 * VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_extern_plan_create(const velo_ast_node_t *program,
                                               velo_lang_extern_plan_t **out,
                                               const velo_ast_node_t **bad);

/** Release @p plan. NULL-safe. */
void velo_lang_extern_plan_destroy(velo_lang_extern_plan_t *plan);

/** The plan keyed on @p decl, or NULL (a NULL plan, a non-extern decl). */
const velo_lang_extern_decl_plan_t *
velo_lang_extern_plan_find(const velo_lang_extern_plan_t *plan,
                           const velo_ast_node_t *decl);

/** The FIRST C slot of declared parameter @p p of @p dp (a blocking extern;
 * @p p < nparams). */
const velo_lang_extern_slot_t *
velo_lang_extern_plan_param(const velo_lang_extern_decl_plan_t *dp, size_t p);

/** Fill @p layout with view @p sdecl's modelled C layout (each field's row,
 * STR for `str`, else HANDLE -- the one view-field classifier; natural
 * alignment); at most
 * VELO_EXTERN_MAX_FIELDS fields. */
void velo_lang_extern_view_model(const velo_ast_node_t *sdecl,
                                 velo_extern_struct_layout_t *layout);

/** A kind's dump spelling: the row's velo name (`i32`), else the shape's
 * (`str`, `struct*`, `handle`, ...). */
const char *velo_lang_extern_kind_name(velo_extern_ctype_t kind);

/**
 * @brief `--dump-extern-plan`: print the plan of every MAIN-module `@extern`
 * task, in declaration order:
 *
 *     extern-plan: <name>@<line>: c-arity <n> velo-arity <m> runtime <r>
 *       slot <c>: <kind> param <p> [arg <v>] [out <kind>] [(<Struct>)]
 *       ret: <kind> [(<Struct>)]
 *
 * a coroutine extern as `extern-plan: <name>@<line>: coroutine` and one
 * `arg <p>: <kind>` line per parameter. Returns the number of declarations
 * printed.
 */
size_t velo_lang_extern_plan_print(const velo_lang_extern_plan_t *plan,
                                   FILE *out);

/* ------------------------------------------------------ the recorder --- */

/** @ref velo_lang_extern_rec_event_t backend ids. */
#define VELO_LANG_EXTERN_REC_VM 0u
#define VELO_LANG_EXTERN_REC_NATIVE 1u

/** What a recorder event reports. */
typedef enum velo_lang_extern_rec_kind {
    /** A lowering of @c decl's C call begins: its SLOT events follow, in C
     * order (the VM's descriptor build; a native wrapper's or trampoline's
     * real call, or a direct call site). */
    VELO_LANG_EXTERN_REC_BEGIN,
    /** One C argument lowered: @c c_index, @c kind, @c out / @c out_kind,
     * @c param, @c sdecl (the struct it marshals, or NULL). */
    VELO_LANG_EXTERN_REC_SLOT,
    /** The return lowered: @c kind, @c sdecl. */
    VELO_LANG_EXTERN_REC_RET,
} velo_lang_extern_rec_kind_t;

/** One recorder event (fields per @ref velo_lang_extern_rec_kind_t). */
typedef struct velo_lang_extern_rec_event {
    velo_lang_extern_rec_kind_t kind;
    unsigned backend;
    const velo_ast_node_t *decl;
    uint32_t c_index;
    velo_extern_ctype_t ctype;
    bool out;
    velo_extern_ctype_t out_kind;
    uint32_t param;
    const velo_ast_node_t *sdecl;
} velo_lang_extern_rec_event_t;

/**
 * THE CROSS-CHECK RECORDER (Debug builds only), the exit / gen plans'
 * pattern: both backends announce each C argument they LOWER, with what
 * they lowered it as. The C arity and the slot order are each backend's
 * own: the VM's descriptor is a copy of the plan's slots, while native fans
 * a counted buffer and an `Emit[T]` out to their two C arguments itself, so
 * a plan that dropped or misplaced a slot disagrees with one of them.
 * Installed only by a test; with none installed a note costs a NULL test.
 */
typedef struct velo_lang_extern_rec_sink {
    void (*note)(void *ctx, const velo_lang_extern_rec_event_t *ev);
    void *ctx;
} velo_lang_extern_rec_sink_t;

/** Install @p sink (NULL uninstalls). Single-threaded use: a test. */
void velo_lang_extern_rec_install(const velo_lang_extern_rec_sink_t *sink);

/** True while a sink is installed. */
bool velo_lang_extern_rec_active(void);

/** A backend's note (no-op with no sink, or a NULL @p ev). */
void velo_lang_extern_rec_note(const velo_lang_extern_rec_event_t *ev);

/** A backend's guard around building an event: the sink's state in a Debug
 * build, a constant false (the note is dead code) in a Release build. */
#ifndef NDEBUG
#define VELO_LANG_EXTERN_REC_ON() velo_lang_extern_rec_active()
#else
#define VELO_LANG_EXTERN_REC_ON() false
#endif

#endif /* VELO_LANG_EXTERN_PLAN_H */
