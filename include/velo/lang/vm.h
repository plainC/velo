/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm.h
 * @brief domain.velo bytecode backend: compile a task to a chunk and execute it
 *        on the stackless VM.
 *
 * The canonical interpreter backend (the VM is the sole interpreter).
 * velo_lang_run_vm / velo_lang_run_source_vm are the production entries. VM-1
 * covers straight-line scalar arithmetic; VM-2 control flow + lists; VM-3
 * user-task calls (compile a whole program, run a named-or-sole entry on a
 * call-frame stack); VM-4 `sleep` suspension; VM-5 `with Domain()` / `spawn`.
 * See docs/lang/README.md (Backend).
 */
#ifndef VELO_LANG_VM_H
#define VELO_LANG_VM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/struct.h" /* velo_lang_struct_layouts_t (the intern table) */
#include "velo/lang/type.h"   /* velo_lang_type_kind_t */
#include "velo/lang/value.h"
#include "velo/types.h" /* velo_error_code_t */

/* The recorded types (velo/lang/typecheck.h). */
typedef struct velo_lang_typeinfo velo_lang_typeinfo_t;

/**
 * @brief Compiles a parameterless @ref VELO_AST_TASK_DECL body to bytecode.
 *
 * @p out_chunk is zero-initialised and filled on success (release with
 * @ref velo_chunk_free). Returns @ref VELO_SUCCESS, or
 * @ref VELO_ERROR_LANG_RUNTIME for a construct outside the VM-1 subset (control
 * flow, lists, calls, sleep, with — added in later phases),
 * @ref VELO_ERROR_OUT_OF_MEMORY, or @ref VELO_ERROR_INVALID_ARGUMENT.
 *
 * @param task_decl A VELO_AST_TASK_DECL node.
 * @param out_chunk Receives the compiled chunk.
 * @param diag      Receives error detail on failure; may be NULL.
 */
velo_error_code_t velo_lang_compile_task(const velo_ast_node_t *task_decl,
                                         velo_chunk_t *out_chunk,
                                         velo_lang_eval_diag_t *diag);

/**
 * @brief Executes a compiled chunk on the VM, returning its value.
 *
 * VM-1 runs the chunk to completion synchronously (no suspension yet). A
 * `return` yields its value; falling off the end yields None. @p out_result and
 * @p diag are optional. Returns @ref VELO_SUCCESS or a
 * @ref VELO_ERROR_LANG_RUNTIME / @ref VELO_ERROR_OUT_OF_MEMORY code.
 *
 * @param chunk      A chunk from @ref velo_lang_compile_task.
 * @param out_result Receives the result (None on error); may be NULL.
 * @param diag       Receives error detail on failure; may be NULL.
 */
velo_error_code_t velo_lang_vm_exec(const velo_chunk_t *chunk,
                                    velo_lang_cell_t *out_result,
                                    velo_lang_eval_diag_t *diag);

