/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_gen.inc -- generator instances (the lazy pull): records, pools,
 * spill, run, close and collect.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* ================== Generator instances (the lazy pull) ==================
 *
 * A generator instance is a RECORD (velo_lang_gen_t) whose
 * frame the CONSUMER pushes onto its own vm_state for each pull (gen_run),
 * suspending at each VELO_OP_GEN_YIELD. Only gen_run (GEN_NEXT, GEN_FREE's
 * close, GEN_COLLECT, CALL_METHOD's runtime collect) and a spawned
 * generator's harness run a generator chunk, so no run_fn can meet
 * VM_OUTCOME_GEN_YIELD. */

static vm_outcome_t vm_run_until_suspend(vm_state_t *vm,
                                         uint32_t *out_sleep_ms);

/* the most instances any one vm_state's gens pool has linked at
 * once, process-wide — a test instrument: an exit edge that leaves an
 * instance linked (the `!` that emitted no GEN_FREE) makes it grow with the
 * iteration count instead of the loop nesting. Relaxed: a high-water mark
 * read after a run. */
static _Atomic uint32_t g_gen_pool_peak;

static void
gen_pool_note(uint32_t live)
{
    uint32_t seen =
        atomic_load_explicit(&g_gen_pool_peak, memory_order_relaxed);
    while (live > seen && !atomic_compare_exchange_weak_explicit(
                              &g_gen_pool_peak, &seen, live,
                              memory_order_relaxed, memory_order_relaxed)) {
    }
}

uint32_t
velo_lang_vm_gen_pool_peak(void)
{
    return atomic_load_explicit(&g_gen_pool_peak, memory_order_relaxed);
}

void
velo_lang_vm_gen_pool_peak_reset(void)
{
    atomic_store_explicit(&g_gen_pool_peak, 0, memory_order_relaxed);
}

/* generator records calloc'd rather than re-minted off a
 * free list, process-wide -- a test instrument (a release that forgot the
 * free list makes it grow with the instance count). Relaxed. */
static _Atomic uint32_t g_gen_record_allocs;

uint32_t
velo_lang_vm_gen_record_allocs(void)
{
    return atomic_load_explicit(&g_gen_record_allocs, memory_order_relaxed);
}

void
velo_lang_vm_gen_record_allocs_reset(void)
{
    atomic_store_explicit(&g_gen_record_allocs, 0, memory_order_relaxed);
}

/* The most released records one vm_state keeps per generator chunk:
 * a mint after a release reuses one in O(1) with no allocation
 * (p21's 200k sequential instances run on ONE record), and a burst of held
 * instances (p20's 190) gives back all but this many at its end. */
#define VELO_GEN_FREE_MAX 8

/* The chunk generator record @p g runs (its function-table entry). */
static const velo_chunk_t *
gen_chunk(const velo_lang_gen_t *g)
{
    return &g->owner->program->functions[g->fn.index].chunk;
}

/* Free @p g's storage outright (its spill and the record). Its @c kids must
 * already be gone. */
static void
gen_record_free(velo_lang_gen_t *g)
{
    velo_memory_budget_free(g->spill);
    velo_memory_budget_free(g->spill_stamps);
    velo_memory_budget_free(g);
}

/* Return @p g -- unlinked, its children gone -- to its owner's free list for
 * its chunk, or free it when the list is full (or its table cannot be
 * allocated). Under ASan the frame block is POISONED while listed, so a
 * stale handle's next run reads poison, a report rather than a silent reuse
 * (the header stays readable: the list link and @c free_listed). */
static void
gen_record_put(velo_lang_gen_t *g)
{
    vm_state_t *vm = g->owner;
    assert(!g->free_listed && "a generator record released twice");
    assert(g->kids == NULL && "a generator record released with children");
    size_t fi = (size_t)g->fn.index;
    if (vm->gen_free == NULL) {
        vm->gen_free = (struct velo_lang_gen **)calloc(vm->program->count,
                                                       sizeof(*vm->gen_free));
        vm->gen_nfree = calloc(vm->program->count, sizeof(*vm->gen_nfree));
        if (vm->gen_free == NULL || vm->gen_nfree == NULL) {
            free((void *)vm->gen_free);
            free(vm->gen_nfree);
            vm->gen_free = NULL;
            vm->gen_nfree = NULL;
        }
    }
    if (vm->gen_free == NULL || vm->gen_nfree[fi] >= VELO_GEN_FREE_MAX) {
        gen_record_free(g);
        return;
    }
    g->free_listed = true;
    g->next = vm->gen_free[fi];
    vm->gen_free[fi] = g;
    vm->gen_nfree[fi]++;
    VELO_ARENA_POISON(g->block, frame_block_size(gen_chunk(g)));
}

/* Free every record on @p vm's free lists, and the lists (the fini). */
static void
gen_free_lists_fini(vm_state_t *vm)
{
    if (vm->gen_free == NULL) {
        return;
    }
    for (size_t fi = 0; fi < vm->program->count; fi++) {
        while (vm->gen_free[fi] != NULL) {
            velo_lang_gen_t *g = vm->gen_free[fi];
            vm->gen_free[fi] = g->next;
            VELO_ARENA_UNPOISON(g->block, frame_block_size(gen_chunk(g)));
            gen_record_free(g);
        }
    }
    free((void *)vm->gen_free);
    free(vm->gen_nfree);
    vm->gen_free = NULL;
    vm->gen_nfree = NULL;
}

/* Release @p g and its whole child subtree (each already unlinked from any
 * pool but its parent's) to the free list: the release of an instance ends
 * every delegation level it still holds. */
static void
gen_record_drop(velo_lang_gen_t *g)
{
    while (g->kids != NULL) {
        velo_lang_gen_t *c = g->kids;
        g->kids = c->next;
        g->nkids--;
        gen_record_drop(c);
    }
    gen_record_put(g);
}

/* An instance that COMPLETED (exhausted / failed) still holding children
 * (none today: every exit edge out of a delegation loop frees its instance)
 * ends them as a task end would, as the sub-VM's completion fini did. */
static void
gen_reap_kids(velo_lang_gen_t *g)
{
    while (g->kids != NULL) {
        velo_lang_gen_t *c = g->kids;
        g->kids = c->next;
        g->nkids--;
        gen_trace_close(c, VELO_GEN_TRACE_WHY_TASK_END);
        gen_record_drop(c);
    }
}

/* Mint an instance of generator functions[fn_idx]: pop its argc arguments
 * (pushed left to right) off @p stack / @p sp into its frame's first locals,
 * and link the instance into @p vm's current gens pool (the fini reaper's
 * ownership; a running generator body's pool is its instance's @c kids).
 * The record comes off @p vm's free list for the chunk when one is there.
 * Argument values are SHARED, not copied -- the instance runs on the
 * consumer's own vm_state and so mints into the consumer's pools: a
 * mutation through an argument applies to the caller's value on both
 * backends identically (native shares its arena the same way), a yielded
 * value needs no boundary copy, and the COW machinery never fires between
 * instance and consumer. RETENTION consequence: an instance's UNYIELDED
 * garbage (values it mints and drops) accumulates in the task's pools until
 * task end instead of dying at exhaustion -- measured 137 MB over 200k
 * short-lived string-minting instances vs 30 MB with per-instance pools
 * (native is 58 MB for the same program: retention-to-task-end is the shared
 * model; per-instance reclaim would need scoped pools). NULL on OOM (the
 * args are left popped; the caller faults the whole run, so the stack state
 * is irrelevant). */
static velo_lang_gen_t *
gen_mint(vm_state_t *vm, int32_t fn_idx, int64_t *stack, int *sp,
         velo_gen_trace_mode_t mode)
{
    const velo_lang_function_t *gfn = &vm->program->functions[fn_idx];
    const velo_chunk_t *ch = &gfn->chunk;
    size_t nslots = ch->param_slots;
    size_t block = frame_block_size(ch);
    velo_lang_gen_t *g = NULL;
    if (vm->gen_nfree != NULL && vm->gen_nfree[fn_idx] > 0) {
        g = vm->gen_free[fn_idx];
        vm->gen_free[fn_idx] = g->next;
        vm->gen_nfree[fn_idx]--;
        VELO_ARENA_UNPOISON(g->block, block);
        assert(g->free_listed && g->owner == vm);
    } else {
        g = velo_memory_budget_calloc(1,
                                      offsetof(velo_lang_gen_t, block) + block);
        if (g == NULL) {
            return NULL;
        }
        atomic_fetch_add_explicit(&g_gen_record_allocs, 1,
                                  memory_order_relaxed);
    }
    /* The record's FRAME LAYOUT is the chunk's local rows:
     * the block's locals are exactly its `size` bytes. */
    assert(ch->gen_frame_layout != NULL &&
           ch->gen_frame_layout->size == ch->nlocals * sizeof(int64_t) &&
           "a generator record minted without its frame's layout");
    g->owner = vm;
    g->layout = ch->gen_frame_layout;
    g->fn.index = fn_idx;
    g->kids = NULL;
    g->nkids = 0;
    g->nstack = 0; /* the spill buffer itself is kept across reuse */
    g->done = false;
    g->free_listed = false;
    g->pc = 0;
    g->tr = (velo_gen_trace_t){0};
    g->locals = frame_block_init(ch, (unsigned char *)g->block);
    /* The arguments: the parameters' slots, verbatim (the rows are laid out
     * in parameter order at their widths), and their stamps. */
    *sp -= (int)nslots;
    memcpy(g->locals, &stack[*sp], nslots * sizeof(int64_t));
    if (vm->stamps != NULL) {
        memcpy(frame_lstamps(ch, g->locals), &vm->stamps[*sp], nslots);
    }
    g->next = vm->gens;
    vm->gens = g;
    gen_pool_note(++vm->n_gens);
    if (velo_gen_trace_enabled()) {
        /* AFTER the arguments are bound: an eager collect
         * evaluated as an argument has minted -- and ended -- first. The
         * parent is the instance whose body this is; an eager drive names
         * none (the native collect function cannot know its caller). */
        velo_gen_trace_mint(&g->tr, ch->gen_trace_name, (int)mode,
                            mode == VELO_GEN_TRACE_LAZY ? vm->gen_trace_inst
                                                        : 0);
    }
    return g;
}

/* Unlink @p g from @p vm's current gens pool and release it (and any
 * children it still holds) to the free list -- every exit edge does, so a
 * record never lives to task teardown. O(live instances), which is the
 * nesting depth in practice. */
static void
gen_release(vm_state_t *vm, velo_lang_gen_t *g, velo_gen_trace_why_t why)
{
    assert(!g->free_listed && "a released generator instance used again");
    gen_trace_close(g, (int)why); /* --trace-gen: before the record goes */
    for (struct velo_lang_gen **pp = &vm->gens; *pp != NULL;
         pp = &(*pp)->next) {
        if (*pp == g) {
            *pp = g->next;
            vm->n_gens--;
            gen_record_drop(g);
            return;
        }
    }
    /* Not in this vm's current pool (impossible today -- every driver's
     * pool is the minting one); leave it to that pool's reaper rather than
     * release a record some other list still links. */
}

/* Ensure @p vm's operand stack (and, in a Debug build, its stamp lane) holds
 * at least @p need slots. False on OOM, the buffers unchanged. */
static bool
vm_stack_reserve(vm_state_t *vm, int need)
{
    if (need <= vm->stack_cap) {
        return true;
    }
    int old_cap = vm->stack_cap;
    void *g = vm_grow(vm->stack, &vm->stack_cap, need, sizeof(*vm->stack));
    if (g == NULL) {
        return false;
    }
    vm->stack = g;
#ifndef NDEBUG
    /* The lane grows with the stack (fresh bytes unset = ANY). */
    uint8_t *gs = velo_memory_budget_realloc(vm->stamps, (size_t)vm->stack_cap);
    if (gs == NULL) {
        return false;
    }
    memset(gs + old_cap, 0, (size_t)(vm->stack_cap - old_cap));
    vm->stamps = gs;
#else
    (void)old_cap;
#endif
    return true;
}

/* GEN_YIELD's spill: copy the generator frame's operand span
 * -- @p n slots at @p src, and their lane stamps at @p src_stamps when the
 * lane exists -- into @p g, growing its spill buffer. False on OOM. */
static bool
gen_spill(velo_lang_gen_t *g, const int64_t *src, const uint8_t *src_stamps,
          int n)
{
    if ((uint32_t)n > g->spill_cap) {
        uint32_t cap = g->spill_cap < 4 ? 4 : g->spill_cap;
        while (cap < (uint32_t)n) {
            cap *= 2;
        }
        int64_t *s = velo_memory_budget_realloc(g->spill, cap * sizeof(*s));
        if (s == NULL) {
            return false;
        }
        g->spill = s;
        if (src_stamps != NULL) {
            uint8_t *st = velo_memory_budget_realloc(g->spill_stamps, cap);
            if (st == NULL) {
                return false;
            }
            g->spill_stamps = st;
        }
        g->spill_cap = cap;
    }
    if (n > 0) {
        memcpy(g->spill, src, (size_t)n * sizeof(*src));
        if (src_stamps != NULL) {
            memcpy(g->spill_stamps, src_stamps, (size_t)n);
        }
    }
    g->nstack = (uint32_t)n;
    return true;
}

/* The pool and trace context a generator body runs in (gen_pool_enter). */
typedef struct {
    struct velo_lang_gen *gens;
    uint32_t n_gens;
    uint64_t trace_inst;
} gen_pool_saved_t;

/* Make @p g's children @p vm's current gens pool (what a mint in its body
 * links into and an exit edge in its body unlinks from) and its trace
 * ordinal the parent of what its body mints lazily; returns what to restore
 * (gen_pool_leave). */
static gen_pool_saved_t
gen_pool_enter(vm_state_t *vm, velo_lang_gen_t *g)
{
    gen_pool_saved_t s = {vm->gens, vm->n_gens, vm->gen_trace_inst};
    vm->gens = g->kids;
    vm->n_gens = g->nkids;
    vm->gen_trace_inst = g->tr.inst;
    return s;
}

static void
gen_pool_leave(vm_state_t *vm, velo_lang_gen_t *g, gen_pool_saved_t s)
{
    g->kids = vm->gens;
    g->nkids = vm->n_gens;
    vm->gens = s.gens;
    vm->n_gens = s.n_gens;
    vm->gen_trace_inst = s.trace_inst;
}

static void vm_nested_fault_chain(vm_state_t *vm, int floor);

/**
 * RUN generator @p g's frame on @p vm -- its CONSUMER's vm_state -- from
 * @p start_pc until it yields, completes, faults or (close mode) reaches its
 * close landing's CANCEL_END (docs/generators-design.md
 * §4.2). The caller has synced @p vm's sp / nframes and re-reads its cached
 * stack and frame pointers afterwards (the run may grow them).
 *
 * Pushes the frame (the record's chunk, @p start_pc, locals = the record's
 * block, stack_base = the consumer's sp) and restores the spilled span above
 * it, then re-enters the dispatch loop on the SAME vm_state with the frame
 * floor raised to the consumer's depth (vm_state_t::gen_floor): a return to
 * it is completion (frame_return), the GEN_YIELD spills into @p g and pops
 * the frame. Every live delegation level is therefore one nested dispatch
 * per pull, as it was with a sub-VM per instance -- the shared depth cap
 * (gen_pull) is unchanged. For the run: `no_park` is set (the frame owes no
 * park; the checker guarantees it -- this is the fence that refuses a
 * runtime="complex" dispatch and keeps the debugger from stopping inside a
 * pull), the record's children are the current gens pool, and the
 * consumer's status / result are saved around the run's own `done:`.
 *
 * Returns the run's outcome; @p *st and @p *res are its status and result
 * (the completion value: None, or the error struct of a `fail`); on a fault
 * @p vm's diag holds the fault, positioned at the generator's own statement.
 * The frame is always off @p vm's stack on return.
 */
static vm_outcome_t
gen_run(vm_state_t *vm, velo_lang_gen_t *g, size_t start_pc,
        velo_error_code_t *st, velo_lang_cell_t *res)
{
    assert(!g->free_listed && "a released generator instance resumed");
    const velo_chunk_t *ch = gen_chunk(g);
    int floor = vm->nframes;
    int base = vm->sp;
    *res = velo_lang_cell_none();
    if (g->free_listed) {
        /* Release-safe twin of the assert: a stale handle faults rather
         * than running a re-minted record. */
        *st = VELO_ERROR_LANG_RUNTIME;
        snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                 "internal: a released generator instance resumed");
        vm->diag.line = 0;
        vm->diag.col = 0;
        vm->diag.path = NULL;
        return VM_OUTCOME_DONE;
    }
    if (floor >= VELO_VM_MAX_FRAMES_HARD) {
        *st = VELO_ERROR_LANG_RUNTIME;
        vm_fault_text(vm->diag.msg, sizeof(vm->diag.msg),
                      VELO_LANG_FAULT_CALL_DEPTH);
        vm->diag.line = 0;
        vm->diag.col = 0;
        vm->diag.path = NULL;
        return VM_OUTCOME_DONE;
    }
    if (floor >= vm->frames_cap) {
        void *gf = vm_grow(vm->frames, &vm->frames_cap, floor + 1,
                           sizeof(*vm->frames));
        if (gf != NULL) {
            vm->frames = gf;
        }
    }
    int need = vm_frame_need(ch);
    if (need < (int)g->nstack) {
        need = (int)g->nstack;
    }
    if (floor >= vm->frames_cap || !vm_stack_reserve(vm, base + need)) {
        *st = VELO_ERROR_OUT_OF_MEMORY;
        snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                 "out of memory resuming a generator");
        vm->diag.line = 0;
        vm->diag.col = 0;
        vm->diag.path = NULL;
        return VM_OUTCOME_DONE;
    }
    /* THE FRAME PUSH: the spilled span above the consumer's operands, at
     * its widths and with its stamps (a cell is its two slots, CELL + HI). */
    if (g->nstack > 0) {
        memcpy(&vm->stack[base], g->spill, g->nstack * sizeof(int64_t));
        if (vm->stamps != NULL) {
            memcpy(&vm->stamps[base], g->spill_stamps, g->nstack);
        }
    }
    vm->frames[floor] =
        (vm_frame_t){.chunk = ch,
                     .pc = start_pc,
                     .locals = g->locals,
                     .locals_mark = velo_arena_mark(&vm->locals_arena),
                     .stack_base = base};
    vm->nframes = floor + 1;
    vm_frame_ll_entered(vm, floor + 1, ch, false);
    vm->sp = base + (int)g->nstack;
    int saved_floor = vm->gen_floor;
    velo_lang_gen_t *saved_running = vm->gen_running;
    bool saved_no_park = vm->no_park;
    velo_error_code_t saved_status = vm->status;
    velo_lang_cell_t saved_result = vm->result;
    gen_pool_saved_t saved_pool = gen_pool_enter(vm, g);
    vm->gen_floor = floor;
    vm->gen_running = g;
    vm->no_park = true;
    vm->status = VELO_SUCCESS;
    uint32_t sleep_ms = 0;
    vm_outcome_t oc;
    /* VM_OUTCOME_YIELD is looped over as the dunder sub-VMs do -- defense in
     * depth, the checker rejects coop loops in generator bodies. */
    while ((oc = vm_run_until_suspend(vm, &sleep_ms)) == VM_OUTCOME_YIELD) {
    }
    if (oc == VM_OUTCOME_DONE) {
        /* A fault: the frames above the floor run their own chains first
         * (a fault inside a close landing owes none). */
        vm_nested_fault_chain(vm, floor);
    }
    *st = vm->status;
    *res = vm->result;
    gen_pool_leave(vm, g, saved_pool);
    vm->gen_floor = saved_floor;
    vm->gen_running = saved_running;
    vm->no_park = saved_no_park;
    vm->status = saved_status;
    vm->result = saved_result;
    if (vm->nframes > floor) {
        /* A fault, a refused park or a close's CANCEL_END left the frame
         * (and, but for the last, any callee frames) on the stack: drop
         * them -- a fault does not unwind, and the consumer is about to
         * fault or move on. Their arena locals go back with the frame's
         * mark. */
        velo_arena_rewind(&vm->locals_arena, vm->frames[floor].locals_mark);
        vm->nframes = floor;
    }
    vm->sp = base;
    return oc;
}

