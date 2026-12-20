/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_run.inc -- the VM's entry points: the entry-argument rules,
 * velo_lang_vm_run, the retained-program count and the prepare / run_vm /
 * run_source_vm drivers.
 *
 * A one-TU fragment of vm.c, included once at file scope; it uses vm.c's
 * types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* THE VM's TWIN of the checker's entry rule (EMB5): does @p decl declare the
 * single `args: str` parameter that receives the caller's argument line?
 *
 * A per-layer copy, exactly as the entry predicate already is (is_main_task in
 * codegen, the name resolution below here) — and this one re-tests the whole
 * SHAPE rather than trusting the checker, because velo_lang_vm_run is reachable
 * WITHOUT it: tests/unit/test_lang_vm.c compiles and runs a chunk directly. On
 * that path a looser test would bind a string into a slot whose body reads an
 * int, which is a type confusion the tag would not catch at the read. So the
 * terms here mirror entry_args_param_ok's one for one, and the binding below is
 * the only thing that acts on them. */
static bool
entry_takes_args_line(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->mod_id != 0 || decl->text_len != 4 ||
        memcmp(decl->text, "main", 4) != 0 || decl->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *p = decl->items.items[0];
    return p != NULL && p->aux == VELO_AST_PARAM_NORMAL && p->b == NULL &&
           p->a != NULL && p->a->a == NULL && p->a->text != NULL &&
           p->a->text_len == 3 && memcmp(p->a->text, "str", 3) == 0;
}

/* THE VM's TWIN of the checker's entry rule for `main(args: List[str])`
 * — the sibling of entry_takes_args_line above, admitting argv
 * as a LIST rather than the caller's argument line joined into one string.
 * Same reason for existing (velo_lang_vm_run is reachable without the
 * checker) and the same one-for-one mirror of entry_args_param_ok /
 * annotation_is_str_list. */