/** One compiled task in a program: its name slice, arity, and bytecode. */
typedef struct velo_lang_function {
    const char *name; /**< Borrowed slice into the AST/source. */
    uint32_t name_len;
    int arity;          /**< Declared parameter count. */
    velo_chunk_t chunk; /**< The compiled body (locals 0..arity-1 = params). */
    const struct velo_ast_node
        *decl; /**< The task/method decl (param names +
                  defaults, for call-argument binding). */
    /* For a struct method: its owning struct's decl (the dynamic-dispatch key,
     * matched against a receiver's runtime type tag); NULL for a plain task. A
     * method's `name` is its bare method name — CALL_METHOD dispatches on
     * (method_of, name), and fn_lookup skips methods so `area(x)` never
     * resolves to one. */
    const struct velo_ast_node *method_of;
    /* A GUARDED DUNDER (recursion_plan.h): its sub-VM checks the call depth
     * before it starts. */
    bool depth_guard;
    /* A LAMBDA's capture-block layout (closure.h): every
     * function value MAKE_CLOSURE mints for this entry is laid out by it;
     * interned in the program's `layouts`. NULL for a lambda capturing
     * nothing and for every non-lambda entry. */
    const struct velo_lang_struct_layout *capture_layout;
    /* The STATIC record of this entry used as a capture-less value (a
     * task-as-value, a lambda capturing nothing): owner/layout NULL,
     * allocated once by the compiler at the first MAKE_CLOSURE site that
     * needs it, read-only at run time (shared by every task of the run),
     * released with the program. NULL when no site needs it. */
    struct velo_lang_closure *value_record;

    /* The task's read-only self-description, built by the compiler from the
     * velo source — one per task definition (code instance), the same shape a
     * hand-written C task declares via VELO_TASK_INFO. `flags` are parser-
     * derived from what the body uses; the docstring is parsed Doxygen-style
     * (first line -> description; @author/@license/@homepage/@deprecated/@tag/
     * @io lines -> the optional fields). The members below own their storage;
     * the info's pointers alias into them. */
    velo_task_info_t info;
    char *info_name;         /**< Owned NUL-terminated task name. */
    char *info_doc;          /**< Owned unescaped docstring; description + the
                                string tag fields point into it (embedded NULs). */
    velo_task_io_t *info_io; /**< Owned @io manifest array (info.io). */
    const char **info_tags;  /**< Owned @tag label array (info.tags). */
    char *
        info_mod_doc; /**< Owned unescaped origin-module docstring; inherited
                         provenance fields (author/license/…) alias into it
                         when the task omits its own. NULL if none inherited. */
    char *info_deprecated; /**< Owned unescaped `@deprecated["…"]` message from
                              the task's meta attribute (meta.h), which
                              info.deprecated_msg then aliases. NULL unless the
                              task carries the attribute WITH a message. */
} velo_lang_function_t;

/** One coroutine `@extern` binding: the registered module + task entry a
 * `spawn` mints (via velo_module_spawn_v), and each parameter's typed-arg kind
 * so the VM packs the operand-stack arguments into a velo_module_arg_t vector.
 * Built at compile time; indexed by VELO_OP_SPAWN_MODULE. */
typedef struct velo_lang_coro_desc {
    char *module;            /**< registered module name (owned). */
    char *task;              /**< module task-entry name (owned). */
    uint8_t nparams;         /**< parameter count. */
    uint8_t param_kinds[16]; /**< velo_module_arg_kind_t each
                                (VELO_EXTERN_MAX_PARAMS). */
} velo_lang_coro_desc_t;

/** A compiled program: the task table calls resolve against (by index), plus
 * the module's own read-only info (from the mandatory module docstring; a task
 *  inherits its provenance tags — @author/@license/@homepage/@deprecated — when
 *  it omits them). The members below own their storage (info's pointers alias).
 */
typedef struct velo_lang_program {
    velo_lang_function_t *functions;
    size_t count;
    bool has_pipe; /**< Under the pipe latch, a print is a cancel position. */
    /** Runs at COMPILE time (a macro sub-program): every VM over it, the
     *  macro run's and each sub-VM it starts (a dunder, a parallel
     *  comprehension chunk; `spawn` itself is refused),
     *  refuses an operation that reaches outside the program (IO, an
     *  `@extern`, a registry row velo_lang_native_compile_time_ok refuses).
     *  velo_lang_macro_run runs only a program that sets it. */
    bool compile_time;
    struct velo_lang_extern_desc *externs; /**< `@extern` C-FFI bindings,
                                              indexed by VELO_OP_EXTERN_CALL. */
    size_t nexterns;
    velo_lang_coro_desc_t *coros; /**< coroutine `@extern` spawn bindings,
                                     indexed by VELO_OP_SPAWN_MODULE. */
    size_t ncoros;
    /** The struct LAYOUTS every object of this program is stamped with
     *  (docs/vm-native-structs-design.md §4.2): one per
     *  (decl, instantiation), interned here at compile time -- every
     *  non-generic STRUCT_DECL eagerly (a decl minted only by a native error
     *  path or an `@extern` return has no ctor site), a generic one per
     *  instantiation at its ctor sites. (The FROM-mirror bridge,
     *  exportvalue.h, is used by the macro layer alone today and takes the
     *  macro decls' own table, velo_astvalue_decls_t.) Chunks (slayouts)
     *  and `@extern` descriptors (ret_slayout) borrow its entries; the VM's
     *  by-decl mints find theirs with velo_lang_struct_layouts_find. Owned;
     *  outlives every value a run makes. */
    velo_lang_struct_layouts_t layouts;
    velo_task_info_t info;   /**< The module's self-description. */
    char *info_doc;          /**< Owned unescaped module docstring. */
    velo_task_io_t *info_io; /**< Owned @io manifest (info.io). */
    const char **info_tags;  /**< Owned @tag labels (info.tags). */
    char *info_deprecated;   /**< Owned unescaped module-level
                                `@deprecated["…"]` message (meta.h), which
                                info.deprecated_msg then aliases. NULL unless the
                                module carries the attribute WITH a message. */
} velo_lang_program_t;