static uint32_t vm_cchain_head_of(const vm_frame_t *f, bool strict);
static velo_error_code_t gen_abandon(vm_state_t *vm, velo_lang_gen_t *g,
                                     velo_gen_trace_why_t why, bool close,
                                     velo_lang_eval_diag_t *fault);

/**
 * THE CLOSE (DEC-568-1 (b); over the record since S6): run
 * what abandoning @p g -- a live instance suspended at a yield (or never
 * pulled) -- owes, its gen plan's CLOSE row at that point: first its own
 * live delegation instances, innermost (the newest in its @c kids) first,
 * each closed when its chunk owes one (gen_owes_close) and freed with the
 * same @p why; then the defers and errdefers armed at its resume point,
 * LIFO -- the chunk's close landing keyed on the record's resume pc
 * (compile_gen_close_landings), run in the instance's own frame (gen_run
 * from the landing's head to its CANCEL_END) and so reading the locals of
 * the iteration they were armed in. One frame, no Domain scope (a generator
 * opens none), so the multi-frame cursor has nothing to walk: the
 * landing is the whole chain. `no_park` holds for the run: a landing cannot
 * suspend.
 *
 * Only from an exit edge's GEN_FREE (the plan's GEN_CLOSE): never at
 * exhaustion / a failure (the instance already completed, its defers ran),
 * a fault, a TERMINATE or the fini reaper (DEC-568-1 (iii)). A fault in a
 * close-time defer wins (DEC-DC-4's analogue): the remaining row is
 * skipped -- the instances not yet closed are freed without running -- and
 * the fault, copied into @p fault, is returned for the consumer to raise.
 *
 * THE INVARIANT the children walk relies on: at a suspension point an
 * instance's @c kids hold exactly its LIVE delegation instances -- an
 * exhausted, failed or broken-out one was released (unlinked) at its own
 * edge, and a faulted one ended the outer's pull too -- so every child here
 * is one the close row's INNER entries name, and none is released twice.
 */
