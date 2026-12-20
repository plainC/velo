/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler.c
 * @brief domain.velo AST -> bytecode compiler (see vm.h).
 *
 * VM-1 lowered a straight-line scalar task body (typed let, assignment, return,
 * arithmetic/comparison/unary over int/float/bool/None literals). VM-2 adds
 * lists (literals, indexing, the len builtin) and `for … in`, lowered to an
 * index walk over compiler-private iterator/index slots using forward/back
 * jumps. VM-3 compiles a whole program (velo_lang_compile_program): a function
 * table built in a first pass lets calls resolve to a fn index (forward
 * references + recursion OK), parameters become the callee's first locals, and
 * a user call emits VELO_OP_CALL after pushing its args. VM-4 lowers `sleep` to
 * VELO_OP_SLEEP; VM-5 lowers `with Domain()` + `spawn` to
 * DOMAIN_OPEN / SPAWN* / DOMAIN_JOIN (validating the domain body at compile
 * time). A spawn is an expression pushing the child's result future, which a
 * `name = await …` (VELO_OP_AWAIT) reads — the dataflow slice — and a `select:`
 * lowers to a SELECT_ARM / SELECT_TRY* / SELECT_WAIT poll-and-park loop over
 * those futures (with an optional `timeout` arm). Control flow —
 * `if`/`elif`/`else`, `while`, and short-circuit
 * `and`/`or`/`not` — lowers to VELO_OP_JUMP_IF_FALSE_BOOL + VELO_OP_JUMP with
 * backpatching. Every condition and logical operand is a BOOL (the checker's
 * require_bool_cond — the truthiness removal), so the branch reads .as.b
 * directly; `and`/`or` keep the deciding operand with DUP (the result is one
 * of the bools) and `not` negates a bool. Local variables
 * are assigned slot
 * indices at compile time; everything outside the subset is a clean
 * VELO_ERROR_LANG_RUNTIME.
 *
 * The compiler is split by topic over compiler_emit.c (lookups, emission, the
 * constant pools), compiler_desc.c (descriptors and layouts), compiler_locals.c
 * (the slot table), compiler_expr.c / compiler_expr_core.c /
 * compiler_expr_call.c (expressions), compiler_stmt.c (blocks, patterns,
 * statements), compiler_exit.c (exit edges and landings); compiler_internal.h
 * is their seam. This file holds the per-body driver, task info, generic
 * specialization, the extern and coroutine tables and the program entry points.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/io.h"       /* VELO_IO_READ / VELO_IO_WRITE (@io modes) */
#include "velo/lang/ast.h" /* velo_ast_enum_mask (@flags bounded `~`) */
#include "velo/lang/ast_imports.h" /* the compile's import scope */
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h"  /* the cancel chain */
#include "velo/lang/capture_plan.h" /* every lambda's captures */
#include "velo/lang/checkstats.h"
#include "velo/lang/closure.h" /* a capture-less value's static record */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/escape.h"      /* VELO_LANG_LL_DEST_MAX */
#include "velo/lang/exit_plan.h"   /* every escape's obligations */
#include "velo/lang/extern_ffi.h"  /* @extern descriptor table */
#include "velo/lang/extern_plan.h" /* the recorded @extern plan */
#include "velo/lang/fault_plan.h"  /* every statement's fault position (S5) */
#include "velo/lang/file_park_plan.h" /* the file latch's sites */
#include "velo/lang/front_stack.h"
#include "velo/lang/gen_plan.h" /* the NAME row, the S1 recorder */
#include "velo/lang/meta.h" /* velo_lang_meta_deprecated (the @deprecated attr) */
#include "velo/lang/recursion_plan.h" /* the frame budget's guard points */
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/string.h"
#include "velo/lang/struct.h" /* the layout stamps */
#include "velo/lang/type.h"   /* typed-opcode select; velo_lang_type_eq */
#include "velo/lang/vm.h"
#include "velo/lang/vm_kinds.h" /* the kind walk (kinds_walk) */
#include "velo/lang/waits.h"    /* velo_lang_program_pipe_latched */
#include "velo/text_out.h"

/* Runtime monomorphization, compile-time side: a generic task body is compiled
 * ONCE, so a var-typed operand would have no typed opcode (a compile error).
 * While compiling a generic task we bind its type parameters to the concrete
 * types from a call site (g_cc_tsubst) and resolve every var through it — as
 * codegen does — so the typed-opcode predicates (compiler_expr.c) see the
 * concrete kind and the VM runs tag-free. */
#define VELO_CC_MAX_TVARS 8
struct cc_tvar_binding {
    const velo_ast_node_t *tvar; /* a `[T]` type-parameter node */
    const velo_lang_type_t *to;  /* its concrete binding for this compile */
};
static const struct cc_tvar_binding *g_cc_tsubst;
static int g_cc_tsubst_n;

/* The most distinct concrete instantiations one generic task is specialized
 * into. UNREACHABLE on any checked program since front-end task
 * monomorphization: drop_generics removes every generic
 * TASK_DECL and the VM entry re-runs the checker, so no generic task decl
 * survives to seed a spec. Kept small deliberately — cc_generic_spec is
 * calloc'd per program item, so this constant is allocation size, not a
 * language limit (the language cap is the checker's TC_MAX_TASK_INSTS). */
#define VELO_CC_MAX_INSTS 16

/* One generic task's monomorphization plan: the distinct concrete
 * instantiations it is specialized into, laid out contiguously in the function
 * table from @c base_slot (specialization k is at base_slot + k). Built by
 * compile_program and published in @c g_cc_specs so each call site can route a
 * call to the specialization matching its argument types. Compile-time only —
 * never part of the runtime program. */
struct cc_generic_spec {
    const velo_ast_node_t *decl; /* the generic task decl */
    int base_slot;
    int ninst;
    struct cc_tvar_binding insts[VELO_CC_MAX_INSTS][VELO_CC_MAX_TVARS];
    int nb[VELO_CC_MAX_INSTS]; /* type-var count of instantiation k */
};
static const struct cc_generic_spec *g_cc_specs;
static int g_cc_nspecs;

/* Resolve @p t through the active bindings (pointer- or name-identity on the
 * `[T]` node, matching codegen's unify); a non-var or unbound var is
 * unchanged.
 */
const velo_lang_type_t *
cc_resolve_tvar(const velo_lang_type_t *t)
{
    if (t == NULL || t->kind != VELO_LT_VAR || t->sdecl == NULL) {
        return t;
    }
    for (int i = 0; i < g_cc_tsubst_n; i++) {
        const velo_ast_node_t *v = g_cc_tsubst[i].tvar;
        if (v == t->sdecl ||
            (v->text_len == t->sdecl->text_len &&
             memcmp(v->text, t->sdecl->text, v->text_len) == 0)) {
            return g_cc_tsubst[i].to;
        }
    }
    return t;
}

/* Compile one task body into out_chunk, resolving calls against (fns,nfns)
 * (may be NULL/0). The task's parameters become locals 0..arity-1, in order,
 * so the VM fills them from the call arguments. */
