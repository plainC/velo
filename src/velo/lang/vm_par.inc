/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_par.inc -- the VM's half of velo_par_fill (velo/lang/par_fill.h): a
 * par_fill CALL (VELO_INSTR_PAR_FILL) whose run may fan out runs each chunk of
 * its chunk task in a fresh sub-VM on whichever thread claimed it.
 *
 * A chunk's sub-VM starts from the call's argument slots, verbatim, with the
 * chunk's own `lo` and `hi` (parameters 1 and 2) written over them. The
 * arguments are the shared result (an Array, or a List its COW_LOCAL leaves
 * shared: vm_state_t.par_out), ints, floats and bools, and read-only rank-1
 * Arrays and Lists of scalars (typecheck_derive_par.c admits nothing else),
 * so a sub-VM on a helper thread reads nothing another thread writes, and
 * writes only its own chunk's slots of the result. Every allocation a chunk
 * makes lands in its own sub-VM's pools, freed when the chunk ends; the
 * element is a scalar, so nothing escapes.
 *
 * A one-TU fragment of vm.c, included once at file scope; it uses vm.c's
 * types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* One par_fill call's chunk runs: the env, and every worker (a chunk builds
 * its sub-VM itself, so a worker needs no state of its own). */
typedef struct {
    const velo_lang_program_t *program;
    const velo_lang_function_t *callee;
    const int64_t *args;   /* the call's parameter slots */
    const uint8_t *stamps; /* their kind stamps (Debug), or NULL */
    size_t depth;          /* the caller's call depth */
} vm_par_env_t;

static bool
vm_par_run(void *worker, int64_t lo, int64_t hi, velo_par_fault_t *fault)
{
    const vm_par_env_t *e = worker;
    const velo_chunk_t *ch = &e->callee->chunk;
    vm_state_t sub;
    memset(fault, 0, sizeof *fault);
    if (vm_state_init(&sub, e->program, ch) != VELO_SUCCESS) {
        fault->code = VELO_ERROR_OUT_OF_MEMORY;
        vm_fault_text(fault->msg, sizeof fault->msg, VELO_LANG_FAULT_OOM);
        return false;
    }
    sub.no_park = true; /* the element touches nothing, parks included */
    sub.depth_base = e->depth;
    int64_t *locals = sub.frames[0].locals;
    memcpy(locals, e->args, (size_t)ch->param_slots * sizeof(int64_t));
#ifndef NDEBUG
    if (e->stamps != NULL) {
        memcpy(frame_lstamps(ch, locals), e->stamps, (size_t)ch->param_slots);
    }
#endif
    /* The result: an Array is stored into in place; a List is foreign to
     * this sub-VM, and COW_LOCAL would privatise it (vm_state_t.par_out). */
    sub.par_out =
        VM_SLOT_PTR(const void, locals[velo_chunk_param_local(ch, 0)]);
    locals[velo_chunk_param_local(ch, 1)] = lo;
    locals[velo_chunk_param_local(ch, 2)] = hi;
    uint32_t sleep_ms = 0;
    vm_outcome_t oc;
    while ((oc = vm_run_until_suspend(&sub, &sleep_ms)) == VM_OUTCOME_YIELD) {
        /* a coop loop in the element resumes at its back-edge */
    }
    if (oc == VM_OUTCOME_DONE) {
        vm_nested_fault_chain(&sub, 0);
    }
    bool ok = true;
    if (oc != VM_OUTCOME_DONE) {
        fault->code = VELO_ERROR_LANG_UNSUPPORTED;
        (void)snprintf(fault->msg, sizeof fault->msg,
                       "a parallel comprehension's element may not suspend");
        ok = false;
    } else if (sub.status != VELO_SUCCESS) {
        fault->code = sub.status;
        fault->path = sub.diag.path;
        fault->line = sub.diag.line;
        fault->col = sub.diag.col;
        (void)snprintf(fault->msg, sizeof fault->msg, "%s", sub.diag.msg);
        ok = false;
    }
    vm_state_fini(&sub);
    return ok;
}

static void *
vm_par_open(void *env)
{
    return env;
}

static void
vm_par_close(void *worker)
{
    (void)worker;
}

static const velo_par_ops_t vm_par_ops = {vm_par_run, vm_par_open,
                                          vm_par_close};

static bool
vm_par_call(const velo_lang_program_t *program,
            const velo_lang_function_t *callee, const int64_t *args,
            const uint8_t *stamps, size_t depth, velo_lang_eval_diag_t *fault)
{
    vm_par_env_t env = {program, callee, args, stamps, depth};
    const velo_chunk_t *ch = &callee->chunk;
    int64_t lo = args[velo_chunk_param_local(ch, 1)];
    int64_t hi = args[velo_chunk_param_local(ch, 2)];
    velo_par_fault_t f;
    /* The range is the call's own [lo, hi): the rewrite passes 0 and the
     * count, so the runtime's indices are the element indices. */
    assert(lo == 0);
    (void)lo;
    /* At compile time every chunk runs here, on the macro's own thread: its
     * fuel and memory budget are this thread's (vm_scope.inc's
     * g_velo_macro_fuel, velo_memory_budget_thread_swap), which a helper
     * thread would not carry. */
    bool ok = program->compile_time
                  ? hi <= 0 || vm_par_run(&env, 0, hi, &f)
                  : velo_par_fill(hi, &vm_par_ops, &env, &env, &f);
    if (ok) {
        return true;
    }
    fault->error = (velo_error_code_t)f.code;
    fault->path = f.path;
    fault->line = f.line;
    fault->col = f.col;
    (void)snprintf(fault->msg, sizeof fault->msg, "%s",
                   f.lit != NULL ? f.lit : f.msg);
    return false;
}