static velo_error_code_t
gen_close(vm_state_t *vm, velo_lang_gen_t *g, velo_gen_trace_why_t why,
          velo_lang_eval_diag_t *fault)
{
    velo_error_code_t rc = VELO_SUCCESS;
    gen_pool_saved_t saved = gen_pool_enter(vm, g);
    while (vm->gens != NULL) {
        velo_lang_gen_t *c = vm->gens;
        bool owes =
            rc == VELO_SUCCESS && !c->done && gen_chunk(c)->gen_owes_close;
        velo_error_code_t crc = gen_abandon(vm, c, why, owes, fault);
        if (rc == VELO_SUCCESS) {
            rc = crc;
        }
    }
    gen_pool_leave(vm, g, saved);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    const vm_frame_t at = {.chunk = gen_chunk(g), .pc = g->pc};
    uint32_t head = vm_cchain_head_of(&at, true);
    if (head == VELO_CANCEL_HEAD_END) {
        return VELO_SUCCESS;
    }
    velo_error_code_t st = VELO_SUCCESS;
    velo_lang_cell_t res;
    vm_outcome_t oc = gen_run(vm, g, head, &st, &res);
    if (oc == VM_OUTCOME_CANCEL_END && st == VELO_SUCCESS) {
        return VELO_SUCCESS;
    }
    /* A close landing that faulted runs no chain (its fault wins): a block it
     * opened is aborted here, its only abort. */
    velo_lang_shared_txn_abort();
    if (st == VELO_SUCCESS) {
        /* A landing cannot suspend (no_park; S8 makes a yield in a defer
         * body a parse error) -- defense in depth, never a value. */
        st = VELO_ERROR_LANG_RUNTIME;
        snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                 "internal: a generator's close-time defer suspended");
        vm->diag.line = 0;
        vm->diag.col = 0;
        vm->diag.path = NULL;
    }
    *fault = vm->diag;
    return st;
}