static bool
entry_takes_args_list(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->mod_id != 0 || decl->text_len != 4 ||
        memcmp(decl->text, "main", 4) != 0 || decl->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *p = decl->items.items[0];
    if (p == NULL || p->aux != VELO_AST_PARAM_NORMAL || p->b != NULL ||
        p->a == NULL) {
        return false;
    }
    const velo_ast_node_t *ty = p->a;
    if (ty->a != NULL || ty->text == NULL || ty->text_len != 4 ||
        memcmp(ty->text, "List", 4) != 0 || ty->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *elem = ty->items.items[0];
    return elem != NULL && elem->a == NULL && elem->text != NULL &&
           elem->text_len == 3 && memcmp(elem->text, "str", 3) == 0;
}

velo_error_code_t
velo_lang_vm_run(const velo_lang_program_t *program, const char *entry_name,
                 velo_lang_cell_t *out_result,
                 velo_lang_type_kind_t *out_result_kind,
                 velo_lang_eval_diag_t *diag)
{
    if (out_result != NULL) {
        *out_result = velo_lang_cell_none();
    }
    if (out_result_kind != NULL) {
        *out_result_kind = VELO_LT_NONE;
    }
    if (program == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* Resolve the entry: by name, or — with a NULL name — the sole task (so
     * the sole-task NULL convention; multiple tasks + NULL is an
     * error). */
    const velo_chunk_t *entry = NULL;
    /* The entry's DECLARATION, carried alongside its chunk purely so the
     * argument-line binding below can ask about its parameters: a chunk knows
     * how many locals it has, not which of them the source wrote as
     * `args: str`. Set in BOTH resolution arms — a sole-task program reached
     * through the NULL-name convention is as much an entry as a named one, and
     * leaving it NULL there would silently un-bind the parameter for exactly
     * the callers that never pass a name. */
    const velo_ast_node_t *entry_decl = NULL;
    /* Only top-level tasks are entry candidates — struct methods (method_of !=
     * NULL) are dispatched, never run as an entry — and, as for a named entry
     * below, only the main module's: an imported module's (a prelude task)
     * is never the sole task. */
    if (entry_name == NULL) {
        size_t ntasks = 0;
        for (size_t i = 0; i < program->count; i++) {
            const velo_ast_node_t *d = program->functions[i].decl;
            if (program->functions[i].method_of == NULL &&
                (d == NULL || d->mod_id == 0)) {
                ntasks++;
                entry = &program->functions[i].chunk;
                entry_decl = program->functions[i].decl;
            }
        }
        if (ntasks != 1) {
            entry = NULL; /* need exactly one sole task */
            entry_decl = NULL;
        }
    } else {
        size_t len = strlen(entry_name);
        for (size_t i = 0; i < program->count; i++) {
            const velo_ast_node_t *d = program->functions[i].decl;
            /* The entry is the MAIN module's — an imported module may declare
             * its own `main` (the loader's duplicate reject is per
             * module), and importing a module is not a way to run it.
             *
             * Stated, because it was true only by MERGE ORDER: the loader
             * appends module 0's declarations first, so the first `main` found
             * happened to be the right one. That is the shape this slice's own
             * design rejected ("it would look right while resting on nothing")
             * — and it rests on the loader's append order, which the module
             * system has every reason to revisit. The C backend states the same
             * rule in is_main_task; two backends agreeing by coincidence is the
             * divergence trap, not an economy.
             *
             * A program the loader never merged is all module 0, so this is
             * transparent to the single-file and API callers. */
            if (d != NULL && d->mod_id != 0) {
                continue;
            }
            if (program->functions[i].method_of == NULL &&
                program->functions[i].name_len == len &&
                memcmp(program->functions[i].name, entry_name, len) == 0) {
                entry = &program->functions[i].chunk;
                entry_decl = d;
                break;
            }
        }
    }
    if (entry == NULL) {
        if (diag != NULL) {
            diag->error = VELO_ERROR_LANG_NAME;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg), "no runnable task %s%s%s",
                     entry_name != NULL ? "named '" : "(expected exactly one)",
                     entry_name != NULL ? entry_name : "",
                     entry_name != NULL ? "'" : "");
        }
        return VELO_ERROR_LANG_NAME;
    }

    lang_vm_task_t *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = vm_state_init(&t->vm, program, entry);
    if (rc != VELO_SUCCESS) {
        free(t);
        return rc;
    }
    /* BIND THE ENTRY'S ARGUMENT LINE (EMB5). `main(args: str)` receives the
     * caller's argument line, and for a program the caller is the command line:
     * the recorded argv (velo_os_set_args) joined by velo_os_args_line, so
     * `velo prog.velo a b` and the compiled `./prog a b` agree — the C backend
     * emits a prologue reading the SAME function.
     *
     * SLOT 0 IS THE FIRST PARAMETER, and that is a property of compile_one
     * (compiler.c), not an assumption: it runs `local_define` over
     * `task_decl->items` in order into a freshly zeroed chunk whose
     * `nlocals` only ever ascends, so a task's parameters ARE its leading
     * locals — the same alignment its `param_types` array documents. The entry
     * rule admits at most one parameter, so slot 0 is the only one to fill.
     * Until now it was left as vm_state_init's zeroed memory and reading it
     * CRASHED, which is precisely why the checker refused the signature; the
     * two changed together and neither is safe alone.
     *
     * The string is minted in THIS run's pool, the same pool an `@extern` str
     * return is minted in and by the same call, so it lives exactly as long as
     * the run and vm_state_fini reclaims it with everything else. Nothing
     * aliases velo_os_args_line's buffer: velo_lang_string_new copies. */
    if (entry_takes_args_line(entry_decl)) {
        const char *line = velo_os_args_line();
        struct velo_lang_string *s =
            velo_lang_string_new(&t->vm.string_pool, line, strlen(line));
        if (s == NULL) {
            /* vm_state_fini AND a bare free, and the pair is what this position
             * asks for: vm_state_init succeeded (so its stack, frames and
             * arena are live and only fini reclaims them), while the HEADER is
             * still calloc'd zeroes — velo_messaging_task_header_init runs
             * below — so there is no refcount to drop and velo_task_destroy
             * would be releasing a task that was never a task. The arm above
             * frees bare for the mirror-image reason: nothing was initialised
             * there at all. */
            vm_state_fini(&t->vm);
            free(t);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        t->vm.frames[0].locals[0] = VM_STR_SLOT(s);
        VM_STAMP_AT(frame_lstamps(entry, t->vm.frames[0].locals), 0,
                    VELO_LT_STRING);
    } else if (entry_takes_args_list(entry_decl)) {
        /* main(args: List[str]): the SAME recorded argv EMB5's
         * string reads, one element per argument rather than joined into one
         * line — exactly what sys.args() returns (os_env.h), built here
         * directly over velo_os_argc/argv instead of through that module's
         * own @extern boundary, since the entry has no caller to reach it
         * through. Minted in THIS run's pool, same as the str form above. */
        int64_t argc = velo_os_argc();
        struct velo_lang_list *args =
            velo_lang_list_new(&t->vm.pool, (size_t)argc, VELO_LT_STRING);
        bool oom = args == NULL;
        for (int64_t i = 0; !oom && i < argc; i++) {
            const char *a = velo_os_argv(i);
            struct velo_lang_string *s =
                velo_lang_string_new(&t->vm.string_pool, a, strlen(a));
            oom = s == NULL;
            if (!oom) {
                velo_lang_list_set(args, (size_t)i, velo_lang_string_value(s));
            }
        }
        if (oom) {
            /* Same pairing as the str arm above: nothing else is initialised
             * yet, so a bare vm_state_fini + free is the correct teardown. */
            vm_state_fini(&t->vm);
            free(t);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        t->vm.frames[0].locals[0] = VM_PTR_SLOT(args);
        VM_STAMP_AT(frame_lstamps(entry, t->vm.frames[0].locals), 0,
                    VELO_LT_LIST);
    }
    /* Messaging tier: a `with Domain()` owns its nursery and parks on this
     * task's mailbox to join. */
    velo_messaging_task_header_init(&t->header, 'V', lang_vm_run_fn);
    t->header.base.sched_state = VELO_TASK_STATUS_READY;
    /* A spawned child torn down after a proved settle frees what it owns;
     * the entry task is the host's to fini below. */
    (void)velo_task_settle_register(lang_vm_child_run, lang_vm_child_settle);
    t->vm.owner = &t->header; /* nursery owner for VELO_OP_DOMAIN_OPEN */

    /* HAND THE DEBUG SESSION THE PROGRAM AND THE ENTRY TASK'S ID, then run its
     * arm hook. HERE and not later, because this is the last
     * point at which the debuggee provably has not run: the header exists and
     * nothing has been queued. A debugger that had to race the first dispatch
     * to install a breakpoint would miss every program that reaches its target
     * before the controller's first poll. The session also ACQUIRES the entry
     * task's registration here — a VM task registers on demand, so without a
     * holder its id is 0 and nothing can address it. A no-op when no session is
     * attached. */
    velo_lang_debug_arm(program, &t->header.base);

    /* Drive on an engine, not a bare scheduler: only the engine's tick loop
     * drains the timer heap, which is what wakes a `sleep`-parked task. */
    velo_scheduler_t *sched = velo_scheduler_create();
    /* THE BOOT: `--cores N` ordinary schedulers — this one
     * at id 0, driven by THIS thread; the rest on their own threads in one
     * termination group — with the dedicated-scheduler tier (Q3b, S5
     * prerequisite 2) above them. Both knobs reach here only from the velo
     * CLI (velo_lang_cluster_set_cores / velo_extern_tier_set_count); an
     * embedded run — the shell's eval session included — leaves both at
     * their zeros, and a core count of 1 with no tier makes the boot the
     * historical single-core engine: the same calls with the same
     * arguments, program behaviour byte-identical. Three ORDERING
     * differences from the old inline boot, each checked harmless (review):
     * the boot's velo_worker_unbind before this thread re-attaches core 0;
     * velo_engine_create now runs before that re-attach (it reads no
     * binding); and core 0's engine is destroyed by the cluster join
     * before the entry task, not after (velo_engine_destroy drains a
     * report request and reads no task). With a tier, core 0
     * stays PAIRLESS on purpose (its idle drain-exit — or the cluster's
     * group — is this run's termination, and the tier's pair must be the
     * only live pair group for velo_scheduler_wake_all), so no sync pair
     * is ever created here. A REQUESTED tier or cluster that fails to boot
     * fails the run: silently dropping it would turn a future S6 dispatch
     * into an inline call, or a parallel program into a sequential one
     * that reports success. */
    velo_lang_cluster_t cluster = {0}; /* zeroed: the join below is a no-op
                                          when no scheduler could be made */
    /* Parked tasks the run ended with: the single-core count
     * from velo_lang_cluster_settle_deadlock plus the cluster's from the
     * join. Nonzero = the program deadlocked. */
    uint32_t deadlocked = 0;
    bool boot_ok =
        sched != NULL &&
        velo_lang_cluster_boot(&cluster, sched, velo_lang_cluster_cores(),
                               velo_extern_tier_count());
    /* NO SYNC PAIR ON THE TIER-LESS BOOT. A single core IS the single-core
     * case, and velo_scheduler_queue_task's own comment gives the rule: "sync
     * configured == multicore ... single-core enqueue needs neither". With one
     * configured, every enqueue on every `velo prog.velo` run took a mutex,
     * broadcast to a cond that nothing can wait on (engine.c gates both waiters
     * on num_schedulers > 1), unlocked, and wrote to the self-pipe to break an
     * IO poll no other thread can be in -- once per task queued and again per
     * park-wake requeue. The TIER path is untouched: extern_tier.c configures
     * sync on the tier's own schedulers, which really are multicore; the
     * cluster's ordinary cores are pairless members of a termination group
     * (velo/termination.h), woken through their private per-member wake. */
    velo_engine_t *engine = NULL;
    /* A NULL scheduler must not fall through to a blanket out-of-memory with no
     * message at all, which would make an exhausted id space read as a leak.
     * Say something instead — but do NOT overclaim: velo_scheduler_create
     * returns NULL for a full id space AND for a failed allocation, and this
     * seam cannot tell them apart (giving it an out-param would churn ~100 call
     * sites for a distinction only this caller wants). So the message names
     * both, and the code names the one a caller can actually act on: the id
     * space is a configured LIMIT, while a failed calloc of a scheduler means
     * the process is already out of memory and about to fail everywhere. */
    if (sched == NULL) {
        rc = VELO_ERROR_SCHEDULER_FULL;
        if (diag != NULL) {
            diag->error = rc;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(
                diag->msg, sizeof(diag->msg),
                "cannot create a scheduler: the id space is full (%u live) "
                "or allocation failed",
                VELO_CONFIG_MAX_SCHEDULERS);
        }
    } else if (!boot_ok) {
        /* Without this arm the boot refusal inherited the blank generic
         * message ("velo: error: " and nothing else, review-measured).
         * The cluster's/tier's own VELO_FATAL carries the specific reason. */
        rc = VELO_ERROR_GENERIC;
        if (diag != NULL) {
            diag->error = rc;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            snprintf(diag->msg, sizeof(diag->msg),
                     "engine boot failed (%u cores requested via --cores, "
                     "%u dedicated schedulers via --extern-schedulers)",
                     velo_lang_cluster_cores() > 0 ? velo_lang_cluster_cores()
                                                   : 1u,
                     velo_extern_tier_count());
        }
    } else {
        rc = VELO_ERROR_OUT_OF_MEMORY;
    }
    if (sched != NULL && boot_ok) {
        velo_worker_attach(sched);
        /* Core 0's engine, created by the boot with the cluster's domains:
         * single-core and tier-less it is the historical engine (the same
         * create call); otherwise routing = the whole cluster and steal domain
         * = the ordinary cores (1 beside a bare tier: this core must never
         * steal a dedicated scheduler's queued extern jobs). The pairless boot
         * above depends on the ordinary cores being group members, never
         * paired — lang_cluster.c owns that cross-reference now. */
        engine = cluster.engines[0];
    }
    if (engine != NULL) {
        /* BEFORE the entry task, and the order is load-bearing: the ready band
         * is FIFO, so queueing the controller first is what guarantees a poll
         * before the debuggee's first dispatch. It is also what keeps the
         * engine alive across a stop — a task parked on an unresolved future
         * is counted by NONE of the engine's idle predicates, and this boot is
         * the pairless single-core one that would take the exit arm
         * (docs/debugger-core.md §4.3). A no-op with no session attached. */
        velo_lang_debug_controller_queue(sched);
        /* The no-receiver rule's entry test. */
        velo_lang_cluster_set_entry(&cluster, &t->header.base);
        velo_scheduler_queue_task(sched, &t->header.base); /* +1 ref */
        velo_engine_run(engine);
        bool debug_ended =
            velo_lang_debug_stopped(NULL) || velo_lang_debug_abandoned();
        /* THE DEADLOCK: a single core idled out with tasks
         * still parked — cancel the entry and drain its tree here, BEFORE
         * the result is read (its status is overridden below, after the
         * join adds the cluster's count). Never under a debugger stop: that
         * is a pause, and its own arm below reports it. */
        if (!debug_ended) {
            deadlocked =
                velo_lang_cluster_settle_deadlock(&cluster, &t->header.base);
        }
        if (debug_ended) {
            /* THE ENGINE STOPPED WITH A TASK STILL PAUSED AT A BREAKPOINT, so
             * the program did not run to its end — and without this arm the
             * run reported VELO_SUCCESS with the task's zero-initialised
             * result, i.e. an ANSWER the program never computed (measured: a
             * poll hook that detaches while a task is stopped returned rc 0
             * and None for a program that had printed nothing). A `velo
             * prog.velo` host would have printed 0 and exited 0. A debugger
             * that abandons its debuggee gets an error, not a fabricated
             * result.
             *
             * TWO TERMS, and the SECOND one had to move off the task. The
             * session's flag alone misses the commonest way to abandon a
             * debuggee — `velo_lang_debug_detach` CLEARS the stop, so nothing
             * is left for it to see. The first attempt at the second term read
             * the task's own `dbg_resume_at1`, and that was WRONG: the
             * documented order is "resume, then clear", and clearing un-patches
             * the site before the woken task reaches it, so the task never
             * re-enters the BREAK arm and the field stays set — condemning a
             * run that had in fact completed correctly (measured: rc 1304 with
             * the full correct output). Abandonment is a property of what the
             * DEBUGGER did, so the latch lives on the session and is set where
             * the debugger acts. The first term still earns its place, and
             * test_debug_a_retired_controller_over_a_stopped_task_fails_the_run
             * is what says so: a poll hook that merely returns false leaves the
             * session stopped and never detaches, so nothing latches. */
            t->vm.status = VELO_ERROR_LANG_RUNTIME;
            t->vm.result = velo_lang_cell_none();
            t->vm.diag.error = VELO_ERROR_LANG_RUNTIME;
            t->vm.diag.line = 0;
            t->vm.diag.col = 0;
            t->vm.diag.path = NULL;
            snprintf(t->vm.diag.msg, sizeof(t->vm.diag.msg),
                     "the debugger detached while the task was stopped");
        }
        rc = t->vm.status;
        /* A compound entry result was already rejected (status/None + diag) in
         * lang_vm_run_fn before its pool was freed, so this read is safe. */
        if (out_result != NULL) {
            *out_result = t->vm.result;
        }
        /* Hand back the entry's STATIC return-type kind (baked into the chunk
         * at compile time) so a C-host caller (the CLI) can interpret the
         * result value without reading its runtime tag (de-box Phase 4). */
        if (out_result_kind != NULL && rc == VELO_SUCCESS) {
            *out_result_kind = t->vm.entry_ret_kind;
            /* A FALLIBLE entry (`-> T ! E`) that SUCCEEDED returned its OK
             * half (the error half is rc VELO_ERROR_LANG_MAIN_ERROR, above),
             * and the union's value IS that half — so report T's kind: the
             * caller (the CLI's exit status, --print-result)
             * then treats `return 7` from a `-> int ! E` main exactly as from
             * a `-> int` one, as the native driver always has (an `int ! E`
             * main must exit 7 on both backends). */
            if (t->vm.entry_ret_kind == VELO_LT_ERRUNION &&
                t->vm.entry_ret_type != NULL &&
                t->vm.entry_ret_type->elem != NULL) {
                *out_result_kind =
                    velo_lang_slot_kind_of_type(t->vm.entry_ret_type->elem);
            }
        }
        if (diag != NULL && rc != VELO_SUCCESS) {
            *diag = t->vm.diag;
        }
    }
    /* END OF THE RUN: un-patch every breakpoint, release any stop the debugger
     * never resumed, and drop the controller's creation reference. Before the
     * caller can free the program, so no table row outlives the chunk it
     * points into. Runs on the engine-setup failure path too, which is the one
     * that would otherwise strand a controller nobody queued. */
    velo_lang_debug_disarm();

    /* The other cores and the tier join FIRST — before the VM state or the
     * task die, not just before the scheduler does (review, Q3b): the join
     * is the only happens-before edge against those threads, and a placed
     * child reads &t->vm's program tables, while S6 dispatch will read the
     * VM's pools — joining after they are freed is a use-after-free. At the
     * group's detection every placed child has already ended (or been
     * abandoned, with the warning), so the join closes at once. This also
     * frees core 0's engine (`engine` above) and the extra schedulers;
     * `sched` stays the caller's. No-op single-core and tier-less beyond
     * the engine free. */
    deadlocked += velo_lang_cluster_shutdown_join(&cluster);
    if (deadlocked > 0 && engine != NULL) {
        /* REPORTED LIKE A FAULT (DEC-482-1): the program did not finish, so
         * whatever the entry left in its status (a cancellation's, or the
         * untouched success of a task parked forever) is not its answer. */
        rc = VELO_ERROR_LANG_DEADLOCK;
        if (out_result != NULL) {
            *out_result = velo_lang_cell_none();
        }
        if (diag != NULL) {
            diag->error = rc;
            diag->line = 0;
            diag->col = 0;
            diag->path = NULL;
            vm_fault_text(diag->msg, sizeof(diag->msg),
                          VELO_LANG_FAULT_DEADLOCK);
        }
    }
    /* Idempotent: run_fn already fini'd on DONE; this also covers the
     * engine-setup-failure path where the task never ran. SKIPPED OUTRIGHT when
     * the cleanup abandoned live children — they still reach into these pools,
     * which is the whole reason that edge released nothing and pinned the task
     * alive. Freeing here would undo it. */
    if (!t->abandoned) {
        vm_state_fini(&t->vm);
    }
    /* Drops the creation ref, which frees t — EXCEPT on the abandoned edge,
     * where the cleanup took a reference nobody will ever drop precisely so
     * that live children keep a valid &t->vm to report through. */
    velo_task_destroy(&t->header.base);
    velo_scheduler_destroy(sched);
    /* The run's tasks are all released: its settle proof ends here. */
    velo_task_settle_set_proved(NULL, 0);
    return rc;
}

/* Programs a run could NOT free because a runtime="noreturn" extern job
 * it dispatched is still executing on a leaked tier thread:
 * that job reads its extern descriptor (extern_raw_call) for as long as
 * it runs, and the descriptor is program-owned. Bounded shutdown, not
 * bounded cleanup — release nothing a live child can reach — so the
 * program and its type arena are RETAINED here for the process's
 * lifetime instead of freed. A process-global list (not a bare leak) so
 * the retention is COUNTED (velo_lang_vm_retained_program_count) and stays
 * reachable: LSan reports none of it, the same as the tier's own leaked
 * engines and schedulers reachable from g_velo_schedulers. No lock: the one
 * writer is velo_lang_run_vm's teardown after its cluster has joined, and
 * a run owns the process-global g_velo_schedulers, so runs never overlap. */
typedef struct retained_program {
    velo_lang_program_t compiled;
    velo_lang_typeinfo_t *types;
    struct retained_program *next;
} retained_program_t;

static retained_program_t *g_retained_programs;
static uint32_t g_retained_program_count;

uint32_t
velo_lang_vm_retained_program_count(void)
{
    return g_retained_program_count;
}

/* Free the run's program and type arena — or RETAIN both when a noreturn
 * job claimed a dedicated scheduler during the run (@p claims_before is
 * velo_extern_pool_noreturn_claims() from before it). A retention that
 * cannot allocate its list node leaks the pair unlisted: still never
 * freed under the live job, only uncounted. The job itself never reads
 * @p types; it is kept because the retained program's print_types tables
 * borrow from it — freeing it alone would leave the kept program
 * dangling. */
static void
run_vm_teardown(velo_lang_program_t *compiled, velo_lang_typeinfo_t *types,
                uint32_t claims_before)
{
    if (velo_extern_pool_noreturn_claims() == claims_before) {
        velo_lang_program_free(compiled);
        velo_lang_typeinfo_free(types); /* after the run: print_types
                                           borrowed it */
        return;
    }
    retained_program_t *r = malloc(sizeof(*r));
    if (r == NULL) {
        return; /* deliberate unlisted leak — see above */
    }
    r->compiled = *compiled;
    r->types = types;
    r->next = g_retained_programs;
    g_retained_programs = r;
    g_retained_program_count++;
}

velo_error_code_t
velo_lang_vm_prepare(const velo_ast_node_t *program,
                     velo_lang_typeinfo_t **out_types,
                     velo_lang_program_t *out_compiled,
                     velo_lang_eval_diag_t *diag)
{
    *out_types = NULL;
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* Type-check through the recording checker — the same entry point the C
     * backend uses — so all three backends share one static-typing rule set.
     * The recorded static types (node->rtype) drive de-boxed typed-opcode
     * selection at compile time; the type arena is ALSO kept alive across the
     * run, because a chunk's print_types table borrows pointers into it so
     * OP_PRINT can render each argument by its static type (de-box D). Freed at
     * teardown, after the run.
     *
     * Self-sufficient, like the C backend: a caller that already checked the
     * program (the `velo` driver does, to collect its warnings/notes and apply
     * --warnings-as-errors) simply checks it twice — one AST pass — rather than
     * this entry trusting an unchecked AST. */
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t tc = velo_lang_typecheck_types(program, diag, &types);
    if (tc != VELO_SUCCESS) {
        velo_lang_typeinfo_free(types);
        return tc;
    }
    velo_error_code_t rc =
        velo_lang_compile_program(program, out_compiled, diag);
    if (rc != VELO_SUCCESS) {
        velo_lang_typeinfo_free(types);
        return rc;
    }
    *out_types = types;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_run_vm_prepared(const velo_ast_node_t *program,
                          velo_lang_program_t *compiled,
                          velo_lang_typeinfo_t *types, const char *task_name,
                          velo_lang_cell_t *out_result,
                          velo_lang_type_kind_t *out_result_kind,
                          velo_lang_eval_diag_t *diag)
{
    if (out_result != NULL) {
        *out_result = velo_lang_cell_none();
    }
    if (out_result_kind != NULL) {
        *out_result_kind = VELO_LT_NONE;
    }
    velo_stop_signal_exit_clear(); /* a previous run's exit() ends with it */
    if (velo_lang_meta_program_spawns(program)) {
        velo_launcher_request();
    }
    /* The `logging` configuration belongs to this run alone. */
    velo_logging_reset();
    uint32_t claims_before = velo_extern_pool_noreturn_claims();
    velo_error_code_t rc = velo_lang_vm_run(compiled, task_name, out_result,
                                            out_result_kind, diag);
    run_vm_teardown(compiled, types, claims_before);
    velo_logging_reset();
    return rc;
}

velo_error_code_t
velo_lang_run_vm(const velo_ast_node_t *program, const char *task_name,
                 velo_lang_cell_t *out_result,
                 velo_lang_type_kind_t *out_result_kind,
                 velo_lang_eval_diag_t *diag)
{
    if (out_result != NULL) {
        *out_result = velo_lang_cell_none();
    }
    if (out_result_kind != NULL) {
        *out_result_kind = VELO_LT_NONE;
    }
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_program_t compiled;
    velo_error_code_t rc =
        velo_lang_vm_prepare(program, &types, &compiled, diag);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    return velo_lang_run_vm_prepared(program, &compiled, types, task_name,
                                     out_result, out_result_kind, diag);
}

velo_error_code_t
velo_lang_run_source_vm(const char *source, size_t length,
                        const char *task_name, velo_lang_cell_t *out_result,
                        velo_lang_eval_diag_t *diag)
{
    if (out_result != NULL) {
        *out_result = velo_lang_cell_none();
    }
    /* Through the loader, as the driver loads a file: it adds the prelude. */
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc =
        velo_lang_load_source_diags(NULL, source, length, &loaded, NULL, diag);
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    rc = velo_lang_run_vm(loaded.merged, task_name, out_result, NULL, diag);
    velo_lang_loaded_free(&loaded);
    return rc;
}