/**
 * @brief The read-only self-description the compiler built for task @p index
 *        (0..count-1) of @p program, or NULL if out of range. Its @c name and
 *        @c description are filled from the velo source (the docstring).
 */
const velo_task_info_t *
velo_lang_program_task_info(const velo_lang_program_t *program, size_t index);

/**
 * @brief Compiles every task in a @ref VELO_AST_PROGRAM to a @ref
 * velo_lang_program_t whose calls are resolved to function indices (forward
 * references OK).
 *
 * @p out_program is zero-initialised and filled on success (release with
 * @ref velo_lang_program_free). Parameters become the callee's first locals.
 * Returns
 * @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_RUNTIME for a construct outside
 * the supported subset (sleep, with — added in later phases),
 * @ref VELO_ERROR_LANG_NAME for an unknown callee or arity mismatch,
 * @ref VELO_ERROR_OUT_OF_MEMORY, or @ref VELO_ERROR_INVALID_ARGUMENT. A
 * program holding a lambda must have been through the recording check
 * (velo_lang_typecheck_types): its capture plan (capture_plan.h) reads the
 * checker's stamps, so an unchecked lambda is VELO_ERROR_INVALID_ARGUMENT
 * and a lambda capturing more than VELO_LANG_MAX_CAPTURES locals
 * VELO_ERROR_LANG_RUNTIME, each at the lambda (the diag's position).
 */
velo_error_code_t velo_lang_compile_program(const velo_ast_node_t *program,
                                            velo_lang_program_t *out_program,
                                            velo_lang_eval_diag_t *diag);

/** @brief Releases every function's chunk and the table. NULL-safe. */
void velo_lang_program_free(velo_lang_program_t *program);

/**
 * @brief An in-progress synchronous macro-body run (macro system S3,
 *        docs/macros-design.md DEC-MACRO-7/8): opaque to typecheck.c, which
 *        cannot see @c vm_state_t but must hold a run's pools alive across a
 *        reify call that reads its (possibly compound) result before they
 *        are freed.
 */
typedef struct velo_lang_macro_run velo_lang_macro_run_t;

/**
 * @brief Runs @p entry_name (a top-level task of @p program, which must
 *        already be compiled — @ref velo_lang_compile_program) synchronously
 *        to completion on a FRESH, NON-PARKING sub-VM, with @p args bound as
 *        its leading locals in order (its parameters — the same "slot 0 is
 *        the first parameter" contract @ref velo_lang_vm_run's argument-line
 *        binding relies on).
 *
 * This is the compile-time-function evaluator a `@macro` task's PROCEDURAL
 * body runs on: no engine (a real park — sleep/await/spawn — is a clean
 * @ref VELO_ERROR_LANG_UNSUPPORTED, the same posture @ref vm_render_struct's
 * dunder sub-VM already takes), and a @p fuel instruction budget (DEC-MACRO-7
 * point 1; negative = unlimited, which no macro caller should ever pass —
 * see @ref VELO_CONFIG_MACRO_FUEL) so a non-terminating body fails cleanly
 * instead of hanging the compiler. @p program must set
 * velo_lang_program_t::compile_time (else @ref VELO_ERROR_INVALID_ARGUMENT),
 * so no sub-VM the run starts can reach outside the program either.
 *
 * On @ref VELO_SUCCESS, `*out` OWNS the run's pools — a compound result (an
 * `ast.Expr`/`ast.Stmt` struct value, typically) borrows them, so read it via
 * @ref velo_lang_macro_run_result and reify it BEFORE calling @ref
 * velo_lang_macro_run_free. On failure nothing is allocated and @p diag (if
 * non-NULL) names why: a suspension, a fuel exhaustion, an unresolved entry,
 * or an ordinary runtime fault (including an uncaught `fail`) in the macro
 * body.
 */