/* An exit edge's end of instance @p g (GEN_FREE): close it first when
 * @p close (gen_close), then release it -- its `free why=` written after the
 * defers its close ran. Returns the close's fault, @p fault filled. */
static velo_error_code_t
gen_abandon(vm_state_t *vm, velo_lang_gen_t *g, velo_gen_trace_why_t why,
            bool close, velo_lang_eval_diag_t *fault)
{
    velo_error_code_t rc = VELO_SUCCESS;
    if (close && !g->done) {
        rc = gen_close(vm, g, why, fault);
    }
    gen_release(vm, g, why);
    return rc;
}

typedef enum {
    GEN_PULL_VALUE,  /* a yield: *out holds the consumer-owned value */
    GEN_PULL_DONE,   /* exhausted: the record is done (released by the
                        caller) */
    GEN_PULL_FAULT,  /* the body faulted (the status returned, the vm's diag
                        carrying the fault) */
    GEN_PULL_FAILED, /* the body ran `fail E`: *out holds the ERROR VALUE.
                        DISTINCT from FAULT, which is a runtime bug in the
                        body; this is a declared, typed failure of the
                        ITERATION (DEC-FALLIBLE-GEN A1) and is the generator's
                        result rather than an element. */
    GEN_PULL_PARK    /* the body suspended — checker-rejected, so this is the
                        defense-in-depth arm (fault it at the call site) */
} gen_pull_t;

