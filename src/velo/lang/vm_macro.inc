/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_macro.inc -- the compile-time-function evaluator (macro runs).
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* ==========================================================================
 * Macro system S3 — the compile-time-function evaluator (docs/macros-
 * design.md DEC-MACRO-7/8): a synchronous, no-park, fuel-capped sub-VM over
 * an ALREADY-COMPILED program, with explicit argument binding and a compound
 * result the caller (typecheck.c, via astvalue.c's reify) reads before the
 * run's pools are freed. velo_lang_vm_exec (above) cannot serve this: it
 * takes no program table (a macro body may call helper tasks) and explicitly
 * REJECTS a compound top-level result (exactly what a macro returns). ======
 * ====================================================================== */
struct velo_lang_macro_run {
    vm_state_t vm;
};

/* Set once before any compile (main, a test's setUp); every run reads it. */
static _Atomic int64_t g_velo_macro_memory_limit =
    (int64_t)VELO_CONFIG_MACRO_MEMORY_MB << 20;

void
velo_lang_macro_set_memory_limit(int64_t bytes)
{
    atomic_store_explicit(&g_velo_macro_memory_limit, bytes < 0 ? 0 : bytes,
                          memory_order_relaxed);
}

int64_t
velo_lang_macro_memory_limit(void)
{
    return atomic_load_explicit(&g_velo_macro_memory_limit,
                                memory_order_relaxed);
}

/* A run's failure, renamed when its memory budget refused an allocation:
 * whatever the refused allocation became on the way out (an out-of-memory
 * fault, an error a native mapped it to), the budget is why. */
static void
macro_memory_diag(const velo_memory_budget_t *budget, int64_t limit,
                  velo_lang_eval_diag_t *diag)
{
    if (budget == NULL || diag == NULL ||
        !velo_memory_budget_was_refused(budget)) {
        return;
    }
    char size[32];
    velo_lang_size_text(limit, size, sizeof size);
    diag->error = VELO_ERROR_MEMORY_BUDGET;
    snprintf(diag->msg, sizeof(diag->msg),
             "compile-time evaluation exceeded its %s memory budget "
             "(--macro-memory-mb raises it)",
             size);
}

velo_error_code_t
velo_lang_macro_run(const velo_lang_program_t *program, const char *entry_name,
                    const velo_lang_cell_t *args, size_t nargs, int64_t fuel,
                    velo_lang_macro_run_t **out, velo_lang_eval_diag_t *diag)
{
    *out = NULL;
    if (program == NULL || entry_name == NULL || !program->compile_time) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    const velo_chunk_t *entry = NULL;
    size_t len = strlen(entry_name);
    /* Top-level tasks only (method_of == NULL) — a macro is never a struct
     * method (item macros, S4, are the `@derive` shape, not this). */
    for (size_t i = 0; i < program->count; i++) {
        if (program->functions[i].method_of == NULL &&
            program->functions[i].name_len == len &&
            memcmp(program->functions[i].name, entry_name, len) == 0) {
            entry = &program->functions[i].chunk;
            break;
        }
    }
    if (entry == NULL) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_LANG_NAME;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg),
                     "macro '%s' has no compiled entry (internal)", entry_name);
        }
        return VELO_ERROR_LANG_NAME;
    }
    /* This is a PUBLIC entry point (vm.h): a caller-supplied `nargs` past the
     * compiled entry's own local-slot count would write past `locals[]`
     * (frame_locals_alloc sizes it from `entry->nlocals`). The one current
     * caller (macro_expand_procedural, typecheck.c) already checked `nargs`
     * against the macro's declared parameter count, but that is this
     * function's PRECONDITION, not its enforcement — a future caller (or a
     * bug in the current one) must fail cleanly here, not corrupt the
     * frame. */
    if (nargs > entry->nlocals) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_INVALID_ARGUMENT;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg),
                     "macro '%s': %zu arguments given, but its compiled "
                     "entry has only %zu locals",
                     entry_name, nargs, entry->nlocals);
        }
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* Every argument binds a PARAMETER, stored by that parameter's static
     * kind: an argument past the parameter list has no kind to
     * be stored by, so it is refused here rather than guessed as a cell.
     * Defence only: both callers check arity upstream, so nothing reaches
     * (or pins) this arm today. */
    if (nargs > entry->nparam_types) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_INVALID_ARGUMENT;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg),
                     "macro '%s': %zu arguments given, but it declares "
                     "%zu parameters",
                     entry_name, nargs, entry->nparam_types);
        }
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_lang_macro_run_t *run =
        (velo_lang_macro_run_t *)calloc(1, sizeof(*run));
    if (run == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* THE MEMORY BUDGET: installed as this thread's budget from before the
     * run's first allocation until its last instruction (restored with the
     * fuel below), so every value, frame and sub-VM of the run is held
     * against it; a nested run installs its own and puts this one back. It
     * chains to the running task's budget, if any. The chunks charged to it
     * keep it alive until velo_lang_macro_run_free credits them. */
    int64_t mem_limit = velo_lang_macro_memory_limit();
    velo_memory_budget_t *budget = NULL;
    if (mem_limit > 0) {
        budget = velo_memory_budget_create(mem_limit,
                                           velo_task_memory_budget_running());
        if (budget == NULL) {
            free(run);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    velo_memory_budget_t *saved_budget = velo_memory_budget_thread_swap(budget);
    velo_error_code_t rc = vm_state_init(&run->vm, program, entry);
    if (rc != VELO_SUCCESS) {
        (void)velo_memory_budget_thread_swap(saved_budget);
        macro_memory_diag(budget, mem_limit, diag);
        velo_memory_budget_release(budget);
        free(run);
        return rc;
    }
    /* THE PURITY BOUNDARY'S RUNTIME BACKSTOP (DEC-MACRO-7 point 3): the
     * checker's static call-graph walk (macro_check_purity, typecheck.c)
     * refuses a macro that reaches an @extern/@native/park BY NAME before
     * this ever runs — these two flags are defense in depth for anything
     * that walk cannot see: an exotic park it does not enumerate
     * (no_park), or a call out of the program reached indirectly, through a
     * dunder an operator dispatches to (compile_time, which vm_state_init
     * already copied from the program, so every sub-VM carries it too).
     * Either turns into the same clean, named error this file already gives
     * __str__/dunder sub-VMs, never a hang or a freed-memory race. */
    run->vm.no_park = true;
    /* "Slot 0 is the first parameter" (velo_lang_vm_run's argument-line
     * comment) — a task's parameters are its leading locals in declaration
     * order, guaranteed by compile_one's local_define walk over
     * task_decl->items. */
    for (size_t i = 0; i < nargs; i++) {
        /* parameter i's row (a cell row is two slots), the
         * value stored by the parameter's kind (the codec's Debug check
         * admits it) -- the macro bridge's value view */
        size_t row = velo_chunk_param_local(entry, i);
        velo_lang_type_kind_t pk =
            velo_lang_slot_kind_of_type(entry->param_types[i]);
        velo_lang_cell_store_as(&run->vm.frames[0].locals[row], pk, args[i]);
        VM_STAMP_AT(frame_lstamps(entry, run->vm.frames[0].locals), row,
                    velo_lang_slot_is_cell(pk) ? VELO_VM_KIND_CELL : pk);
        if (velo_lang_slot_is_cell(pk)) {
            VM_STAMP_AT(frame_lstamps(entry, run->vm.frames[0].locals), row + 1,
                        VELO_VM_KIND_HI);
        }
        /* The arguments live in the caller's pools: bound as they are, a
         * mutation's copy-on-write inside a rewinding pass would copy one
         * into the pass's scratch under a binding that outlives the pass.
         * Copied here once, as a spawn's arguments are, nothing the run
         * holds is foreign. */
        if (!vm_cow_slot(&run->vm, &run->vm.frames[0].locals[row],
                         entry->param_types[i], NULL)) {
            (void)velo_memory_budget_thread_swap(saved_budget);
            vm_state_fini(&run->vm);
            if (diag != NULL) {
                diag->error = VELO_ERROR_OUT_OF_MEMORY;
                snprintf(diag->msg, sizeof(diag->msg),
                         "macro '%s': out of memory binding its arguments",
                         entry_name);
            }
            macro_memory_diag(budget, mem_limit, diag);
            velo_memory_budget_release(budget);
            free(run);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    /* DEC-MACRO-7 point 1, saved/restored (not just set) so a procedural
     * macro's own body invoking ANOTHER macro (a future, not-yet-shipped
     * composition) nests two independent per-invocation budgets rather than
     * one clobbering the other — see g_velo_macro_fuel's own doc comment for
     * why this is thread-local, not a field on `run->vm`. */
    int64_t saved_fuel = g_velo_macro_fuel;
    int64_t saved_fuel_initial = g_velo_macro_fuel_initial;
    g_velo_macro_fuel = fuel;
    g_velo_macro_fuel_initial = fuel;
    uint32_t sleep_ms = 0;
    vm_outcome_t oc;
    while ((oc = vm_run_until_suspend(&run->vm, &sleep_ms)) ==
           VM_OUTCOME_YIELD) {
        /* a coop loop inside the macro body resumes at its back-edge */
    }
    /* Restore BEFORE any error handling below: no further instruction of
     * THIS run dispatches past this point (reify/reflect never run VM
     * bytecode), so the invocation's fuel window is over here on every
     * path — success, a park, or a fault alike. */
    g_velo_macro_fuel = saved_fuel;
    g_velo_macro_fuel_initial = saved_fuel_initial;
    (void)velo_memory_budget_thread_swap(saved_budget);
    if (oc != VM_OUTCOME_DONE) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_LANG_UNSUPPORTED;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg),
                     "macro '%s' may not suspend (sleep/await/spawn)",
                     entry_name);
        }
        rc = VELO_ERROR_LANG_UNSUPPORTED;
        velo_memory_budget_release(budget);
        vm_state_fini(&run->vm);
        free(run);
        return rc;
    }
    if (run->vm.status != VELO_SUCCESS) {
        if (diag != NULL) {
            *diag = run->vm.diag;
        }
        rc = run->vm.status;
        macro_memory_diag(budget, mem_limit, diag);
        velo_memory_budget_release(budget);
        vm_state_fini(&run->vm);
        free(run);
        return rc;
    }
    velo_memory_budget_release(budget);
    *out = run;
    return VELO_SUCCESS;
}

velo_lang_cell_t
velo_lang_macro_run_result(const velo_lang_macro_run_t *run)
{
    return run->vm.result;
}

velo_lang_type_kind_t
velo_lang_macro_run_result_kind(const velo_lang_macro_run_t *run)
{
    return run->vm.entry_ret_kind;
}

void
velo_lang_macro_run_free(velo_lang_macro_run_t *run)
{
    if (run == NULL) {
        return;
    }
    vm_state_fini(&run->vm);
    free(run);
}