velo_error_code_t
velo_lang_macro_run(const velo_lang_program_t *program, const char *entry_name,
                    const velo_lang_cell_t *args, size_t nargs, int64_t fuel,
                    velo_lang_macro_run_t **out, velo_lang_eval_diag_t *diag);

/**
 * @brief Sets the memory budget of every later @ref velo_lang_macro_run in
 *        this process, in bytes (0: none), before any compile starts. The
 *        default is @ref VELO_CONFIG_MACRO_MEMORY_MB MiB.
 *
 * A run holds what it allocates (its values, frames and every sub-VM it
 * starts) against the budget and fails with a compile error naming it once
 * an allocation would pass it (velo/memory_budget.h, the thread budget).
 */
void velo_lang_macro_set_memory_limit(int64_t bytes);

/** @brief The budget @ref velo_lang_macro_set_memory_limit set, in bytes. */
int64_t velo_lang_macro_memory_limit(void);

/**
 * @brief The finished run's result value. Borrows @p run's pools — read it
 *        (and reify it, if compound) before @ref velo_lang_macro_run_free.
 *
 * @param run A non-NULL run from a @ref VELO_SUCCESS @ref velo_lang_macro_run
 *        call (unlike @ref velo_lang_macro_run_free, this is NOT NULL-safe —
 *        there is no result to return for a run that never started).
 */
velo_lang_cell_t velo_lang_macro_run_result(const velo_lang_macro_run_t *run);

/**
 * @brief The STATIC slot kind of @p run's result (the entry task's return
 *        kind, slot.h): what the result cell above was widened from.
 * A bare kind's result is read as its payload
 *        (velo_lang_cell_payload) by that kind; a cell kind's (a sum, an
 *        error union) is the cell, whose tag is data (the macro
 *        bridge reads a result by this, never by the cell's tag). Same
 *        precondition as @ref velo_lang_macro_run_result.
 */
velo_lang_type_kind_t
velo_lang_macro_run_result_kind(const velo_lang_macro_run_t *run);

/** @brief Frees a run's pools. NULL-safe. */
void velo_lang_macro_run_free(velo_lang_macro_run_t *run);

/**
 * @brief Runs the task named @p entry_name in @p program on the VM, returning
 *        its value.
 *
 * Executes on an explicit call-frame stack (each call gets its own locals; the
 * operand stack is shared), so deep / runaway recursion hits a call-depth limit
 * rather than overflowing the C stack. With a NULL @p entry_name the sole task
 * is used (multiple tasks + NULL is a @ref VELO_ERROR_LANG_NAME). @p out_result
 * and @p diag are optional. @p out_result_kind (optional) receives the entry's
 * static return-type kind on success, so a C-host caller can interpret the
 * result value without reading its runtime tag (de-box Phase 4) — for a
 * FALLIBLE entry (`-> T ! E`), which succeeds only by returning its OK half,
 * the kind of T. It is the SLOT kind: an `@extern` handle result
 * is VELO_LT_HANDLE (its cell's payload the foreign pointer).
 * Returns @ref VELO_SUCCESS, @ref VELO_ERROR_LANG_NAME if the entry can't be
 * resolved, or a @ref VELO_ERROR_LANG_RUNTIME / @ref VELO_ERROR_OUT_OF_MEMORY
 * code.
 *
 * @p program must OUTLIVE any runtime="noreturn" @extern the run dispatched:
 * that job keeps reading the program-owned descriptor on a leaked tier thread.
 * @ref velo_lang_run_vm handles this (it retains the program
 * when velo_extern_pool_noreturn_claims() moved during the run); a caller
 * pairing this with @ref velo_lang_program_free directly must do the same.
 */
velo_error_code_t velo_lang_vm_run(const velo_lang_program_t *program,
                                   const char *entry_name,
                                   velo_lang_cell_t *out_result,
                                   velo_lang_type_kind_t *out_result_kind,
                                   velo_lang_eval_diag_t *diag);