/* A bounded block's deadline, applied to a park that waits on a CHANNEL.
 *
 * Returns true when the block's deadline has already expired, having cancelled
 * the outstanding children and cleared it. The caller must then FAIL the wait:
 * unlike an `await` — where cancelling breaks the child's future and the retry
 * raises by itself — cancelling does not make a channel produce a value, so a
 * recv whose sender is gone would simply park again and the bounded block would
 * hang anyway (measured: 5.00s against a 50ms bound). The deadline expiring is
 * therefore the answer, not a step towards one.
 *
 * Returns false when there is no deadline or budget remains; *out_ms then holds
 * the remaining budget for a bounded park, or 0 for an unbounded one. */
static bool
vm_domain_deadline_expired(vm_state_t *vm, int nframes, uint32_t *out_ms)
{
    *out_ms = 0;
    if (vm_scope_deadline(vm) == 0) {
        return false;
    }
    uint64_t now = velo_clock_now_ns();
    if (now >= vm_scope_deadline(vm)) {
        vm_scope_deadline_expire(vm, nframes);
        return true;
    }
    uint64_t rem = vm_scope_deadline(vm) - now;
    uint32_t rem_ms = (uint32_t)((rem + 999999ULL) / 1000000ULL);
    *out_ms = rem_ms > 0 ? rem_ms : 1;
    return false;
}