static velo_error_code_t
compile_one(const velo_ast_node_t *task_decl, const velo_ast_node_t *program,
            velo_lang_function_t *fns, size_t nfns,
            const velo_lang_extern_desc_t *externs, size_t nexterns,
            velo_lang_struct_layouts_t *layouts,
            const velo_lang_capture_plan_t *capplan,
            const velo_lang_recursion_plan_t *rplan,
            const velo_lang_extern_plan_t *extplan, velo_chunk_t *out_chunk,
            velo_lang_eval_diag_t *diag)
{
    memset(out_chunk, 0, sizeof(*out_chunk));
    /* THE RECORDED-TYPES REQUIREMENT: the VM compiles only a
     * body the recording checker (velo_lang_typecheck_types) has stamped --
     * every slot kind, stamp and descriptor below is read off node->rtype,
     * and no untyped fallback is left to read instead. The checker stamps
     * every task / method decl it accepts with its return type, so an
     * unstamped decl means the caller skipped the check: a Debug build
     * aborts (a contract violation, the posture of every store check), a
     * Release build refuses cleanly. */
    if (task_decl->rtype == NULL) {
        assert(!"velo_lang_compile_*: the program was not type-checked "
                "(velo_lang_typecheck_types records the types the VM reads)");
        if (diag != NULL) {
            diag->error = VELO_ERROR_INVALID_ARGUMENT;
            diag->line = task_decl->line;
            diag->col = task_decl->col;
            snprintf(diag->msg, sizeof(diag->msg),
                     "internal: '%.*s' has no recorded types: type-check the "
                     "program (velo_lang_typecheck_types) before compiling it",
                     (int)task_decl->text_len, task_decl->text);
        }
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* Bake the task's static return SLOT kind into the chunk (the type's
     * kind, except an `@extern` handle: HANDLE, its bare pointer
     * -- the entry's result is decoded by it). The task-result boundary
     * then decides from the STATIC type rather than the runtime value tag
     * (de-box Phase 4). */
    out_chunk->eu_ioerror = -1;  /* set by a FILE_EU native call below */
    out_chunk->eu_tlserror = -1; /* set by a TLS_STEP park below */
    out_chunk->eu_valueerror = -1;
    out_chunk->eu_timeouterror = -1;
    out_chunk->ret_kind = velo_lang_slot_kind_of_type(task_decl->rtype);
    /* Also borrow the full return type (into the checker's type arena, kept
     * alive across the run) so the spawned-child result deep-copy can thread
     * the static element types, not just the top-level kind. */
    out_chunk->ret_type = task_decl->rtype;
    /* A cell-kinded return is two slots; a generator's
     * RETURN leaves no value. */
    out_chunk->ret_wide =
        !task_decl->is_generator &&
        velo_lang_slot_is_cell(velo_lang_slot_kind_of_type(task_decl->rtype));
    /* Borrow each parameter's static type (checker-arena lifetime, like
     * ret_type) so VELO_OP_SPAWN can deep-copy a by-ref arg into the child's
     * pools by its static type — the snapshot-at-spawn that makes an arg
     * call-by-value. Index-aligned with the first params/locals below. */
    out_chunk->nparam_types = task_decl->items.count;
    if (out_chunk->nparam_types > 0) {
        out_chunk->param_types = (const struct velo_lang_type **)malloc(
            out_chunk->nparam_types * sizeof(*out_chunk->param_types));
        if (out_chunk->param_types == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    compiler_t co = {.chunk = out_chunk,
                     .program = program,
                     .fns = fns,
                     .nfns = nfns,
                     .externs = externs,
                     .nexterns = nexterns,
                     .layouts = layouts,
                     /* The module this body is written in — fn_lookup scopes
                      * names to it, exactly as the checker does. One
                      * compiler_t is built per task, so this is simply the
                      * task's own module. */
                     .cur_mod = task_decl->mod_id,
                     .pos_mod = task_decl->mod_id,
                     .task_decl = program != NULL ? task_decl : NULL,
                     .capplan = capplan,
                     .rplan = rplan,
                     .extplan = extplan,
                     /* recorded types are required (above); the
                      * single-task entry has no program to resolve
                      * declarations against */
                     .checked = program != NULL,
                     .fault_cur = -1};

    /* THE CANCEL PLAN: only a body with a program (the
     * single-task path has none) that holds a `defer` has anything to run on
     * a cancel. A plan that fails to build is an allocation failure,
     * reported as one. */
    if (program != NULL && velo_lang_cancel_body_has_defer(task_decl)) {
        if (velo_lang_cancel_plan_create(program, task_decl, &co.cplan) !=
            VELO_SUCCESS) {
            co_fail(&co, VELO_ERROR_OUT_OF_MEMORY, task_decl,
                    "out of memory building the cancel plan");
        }
    }

    /* THE EXIT PLAN: every body, with a program or not — the
     * single-task entry's (no program) plans its defers and
     * joins and no lazy pull or rewind, exactly the window this compiler
     * lowers those in (lazy_window, plan_loop). */
    if (!co.failed) {
        velo_error_code_t xrc =
            velo_lang_exit_plan_create(program, task_decl, &co.xplan);
        if (xrc != VELO_SUCCESS) {
            co_fail(&co, xrc, task_decl,
                    xrc == VELO_ERROR_OUT_OF_MEMORY
                        ? "out of memory building the exit plan"
                        : "internal: the exit plan could not be built");
        }
    }

    /* THE FAULT PLAN: the position rule, once per node. */
    if (!co.failed) {
        velo_error_code_t frc =
            velo_lang_fault_plan_create(program, task_decl, &co.fplan);
        if (frc != VELO_SUCCESS) {
            co_fail(&co, frc, task_decl,
                    frc == VELO_ERROR_OUT_OF_MEMORY
                        ? "out of memory building the fault plan"
                        : "internal: the fault plan could not be built");
        } else {
            out_chunk->frameless = co.fplan->frameless;
        }
    }

    /* Parameters claim the first slots, so a body reference resolves to the
     * argument the VM stored there. */
    for (size_t i = 0; i < task_decl->items.count && !co.failed; i++) {
        const velo_ast_node_t *param = task_decl->items.items[i];
        if (out_chunk->param_types != NULL) {
            out_chunk->param_types[i] = param->rtype;
        }
        local_define(&co, param->text, param->text_len, param->rtype);
    }
    /* The parameters' rows, HI twins included: what a CALL copies.
     * */
    out_chunk->param_slots = out_chunk->nlocals;
    co.prologue_done = true;
    co.call_ret_slot = -1;
    co.call_rewinds = !co.failed && co.xplan != NULL && co.xplan->call_rewinds;
    if (co.call_rewinds && co.xplan->call_carries) {
        co.call_ret_slot =
            local_temp(&co, co.xplan->decl->a != NULL ? co.xplan->decl->a->rtype
                                                      : co.xplan->decl->rtype);
    }
    emit_call_mark(&co);
    out_chunk->ll_per_call =
        !co.failed && co.xplan != NULL && co.xplan->ll_per_call;
    out_chunk->ll_call_borrows =
        out_chunk->ll_per_call && co.xplan->ll_call_borrows;
    /* One hidden INT local per destination parameter, consecutive: a
     * destination call writes the regions it names there (MM v4 slice C). */
    uint16_t lld = out_chunk->ll_per_call ? co.xplan->ll_dest_params : 0;
    out_chunk->ll_dests = lld;
    uint32_t nld = 0;
    for (int i = 0; i < VELO_LANG_LL_DEST_MAX && !co.failed; i++) {
        if (((lld >> i) & 1u) == 0) {
            continue;
        }
        int slot = local_temp_kind(&co, VELO_LT_INT);
        if (slot < 0) {
            break;
        }
        if (nld == 0) {
            out_chunk->ll_dest_base = (uint32_t)slot;
        }
        assert((uint32_t)slot == out_chunk->ll_dest_base + nld);
        nld++;
        co.ll_dest_slot1[i] = slot + 1;
    }

    /* EVERY generator chunk — flat, module, or METHOD — is the YIELD form:
     * VELO_OP_GEN_YIELD suspends the instance's frame; only GEN_NEXT /
     * GEN_COLLECT / OP_CALL_METHOD's runtime collect branch drive one. (The
     * method collecting-acc split died with method laziness — dynamic
     * dispatch now collects inline at the call site instead.) */
    out_chunk->is_generator = task_decl->is_generator;
    out_chunk->rx_params = task_decl->rx_params;
    /* What every collector of this generator stamps its list with:
     * the declared `List[T]`'s T -- the yield kind. Recorded on
     * the CHUNK because OP_CALL_METHOD's runtime-dispatched collect knows
     * its callee only at run time. */
    out_chunk->gen_elem_kind = task_decl->is_generator
                                   ? list_elem_kind(task_decl->rtype)
                                   : VELO_LT_ANY;
    /* an instance abandoned mid-stream runs the defers armed
     * where it is suspended -- its close landings come from the gen plan's
     * CLOSE rows, built only for a generator that owes one (a checked body:
     * the window a lazy pull, and so an abandonment, exists in). */
    out_chunk->gen_owes_close = program != NULL && task_decl->is_generator &&
                                velo_lang_gen_owes_close(task_decl);
    if (out_chunk->gen_owes_close && !co.failed) {
        velo_error_code_t grc =
            velo_lang_gen_plan_create(program, task_decl, &co.gplan);
        if (grc != VELO_SUCCESS) {
            co_fail(&co, grc, task_decl,
                    grc == VELO_ERROR_OUT_OF_MEMORY
                        ? "out of memory building the generator plan"
                        : "internal: the generator plan could not be built");
        }
    }
    if (task_decl->is_generator && !co.failed) {
        /* --trace-gen's `<decl>`: the backend-neutral name
         * (the gen plan's NAME row, S1), the one spelling the C backend
         * emits as a literal too. */
        char tname[VELO_LANG_GEN_NAME_MAX];
        velo_lang_gen_plan_decl_name(program, task_decl, tname, sizeof tname);
        size_t tlen = strlen(tname) + 1;
        out_chunk->gen_trace_name = malloc(tlen);
        if (out_chunk->gen_trace_name != NULL) {
            memcpy(out_chunk->gen_trace_name, tname, tlen);
        }
        if (out_chunk->gen_trace_name == NULL) {
            co_fail(&co, VELO_ERROR_OUT_OF_MEMORY, task_decl,
                    "out of memory naming a generator");
        }
    }

    const velo_ast_node_t *body = task_decl->b;
    for (size_t i = 0; i < body->items.count && !co.failed; i++) {
        compile_stmt(&co, body->items.items[i]);
    }
    if (!co.failed && co.n_defers > 0) {
        /* Fall-off-end defers: the implicit normal exit runs them too
         * (dead code after a terminal last statement is harmless in
         * bytecode — HALT below is equally unreachable then). */
        emit_fallthrough_defers(&co, 0);
    }
    int halt_at = -1;
    if (!co.failed) {
        /* The fall-off end of a CALL scope's body: its result is the
         * implicit None, nothing to carry. Not after a terminal last
         * statement: that return rewound already. */
        size_t nb = body->items.count;
        velo_ast_kind_t last =
            nb > 0 ? body->items.items[nb - 1]->kind : VELO_AST_PASS;
        if (co.call_rewinds && last != VELO_AST_RETURN &&
            last != VELO_AST_FAIL) {
            if (co.xplan != NULL && co.xplan->ll_per_call) {
                emit(&co, VELO_OP_LL_ADOPT, 0); /* freed with the call */
            }
            emit(&co, VELO_OP_SCOPE_REWIND, 0);
        }
        halt_at = emit(&co, VELO_OP_HALT, 0); /* implicit None return */
    }
    if (!co.failed && co.cplan != NULL) {
        compile_cancel_landings(&co, halt_at);
    }
    if (!co.failed && co.gplan != NULL) {
        compile_gen_close_landings(&co);
    }
    free(co.gyields);
    velo_lang_gen_plan_destroy(co.gplan);
    co.gplan = NULL;
    free(co.cnotes);
    free(co.fnotes);
    velo_lang_cancel_plan_destroy(co.cplan);
    co.cplan = NULL;
    velo_lang_exit_plan_destroy(co.xplan);
    co.xplan = NULL;
    velo_lang_fault_plan_destroy(co.fplan);
    co.fplan = NULL;
    local_table_trim(out_chunk);
    if (!co.failed && task_decl->is_generator && layouts != NULL) {
        /* THE GENERATOR FRAME's LAYOUT: the finished local
         * rows, interned -- what an instance's record holds (vm.c
         * gen_mint). */
        size_t nrows = out_chunk->nlocals;
        uint8_t *rk = nrows > 0 ? malloc(nrows) : NULL;
        if (nrows > 0 && rk == NULL) {
            co_fail(&co, VELO_ERROR_OUT_OF_MEMORY, task_decl,
                    "out of memory laying out a generator's frame");
        } else {
            for (size_t r = 0; r < nrows; r++) {
                rk[r] = out_chunk->locals[r].slot_kind;
            }
            out_chunk->gen_frame_layout =
                velo_lang_frame_layouts_intern(layouts, task_decl, rk, nrows);
            free(rk);
            if (out_chunk->gen_frame_layout == NULL) {
                co_fail(&co, VELO_ERROR_LANG_RUNTIME, task_decl,
                        "internal: a generator's frame rows do not lay out "
                        "(out of memory, or a HI row without its cell)");
            }
        }
    }
    if (!co.failed && task_decl->is_generator && VELO_LANG_GEN_REC_ON()) {
        /* The finished chunk, for the gen plan's cross-check to read the
         * bytecode's own liveness off. */
        velo_lang_gen_rec_event_t ev = {
            .kind = VELO_LANG_GEN_REC_CHUNK,
            .backend = VELO_LANG_GEN_REC_VM,
            .decl = co.task_decl,
            .pc = -1,
            .slot = -1,
            .chunk = out_chunk,
        };
        velo_lang_gen_rec_note(&ev);
    }

    if (co.failed) {
        if (diag != NULL) {
            diag->error = co.error;
            diag->line = co.err_line;
            diag->col = co.err_col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", co.err_msg);
        }
        velo_chunk_free(out_chunk);
        return co.error;
    }
    return VELO_SUCCESS;
}

/* THE BYTECODE WALK every compile runs (vm_kinds.h) over @p program, or
 * over @p single without one: it proves the kind contract and records each
 * chunk's operand depth, which the VM reserves at frame entry. A Debug
 * compile also writes the lane's per-pc map, and a finding ABORTS -- the
 * posture of every slot store check -- unless VELO_VM_KINDS=report is set,
 * the corpus-sweep hatch that lets one run list every finding (and
 * --dump-bytecode show the offending chunk) instead of dying at the first.
 * A Release compile refuses the program on a finding: a frame depth the walk
 * did not prove must never run. A walk that ran out of memory is an
 * out-of-memory compile error in every build. The caller frees what it
 * compiled. */
static velo_error_code_t
kinds_walk(velo_lang_program_t *program, velo_chunk_t *single,
           velo_lang_eval_diag_t *diag)
{
#ifndef NDEBUG
    const bool write_map = true;
#else
    const bool write_map = false;
#endif
    size_t findings =
        velo_lang_vm_kinds_verify(program, single, write_map, stderr);
    if (findings == 0) {
        return VELO_SUCCESS;
    }
    if (findings == SIZE_MAX) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_OUT_OF_MEMORY;
            diag->line = 0;
            diag->col = 0;
            snprintf(diag->msg, sizeof(diag->msg), "out of memory");
        }
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_text_printf(
        stderr,
        "velo: vm kinds: the bytecode kind walk found the disagreement(s) "
        "above (docs/vm-debox-design.md §R7)\n");
#ifndef NDEBUG
    const char *mode = getenv("VELO_VM_KINDS");
    if (mode == NULL || strcmp(mode, "report") != 0) {
        abort();
    }
    (void)diag;
    return VELO_SUCCESS;
#else
    if (diag != NULL) {
        diag->error = VELO_ERROR_LANG_RUNTIME;
        diag->line = 0;
        diag->col = 0;
        snprintf(diag->msg, sizeof(diag->msg),
                 "internal: the bytecode kind walk failed, so the program's "
                 "operand depth is unproved");
    }
    return VELO_ERROR_LANG_RUNTIME;
#endif
}

static velo_error_code_t
compile_task_impl(const velo_ast_node_t *task_decl, velo_chunk_t *out_chunk,
                  velo_lang_eval_diag_t *diag)
{
    if (task_decl == NULL || task_decl->kind != VELO_AST_TASK_DECL ||
        task_decl->b == NULL || out_chunk == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* No program/function table: user-task calls + struct construction cannot
     * resolve (only len()); no extern table either. */
    velo_error_code_t rc = compile_one(task_decl, NULL, NULL, 0, NULL, 0, NULL,
                                       NULL, NULL, NULL, out_chunk, diag);
    if (rc == VELO_SUCCESS) {
        rc = kinds_walk(NULL, out_chunk, diag);
        if (rc != VELO_SUCCESS) {
            velo_chunk_free(out_chunk);
        }
    }
    return rc;
}

typedef struct {
    const velo_ast_node_t *task_decl;
    velo_chunk_t *out_chunk;
    velo_lang_eval_diag_t *diag;
    velo_error_code_t rc;
} compile_task_call_t;

static void
compile_task_call(void *arg)
{
    compile_task_call_t *c = arg;
    c->rc = compile_task_impl(c->task_decl, c->out_chunk, c->diag);
}

velo_error_code_t
velo_lang_compile_task(const velo_ast_node_t *task_decl,
                       velo_chunk_t *out_chunk, velo_lang_eval_diag_t *diag)
{
    compile_task_call_t c = {task_decl, out_chunk, diag, VELO_SUCCESS};
    velo_lang_front_stack_call(compile_task_call, &c);
    return c.rc;
}

/* Split a leading whitespace-delimited word off @p s in place: NUL-terminate
 * the word, return the trimmed remainder (or "" if none). */
static char *
split_word(char *s)
{
    while (*s != '\0' && *s != ' ' && *s != '\t') {
        s++;
    }
    if (*s == '\0') {
        return s; /* no remainder */
    }
    *s++ = '\0';
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

/* Grow-append a @tag label (borrowed into info_doc). false on OOM. */
static bool
tags_push(const char ***arr, uint16_t *count, const char *label)
{
    /* Explicit casts: realloc's void* to/from the multi-level `const char **`
     * trips clang-tidy bugprone-multi-level-implicit-pointer-conversion. */
    const char **grown = (const char **)realloc(
        (void *)*arr, ((size_t)*count + 1) * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    grown[*count] = label;
    *arr = grown;
    (*count)++;
    return true;
}

/* Grow-append an @io manifest entry (name borrowed into info_doc). false on
 * OOM. */
static bool
io_push(velo_task_io_t **arr, uint16_t *count, const char *name, uint8_t access)
{
    velo_task_io_t *grown =
        realloc(*arr, ((size_t)*count + 1) * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    grown[*count] = (velo_task_io_t){.name = name, .access = access};
    *arr = grown;
    (*count)++;
    return true;
}

/* Parse one `@tag args` directive line (leading '@' already stripped) into @p
 * info + its owned @io / @tag arrays. Unrecognised tags are ignored (Doxygen-
 * lenient). false on OOM. */
static bool
apply_doc_tag(velo_task_info_t *info, velo_task_io_t **io_arr,
              const char ***tags_arr, char *tag)
{
    char *args = split_word(tag);
    /* An empty argument leaves the field NULL (the "unspecified" convention),
     * not a present-but-"" value. */
    if (*args == '\0') {
        return true;
    }
    if (strcmp(tag, "author") == 0) {
        info->author = args;
    } else if (strcmp(tag, "license") == 0) {
        info->license = args;
    } else if (strcmp(tag, "homepage") == 0) {
        info->homepage = args;
    } else if (strcmp(tag, "deprecated") == 0) {
        info->deprecated_msg = args;
    } else if (strcmp(tag, "tag") == 0) {
        return tags_push(tags_arr, &info->tag_count, args);
    } else if (strcmp(tag, "io") == 0) {
        char *mode = split_word(args); /* args now = channel name */
        uint8_t access = 0;
        if (strcmp(mode, "read") == 0) {
            access = VELO_IO_READ;
        } else if (strcmp(mode, "write") == 0) {
            access = VELO_IO_WRITE;
        } else if (strcmp(mode, "readwrite") == 0) {
            access = VELO_IO_READ | VELO_IO_WRITE;
        }
        if (*args != '\0' && access != 0) {
            return io_push(io_arr, &info->io_count, args, access);
        }
    }
    return true;
}

/* Fill @p info (+ its owned doc buffer / @io / @tag arrays) from a docstring
 * lexeme (@p doc / @p doc_len, "" if NULL — robust on a docstring-less decl),
 * parsed Doxygen-style in place: the first line is the description, then
 * `@author`/`@license`/`@homepage`/`@deprecated`/`@tag`/`@io` lines fill the
 * optional fields (their strings alias into *out_doc). Shared by tasks and the
 * module. false on OOM. */
static bool
fill_info_from_doc(velo_task_info_t *info, char **out_doc,
                   velo_task_io_t **out_io, const char ***out_tags,
                   const char *name, uint32_t flags, const char *doc,
                   uint32_t doc_len)
{
    if (doc != NULL) {
        size_t len = 0;
        if (!velo_lang_string_unescape(doc, doc_len, out_doc, &len)) {
            return false;
        }
    } else {
        *out_doc = calloc(1, 1);
        if (*out_doc == NULL) {
            return false;
        }
    }
    /* `.own` stays 0.0.0: velo has no source-level version to report yet. */
    *info = (velo_task_info_t){
        .struct_bytes = (uint16_t)sizeof(velo_task_info_t),
        .velo = VELO_VERSION_CURRENT,
        .name = name,
        .flags = flags,
        .description = *out_doc, /* narrowed to the first line below */
    };
    char *rest = strchr(*out_doc, '\n');
    if (rest != NULL) {
        *rest++ = '\0';
    }
    while (rest != NULL && *rest != '\0') {
        char *line = rest;
        rest = strchr(rest, '\n');
        if (rest != NULL) {
            *rest++ = '\0';
        }
        while (*line == ' ' || *line == '\t') {
            line++;
        }
        if (*line == '@') {
            if (!apply_doc_tag(info, out_io, out_tags, line + 1)) {
                return false;
            }
        }
    }
    info->io = *out_io; /* final pointer (arrays may have grown) */
    info->tags = *out_tags;
    return true;
}

/* Build @p fn's read-only self-description from its task decl @p d: an owned
 * NUL-terminated name + the parsed docstring, with `flags` from the parser. A
 * missing provenance tag (@author/@license/@homepage/@deprecated) is inherited
 * (Doxygen-style) from the task's ORIGIN-module docstring — @p d->mod_doc when
 * the loader merged this task from an imported module, else the current
 * module's docstring (@p prog_doc / @p prog_doc_len). The module docstring is
 * parsed into fn->info_mod_doc (owned), which the inherited pointers alias, so
 * each function is self-contained. false on OOM (the caller frees the partial
 * fill via velo_lang_program_free). */
static bool
build_task_info(velo_lang_function_t *fn, const velo_ast_node_t *d,
                const char *prog_doc, uint32_t prog_doc_len,
                const char *prog_dep, uint32_t prog_dep_len)
{
    /* A MONOMORPHIZED CLONE reports the name the programmer WROTE —
     * `max[int]`, not the mangled `max__int` its symbol carries. `ps` should
     * say what the source says; the mangling is the backend's business, not
     * the operator's.
     */
    const char *iname = d->src_name != NULL ? d->src_name : d->text;
    uint32_t ilen = d->src_name != NULL ? d->src_name_len : d->text_len;
    fn->info_name = malloc((size_t)ilen + 1);
    if (fn->info_name == NULL) {
        return false;
    }
    memcpy(fn->info_name, iname, ilen);
    fn->info_name[ilen] = '\0';
    if (!fill_info_from_doc(&fn->info, &fn->info_doc, &fn->info_io,
                            &fn->info_tags, fn->info_name, d->task_flags,
                            d->doc, d->doc_len)) {
        return false;
    }
    /* `@priority[BAND]`: the task's declared scheduling band, recorded in the
     * hint field that exists for exactly this (velo_task_resources_t — biased
     * by +1 so 0 stays "unspecified"). This is that field's FIRST consumer:
     * VELO_OP_SPAWN reads it back and sets the child's band before queuing it,
     * the one moment the runtime sanctions for setting another task's band.
     *
     * AFTER fill_info_from_doc, not before: that assigns the WHOLE info struct
     * (`*info = (velo_task_info_t){…}`), so a band written first is silently
     * wiped — which it was, until a print-ordering test showed the VM ignoring
     * a band the native backend honoured. A malformed band is the checker's
     * diagnostic, already reported; here it contributes nothing. */
    int band = VELO_LANG_META_PRIORITY_NONE;
    velo_lang_eval_diag_t pdiag = {0};
    if (velo_lang_meta_priority(d, &band, &pdiag) == VELO_SUCCESS &&
        band != VELO_LANG_META_PRIORITY_NONE) {
        fn->info.resources.default_priority =
            VELO_TASK_PRIO_HINT((velo_task_priority_t)band);
    }
    /* The `@deprecated` attribute (meta.h) is the source of truth for a task's
     * deprecation: it OVERRIDES the docstring's `@deprecated` tag parsed just
     * above, and — unlike the tag — it also states the stability level, so the
     * shell's `proc` reports the task as deprecated rather than merely
     * carrying a message. A bare `@deprecated` leaves the message unspecified.
     */
    uint32_t dep_len = 0;
    const char *dep = velo_lang_meta_deprecated(d, &dep_len);
    /* A `@deprecated` MODULE deprecates the tasks it exports, so a task that
     * did not deprecate itself INHERITS its module's deprecation: its ORIGIN
     * module's when it was imported (mod_dep, which mod_doc marks as present),
     * else the module being compiled (prog_dep). No call site warns for this —
     * the warning is raised once, at the import; what the task carries is the
     * runtime fact. */
    bool inherited = false;
    if (dep == NULL) {
        dep = d->mod_doc != NULL ? d->mod_dep : prog_dep;
        dep_len = d->mod_doc != NULL ? d->mod_dep_len : prog_dep_len;
        inherited = dep != NULL;
    }
    if (dep != NULL) {
        fn->info.stability = VELO_STABILITY_DEPRECATED;
        /* Precedence, most specific first: the task's own attribute, then its
         * own docstring `@deprecated` tag (already in deprecated_msg, from
         * fill_info_from_doc), then the module's. An INHERITED message must
         * not clobber the task's own — the module says the whole file is
         * going; the task says what to do instead, which is the more useful of
         * the two. */
        if (dep_len > 0 && !(inherited && fn->info.deprecated_msg != NULL)) {
            size_t len = 0;
            if (!velo_lang_string_unescape(dep, dep_len, &fn->info_deprecated,
                                           &len)) {
                return false;
            }
            /* An empty message is no message: leave the field unspecified
             * rather than present-but-"" (the record's 0/NULL convention). */
            if (len > 0) {
                fn->info.deprecated_msg = fn->info_deprecated;
            }
        }
    }
    /* The origin-module docstring the provenance tags fall back to. */
    const char *mdoc = d->mod_doc != NULL ? d->mod_doc : prog_doc;
    uint32_t mdoc_len = d->mod_doc != NULL ? d->mod_doc_len : prog_doc_len;
    if (mdoc == NULL) {
        return true;
    }
    velo_task_info_t minfo = {0};
    velo_task_io_t *mio = NULL;
    const char **mtags = NULL;
    if (!fill_info_from_doc(&minfo, &fn->info_mod_doc, &mio, &mtags, NULL, 0,
                            mdoc, mdoc_len)) {
        free(mio);
        free((void *)mtags);
        return false;
    }
    free(mio); /* @io / @tag are task-specific — not inherited (discard). */
    free((void *)mtags);
    /* Provenance falls back to the module's (aliasing fn->info_mod_doc). */
    if (fn->info.author == NULL) {
        fn->info.author = minfo.author;
    }
    if (fn->info.license == NULL) {
        fn->info.license = minfo.license;
    }
    if (fn->info.homepage == NULL) {
        fn->info.homepage = minfo.homepage;
    }
    if (fn->info.deprecated_msg == NULL) {
        fn->info.deprecated_msg = minfo.deprecated_msg;
    }
    return true;
}

const velo_task_info_t *
velo_lang_program_task_info(const velo_lang_program_t *program, size_t index)
{
    if (program == NULL || index >= program->count) {
        return NULL;
    }
    return &program->functions[index].info;
}

/* Assign each lambda expression a function-table slot (@c base + ordinal,
 * stored in the node's aux) by walking the whole program AST. Recurses through
 * nested lambdas; an outer lambda is numbered before the lambdas in its body.
 */
typedef struct {
    size_t base;
    size_t *count;
} lambda_slots_t;

static velo_ast_visit_t
assign_lambda_slots_visit(const velo_ast_node_t *node, void *ctx)
{
    lambda_slots_t *w = ctx;
    if (node->kind == VELO_AST_LAMBDA) {
        ((velo_ast_node_t *)node)->aux = (int32_t)(w->base + *w->count);
        (*w->count)++;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
assign_lambda_slots(const velo_ast_node_t *node, size_t base, size_t *count)
{
    lambda_slots_t w = {base, count};
    (void)velo_ast_visit(node, assign_lambda_slots_visit, &w);
}

/* Unify a parameter type @p p (which may contain type var @p tv) against a
 * concrete argument type @p a, returning tv's binding or NULL. Pointer- or
 * name-identity on the `[T]` node (matching codegen). Recurses into elem/key.
 */
static const velo_lang_type_t *
unify_var(const velo_lang_type_t *p, const velo_lang_type_t *a,
          const velo_ast_node_t *tv)
{
    if (p == NULL || a == NULL) {
        return NULL;
    }
    if (p->kind == VELO_LT_VAR && p->sdecl != NULL &&
        (p->sdecl == tv ||
         (p->sdecl->text_len == tv->text_len &&
          memcmp(p->sdecl->text, tv->text, tv->text_len) == 0))) {
        return a;
    }
    const velo_lang_type_t *r = unify_var(p->elem, a->elem, tv);
    return r != NULL ? r : unify_var(p->key, a->key, tv);
}

/* Bind all of generic task @p task's type parameters from a single @p call
 * into
 * @p out (task->c order); returns the count, or -1 if a parameter stays
 * unbound (a return-only var). */
static int
cc_bind_call(const velo_ast_node_t *task, const velo_ast_node_t *call,
             struct cc_tvar_binding *out)
{
    int nb = 0;
    for (size_t t = 0; t < task->c->items.count && nb < VELO_CC_MAX_TVARS;
         t++) {
        const velo_ast_node_t *tv = task->c->items.items[t];
        const velo_lang_type_t *bound = NULL;
        for (size_t i = 0;
             i < task->items.count && i < call->items.count && bound == NULL;
             i++) {
            bound = unify_var(task->items.items[i]->rtype,
                              call->items.items[i]->rtype, tv);
        }
        if (bound == NULL) {
            return -1;
        }
        out[nb].tvar = tv;
        out[nb].to = bound;
        nb++;
    }
    return nb;
}

/* True if the call-site binding @p local (@p ln entries) is the identity —
 * each type var mapped back to its own `[T]` node. That marks a genuine self-
 * recursive call (from inside the generic's own body): it always carries the
 * same concrete T the body is compiled for, so it must not drive/conflict the
 * instantiation. */
static bool
cc_binding_is_identity(const struct cc_tvar_binding *local, int ln)
{
    for (int i = 0; i < ln; i++) {
        const velo_lang_type_t *to = local[i].to;
        if (to == NULL || to->kind != VELO_LT_VAR ||
            to->sdecl != local[i].tvar) {
            return false;
        }
    }
    return true;
}

/* Fold one call-site binding (@p local, @p ln entries) into the running single
 * instantiation (@p subst / @p *nb). A genuine self-recursion (@p skip) is
 * dropped; the first real binding is adopted; a later binding that disagrees
 * on arity or any type sets @p *conflict, which leaves the generic
 * tag-dispatched (matching codegen, which boxes a multi-instantiation
 * generic). */
static void
cc_fold_inst(const struct cc_tvar_binding *local, int ln, bool skip,
             struct cc_tvar_binding *subst, int *nb, bool *found,
             bool *conflict)
{
    if (skip) {
        return;
    }
    if (!*found) {
        for (int i = 0; i < ln; i++) {
            subst[i] = local[i];
        }
        *nb = ln;
        *found = true;
    } else if (ln != *nb) {
        *conflict = true;
    } else {
        for (int i = 0; i < ln; i++) {
            if (!velo_lang_type_eq(local[i].to, subst[i].to)) {
                *conflict = true;
                return;
            }
        }
    }
}

/* Bind generic struct @p sdecl's type parameters from a concrete instance type
 * @p recv (a method-call receiver's static type, e.g. `Box[int]`): the type
 * args live in the instance's elem (first param) / key (second). Fills @p out
 * in sdecl->c order and returns the count, or -1 if @p recv isn't a concrete
 * instance of @p sdecl. A method's own type vars are the struct's, so this is
 * the method analogue of cc_bind_call. */
static int
cc_bind_struct_inst(const velo_ast_node_t *sdecl, const velo_lang_type_t *recv,
                    struct cc_tvar_binding *out)
{
    if (recv == NULL || recv->kind != VELO_LT_STRUCT || recv->sdecl != sdecl ||
        sdecl->c == NULL) {
        return -1;
    }
    const velo_ast_node_t *params = sdecl->c;
    int nb = 0;
    if (params->items.count >= 1) {
        if (recv->elem == NULL) {
            return -1;
        }
        out[nb].tvar = params->items.items[0];
        out[nb].to = recv->elem;
        nb++;
    }
    if (params->items.count >= 2 && nb < VELO_CC_MAX_TVARS) {
        if (recv->key == NULL) {
            return -1;
        }
        out[nb].tvar = params->items.items[1];
        out[nb].to = recv->key;
        nb++;
    }
    return nb;
}

/* Scan for a generic struct's method @p md (on @p sdecl): a
 * method call `recv.<md>(...)` is matched by name AND by the receiver being a
 * concrete instance of @p sdecl, and its instantiation is read from the
 * receiver's static type (a well-typed call always records one). Two structs
 * with a same-named method never collide (the sdecl check pins the owner). A
 * genuine self-call `self.<md>(...)` inside md's body binds the identity and
 * is skipped, exactly as for tasks. */
typedef struct {
    const velo_ast_node_t *sdecl;
    const velo_ast_node_t *md;
    const velo_ast_node_t *enclosing;
    const velo_ast_node_t *root; /* the node whose walk set `enclosing` */
    struct cc_tvar_binding *subst;
    int *nb;
    bool *found;
    bool *conflict;
} cc_method_scan_t;

static velo_ast_visit_t
cc_scan_method_insts_visit(const velo_ast_node_t *n, void *ctx)
{
    const cc_method_scan_t *w = ctx;
    if (*w->conflict) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_TASK_DECL && n != w->root) {
        /* A task/method body sets the enclosing task for the calls inside
         * it: walk it with that context. */
        cc_method_scan_t inner = *w;
        inner.enclosing = n;
        inner.root = n;
        return velo_ast_visit(n, cc_scan_method_insts_visit, &inner)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    const velo_ast_node_t *sdecl = w->sdecl;
    const velo_ast_node_t *md = w->md;
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR && n->a->a != NULL &&
        n->a->text_len == md->text_len &&
        memcmp(n->a->text, md->text, md->text_len) == 0 &&
        n->a->a->rtype != NULL && n->a->a->rtype->sdecl == sdecl) {
        struct cc_tvar_binding local[VELO_CC_MAX_TVARS];
        int ln = cc_bind_struct_inst(sdecl, n->a->a->rtype, local);
        if (ln < 0) {
            *w->conflict = true;
            return VELO_AST_VISIT_STOP;
        }
        bool skip = w->enclosing == md && cc_binding_is_identity(local, ln);
        cc_fold_inst(local, ln, skip, w->subst, w->nb, w->found, w->conflict);
        if (*w->conflict) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
cc_scan_method_insts(const velo_ast_node_t *n, const velo_ast_node_t *sdecl,
                     const velo_ast_node_t *md,
                     const velo_ast_node_t *enclosing,
                     struct cc_tvar_binding *subst, int *nb, bool *found,
                     bool *conflict)
{
    const velo_ast_node_t *encl =
        n != NULL && n->kind == VELO_AST_TASK_DECL ? n : enclosing;
    cc_method_scan_t w = {sdecl, md, encl, n, subst, nb, found, conflict};
    (void)velo_ast_visit(n, cc_scan_method_insts_visit, &w);
}

/* True if @p t names no type variable anywhere (a fully concrete type). Only a
 * concrete instantiation can drive a specialization; a binding that still
 * mentions a var is a cross-generic call (or a nested generic) that stays
 * tag-dispatched. */
static bool
cc_type_concrete(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return true;
    }
    if (t->kind == VELO_LT_VAR) {
        return false;
    }
    return cc_type_concrete(t->elem) && cc_type_concrete(t->key);
}

/* Two instantiations are the same iff every bound type matches structurally
 * (velo_lang_type_eq). */
static bool
cc_inst_same(const struct cc_tvar_binding *a, const struct cc_tvar_binding *b,
             int n)
{
    for (int i = 0; i < n; i++) {
        if (!velo_lang_type_eq(a[i].to, b[i].to)) {
            return false;
        }
    }
    return true;
}

/* Walk @p n (whose enclosing task body is @p enclosing) collecting generic
 * @p task's DISTINCT concrete instantiations into @p spec. A genuine self-
 * recursive call (identity binding in task's own body) is skipped. A call that
 * cannot bind, or binds a type var (a cross-generic / nested call), or a 17th
 * distinct instantiation, sets @p *bail — the task then stays generic (one
 * tag-dispatched chunk), preserving today's behavior for those cases (Slice 2
 * rejects them at the checker). Mirrors the single-task scan, but accumulates
 * a list instead of folding to a single instantiation. */
typedef struct {
    const velo_ast_node_t *task;
    const velo_ast_node_t *enclosing;
    const velo_ast_node_t *root; /* the node whose walk set `enclosing` */
    struct cc_generic_spec *spec;
    bool *bail;
} cc_collect_t;

static velo_ast_visit_t
cc_collect_insts_visit(const velo_ast_node_t *n, void *ctx)
{
    const cc_collect_t *w = ctx;
    if (*w->bail) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_TASK_DECL && n != w->root) {
        /* A task body sets the enclosing task for the calls inside it. */
        cc_collect_t inner = *w;
        inner.enclosing = n;
        inner.root = n;
        return velo_ast_visit(n, cc_collect_insts_visit, &inner)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    const velo_ast_node_t *task = w->task;
    struct cc_generic_spec *spec = w->spec;
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT && n->a->text_len == task->text_len &&
        memcmp(n->a->text, task->text, task->text_len) == 0) {
        struct cc_tvar_binding local[VELO_CC_MAX_TVARS];
        int ln = cc_bind_call(task, n, local);
        if (ln < 0) {
            *w->bail = true;
            return VELO_AST_VISIT_STOP;
        }
        bool self_rec =
            w->enclosing == task && cc_binding_is_identity(local, ln);
        if (!self_rec) {
            for (int i = 0; i < ln; i++) {
                if (!cc_type_concrete(local[i].to)) {
                    *w->bail = true; /* a var-bearing (cross-generic) call */
                    return VELO_AST_VISIT_STOP;
                }
            }
            bool seen = false;
            for (int k = 0; k < spec->ninst && !seen; k++) {
                seen = spec->nb[k] == ln &&
                       cc_inst_same(spec->insts[k], local, ln);
            }
            if (!seen) {
                if (spec->ninst >= VELO_CC_MAX_INSTS) {
                    *w->bail = true; /* too many specializations */
                    return VELO_AST_VISIT_STOP;
                }
                for (int i = 0; i < ln; i++) {
                    spec->insts[spec->ninst][i] = local[i];
                }
                spec->nb[spec->ninst] = ln;
                spec->ninst++;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
cc_collect_insts(const velo_ast_node_t *n, const velo_ast_node_t *task,
                 const velo_ast_node_t *enclosing, struct cc_generic_spec *spec,
                 bool *bail)
{
    const velo_ast_node_t *encl =
        n != NULL && n->kind == VELO_AST_TASK_DECL ? n : enclosing;
    cc_collect_t w = {task, encl, n, spec, bail};
    (void)velo_ast_visit(n, cc_collect_insts_visit, &w);
}

/* Resolve a call to generic task @p decl to the function-table slot of the
 * specialization matching THIS call's argument types, or -1 if @p decl is not
 * a specialized generic (a non-generic task, or one that stayed generic).
 * Binds the call's type args (resolved through the active substitution so a
 * concrete call from inside another specialization still matches) and looks
 * the tuple up in g_cc_specs. */
int
cc_resolve_call_slot(const velo_ast_node_t *decl, const velo_ast_node_t *call)
{
    for (int s = 0; s < g_cc_nspecs; s++) {
        const struct cc_generic_spec *spec = &g_cc_specs[s];
        if (spec->decl != decl) {
            continue;
        }
        struct cc_tvar_binding local[VELO_CC_MAX_TVARS];
        int ln = cc_bind_call(decl, call, local);
        if (ln < 0) {
            return -1;
        }
        for (int i = 0; i < ln; i++) {
            local[i].to = cc_resolve_tvar(local[i].to);
        }
        for (int k = 0; k < spec->ninst; k++) {
            if (spec->nb[k] == ln && cc_inst_same(spec->insts[k], local, ln)) {
                return spec->base_slot + k;
            }
        }
        return -1;
    }
    return -1;
}

/* The specialization plan for generic task @p decl, or NULL if it is not a
 * specialized generic (compiled as a single chunk). */
static struct cc_generic_spec *
find_spec(struct cc_generic_spec *specs, int nspecs,
          const velo_ast_node_t *decl)
{
    for (int s = 0; s < nspecs; s++) {
        if (specs[s].decl == decl) {
            return &specs[s];
        }
    }
    return NULL;
}

/* The (byte offset, ABI kind) of field @p idx of `@extern` view @p sdecl —
 * the C layout the VM reads the pointee through, modelled by the extern
 * plan's one field classifier (velo_lang_extern_view_model, natural
 * alignment, the STRUCT_PTR marshaller's rule), so the two cannot disagree
 * about a field's placement. The C backend never reads offsets (it emits
 * real member access); parity between the two IS the layout check. */
void
extern_view_field(const velo_ast_node_t *sdecl, int idx, uint16_t *off,
                  uint8_t *kind)
{
    velo_extern_struct_layout_t lay;
    velo_lang_extern_view_model(sdecl, &lay);
    if (idx < 0 || idx >= lay.nfields) { /* unreachable: the checker caps
                                            fields at 32 and resolved aux */
        *off = 0;
        *kind = VELO_EXTERN_I64;
        return;
    }
    *off = lay.field_offsets[idx];
    *kind = lay.field_kinds[idx];
}

/* The extern plan's recorder (extern_plan.h; Debug builds, a test's sink
 * installed): announce descriptor @p desc's C slots as the VM will marshal
 * them -- each slot's declared parameter and the struct it packs from
 * @p dp, the plan the descriptor was copied from -- and its return. */
static void
note_extern_desc(const velo_lang_extern_desc_t *desc,
                 const velo_lang_extern_decl_plan_t *dp)
{
    velo_lang_extern_rec_event_t ev = {.kind = VELO_LANG_EXTERN_REC_BEGIN,
                                       .backend = VELO_LANG_EXTERN_REC_VM,
                                       .decl = desc->decl};
    velo_lang_extern_rec_note(&ev);
    for (uint8_t c = 0; c < desc->nparams; c++) {
        ev.kind = VELO_LANG_EXTERN_REC_SLOT;
        ev.c_index = c;
        ev.ctype = (velo_extern_ctype_t)desc->param_kinds[c];
        ev.out = (desc->out_mask & (1u << c)) != 0;
        ev.out_kind = (velo_extern_ctype_t)desc->out_kinds[c];
        ev.param = dp->slots[c].param;
        ev.sdecl = desc->param_kinds[c] == VELO_EXTERN_STRUCT_PTR
                       ? dp->slots[c].sdecl
                       : NULL;
        velo_lang_extern_rec_note(&ev);
    }
    ev.kind = VELO_LANG_EXTERN_REC_RET;
    ev.c_index = 0;
    ev.ctype = (velo_extern_ctype_t)desc->ret_kind;
    ev.out = false;
    ev.param = 0;
    ev.sdecl = desc->ret_sdecl;
    velo_lang_extern_rec_note(&ev);
}

/* A heap copy of plan layout @p lay (the descriptor owns its layouts;
 * velo_lang_extern_desc_free releases them). NULL on OOM. */
static velo_extern_struct_layout_t *
copy_layout(const velo_extern_struct_layout_t *lay)
{
    velo_extern_struct_layout_t *c = malloc(sizeof(*c));
    if (c != NULL) {
        *c = *lay;
    }
    return c;
}

/* Build @p out's `@extern` binding table — one descriptor per blocking
 * `@extern` of @p xplan (its C symbol, library, and the plan's C slots and
 * return, copied: the descriptor classifies nothing itself).
 * VELO_OP_EXTERN_CALL indexes it (by declaration). Returns false on OOM (the
 * caller's velo_lang_program_free releases whatever was filled). */
static bool
build_extern_table(velo_lang_program_t *out,
                   const velo_lang_extern_plan_t *xplan)
{
    size_t n = 0;
    for (size_t i = 0; i < xplan->n_decls; i++) {
        n += xplan->decls[i].coroutine ? 0 : 1;
    }
    if (n == 0) {
        return true;
    }
    out->externs = calloc(n, sizeof(*out->externs));
    if (out->externs == NULL) {
        return false;
    }
    size_t idx = 0;
    for (size_t i = 0; i < xplan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &xplan->decls[i];
        if (dp->coroutine) {
            continue; /* a module spawn: build_coro_table's */
        }
        const velo_ast_node_t *d = dp->decl;
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(d, &ext, NULL) != VELO_SUCCESS) {
            continue; /* the plan read the same meta; be defensive */
        }
        velo_lang_extern_desc_t *desc = &out->externs[idx];
        desc->decl = d;
        /* The runtime= dispatch class (S6b): the VM's EXTERN_CALL opcode
         * dispatches on this; INLINE (0) is the calloc default. */
        desc->runtime = dp->runtime;
        desc->contained = ext.contained;
        size_t slen = 0;
        size_t llen = 0;
        out->nexterns = idx + 1; /* count the (possibly partial) desc so its
                                    owned strings are freed on the OOM path */
        if (!velo_lang_string_unescape(ext.name, ext.name_len, &desc->symbol,
                                       &slen)) {
            return false;
        }
        /* lib= is optional: absent (ext.lib == NULL) means a HOST-process
         * symbol, and desc->lib stays NULL so extern_open_lib dlopen(NULL)s
         * the running process. Only unescape a lib that was actually written —
         * velo_lang_string_unescape(NULL, 0, ...) would walk a NULL buffer. */
        if (ext.lib != NULL && !velo_lang_string_unescape(ext.lib, ext.lib_len,
                                                          &desc->lib, &llen)) {
            return false;
        }
        if (ext.free_fn != NULL) {
            size_t flen = 0;
            if (!velo_lang_string_unescape(ext.free_fn, ext.free_fn_len,
                                           &desc->free_symbol, &flen)) {
                return false;
            }
        }
        /* THE PLAN'S C SLOTS, one descriptor entry each and in order: an
         * Emit pair's two slots (EMIT_FN, EMIT_ENV), a counted buffer's
         * (U8_ARRAY / U8_BUF, ARRAY_LEN) and an `Out[T]`'s pointer are
         * already separate slots there, so there is no C-slot cursor to keep
         * beside the declaration's (the former `ci` / `p` walk, whose drift
         * was a recorded heap corruption and an Emit-slot ASan SEGV). */
        for (uint8_t c = 0; c < dp->nslots; c++) {
            const velo_lang_extern_slot_t *sl = &dp->slots[c];
            desc->param_kinds[c] = (uint8_t)sl->kind;
            desc->velo_args[c] = sl->velo_arg < 0 ? VELO_EXTERN_NO_VELO_ARG
                                                  : (uint8_t)sl->velo_arg;
            if (sl->out) {
                desc->out_mask |= 1u << c;
                desc->out_kinds[c] = (uint8_t)sl->out_kind;
            }
            if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                desc->param_layout[c] = copy_layout(sl->layout);
                if (desc->param_layout[c] == NULL) {
                    return false;
                }
            }
        }
        desc->nparams = dp->nslots; /* the C arity */
        desc->nouts = dp->nouts;
        desc->nemits = dp->nemits;
        desc->narraylens = dp->narraylens;
        desc->ret_kind = (uint8_t)dp->ret.kind;
        if (dp->ret.kind == VELO_EXTERN_STRUCT_VAL) {
            /* A transparent struct RETURN by value: libffi returns it into
             * a buffer of the plan's modelled layout, unpacked into a fresh
             * velo struct of the checker's decl. */
            desc->ret_layout = copy_layout(dp->ret.layout);
            if (desc->ret_layout == NULL) {
                return false;
            }
            desc->ret_sdecl = dp->ret.sdecl;
            /* The VM layout the returned velo struct is stamped with:
             * an `@extern` struct is never generic. */
            desc->ret_slayout = velo_lang_struct_layouts_intern(
                &out->layouts, dp->ret.sdecl, NULL, 0);
            if (desc->ret_slayout == NULL) {
                return false;
            }
        }
        /* What an `Out[T]` binding's result tuple stores each position by. */
        velo_lang_extern_result_kinds_finish(desc);
        if (VELO_LANG_EXTERN_REC_ON()) {
            note_extern_desc(desc, dp);
        }
        idx++;
    }
    out->nexterns = idx;
    return true;
}

/* The coroutine table's index for the coroutine `@extern` the spawn target
 * @p name resolves to (fn_lookup: module-scoped, alias-aware -- the same
 * resolution every spawn target gets), read off the recorded plan's
 * coro_index (build_coro_table placed it there), and its
 * decl in @p out_decl; -1 when the target is not a coroutine extern. */
int
coro_lookup(const compiler_t *co, const char *name, uint32_t len,
            const velo_ast_node_t **out_decl)
{
    int fn = fn_lookup(co, name, len);
    if (fn < 0 || co->extplan == NULL) {
        return -1;
    }
    const velo_lang_extern_decl_plan_t *dp =
        velo_lang_extern_plan_find(co->extplan, co->fns[fn].decl);
    if (dp == NULL || !dp->coroutine) {
        return -1;
    }
    if (out_decl != NULL) {
        *out_decl = dp->decl;
    }
    return (int)dp->coro_index;
}

/* Build @p out's coroutine `@extern` spawn table — one descriptor per
 * coroutine extern of @p xplan (module + task name, and each parameter's
 * typed-arg kind, the plan's -- native's coroutine spawn reads the same).
 * VELO_OP_SPAWN_MODULE indexes it by the plan's coro_index (declaration
 * order).
 * Returns false on OOM (velo_lang_program_free releases whatever was
 * filled). */
static bool
build_coro_table(velo_lang_program_t *out, const velo_lang_extern_plan_t *xplan)
{
    size_t n = 0;
    for (size_t i = 0; i < xplan->n_decls; i++) {
        n += xplan->decls[i].coroutine ? 1 : 0;
    }
    if (n == 0) {
        return true;
    }
    out->coros = calloc(n, sizeof(*out->coros));
    if (out->coros == NULL) {
        return false;
    }
    for (size_t i = 0; i < xplan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &xplan->decls[i];
        if (!dp->coroutine) {
            continue;
        }
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(dp->decl, &ext, NULL) != VELO_SUCCESS) {
            continue; /* the plan read the same meta; be defensive */
        }
        /* The plan's ordinal IS the slot (coro_lookup's answer). */
        size_t idx = dp->coro_index;
        velo_lang_coro_desc_t *desc = &out->coros[idx];
        out->ncoros = idx + 1; /* count the (possibly partial) desc so its
                                  owned strings are freed on the OOM path */
        size_t mlen = 0;
        size_t tlen = 0;
        if (!velo_lang_string_unescape(ext.module, ext.module_len,
                                       &desc->module, &mlen) ||
            !velo_lang_string_unescape(ext.name, ext.name_len, &desc->task,
                                       &tlen)) {
            return false;
        }
        desc->nparams = dp->nparams;
        for (uint8_t p = 0; p < dp->nparams; p++) {
            desc->param_kinds[p] = dp->coro_kinds[p];
        }
    }
    return true;
}

static velo_error_code_t
compile_program_untimed(const velo_ast_node_t *program,
                        velo_lang_program_t *out_program,
                        velo_lang_eval_diag_t *diag);
static velo_error_code_t compile_program_planned(
    const velo_ast_node_t *program, velo_lang_program_t *out_program,
    const velo_lang_extern_plan_t *xplan, velo_lang_eval_diag_t *diag);

typedef struct {
    const velo_ast_node_t *program;
    velo_lang_program_t *out_program;
    velo_lang_eval_diag_t *diag;
    velo_error_code_t rc;
} compile_program_call_t;

/* Timed under VELO_CHECK_STATS (checkstats.h). */
static void
compile_program_call(void *arg)
{
    compile_program_call_t *c = arg;
    velo_lang_program_t *out_program = c->out_program;
    velo_lang_eval_diag_t *diag = c->diag;
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_COMPILE);
    /* Compiling adds no import (velo/lang/ast_imports.h). */
    velo_ast_import_index_t *imports = velo_ast_import_scope_begin(c->program);
    velo_error_code_t rc =
        compile_program_untimed(c->program, out_program, diag);
    velo_ast_import_scope_end(imports);
    /* THE BYTECODE KIND CONTRACT (vm_kinds.h): every
     * consumer's slot kind is its producer's, proved over the whole program
     * before it can run; every frame's operand depth is recorded, and the
     * per-chunk map the Debug lane reads is written here. A finding is a
     * compiler / VM disagreement S4d would turn into a silent wrong value:
     * loud, as the slot store checks are. */
    if (rc == VELO_SUCCESS) {
        rc = kinds_walk(out_program, NULL, diag);
        if (rc != VELO_SUCCESS) {
            velo_lang_program_free(out_program);
        }
    }
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_COMPILE);
    c->rc = rc;
}

velo_error_code_t
velo_lang_compile_program(const velo_ast_node_t *program,
                          velo_lang_program_t *out_program,
                          velo_lang_eval_diag_t *diag)
{
    compile_program_call_t c = {program, out_program, diag, VELO_SUCCESS};
    velo_lang_front_stack_call(compile_program_call, &c);
    if (c.rc == VELO_SUCCESS) {
        out_program->has_pipe = velo_lang_program_pipe_latched(program);
    }
    return c.rc;
}

/* THE LAYOUT CENSUS (design §6 risk 2): with
 * VELO_STRUCT_LAYOUT_CENSUS set, report on stderr how many constructor
 * stamps (MAKE_STRUCT entries across the program's chunks) carry an
 * UNRESOLVED type-parameter field (velo_lang_struct_layout_nvar) -- a mint
 * site handed a generic decl's own layout instead of the instantiation's.
 * The corpus sweep expects 0 (plant A reads non-zero). Compile-time only:
 * it costs nothing unless asked for. */
/* (The "layouts" total also counts the lambdas'
 * capture-block layouts, which no ctor stamps name; a VAR capture is a cell
 * kind, always correct, so the unresolved count needs no capture arm.) */
static void
layout_census(const velo_lang_program_t *program)
{
    if (getenv("VELO_STRUCT_LAYOUT_CENSUS") == NULL) {
        return;
    }
    size_t stamps = 0;
    size_t with_var = 0;
    for (size_t i = 0; i < program->count; i++) {
        const velo_chunk_t *ch = &program->functions[i].chunk;
        for (size_t k = 0; k < ch->nslayouts; k++) {
            stamps++;
            if (velo_lang_struct_layout_nvar(ch->slayouts[k]) > 0) {
                with_var++;
            }
        }
    }
    velo_text_printf(
        stderr,
        "velo: struct-layout census: %zu layouts, %zu ctor stamps, %zu "
        "with an unresolved type-parameter field\n",
        program->layouts.count, stamps, with_var);
}

static velo_error_code_t
compile_program_untimed(const velo_ast_node_t *program,
                        velo_lang_program_t *out_program,
                        velo_lang_eval_diag_t *diag)
{
    if (program == NULL || program->kind != VELO_AST_PROGRAM ||
        out_program == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    memset(out_program, 0, sizeof(*out_program));
    /* THE RECORDED @extern PLAN (extern_plan.h): every
     * `@extern`'s C slots and return, classified once over the checked
     * program -- the binding tables copy it and the coroutine spawn reads
     * its table index from it (coro_lookup), so it lives for the whole
     * compile. A refusal (a struct the checker never resolved: an unchecked
     * program) is this compile's error at the declaration it names; the VM
     * never re-derives a binding. */
    velo_lang_extern_plan_t *xplan = NULL;
    const velo_ast_node_t *xbad = NULL;
    velo_error_code_t xrc =
        velo_lang_extern_plan_create(program, &xplan, &xbad);
    if (xrc != VELO_SUCCESS) {
        if (diag != NULL) {
            diag->error = xrc;
            diag->line = xbad != NULL ? xbad->line : 0;
            diag->col = xbad != NULL ? xbad->col : 0;
            snprintf(diag->msg, sizeof(diag->msg), "%s",
                     xrc == VELO_ERROR_OUT_OF_MEMORY
                         ? "out of memory building the extern plan"
                         : "internal: the extern plan refused this "
                           "'@extern' declaration (an unchecked program?)");
        }
        return xrc;
    }
    velo_error_code_t rc =
        compile_program_planned(program, out_program, xplan, diag);
    velo_lang_extern_plan_destroy(xplan);
    return rc;
}

/* compile_program_untimed's body, over the program's recorded extern plan
 * @p xplan (borrowed; the caller destroys it after this returns). */
static velo_error_code_t
compile_program_planned(const velo_ast_node_t *program,
                        velo_lang_program_t *out_program,
                        const velo_lang_extern_plan_t *xplan,
                        velo_lang_eval_diag_t *diag)
{
    /* Without libffi the VM cannot call a C symbol. That is refused at the
     * CALL (velo_lang_extern_call's no-FFI stub returns "not executable: this
     * build has no libffi"), NOT here over the declarations, because DECLARING
     * an extern costs nothing to run: the compile loop below already skips a
     * body-less extern task rather than deref its NULL body.
     *
     * The difference is not academic. The standard library binds C through
     * `@extern`, and merge_program merges a module WHOLE, so importing one
     * name injects every one of the module's bindings into the program.
     * Refusing over declarations would refuse any program that so much as
     * imported such a module on a -DVELO_EXTERN=OFF build — including a program
     * that calls nothing foreign, and citing a line in embedded source the user
     * cannot open. An unused binding now costs nothing on either backend. */

    /* Every NON-GENERIC struct declaration's layout, interned EAGERLY
     * (design §4.2): a decl minted only by a native error path
     * (`ValueError`), an `@extern` return or the `@export` bridge may have no
     * constructor site in the program, and those mints look their layout up
     * BY DECL (velo_lang_struct_layouts_find). A generic decl's layouts are
     * interned per instantiation at its ctor sites (ctor_slayout). */
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !velo_ast_decl_is_generic(d) &&
            velo_lang_struct_layouts_intern(&out_program->layouts, d, NULL,
                                            0) == NULL) {
            velo_lang_program_free(out_program);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }

    /* The `@extern` C-FFI binding table (one descriptor per foreign function),
     * indexed by VELO_OP_EXTERN_CALL; the coroutine `@extern` spawn table
     * (module task bindings), indexed by VELO_OP_SPAWN_MODULE. Each empty for
     * a program with none. */
    bool tables_ok = build_extern_table(out_program, xplan) &&
                     build_coro_table(out_program, xplan);
    if (!tables_ok) {
        velo_lang_program_free(out_program);
        return VELO_ERROR_OUT_OF_MEMORY;
    }

    /* Build the module's own info from its docstring (a task then inherits its
     * provenance tags). Done first so build_task_info can reference it. */
    if (!fill_info_from_doc(&out_program->info, &out_program->info_doc,
                            &out_program->info_io, &out_program->info_tags,
                            NULL, 0, program->doc, program->doc_len)) {
        velo_lang_program_free(out_program);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* The module's own `@deprecated` attribute (meta.h): it says so in its own
     * info, and every task it declares inherits it (build_task_info). */
    uint32_t prog_dep_len = 0;
    const char *prog_dep = velo_lang_meta_deprecated(program, &prog_dep_len);
    if (prog_dep != NULL) {
        out_program->info.stability = VELO_STABILITY_DEPRECATED;
        if (prog_dep_len > 0) {
            size_t mlen = 0;
            if (!velo_lang_string_unescape(prog_dep, prog_dep_len,
                                           &out_program->info_deprecated,
                                           &mlen)) {
                velo_lang_program_free(out_program);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            /* An empty message is no message (0/NULL = unspecified). */
            if (mlen > 0) {
                out_program->info.deprecated_msg = out_program->info_deprecated;
            }
        }
    }

    /* Pass 0 — plan generic-task specializations. Collect each generic task's
     * distinct CONCRETE instantiations so a multiply-instantiated generic
     * compiles once PER instantiation (each a tag-free specialization) instead
     * of once tag-dispatched. A generic that bails (a cross-generic /
     * unresolved-var call, > VELO_CC_MAX_INSTS distinct instantiations, or one
     * never called concretely) stays a single generic chunk, exactly as before
     * — Slice 2 rejects those cases at the checker. Struct methods stay
     * single- instantiation (a multi-inst method is a checker error). */
    struct cc_generic_spec *specs =
        calloc(program->items.count + 1, sizeof(*specs));
    if (specs == NULL) {
        /* Free what is already on out_program (the module info built above,
         * and the extern table). */
        velo_lang_program_free(out_program);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    int nspecs = 0;
    size_t nfuncs = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            size_t nslots = 1;
            if (velo_ast_decl_is_generic(d)) {
                struct cc_generic_spec *sp = &specs[nspecs];
                sp->decl = d;
                sp->ninst = 0;
                bool bail = false;
                cc_collect_insts(program, d, NULL, sp, &bail);
                if (!bail && sp->ninst > 0) {
                    nslots = (size_t)sp->ninst;
                    nspecs++; /* a specialized generic: keep its plan */
                }
            }
            nfuncs += nslots;
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            /* An enum's methods take a function-table slot each,
             * same as a struct's — an enum is never generic, so there is no
             * per-instantiation slot count to add. */
            nfuncs += d->b->items.count; /* its methods */
        }
    }
    if (nfuncs == 0) {
        free(specs);
        return VELO_SUCCESS; /* empty program: nothing to run */
    }
    /* Each lambda expression gets its own function-table slot after the tasks
     * + methods; assign the slots up front (stored in the lambda node's aux)
     * so the table is sized once and never grows during compilation (which
     * would dangle the in-progress chunk pointers). */
    size_t nlambdas = 0;
    assign_lambda_slots(program, nfuncs, &nlambdas);
    size_t total = nfuncs + nlambdas;
    velo_lang_function_t *fns = calloc(total, sizeof(*fns));
    if (fns == NULL) {
        free(specs);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* Publish now so any OOM below is cleaned up by velo_lang_program_free
     * (calloc zeroed every slot, so its frees are NULL-safe on partial fills).
     */
    out_program->functions = fns;
    out_program->count = total;
    /* Fill the table in source order: a non-generic task / method takes one
     * slot; a SPECIALIZED generic takes NINST contiguous slots (all share the
     * decl/name/info — the instantiation distinguishes them), whose base is
     * recorded for call-site resolution. The compile pass walks the same
     * order, so a slot index tracks the same fns[] entry both passes touch. */
    size_t n = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            struct cc_generic_spec *sp = find_spec(specs, nspecs, d);
            size_t nslots = sp != NULL ? (size_t)sp->ninst : 1;
            if (sp != NULL) {
                sp->base_slot = (int)n;
            }
            for (size_t k = 0; k < nslots; k++) {
                fns[n].name = d->text;
                fns[n].name_len = d->text_len;
                fns[n].arity = (int)d->items.count;
                fns[n].decl = d;
                if (!build_task_info(&fns[n], d, program->doc, program->doc_len,
                                     prog_dep, prog_dep_len)) {
                    free(specs);
                    velo_lang_program_free(out_program);
                    return VELO_ERROR_OUT_OF_MEMORY;
                }
                n++;
            }
            continue;
        }
        if ((d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL) {
            continue;
        }
        for (size_t m = 0; m < d->b->items.count; m++) {
            const velo_ast_node_t *md = d->b->items.items[m];
            fns[n].name = md->text;
            fns[n].name_len = md->text_len;
            fns[n].arity = (int)md->items.count; /* incl. self */
            fns[n].method_of = d;
            fns[n].decl = md;
            if (!build_task_info(&fns[n], md, program->doc, program->doc_len,
                                 prog_dep, prog_dep_len)) {
                free(specs);
                velo_lang_program_free(out_program);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            n++;
        }
    }

    /* THE CAPTURE PLAN: every lambda's captured locals,
     * computed once over the checked program; compile_lambda reads it. Its
     * refusals are this compile's errors, at the lambda it names: too many
     * captures (the one cap both backends enforce), or a lambda
     * the checker never stamped (an unchecked program -- fail closed). */
    velo_lang_capture_plan_t *capplan = NULL;
    if (nlambdas > 0) {
        const velo_ast_node_t *bad = NULL;
        velo_error_code_t crc =
            velo_lang_capture_plan_create(program, &capplan, &bad);
        if (crc != VELO_SUCCESS) {
            if (diag != NULL) {
                diag->error = crc;
                diag->line = bad != NULL ? bad->line : 0;
                diag->col = bad != NULL ? bad->col : 0;
                if (crc == VELO_ERROR_LANG_RUNTIME) {
                    snprintf(diag->msg, sizeof(diag->msg),
                             "lambda captures too many variables (the limit "
                             "is %d)",
                             VELO_LANG_MAX_CAPTURES);
                } else {
                    snprintf(diag->msg, sizeof(diag->msg), "%s",
                             crc == VELO_ERROR_OUT_OF_MEMORY
                                 ? "out of memory building the capture plan"
                                 : "lambdas require the checked program");
                }
            }
            free(specs);
            velo_lang_program_free(out_program);
            return crc;
        }
    }

    /* THE RECURSION PLAN: the calls that check the frame budget, the same
     * calls native code guards (recursion_plan.h). */
    velo_lang_recursion_plan_t *rplan = NULL;
    if (velo_lang_recursion_plan_create(program, &rplan) != VELO_SUCCESS) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_OUT_OF_MEMORY;
            snprintf(diag->msg, sizeof(diag->msg),
                     "out of memory building the recursion plan");
        }
        velo_lang_capture_plan_destroy(capplan);
        free(specs);
        velo_lang_program_free(out_program);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* THE FILE PARK SITES: where a File operation parks under the file latch,
     * the same sites native code parks at (file_park_plan.h). */
    size_t nsites = 0;
    if (velo_lang_file_park_sites_stamp(program, &nsites) != VELO_SUCCESS) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_OUT_OF_MEMORY;
            snprintf(diag->msg, sizeof(diag->msg),
                     "out of memory building the file park sites");
        }
        velo_lang_recursion_plan_destroy(rplan);
        velo_lang_capture_plan_destroy(capplan);
        free(specs);
        velo_lang_program_free(out_program);
        return VELO_ERROR_OUT_OF_MEMORY;
    }

    /* Compile pass — publish the specialization plans so every call site
     * (incl. forward references) resolves to the right specialization, then
     * compile each generic specialization under its own type-var substitution
     * and everything else once. Same walk order as the fill pass. */
    g_cc_specs = specs;
    g_cc_nspecs = nspecs;
    velo_error_code_t rc = VELO_SUCCESS;
    size_t slot = 0;
    velo_lang_waits_t *waits = velo_lang_waits_create(program);
    for (size_t i = 0; i < program->items.count && rc == VELO_SUCCESS; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            if (d->b == NULL) {
                /* An @extern function holds a fns[] slot (so fn_lookup
                 * resolves it) but has no velo body to compile — its calls
                 * emit VELO_OP_EXTERN_CALL. Advance the slot in lockstep with
                 * the fill pass; an extern fn is never generic (nslots == 1).
                 */
                /* The shell chunk is never run, but it carries the decl's
                 * declared return like every other chunk, so a
                 * reader that walks the table never sees ret_kind ANY for a
                 * typed decl. */
                fns[slot].chunk.ret_type = d->rtype;
                fns[slot].chunk.ret_kind =
                    velo_lang_slot_kind_of_type(d->rtype);
                slot++;
                continue;
            }
            struct cc_generic_spec *sp = find_spec(specs, nspecs, d);
            size_t nslots = sp != NULL ? (size_t)sp->ninst : 1;
            /* Per declaration; a program whose context did not build (out of
             * memory) reads as not suspending: only a fault line's cut. */
            bool d_waits =
                waits != NULL &&
                velo_lang_waits_body(waits, d, VELO_LANG_WAIT_MODE_NATIVE);
            for (size_t k = 0; k < nslots && rc == VELO_SUCCESS; k++) {
                const struct cc_tvar_binding *saved_sub = g_cc_tsubst;
                int saved_n = g_cc_tsubst_n;
                if (sp != NULL) { /* this specialization's substitution */
                    g_cc_tsubst = sp->insts[k];
                    g_cc_tsubst_n = sp->nb[k];
                }
                rc = compile_one(d, program, fns, total, out_program->externs,
                                 out_program->nexterns, &out_program->layouts,
                                 capplan, rplan, xplan, &fns[slot].chunk, diag);
                fns[slot].chunk.native_waits = d_waits;
                g_cc_tsubst = saved_sub;
                g_cc_tsubst_n = saved_n;
                slot++;
            }
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && rc == VELO_SUCCESS;
                 m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                /* Monomorphize a generic struct's method the same way as a
                 * generic task: its type vars are the struct's, bound from the
                 * concrete receiver at each call site (single-instantiation).
                 * An enum's `d->c` is always NULL (never generic), so this
                 * block is simply skipped for one. */
                struct cc_tvar_binding subst[VELO_CC_MAX_TVARS];
                const struct cc_tvar_binding *saved_sub = g_cc_tsubst;
                int saved_n = g_cc_tsubst_n;
                if (velo_ast_decl_is_generic(d)) {
                    int nb = 0;
                    bool found = false, conflict = false;
                    cc_scan_method_insts(program, d, md, NULL, subst, &nb,
                                         &found, &conflict);
                    if (found && !conflict && nb > 0) {
                        g_cc_tsubst = subst;
                        g_cc_tsubst_n = nb;
                    }
                }
                rc = compile_one(md, program, fns, total, out_program->externs,
                                 out_program->nexterns, &out_program->layouts,
                                 capplan, rplan, xplan, &fns[slot].chunk, diag);
                fns[slot].chunk.native_waits =
                    waits != NULL &&
                    velo_lang_waits_body(waits, md, VELO_LANG_WAIT_MODE_NATIVE);
                fns[slot].depth_guard =
                    velo_lang_recursion_plan_guards_dunder(rplan, md);
                g_cc_tsubst = saved_sub;
                g_cc_tsubst_n = saved_n;
                slot++;
            }
        }
    }
    g_cc_specs = NULL;
    g_cc_nspecs = 0;
    velo_lang_waits_destroy(waits);
    free(specs);
    velo_lang_capture_plan_destroy(capplan);
    velo_lang_recursion_plan_destroy(rplan);
    if (rc != VELO_SUCCESS) {
        velo_lang_program_free(out_program);
        return rc;
    }
    layout_census(out_program);
    return VELO_SUCCESS;
}

void
velo_lang_program_free(velo_lang_program_t *program)
{
    if (program == NULL) {
        return;
    }
    for (size_t i = 0; i < program->count; i++) {
        velo_chunk_free(&program->functions[i].chunk);
        velo_lang_closure_static_free(program->functions[i].value_record);
        free(program->functions[i].info_name);
        free(program->functions[i].info_doc);
        free(program->functions[i].info_io);
        free((void *)program->functions[i].info_tags);
        free(program->functions[i].info_mod_doc);
        free(program->functions[i].info_deprecated);
    }
    free(program->functions);
    program->functions = NULL;
    program->count = 0;
    /* The @extern bindings: each owns its symbol/lib strings and a
     * lazily-built libffi cache (+ its dlopen handle). */
    for (size_t i = 0; i < program->nexterns; i++) {
        velo_lang_extern_desc_free(&program->externs[i]);
    }
    free(program->externs);
    program->externs = NULL;
    program->nexterns = 0;
    /* The coroutine @extern spawn bindings: each owns its module + task name.
     */
    for (size_t i = 0; i < program->ncoros; i++) {
        free(program->coros[i].module);
        free(program->coros[i].task);
    }
    free(program->coros);
    program->coros = NULL;
    program->ncoros = 0;
    /* The module's own info (present even when functions is NULL). */
    free(program->info_doc);
    free(program->info_io);
    free((void *)program->info_tags);
    free(program->info_deprecated);
    program->info_doc = NULL;
    program->info_io = NULL;
    program->info_tags = NULL;
    program->info_deprecated = NULL;
    /* The struct layouts, LAST: the chunks and extern descriptors above
     * borrowed them. */
    velo_lang_struct_layouts_free(&program->layouts);
}

void
velo_chunk_free(velo_chunk_t *chunk)
{
    if (chunk == NULL) {
        return;
    }
    free(chunk->code);
    /* Constants are scalars (int/float/bool/None) with no heap. String
     * literals are interned strings, owned here. */
    free(chunk->consts);
    for (size_t i = 0; i < chunk->nstr_lits; i++) {
        velo_lang_string_intern_free(chunk->str_lits[i]);
    }
    free((void *)chunk->str_lits);
    free(
        (void *)chunk->sdecls); /* borrowed pointers; only the array is owned */
    free((void *)chunk->slayouts); /* borrowed layouts; only the array owned */
    free(chunk->mcalls); /* borrowed name slices; only the array is owned */
    for (size_t i = 0; i < chunk->nfuse_recipes; i++) {
        free(chunk->fuse_recipes[i].steps); /* OWNED, unlike mcalls' rows */
    }
    free(chunk->fuse_recipes);
    free((void *)chunk->print_types); /* borrowed types; only the array owned */
    free(chunk->gen_trace_name);
    chunk->gen_trace_name = NULL;
    free((void *)chunk->print_descs); /* the array; the nodes are the arena's */
    free((void *)chunk->eq_descs);    /* the array; the nodes are the arena's */
    velo_arena_fini(&chunk->render_descs);
    free((void *)chunk->param_types); /* borrowed types; only the array owned */
    free(chunk->native_arg_kinds);    /* owned (copied kinds) */
    /* owned; the tuples MAKE_TUPLE built borrow it, and are gone by now */
    free(chunk->tuple_kinds);
    free(chunk->positions);    /* owned rows; each row's path is borrowed */
    free(chunk->spawn_sites);  /* owned rows; each row's task is borrowed */
    free(chunk->cancel_heads); /* owned rows */
    free(chunk->fault_heads);
    /* Owned rows; each row's NAME and TYPE are borrowed (the AST and the
     * checker's type arena), exactly as a position row's path is. */
    free(chunk->locals);
    free(chunk->bind_types);  /* owned rows; types borrowed */
    free(chunk->const_kinds); /* owned */
    free(chunk->rkinds);      /* owned rows */
    free(chunk->kind_map);    /* owned; Debug-only content */
    memset(chunk, 0, sizeof(*chunk));
}

size_t
velo_chunk_param_local(const velo_chunk_t *chunk, size_t i)
{
    size_t slot = 0;
    for (size_t p = 0; p < i; p++) {
        slot +=
            slot < chunk->nlocals &&
                    velo_lang_slot_is_cell(
                        (velo_lang_type_kind_t)chunk->locals[slot].slot_kind) &&
                    chunk->locals[slot].slot_kind < VELO_LT_KIND_COUNT
                ? 2
                : 1;
    }
    return slot;
}

const velo_rkind_entry_t *
velo_chunk_rkind_row(const velo_chunk_t *chunk, size_t at)
{
    if (chunk == NULL || chunk->nrkinds == 0 || at > UINT32_MAX) {
        return NULL;
    }
    size_t lo = 0;
    size_t hi = chunk->nrkinds;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if ((size_t)chunk->rkinds[mid].at < at) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < chunk->nrkinds && (size_t)chunk->rkinds[lo].at == at) {
        return &chunk->rkinds[lo];
    }
    return NULL;
}

bool
velo_chunk_rkind(const velo_chunk_t *chunk, size_t at, velo_vm_kind_t *out)
{
    const velo_rkind_entry_t *row = velo_chunk_rkind_row(chunk, at);
    if (row == NULL) {
        return false;
    }
    if (out != NULL) {
        *out = row->kind;
    }
    return true;
}

const velo_lang_spawn_site_t *
velo_chunk_spawn_site(const velo_chunk_t *chunk, size_t at)
{
    if (chunk == NULL || at > UINT32_MAX) {
        return NULL;
    }
    size_t lo = 0;
    size_t hi = chunk->nspawn_sites;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (chunk->spawn_sites[mid].at < (uint32_t)at) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < chunk->nspawn_sites && chunk->spawn_sites[lo].at == (uint32_t)at) {
        return &chunk->spawn_sites[lo];
    }
    return NULL;
}

bool
velo_chunk_position(const velo_chunk_t *chunk, size_t at, uint32_t *out_line,
                    uint32_t *out_col, const char **out_path)
{
    if (chunk == NULL || chunk->npositions == 0 || at > UINT32_MAX) {
        return false;
    }
    /* The last row whose `at` is <= the instruction's index. Rows ascend, so a
     * binary search finds it; the table is read only when a fault is already
     * being reported, so the cost is irrelevant either way. */
    size_t lo = 0;
    size_t hi = chunk->npositions;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (chunk->positions[mid].at <= (uint32_t)at) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return false; /* before the first row: no position, not a guessed one
                       */
    }
    const velo_pos_entry_t *e = &chunk->positions[lo - 1];
    *out_line = e->line;
    *out_col = e->col;
    *out_path = e->path;
    return true;
}