/**
 * @brief Canonical VM entry: compile @p program and run its @p task_name entry
 *        on the bytecode VM (compile + @ref velo_lang_vm_run + free).
 *
 * The production interpreter entry. @p task_name NULL selects the sole task.
 * @p out_result_kind (optional) receives the entry's static return-type kind on
 * success — the OK half's for a fallible entry (de-box Phase 4, ;
 * see @ref velo_lang_vm_run).
 */
velo_error_code_t velo_lang_run_vm(const velo_ast_node_t *program,
                                   const char *task_name,
                                   velo_lang_cell_t *out_result,
                                   velo_lang_type_kind_t *out_result_kind,
                                   velo_lang_eval_diag_t *diag);

/**
 * @brief The front half of @ref velo_lang_run_vm: the recording type check
 *        and the compile of @p program, with no run.
 *
 * On @ref VELO_SUCCESS the caller owns @p out_types and @p out_compiled and
 * hands both to @ref velo_lang_run_vm_prepared (which frees them); on
 * failure nothing is held and @p diag says why. The daemon's program cache
 * (docs/daemon-design.md) prepares once and runs the result in each run's
 * child.
 */
velo_error_code_t velo_lang_vm_prepare(const velo_ast_node_t *program,
                                       velo_lang_typeinfo_t **out_types,
                                       velo_lang_program_t *out_compiled,
                                       velo_lang_eval_diag_t *diag);

/**
 * @brief The back half of @ref velo_lang_run_vm: runs @p task_name of a
 *        program @ref velo_lang_vm_prepare prepared from @p program, then
 *        frees @p compiled and @p types (or retains them, as
 *        @ref velo_lang_run_vm does, when a noreturn `@extern` still reads
 *        them).
 */
velo_error_code_t velo_lang_run_vm_prepared(
    const velo_ast_node_t *program, velo_lang_program_t *compiled,
    velo_lang_typeinfo_t *types, const char *task_name,
    velo_lang_cell_t *out_result, velo_lang_type_kind_t *out_result_kind,
    velo_lang_eval_diag_t *diag);

/**
 * @brief How many compiled programs @ref velo_lang_run_vm RETAINED instead
 *        of freeing, process-wide.
 *
 * A run that dispatched a runtime="noreturn" @extern leaves a job executing
 * on a leaked dedicated-tier thread, and that job reads the program-owned
 * extern descriptor for as long as it runs — so the program (and its type
 * arena) is kept for the process's lifetime: release nothing a live child
 * can reach. Sticky; diagnostics and the regression pin read it.
 */
uint32_t velo_lang_vm_retained_program_count(void);

/**
 * @brief The most generator instances any one VM task state has held live
 *        at once since the last @ref velo_lang_vm_gen_pool_peak_reset,
 *        process-wide.
 *
 * Every escape out of a lazy generator loop — `return`, `fail`, `!`,
 * `break` / `continue` out of it or an outer loop — frees its instance, so
 * the peak is bounded by the lazy loop nesting, never by how many times an
 * escape ran. A test instrument (the regression pin reads it).
 */
uint32_t velo_lang_vm_gen_pool_peak(void);

/** Reset @ref velo_lang_vm_gen_pool_peak to zero. */
void velo_lang_vm_gen_pool_peak_reset(void);

/**
 * @brief How many generator instance RECORDS the VM has allocated (rather
 *        than re-minted off a free list) since the last
 *        @ref velo_lang_vm_gen_record_allocs_reset, process-wide.
 *
 * A released record returns to its task's per-chunk free list (at most a
 * handful kept per chunk), so a run of sequential instances allocates ONE,
 * however many it mints. A test instrument (the regression pin reads it).
 */
uint32_t velo_lang_vm_gen_record_allocs(void);

/** Reset @ref velo_lang_vm_gen_record_allocs to zero. */
void velo_lang_vm_gen_record_allocs_reset(void);

/**
 * @brief Convenience: load (as the loader does a file, prelude included) +
 *        @ref velo_lang_run_vm from source bytes.
 *
 * Frees the loaded program before returning. A load error (lex, parse, a
 * missing module docstring) is reported through @p diag, its message without
 * a path, and returned.
 */
velo_error_code_t velo_lang_run_source_vm(const char *source, size_t length,
                                          const char *task_name,
                                          velo_lang_cell_t *out_result,
                                          velo_lang_eval_diag_t *diag);

#endif /* VELO_LANG_VM_H */