/* Drive @p g to its next yield: run its frame on @p vm (gen_run) from its
 * resume point. The frame mints into the consumer's own pools, so a yielded
 * value is consumer-owned from the start -- the latch needs no boundary
 * copy and survives the instance's exhaustion by construction. On
 * GEN_PULL_VALUE the caller reads the element straight out of
 * vm->gen_yield (its slot(s) at the yield kind); @p *out is written only on
 * GEN_PULL_FAILED (the error cell). @p *st is the status of a
 * FAULT (the fault itself in @p vm's diag).
 *
 * Each LIVE delegation level costs one C frame per pull (gen_pull ->
 * gen_run -> vm_run_until_suspend -> the inner GEN_NEXT -> gen_pull ...),
 * and vm_run_until_suspend's frame is large — unbounded recursion segfaults
 * around a thousand levels. Cap it well below that; recursion past the cap
 * is a clean runtime fault. Thread-local: one engine thread runs one task's
 * pulls at a time.
 *
 * Per-backend depth limits differ by construction (native's step frames are
 * small C frames and go orders of magnitude deeper; plain recursion already
 * differs the other way, VM heap frames vs the C stack) — this cap is a VM
 * implementation limit, VELO_VM_MAX_FRAMES' class but FAR tighter, because
 * each delegation level costs a real (and large) C frame per pull, not a
 * heap frame. VELO_GEN_MAX_PULL_DEPTH and the depth counter itself are
 * SHARED with the C backend (velo/lang/gen_depth.h) — its
 * delegation-site emitter recurses the same way, one real C frame per
 * level, and refuses at the identical depth rather than spelling a second
 * literal. */
static gen_pull_t
gen_pull(vm_state_t *vm, velo_lang_gen_t *g, velo_lang_cell_t *out,
         velo_error_code_t *st)
{
    if (!velo_gen_depth_enter()) {
        /* Refused for the INNER instance before it runs: a position-less
         * fault, so the pull site is blamed (vm_sub_fault_propagate). */
        *st = VELO_ERROR_LANG_RUNTIME;
        vm_fault_text(vm->diag.msg, sizeof(vm->diag.msg),
                      VELO_LANG_FAULT_GEN_DEPTH);
        vm->diag.line = 0;
        vm->diag.col = 0;
        vm->diag.path = NULL;
        velo_gen_trace_outcome(&g->tr, VELO_GEN_TRACE_FAULT);
        return GEN_PULL_FAULT;
    }
    velo_lang_cell_t result;
    vm_outcome_t oc = gen_run(vm, g, g->pc, st, &result);
    velo_gen_depth_leave();
    if (oc == VM_OUTCOME_GEN_YIELD) {
        /* The frame minted into the consumer's pools, so the latched value
         * is already consumer-owned — the caller reads it straight out of
         * vm->gen_yield (the slot(s) of the yield kind): no boundary copy,
         * no lifetime cliff at exhaustion, and a shared argument mutates in
         * place exactly as native's shared arena does. */
        velo_gen_trace_yield(&g->tr);
        return GEN_PULL_VALUE;
    }
    if (oc == VM_OUTCOME_DONE) {
        if (*st != VELO_SUCCESS) {
            velo_gen_trace_outcome(&g->tr, VELO_GEN_TRACE_FAULT);
            return GEN_PULL_FAULT;
        }
        g->done = true;
        gen_reap_kids(g);
        /* A `fail E` inside the body is an ORDINARY RETURN of the error value
         * (compiler.c's VELO_AST_FAIL: compile e, run error-exit defers,
         * RETURN) -- so without this arm the frame completes "successfully"
         * and the consumer sees a clean end-of-stream. MEASURED with the
         * parser fence down: THE YIELDS SO FAR WERE HANDED OVER AS A
         * SUCCESSFUL RESULT -- an immediate failure read as an empty
         * successful stream, a mid-stream one as a TRUNCATED successful list.
         * Stating the class rather than the first case, because the truncated
         * form is the one that would survive a casual test.
         *
         * Telling the two apart needs no flag and no heuristic: a generator
         * CANNOT return a value (a valued return is a parse error -- its value
         * IS its yields), so a non-None result at completion can only have
         * come from `fail` -- or from a `!` that PROPAGATED one, which lowers
         * to a conditional RETURN of the same error value (`yield from
         * inner(...)!` inside a fallible generator takes that path). Both are
         * the declared failure of this iteration, which is why one test covers
         * them. Verified against bare `return` (CONST none), fall-off-end
         * (HALT -> none), `yield from` (a parse-time for-loop, no return), a
         * valued return and a return inside `defer` (both parse errors), a
         * generator METHOD, and a generic clone.
         *
         * lang_eu_classify's explicit is_err is equivalent to
         * the older bare non-None test by the same invariant — a fallible
         * generator's completion value is EITHER None (ok) or the error
         * struct (fail), never any other tag — and it says so: this is the
         * error-union discriminant, not an incidental None comparison. The
         * error struct lives in the consumer's pools (the frame minted it
         * there), so it outlives the record. */
        if (lang_eu_classify(result).is_err) {
            *out = result;
            velo_gen_trace_outcome(&g->tr, VELO_GEN_TRACE_FAIL);
            return GEN_PULL_FAILED;
        }
        velo_gen_trace_outcome(&g->tr, VELO_GEN_TRACE_DONE);
        return GEN_PULL_DONE;
    }
    return GEN_PULL_PARK;
}

/* The EAGER driver both non-for-in call shapes share: mint an instance of
 * functions[@p fn_idx] (its argc args, self included for a method, are on
 * top of @p vm's operand stack at vm->sp — popped by gen_mint), drive it to
 * exhaustion appending each element into a fresh list in @p pool, release
 * the instance, and push the list at vm->sp. The caller has synced vm->sp /
 * nframes and re-reads sp and its cached stack / frame pointers afterwards
 * (each pull may grow them). Used by the GEN_COLLECT opcode
 * (compile-time-resolved flat/module calls) and by OP_CALL_METHOD's runtime
 * branch (a dynamically-dispatched generator METHOD — the resolved callee
 * is only known at run time, so the collect decision is made there).
 *
 * VELO_SUCCESS or a fault, with @p out_diag filled on a fault: @c msg always
 * (every arm below), and @c line/col/path too on the GEN_PULL_FAULT arm,
 * where the position came from the generator's OWN frame (see
 * @ref vm_sub_fault_propagate — the caller is expected to feed @p out_diag
 * through it). The other fault arms (OOM) leave @p out_diag's position at
 * its caller-supplied zero: an allocation failure has no source statement to
 * name, and that was never tracked before this slice either. */
static velo_error_code_t
gen_collect_into(vm_state_t *vm, int fn_idx, velo_lang_list_pool_t *pool,
                 velo_lang_eval_diag_t *out_diag)
{
    /* What the collect PUSHES: the list -- or, for a
     * FALLIBLE generator, its `List[T] ! E` cell, holding the list or the
     * error struct (the walker's rule, fn_ret_kind). */
    velo_lang_type_kind_t push_kind = velo_lang_slot_kind_of_type(
        vm->program->functions[fn_idx].chunk.ret_type);
    if (!velo_lang_slot_is_cell(push_kind)) {
        push_kind = VELO_LT_LIST;
    }
    velo_lang_gen_t *g =
        gen_mint(vm, fn_idx, vm->stack, &vm->sp, VELO_GEN_TRACE_EAGER);
    if (g == NULL) {
        snprintf(out_diag->msg, sizeof(out_diag->msg),
                 "out of memory minting a generator");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    /* Stamped with the generator's yield kind, read off the CALLEE's chunk:
     * the runtime-dispatched method branch knows its
     * callee only here. */
    struct velo_lang_list *acc = velo_lang_list_new(
        pool, 0, vm->program->functions[fn_idx].chunk.gen_elem_kind);
    if (acc == NULL) {
        snprintf(out_diag->msg, sizeof(out_diag->msg),
                 "out of memory collecting a generator");
        gen_release(vm, g, VELO_GEN_TRACE_WHY_FAULT);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_lang_type_kind_t yk =
        vm->program->functions[fn_idx].chunk.gen_elem_kind;
    for (;;) {
        velo_lang_cell_t elem;
        velo_error_code_t pst = VELO_SUCCESS;
        gen_pull_t pr = gen_pull(vm, g, &elem, &pst);
        if (pr == GEN_PULL_VALUE) {
            bool app =
                velo_lang_slot_is_cell(yk)
                    ? velo_lang_list_append_cell(
                          acc, velo_lang_cell_load_inline(vm->gen_yield))
                    : velo_lang_list_append(
                          acc, velo_lang_slot_value(vm->gen_yield[0], yk));
            if (!app) {
                snprintf(out_diag->msg, sizeof(out_diag->msg),
                         "out of memory collecting a generator");
                gen_release(vm, g, VELO_GEN_TRACE_WHY_FAULT);
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            continue;
        }
        if (pr == GEN_PULL_DONE) {
            gen_release(vm, g, VELO_GEN_TRACE_WHY_EXHAUST);
            break;
        }
        if (pr == GEN_PULL_FAILED) {
            /* The generator's declared failure. Its static type is
             * `List[T] ! E`, whose runtime rep is the untagged value, so the
             * error VALUE is simply what this call evaluates to -- the `!` or
             * `match` at the call site does the rest, with no new machinery.
             * The partial list is dropped ON PURPOSE: A1 says the error
             * belongs to the ITERATION, so a failed collect has no elements,
             * not some of them. */
            gen_release(vm, g, VELO_GEN_TRACE_WHY_FAIL);
            vm_push_cell_as(vm->stack, vm->stamps, &vm->sp, push_kind, elem);
            return VELO_SUCCESS;
        }
        if (pr == GEN_PULL_FAULT) {
            /* Release BEFORE returning (snapshot the fault first): a
             * retained record outlives nothing it should, and the release
             * is the eager edge's own. */
            *out_diag = vm->diag;
            gen_release(vm, g, VELO_GEN_TRACE_WHY_FAULT);
            return pst;
        }
        snprintf(out_diag->msg, sizeof(out_diag->msg),
                 "a generator may not suspend (sleep/await/spawn)");
        gen_release(vm, g, VELO_GEN_TRACE_WHY_FAULT);
        return VELO_ERROR_LANG_UNSUPPORTED;
    }
    vm_push_cell_as(vm->stack, vm->stamps, &vm->sp, push_kind,
                    velo_lang_cell_of(VELO_LT_LIST, velo_lang_list_value(acc)));
    return VELO_SUCCESS;
}
