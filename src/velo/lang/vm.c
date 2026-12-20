/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm.c
 * @brief domain.velo stackless bytecode VM (see vm.h).
 *
 * Executes a compiled chunk on an explicit operand stack + a locals array,
 * returning the task's value. All execution state is data (not the C stack),
 * which is what lets the VM suspend on sleep / Domain-join by saving the
 * program counter + stacks and resume on a later dispatch.
 *
 * VM-2 adds jumps (the program counter is data-driven, so `for … in` loops),
 * plus list values built/indexed/measured at runtime. Lists are heap objects
 * owned by a per-exec pool freed when the chunk finishes — list values on the
 * stack/locals only borrow the pointer (no per-value refcount), A list *result*
 * would dangle past the pool free, so it is rejected as a clean error.
 *
 * VM-3 adds user-task calls. velo_lang_vm_run executes a named task in a
 * compiled program on an explicit call-frame stack: VELO_OP_CALL allocates the
 * callee's locals, moves the pushed args into them, and pushes a frame;
 * RETURN/fall-off-end pops the frame and leaves the result where the args were.
 * The operand stack is shared across frames; each frame owns its locals.
 * Keeping the call stack as data (not the C stack) bounds runaway recursion
 * with a call-depth limit.
 *
 * VM-4 cashes that in: execution is resumable. The whole execution state — the
 * operand stack, the call-frame stack, the frame-locals region, and the list
 * pool — lives in a heap vm_state_t (frame locals are bump-allocated from an
 * inline LIFO region, not malloc'd per call), and vm_run_until_suspend runs
 * until the chunk completes or hits
 * VELO_OP_SLEEP, at which point it saves the program counter into the top frame
 * and returns. velo_lang_vm_run drives that on a real Velo task on a
 * single-core engine, so a `sleep` parks on a timer and the next dispatch
 * resumes exactly where it left off — from anywhere in the call stack, not just
 * the top level. (velo_lang_vm_exec stays a synchronous, engine-free path for
 * leaf-chunk tests and so reports a `sleep` as an error.)
 *
 * VM-5 adds `with Domain()` + `spawn`: DOMAIN_OPEN binds a nursery to the
 * (messaging-tier) VM-task, each SPAWN queues a child VM-task under it with its
 * args bound into the child's locals, and DOMAIN_JOIN drains completions and
 * parks the task on its mailbox (VM_OUTCOME_JOIN) until every child has
 * reported — then continues past the scope. Children are themselves resumable
 * VM-tasks (they may `sleep`) but may not open a nested Domain.
 *
 * `with Domain(50ms)` gives the block a SCOPE DEADLINE (domain_deadline_ns,
 * absolute from OPEN). It bounds the FOUR places the block WAITS ON ITS
 * CHILDREN — the JOIN, an AWAIT, a SELECT and a RECV — each parking with the
 * remaining budget instead of flat. On expiry each cancels the outstanding
 * children and clears the deadline; the await/select paths then read the
 * cancelled child's future, failed with VELO_ERROR_DEADLINE (a value to
 * `await h ! TaskFault`, a raise to a plain await), while a RECV fails outright
 * (cancelling cannot make a channel produce a value, so re-parking would hang
 * the block anyway). The deadline bounds the WORK, never the scope, and the
 * owner's own parks (a `sleep` it wrote) are deliberately NOT bounded by it.
 *
 * The dataflow slice: SPAWN pushes the child's result future (bound to a local
 * by a following STORE), the child fulfills it with its scalar result on
 * completion, and VELO_OP_AWAIT parks the task on its mailbox until that future
 * resolves (VM_OUTCOME_AWAIT — the resolving child's completion wakes it), then
 * pushes the value. A failed/erroring child fails the future, which the await
 * surfaces as the same error.
 *
 * `select:` over those futures: SELECT_ARM sets an absolute deadline (none
 * without a `timeout` arm; `timeout 0` polls), SELECT_TRY per case takes the
 * first ready future (jumping to its body with the value), and SELECT_WAIT
 * parks — on the mailbox, or bounded by the deadline (VM_OUTCOME_RECV_TIMEOUT →
 * velo_task_receive_timeout) — resuming to re-poll, or jumping to the `timeout`
 * body once the deadline passes.
 *
 * One translation unit: the dispatch switch's arms live in vm_ops_*.inc and
 * the file-scope helpers in vm_{frame,scope,cow,eq,gen,render,macro,task,
 * debug}.inc, each included where its code sits in the TU.
 */

#include "velo/lang/vm.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h> /* the gen pool high-water mark */
#include <stddef.h>    /* offsetof (common object-header prefix invariant) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"  /* per-task locals arena (velo_arena_t) */
#include "velo/config.h" /* VELO_CONFIG_MAX_SCHEDULERS (id-space full) */
#include "velo/core/extern_tier.h"  /* velo_extern_tier_count (the tier size) */
#include "velo/core/lang_cluster.h" /* the multi-core boot */
#include "velo/engine.h"
#include "velo/extern_pool.h" /* noreturn claims */
#include "velo/future.h"      /* await lowering */
#include "velo/io.h"  /* VELO_TASK_IO_WAIT / VELO_IO_READ (file reads) */
#include "velo/ipc.h" /* velo_ipc_poll_in/accept/recv_frame (sockets) */
#include "velo/lang/array.h"
#include "velo/lang/ast.h" /* VELO_AST_RX_MAX_PARAMS (the SPAWN arm) */
#include "velo/lang/bytecode.h"
#include "velo/lang/cgkeyed.h" /* velo_cgkeyed_ops: the explicit keyed record */
#include "velo/lang/cgoffload.h" /* an offload row's park (CALL_NATIVE) */
#include "velo/lang/cgstr.h"     /* the string span core (str ==, `in`) */
#include "velo/lang/cgstruct.h"  /* the derived dunders */
#include "velo/lang/chan.h"
#include "velo/lang/closure.h"
#include "velo/lang/coop_tick.h" /* a coop back-edge's yield rule */
#include "velo/lang/crossing.h"  /* the crossing cells (E1/E7/E8) */
#include "velo/lang/crossnote.h" /* the refusal wording both backends build */
#include "velo/lang/dict.h"
#include "velo/lang/escape.h" /* VELO_LANG_SCOPE_MAX_CARRY */
#include "velo/lang/extern_ffi.h"
#include "velo/lang/fault_print.h" /* velo_lang_fault_print, _dropped */
#include "velo/lang/faultmsg.h"    /* every fixed fault wording */
#include "velo/lang/file.h"
#include "velo/lang/float_ops.h" /* velo_lang_fdiv/_ffloordiv/_fpow (vm_ops_scalar.inc) */
#include "velo/lang/future_pool.h"
#include "velo/lang/gen_depth.h"  /* the shared yield-from delegation cap */
#include "velo/lang/gen_trace.h"  /* --trace-gen */
#include "velo/lang/int_ops.h"    /* islice_at (str slice walk), ishl/ishr */
#include "velo/lang/io_timeout.h" /* a socket call's timeout= meaning */
#include "velo/lang/list.h"
#include "velo/lang/loader.h" /* velo_lang_run_source_vm */
#include "velo/lang/mangle.h" /* the hygiene joints a debugger name is scrubbed of */
#include "velo/lang/meta.h" /* uses: VELO_LANG_META_PRIORITY_NONE */
#include "velo/lang/native.h"
#include "velo/lang/object.h" /* velo_lang_obj_header_t (shared owner prefix) */
#include "velo/lang/oslang.h" /* velo_oslang_domain_bind (DOMAIN_OPEN) */
#include "velo/lang/par_fill.h"     /* the par_fill CALL (vm_par.inc) */
#include "velo/lang/print_stream.h" /* uses: velo_lang_print_put_park */
#include "velo/lang/range.h"
#include "velo/lang/render.h"  /* the walker's ops record */
#include "velo/lang/reqchan.h" /* request channels: ask / owed replies */
#include "velo/lang/scope_mark.h"
#include "velo/lang/served.h" /* the SERVED_* opcodes */
#include "velo/lang/set.h"
#include "velo/lang/shared_coll.h"  /* the SHARED_* opcodes */
#include "velo/lang/shared_lower.h" /* velo_lang_type_is_shared */
#include "velo/lang/simlang.h" /* velo_lang_extern_world_refused (EXTERN_CALL) */
#include "velo/lang/slot.h"    /* velo_lang_type_is_extern_handle, _bare_tag */
#include "velo/lang/socket.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/tlslang.h"
#include "velo/lang/trap.h" /* velo_lang_trap_numeric_enabled (the guard's gate) */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (static return type) */
#include "velo/lang/typecheck.h"
#include "velo/lang/utf8.h"     /* decode(): the one validator */
#include "velo/lang/vm_kinds.h" /* the Debug shadow-kind lane */
#include "velo/lang/vmdebug.h" /* the D0 debug session: breakpoints + stop/continue */
#include "velo/launcher.h"
#include "velo/macros.h"        /* VELO_CONTAINER_OF */
#include "velo/memory_budget.h" /* a refusal faults as the budget code */
#include "velo/module.h"  /* velo_module_spawn_v (coroutine @extern spawn) */
#include "velo/nursery.h" /* with Domain() / spawn lowering */
#include "velo/os_env.h"  /* velo_os_args_line (the entry's `args` parameter) */
#include "velo/ref.h"     /* velo_ref_inc (pinning an abandoning cleanup) */
#include "velo/scheduler.h"
#include "velo/stack_floor.h" /* a guarded dunder's sub-VM entry */
#include "velo/stop_signal.h" /* exit() */
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/task_stdio.h"    /* the slots */
#include "velo/text_out.h"
#include "velo/timer.h"     /* velo_task_sleep_ms, velo_task_unwind_park */
#include "velo/utils/log.h" /* VELO_CRITICAL: the park-OOM guard's one log */

/* The misuse guard of every vm_*.inc fragment (file scope and the dispatch
 * switch's vm_ops_*.inc alike). */
#define VELO_VM_C_FRAGMENT

/* THE VM'S ONE READING of a fixed fault wording: every
 * VM fault whose text is a faultmsg.h row writes it through here, so the
 * VM and the C backend (velo_cgfault_kind, velo_cgmsg) print the SAME bytes
 * from ONE copy -- a wording edited in the table changes both backends at
 * once. The code (`rc`) stays the caller's: a row is a wording, not a code
 * (OOM is VELO_ERROR_OUT_OF_MEMORY, a channel fault VELO_ERROR_LANG_RUNTIME).
 * A wording that bakes in a runtime value is not a row and is formatted where
 * it fires. native.c's twin is nat_fault_text. */
static void
vm_fault_text(char *msg, size_t cap, velo_lang_fault_kind_t kind)
{
    snprintf(msg, cap, "%s", velo_lang_fault_text(kind));
}

/* A SHARED_GET / SHARED_GET_OR result, or a key or value SHARED_COPY's
 * visitor copies, of static kind @p kind: a str or bytes
 * word is the collection's copy, live only until this scheduler next passes
 * a quiescent state, so it is replaced by a fresh string in @p pool before
 * the push; any other word stands. false on OOM. */
static bool
vm_shared_copy_out(velo_lang_string_pool_t *pool, velo_lang_type_kind_t kind,
                   uint64_t *word)
{
    if (kind != VELO_LT_STRING && kind != VELO_LT_BYTES) {
        return true;
    }
    const velo_cgstr *src = (const velo_cgstr *)(uintptr_t)*word;
    struct velo_lang_string *s =
        velo_lang_string_new(pool, src->velo__bytes, (size_t)src->velo__len);
    if (s == NULL) {
        return false;
    }
    *word = (uint64_t)(uintptr_t)velo_lang_string_body(s);
    return true;
}

/* SHARED_COPY's visit (velo_lang_shared_walk): each entry of the snapshot
 * into the plain Set, Dict or List, stamped with the collection's static
 * kinds, a str key or value minted into @c strings first
 * (vm_shared_copy_out). A List's entries come in index order. */
typedef struct vm_shared_copy {
    velo_lang_string_pool_t *strings;
    struct velo_lang_set *set;   /* the Set's copy, or NULL */
    struct velo_lang_dict *dict; /* the Dict's, or NULL */
    struct velo_lang_list *list; /* else the List's */
    velo_lang_type_kind_t key_kind;
    velo_lang_type_kind_t value_kind;
    const velo_cgkeyed_ops *kops;
} vm_shared_copy_t;

static bool
vm_shared_copy_visit(int64_t key, uint64_t value, void *ctx)
{
    const vm_shared_copy_t *c = ctx;
    if (c->list != NULL) {
        return vm_shared_copy_out(c->strings, c->value_kind, &value) &&
               velo_lang_list_append(
                   c->list,
                   velo_lang_slot_value((int64_t)value, c->value_kind));
    }
    uint64_t kw = (uint64_t)key;
    if (!vm_shared_copy_out(c->strings, c->key_kind, &kw)) {
        return false;
    }
    velo_lang_value_t kv = velo_lang_keyed_value((int64_t)kw, c->key_kind);
    if (c->set != NULL) {
        return velo_lang_set_add(c->set, kv, c->kops);
    }
    return vm_shared_copy_out(c->strings, c->value_kind, &value) &&
           velo_lang_dict_set(
               c->dict, kv, velo_lang_slot_value((int64_t)value, c->value_kind),
               c->kops);
}

/* Format a value-baking faultmsg.h row that bakes in a builtin's NAME (a
 * `%.*s` row: IO_TIMEOUT, IO_MAX) into the dispatch loop's @p m buffer. A
 * macro, not a function, so @p fmt stays a string LITERAL and -Wformat checks
 * the row's arity and types at every site. */
#define VM_FAULT_NAMED(m, fmt, name)                                           \
    do {                                                                       \
        const char *vm__nm = (name);                                           \
        snprintf((m), sizeof(m), fmt, (int)strlen(vm__nm), vm__nm);            \
    } while (0)

/* Initial capacities for the growable operand stack and call-frame array; both
 * double via realloc as needed (so deep recursion / wide expressions are not
 * capped — see vm_grow). Frame locals come from a per-task arena instead. */
#define VELO_VM_STACK_INIT 64
#define VELO_VM_FRAMES_INIT 16

/* Call-depth safety ceiling. The frame array grows, so this is just the guard
 * that turns genuine runaway recursion into a clean "call depth exceeded"
 * (rather than an eventual OOM). It is checked only at the recursion plan's
 * guard points (VELO_INSTR_DEPTH_GUARD), so a runaway cycle faults at a call
 * the plan names, whichever backend runs it. Any other call checks only the
 * HARD cap above it, a backstop for calls outside the plan: between two
 * guard points a chain is one call per declaration at most
 * (recursion_plan.h), far under the slack for any real program. */
#define VELO_VM_MAX_FRAMES 1000000
#define VELO_VM_MAX_FRAMES_HARD (VELO_VM_MAX_FRAMES + 65536)

/* The frame limit instruction @p instr checks (a call op). */
#define VM_FRAME_LIMIT(instr)                                                  \
    ((size_t)(((instr)->flags & VELO_INSTR_DEPTH_GUARD) != 0                   \
                  ? VELO_VM_MAX_FRAMES                                         \
                  : VELO_VM_MAX_FRAMES_HARD))
/* The running task's call depth inside the dispatch loop: this VM's frames
 * plus those of the VMs it runs nested in. */
#define VM_DEPTH (vm->depth_base + (size_t)nframes)
/* Refuse, inside the dispatch loop and before it acts, an operation that
 * reaches outside the program when this VM runs at compile time
 * (vm_state_t::compile_time); @p what (a printf %s argument) names it. */
#define VM_COMPILE_TIME_REFUSE(what)                                           \
    do {                                                                       \
        if (vm->compile_time) {                                                \
            rc = VELO_ERROR_LANG_UNSUPPORTED;                                  \
            snprintf(msg, sizeof(msg),                                         \
                     "%s cannot run at compile time: a macro must be pure "    \
                     "(DEC-MACRO-7)",                                          \
                     what);                                                    \
            goto done;                                                         \
        }                                                                      \
    } while (0)
/* Does call op @p instr refuse for depth? Past its frame limit; or, at a
 * guard point inside a nested sub-VM, which runs on the C stack, below the
 * stack floor, where native code refuses the same call. */
#define VM_DEPTH_REFUSED(instr)                                                \
    (VM_DEPTH >= VM_FRAME_LIMIT(instr) ||                                      \
     (((instr)->flags & VELO_INSTR_DEPTH_GUARD) != 0 && vm->depth_base > 0 &&  \
      velo_stack_floor_reached()))

/* Ceiling on OPEN `with Domain()` scopes in one task. VELO_VM_MAX_FRAMES' class
 * of implementation limit but FAR tighter, and for a different reason: lexical
 * nesting is static and shallow, so any real program sits in single digits, but
 * a called helper that opens a Domain shares its caller's vm_state — so
 * recursion through one grows the scope stack with no lexical bound at all.
 * Each scope owns a nursery and its children, which is why this is 64 and not a
 * million. */
#define VELO_VM_MAX_DOMAIN_DEPTH 64

/* The VM's dispatch is deliberately monolithic — one flat switch over the
 * opcode stream is the fast path, and splitting it across function calls only
 * adds overhead on the hottest loop in the language. So clang-tidy's
 * cognitive-complexity / function-size heuristics are lifted for this whole
 * file: here speed wins over the readability metric. (The bug-finding checks —
 * bugprone-* / clang-analyzer-* — still apply.) */
// NOLINTBEGIN(readability-function-cognitive-complexity,readability-function-size)

/* One activation on the call stack. Its locals are an arena allocation (stable
 * pointer; freed LIFO by rewinding locals_mark on return); the operand stack is
 * shared, so the frame records its floor. */
typedef struct {
    const velo_chunk_t *chunk;
    size_t pc;       /* resume point while a callee runs */
    int64_t *locals; /* 8-byte SLOTS (slot.h's codec; a cell-kinded
                        row is two, the inline {tag, obj} pair): an arena alloc,
                        stable across realloc/grow */
    velo_arena_mark_t locals_mark; /* arena savepoint; rewound on return */
    int stack_base;                /* operand-stack floor: sp is rewound here on
                                      return, discarding anything the frame left
                                      (e.g. a FOR_ITER iterator when the body
                                      `return`s mid-loop). */
    /* The sp this frame's cancel / fault landings start from, recorded the
     * first time a chain runs one of its heads (landing_set; zeroed with
     * the frame): every later head of the same frame -- after a landing
     * faulted and was dropped, or after a callee it called was popped --
     * starts here again, so abandoned spans never stack past the frame's
     * reservation (vm_frame_need covers ONE landing above the park). */
    int landing_sp;
    bool landing_set;
    /* The frame's per-call LONG-LIVED strings (its chunk's ll_per_call):
     * ll_frame_pool from ll_mark up, recorded at the frame's first
     * LL_COPY / LL_CONCAT (ll_frame) and adopted into the task's string
     * pool when the frame leaves (vm_frame_ll_adopt); 32-bit: size pin. */
    bool ll_frame;
    /* Set while the frame's twin pool (vm_state_t's ll_frame_structs) holds
     * per-call long-lived structs, adopted at its exit (vm_frame_ll_adopt). */
    bool ll_sframe;
    uint32_t ll_mark;
} vm_frame_t;

/**
 * One OPEN `with Domain()` scope.
 *
 * The deadline lives HERE and not on the vm_state because it must move PER
 * SCOPE: an inner `with Domain(50ms)` must bound its own block and leave the
 * enclosing block's deadline (or lack of one) alone. That is the whole reason a
 * scope is a struct rather than the stack being a bare array of nurseries.
 *
 * HEAP-ALLOCATED ONE AT A TIME, and pointed to from the stack rather than
 * stored in it — a growable array of scopes BY VALUE would be wrong, however
 * natural it looks. A live velo_nursery_t is intrusively linked into its
 * owner's nursery stack, so it needs a STABLE ADDRESS from init
 * to fini; a realloc that moved the array would leave the owner's chain naming
 * freed memory and the next drain would walk into it. The array of POINTERS may
 * realloc freely.
 */
typedef struct {
    velo_nursery_t nursery;
    /* `with Domain(50ms)` — this block's absolute deadline; 0 = unbounded
     * (every Domain before that feature). Every park honours the TIGHTEST
     * deadline over all OPEN scopes, so this one also bounds the blocks nested
     * inside it; on expiry the children of this scope AND of everything nested
     * in it are cancelled and their deadlines cleared, and the blocks then keep
     * draining unbounded, because a cancelled child still has to settle and a
     * block does not outlive its children whatever the clock says. */
    uint64_t deadline_ns;
    /* The live frame depth (vm nframes) when this block OPENED. A frame
     * DEEPER than this, while the block is open, is a SYNC CALL made from the
     * block's body — which the C backend lowers as an implicit spawn under
     * this block's nursery plus an await. So the block's
     * deadline bounds a park in such a frame even though it is a park of the
     * owner TASK here: natively it is a park of a CHILD. See
     * vm_sync_call_deadline. */
    int open_depth;
    /* This block's deadline ran out WHILE a sync call made from its body was
     * in flight (nframes > open_depth at the expiry): that call's implicit
     * child is cancelled, so the caller faults at the call site with "awaited
     * task failed" — what natively awaiting the broken future reports. Set
     * only by vm_scope_deadline_expire; consumed by the very next resume or
     * fault of the dispatch loop (vm_sync_call_cut_scope). */
    bool cut;
} vm_scope_t;

/* The whole execution state, heap-resident so it survives a `sleep` park: the
 * operand stack and call-frame array (both heap, realloc-grown so recursion /
 * expressions are unbounded), the per-task locals arena, and the per-run list
 * pool. VM-4 makes execution resumable, so none of this can live on the C stack
 * across a suspend; nothing is fixed-size, so deep Ackermann runs. */
typedef struct vm_state_s {
    const velo_lang_program_t *program; /* CALL target table; may be NULL */
    int64_t *stack;                     /* growable operand stack of 8-byte
                                           SLOTS (the slot codec's representation; a
                                           cell-kinded value is two slots) */
    /* THE SHADOW-KIND LANE'S STAMPS: one byte
     * per operand slot, parallel to `stack` and grown with it -- the kind
     * the pushing ARM claims (VELO_VM_KIND_CELL + HI for a pair), copied by
     * the movers, compared to the kind walker's map at every loop top. A
     * Debug build allocates it; Release leaves it NULL and every stamp
     * macro empty. */
    uint8_t *stamps;
    int sp;
    int stack_cap;
    vm_frame_t *frames; /* growable call-frame array */
    int nframes;
    int frames_cap;
    /* The frames of the VMs this one runs nested in (a dunder's sub-VM):
     * the frame budget is one per task, so a sub-VM counts from there. */
    size_t depth_base;
    /* Cooperative-loop accounting: a `coop for`/`coop while` charges one tick
     * per iteration (OP_COOP_TICK) and yields when velo/lang/coop_tick.h
     * says so; the state starts again in each slice it is checked in. */
    velo_coop_tick_t coop;
    /* Per-task bump arena for frame locals: mark on call, rewind on return.
     * NOT the per-scheduler scratch arena — that is slice-reset and would
     * be invalidated when this task sleeps; this one lives with the task. */
    velo_arena_t locals_arena;
    velo_lang_list_pool_t pool;
    velo_lang_array_pool_t array_pool;   /* Array storage blocks (T3) */
    velo_lang_struct_pool_t struct_pool; /* struct instances for this run */
    velo_lang_string_pool_t string_pool; /* string objects for this run */
    /* The LONG-LIVED strings (LL_COPY, LL_CONCAT): what a store the exit plan
     * keeps long-lived copies out of a pass or builds there; never rewound,
     * freed with the run. */
    velo_lang_string_pool_t ll_string_pool;
    /* The per-call LONG-LIVED strings of the live frames (vm_frame_t's
     * ll_mark): never rewound by a pass, adopted by the string pool at
     * each such frame's exit; what a fault leaves is freed with the run. */
    velo_lang_string_pool_t ll_frame_pool;
    /* The LONG-LIVED structs (LL_MAKE_STRUCT): the constructors a long-lived
     * store of a region root builds straight there (MM v4 T2); never
     * rewound, freed with the run. */
    velo_lang_struct_pool_t ll_struct_pool;
    /* The live frames' per-call long-lived structs, VM_LL_FRAME_STRUCT_POOLS
     * twin pools, one per frame index, allocated at the first (vm_frame.inc);
     * never rewound, adopted by struct_pool at each frame's exit. A struct
     * keeps its twin as owner, so the COW owner test accepts the array. */
    velo_lang_struct_pool_t *ll_frame_structs;
    velo_lang_dict_pool_t dict_pool;     /* dict objects for this run */
    velo_lang_set_pool_t set_pool;       /* set objects for this run */
    velo_chan_pool_t chan_pool;          /* channel objects for this run */
    velo_lang_emit_ctx_t emit_ctx;       /* Emit host + envelopes (GI 7a) */
    velo_lang_range_pool_t range_pool;   /* range objects for this run */
    velo_lang_file_pool_t file_pool;     /* File handles for this run */
    velo_lang_socket_pool_t socket_pool; /* Socket handles for this run */
    velo_lang_future_pool_t futures; /* spawn result futures (await lowering) */
    /* Request channels: this task's in-flight `ask` and the
     * replies its request-channel `recv`s owe. Per-INSTANCE private state
     * like the futures pool, settled by vm_state_fini on every exit edge —
     * an owed reply is FAILED there, so its asker faults rather than
     * parking forever. */
    velo_lang_reqstate_t rq;
    /* The served Dict op this task parked on (the SERVED opcode's phase):
     * NULL = not posted, else the request's future, this state's one
     * reference. Released when the op completes, and by a cancel or a
     * teardown that abandons the park (the owner answers into a future
     * nobody reads, freed at its last release). */
    velo_future_t *served;
    /* When a CHAN_RECV parks (VM_OUTCOME_CHAN_RECV), the channel's wake future
     * the task will velo_future_await. Owned by the channel, not this state. */
    velo_future_t *recv_future;
    /* The File job this task parked on (VM_OUTCOME_FILE_JOB): its opcode's
     * re-run collects that job rather than staging again. Cleared when the
     * opcode completes and when a cancel or a cut abandons the park, so a
     * job a cancelled park left out is settled, never taken for this one. */
    velo_future_t *file_wait;
    /* An offload row's call at a park site (velo/lang/cgoffload.h): begun
     * on the CALL_NATIVE's first run, read on its re-run, ended then or by
     * a cancel that abandons the park. */
    velo_lang_offload_slot_t oslot;
    /* When a runtime="complex" EXTERN_CALL parks (VM_OUTCOME_EXTERN_WAIT,
     * S6b): the dispatched job's completion future (this state holds the
     * CALLER's reference; the job holds its own) and the opaque job the
     * result is consumed from. Non-NULL exactly while one dispatch is in
     * flight — the VM is sequential, so a non-NULL future at an
     * EXTERN_CALL entry always means "resuming this same parked call".
     * If the task dies mid-flight (cancelled), both LEAK deliberately:
     * the tier thread may still be inside the C call and writes the
     * job's buffers on its way out — freeing here is a use-after-free
     * (the async-terminate give-up posture). */
    velo_future_t *extern_future;
    void *extern_job;
    /* Remaining bounded-block budget for the extern park, written by
     * vm_domain_deadline_expired at the park (chan_wait_ms's twin — a
     * separate slot because a select can hold recv_future while an
     * EXTERN_CALL runs in an arm). 0 = park unbounded. */
    uint32_t extern_wait_ms;
    /* A NO-PARK context (the __str__/dunder sub-VMs and generators): a
     * runtime="complex" dispatch is REFUSED here BEFORE it happens (the
     * Blocker-2 fence). These contexts reject every park outcome with
     * "may not suspend" — but EXTERN_WAIT would be rejected only AFTER
     * the job had already been posted with a borrowed str pointer into
     * pools the rejection then frees: the tier thread ffi_calls on freed
     * memory (review-reproduced 5/5). The fence must run pre-dispatch,
     * which only this flag can do. */
    bool no_park;
    /* The macro purity boundary's RUNTIME BACKSTOP (DEC-MACRO-7 point 3):
     * the program's compile_time, copied by vm_state_init, so every VM over
     * a macro sub-program carries it. Each operation that reaches outside
     * the program refuses under it, pre-dispatch (VM_COMPILE_TIME_REFUSE):
     * an @extern, a registry row velo_lang_native_compile_time_ok refuses,
     * print, file, socket and TLS IO, a sleep, a spawn. The static walk
     * (macro_purity_violation) cannot see a dunder an operator reaches. */
    bool compile_time;
    /* A parallel comprehension chunk's result List (vm_par.inc), written in
     * place by every chunk: COW_LOCAL leaves this one foreign List shared.
     * NULL everywhere else. */
    const void *par_out;
    /* THE DEBUGGER'S RESUME POINT, +1 (0 = none; D0 slice 2). Written when a
     * breakpoint pauses this task, consumed by the VELO_OP_BREAK arm at that
     * EXACT instruction index — which then runs the displaced instruction
     * instead of stopping a second time at the stop it has already served.
     *
     * PER-TASK, not per-session, because two tasks may be stopped at the same
     * patched site in the same shared chunk and each has its own resume to
     * make. Keyed on the pc for the same reason a bare bool would not do: a
     * bool set at one site and consumed at another is a silently swallowed
     * stop. (The remaining hole — clearing a breakpoint UNDER a stopped task,
     * so nothing ever consumes the record — is closed at the other end:
     * velo_lang_debug_break_clear_all refuses while a task is stopped.) */
    size_t dbg_resume_at1;
    /* Remaining budget (ms) for a CHAN_RECV park inside a BOUNDED block; 0 =
     * park unbounded. Written by vm_domain_deadline_expired at the park. */
    uint32_t chan_wait_ms;
    /* When an IO op parks (VM_OUTCOME_IO_WAIT), the fd to wait on + the
     * readiness direction (VELO_IO_READ for reads/accept/recv, VELO_IO_WRITE
     * for writes). */
    int io_fd;
    int io_events;
    /* A timed sock_read's absolute deadline, 0 = no active
     * per-call IO deadline. The SAME "store an absolute deadline, re-derive
     * the remaining budget from the wall clock on every resume" idiom
     * select_deadline_ns uses below, and for the identical reason: the VM has
     * no task-header access inside vm_run_until_suspend, so it cannot read
     * velo_task_timed_out on resume to tell a timer-fired wake from an
     * fd-ready one -- it does not need to, since it re-polls the fd AND
     * re-checks this deadline every time regardless of which one actually
     * woke the task. Set once by VELO_OP_SOCK_READ's first not-yet-ready poll
     * (when its has-timeout bit is set), cleared back to 0 the moment that
     * same opcode resolves (success, fault, or the timeout IoError value) --
     * ONLY that opcode ever writes it, so it is never stale for an unrelated
     * IO_WAIT elsewhere in the same task. */
    uint64_t io_deadline_ns;
    /* A sock_write's absolute deadline (UINT64_MAX for `timeout=None`) -- the
     * write twin of io_deadline_ns just above, kept as a SEPARATE field rather
     * than shared: a task can hold both a timed sock_read and a sock_write
     * (two different call sites, never concurrent within one task, but each
     * opcode arms/clears only its OWN field, matching the C backend's
     * separate velo__read_deadline/velo__write_deadline struct members).
     * Set once by VELO_OP_SOCK_WRITE's first entry, cleared
     * back to 0 the moment that opcode resolves (success, fault, or the
     * timeout IoError value). */
    uint64_t io_write_deadline_ns;
    /* Bytes of the CURRENT VELO_OP_SOCK_WRITE's `data` already sent, across
     * however many not-yet-writable re-entries it takes -- unlike SOCK_READ
     * (one read attempt, partial return, no offset to track), a write must
     * send every byte before it may report success, so a partial write(2)
     * on one re-entry must resume from where the last one left off rather
     * than resending already-sent bytes. Cleared to 0 the moment the opcode
     * resolves, the same lifecycle io_write_deadline_ns has. */
    int64_t io_write_off;
    /* A timed `read_tls`/`write_tls`/`handshake_tls`'s
     * absolute deadline --
     * the TLS twin of io_deadline_ns/io_write_deadline_ns above, kept as a
     * SEPARATE field for the identical reason: a task could in principle
     * hold a timed sock_read/sock_write AND a timed TLS op (different call
     * sites, never concurrent within one task -- VELO_OP_TLS_STEP is the
     * only opcode that ever arms or reads it). UNLIKE the plain-socket pair,
     * ONE field serves BOTH directions: a TLS step can ask to wait on EITHER
     * VELO_IO_READ or VELO_IO_WRITE from one re-entry to the next (a
     * renegotiation mid-read, say), so the deadline bounds the WHOLE call
     * regardless of which direction the step names at any given re-entry --
     * io_active_deadline_ns (below) does not need to know which. Set once by
     * VELO_OP_TLS_STEP's first not-yet-done step (when its has-timeout bit is
     * set), cleared back to 0 the moment that same opcode resolves (DONE, a
     * TlsError, or the timeout TlsError value). */
    uint64_t io_tls_deadline_ns;
    /* The pending Socket of the VELO_OP_SOCK_CONNECT this VM is parked in,
     * NULL otherwise: how a resume tells itself from a first entry. Its
     * deadline is io_deadline_ns. Owned by the socket pool, so a task torn
     * down mid-park needs nothing done here. */
    struct velo_lang_socket *io_connect;
    /* VM-5 `with Domain()` state. owner is the task that owns the nursery +
     * parks on its mailbox to join; NULL on the engine-free path, so a Domain
     * there is an error.
     *
     * Typed as the MESSAGING header, not the base, because a Domain owner needs
     * a mailbox by definition — and a SPAWNED child (which may now open its own
     * Domain) is initialised LIGHT and promoted at DOMAIN_OPEN, which
     * takes exactly this pointer. Holding the base would make that promotion a
     * cast whose correctness nothing checks. */
    velo_messaging_task_header_t *owner;
    /* THE SCOPE STACK: one entry per OPEN `with Domain()` block, innermost
     * LAST, so vm_scope_top() is the block a DOMAIN_* opcode is talking about.
     * NULL/0 until the first Domain opens, so a task that never opens one pays
     * nothing. Every scope is separately heap-allocated — see vm_scope_t on why
     * they cannot live in the array by value. */
    vm_scope_t **scopes;
    int nscopes;
    int scopes_cap;
    uint64_t
        select_deadline_ns; /* active select's absolute deadline; 0 = none */
    /* the fd of the select's `readable` arm that was polled NOT
     * ready on this pass (SELECT_READABLE[_TLS] records it), so SELECT_WAIT
     * parks on that fd as well as the mailbox (VM_OUTCOME_SELECT_IO).
     * select_io_pending is cleared by SELECT_ARM (a new select), consumed by
     * SELECT_WAIT and cleared when any arm fires, so it never outlives the
     * pass that set it. Zero-initialised = no readable arm pending. */
    bool select_io_pending;
    int select_io_fd;
    /* The wake future of the select's recv arm's channel when it was polled
     * EMPTY on this pass (SELECT_RECV records it; the channel owns it), so
     * SELECT_WAIT parks on it as well as the mailbox
     * (VM_OUTCOME_SELECT_FUTURE). Same lifetime rules as select_io_pending. */
    velo_future_t *select_recv_future;
    /* The statically-checked return-type kind of the task this vm_state runs
     * (baked into the chunk at compile time). Lets the task-result boundary
     * name a pool-borrowed / future / channel result from the STATIC type
     * rather than the runtime value tag (de-box Phase 4); always recorded
     * (the compiler requires recorded types). */
    velo_lang_type_kind_t entry_ret_kind;
    /* The entry task's full return type (borrowed from the checker's type
     * arena, alive across the run; recorded). Threads the
     * static element types into the spawned-child result deep-copy so it copies
     * the returned compound tag-free, not just by the top-level kind. */
    const velo_lang_type_t *entry_ret_type;
    /* THE GENERATOR FRAME FLOOR: nonzero while this
     * vm_state runs a generator instance's frame (gen_run) -- the depth of
     * the frames BELOW it, its consumer's. A return to the floor is the
     * instance's completion (frame_return), the GEN_YIELD spills the frame
     * above it into @c gen_running and pops it, and the checks that belong
     * to a resumed TASK (the cut, the escaping-result rule) are
     * skipped above it. 0 for a task's own frames -- a SPAWNED generator's
     * entry frame among them, which suspends in place for the spawn
     * harness. Saved and restored by each nested gen_run, so delegation
     * nests. A generator frame mints into this vm_state's own pools: no
     * vm_state aliases another's (the sub-VM-per-instance design did). */
    int gen_floor;
    /* The record whose frame sits at gen_floor (gen_run), or NULL. */
    struct velo_lang_gen *gen_running;
    /* The per-chunk FREE LISTS of released generator records (gen_record_put;
     * gen_mint takes from them): indexed by function-table entry, at most
     * VELO_GEN_FREE_MAX records each, freed at the fini. NULL until the first
     * release. Sized by the whole function table (~9 B per entry per vm_state
     * that ever releases a record), not by the generators: fine at today's
     * program sizes; a per-program generator ordinal would shrink it. */
    struct velo_lang_gen **gen_free;
    uint8_t *gen_nfree;
    /* Live GENERATOR instances this vm_state's own frames minted
     * (VELO_OP_GEN_MAKE), a singly linked pool the fini reaps -- every exit
     * edge out of a consuming loop releases its instance eagerly,
     * so what is left is a straggler (a fault mid-pull, a parked
     * task torn down). Bounded by the task's live loops. While a generator
     * frame runs (gen_run) this is the RUNNING instance's own children
     * (velo_lang_gen_t::kids), swapped in for the run. */
    struct velo_lang_gen *gens;
    /* How many instances @c gens links right now (the
     * process-wide high-water mark of this count is
     * velo_lang_vm_gen_pool_peak). */
    uint32_t n_gens;
    /* --trace-gen: the trace ordinal of the generator
     * instance whose frame is running (0 for a task's own frames; gen_run
     * sets it for the run) -- the `parent=` of every instance its body
     * mints lazily. */
    uint64_t gen_trace_inst;
    /* A GEN_YIELD's latched value, as the slot(s) the yield popped (one for
     * a bare element kind, the inline pair for a cell kind: the chunk's
     * gen_elem_kind says which) — read (and handed out directly) by the
     * consumer's GEN_NEXT before the frame runs again. Minted in this
     * vm_state's own pools (the generator frame runs on it), so it outlives
     * the instance. */
    int64_t gen_yield[2];
    /* Set by GEN_NEXT when a pull came back FAILED, cleared by the
     * GEN_TRY_FAIL that guards the loop's propagate block. A flag rather than
     * a stack discriminator on purpose: exhaustion pops the instance and
     * leaves nothing while a failure leaves the error value, so telling them
     * apart by stack SHAPE at the exit target would couple the exit path to
     * the loop body's layout. */
    bool gen_failed;
    /* THE CANCEL CHAIN's progress (lang_vm_cancel_chain):
     * VM_CCHAIN_NONE until the unwind first looks, RUNNING while the
     * landings execute (a file-I/O park inside one resumes HERE, never at
     * the head), DONE once it ran or was found to have nothing to run — so a
     * chain runs at most once per task. `cchain_faulted` records that a
     * landing faulted: the cancel loses (DEC-DC-4 (a)). */
    uint8_t cchain;
    bool cchain_faulted;
    /* THE MULTI-FRAME CURSOR: the frame depth the chain
     * stops at — 0 for a cancel (every frame runs its chain, top first),
     * the cut scope's open_depth for the CUT (only the callee frames
     * above it run theirs) — and whether the cursor sits BETWEEN frames
     * (the next step looks the next frame's head up, or joins a chainless
     * frame's open scopes and pops it: lang_vm_cchain_advance) rather than
     * inside a frame's landings (the next step resumes them in place). */
    int cchain_floor;
    bool cchain_between;
    /* Set when a CUT phase has finished: the next vm_run_until_suspend
     * faults the owner at its call site ("awaited task failed") exactly as
     * the cut always did, with the callee frames already run and popped. */
    bool cut_relabel;
    /* Set by a CANCEL_JOIN that met an UNUSABLE nursery:
     * the chain stops there, as on the give-up edge (DEC-DC-5 (a)). */
    bool cchain_unusable;
    /* The open scopes' children have been SIGNALLED on the way out:
     * by the cancel chain's entry sweep, or by
     * lang_vm_cleanup_join's first pass — whichever came first, so a resume
     * drains instead of re-signalling. Its own flag rather than `unwinding`,
     * because the chain sets `unwinding` (VELO_TASK_UNWIND_BEGIN) before the
     * cleanup join ever runs. */
    bool scopes_cancelled;
    /* The chain is running for a FAULT (docs/defer-on-cancel-design.md §10),
     * not a cancel: heads come from the chunks' fault_heads, the ORIGINAL
     * fault (`fault_status` / `fault_diag`, saved at entry) is the outcome
     * and is restored when the chain ends, and a landing's own fault is
     * dropped and the chain goes on (DEC-99-2). */
    bool cchain_fault;
    /* Outputs, finalised when execution completes (VM_OUTCOME_DONE). The
     * result is a CELL: a value crossing the task
     * boundary -- to the host, a parent's future, a generator's consumer --
     * widened by the entry's static return kind (a cell return as itself). */
    velo_lang_cell_t result;
    velo_error_code_t status;
    /* The original fault a fault-mode chain restores (cchain_fault). */
    velo_error_code_t fault_status;
    velo_lang_eval_diag_t diag;
    velo_lang_eval_diag_t fault_diag;
    /* The CARRIED slots SCOPE_CARRY records for the SCOPE_REWIND right
     * after it, which copies out the values it frees and mints them again
     * (escape.h's velo_lang_scope_carry_t). Empty except between those
     * instructions; `bytes` is a malloc'd copy only inside SCOPE_REWIND
     * (freed there, or by vm_state_fini). */
    struct {
        int32_t slot;
        char *bytes;
        size_t len;
        /* a carried future's cell, out of the future pool across the rewind */
        bool kept;
    } carry[VELO_LANG_SCOPE_MAX_CARRY];
    size_t ncarry;
} vm_state_t;

/* The TASK the running frame acts for: @p vm's owner -- except above a
 * generator frame floor (gen_run), where the frame is a
 * generator body's or a helper it called: no task there, exactly as on the
 * sub-VM per instance a generator ran on before (an owner-less vm_state),
 * so `set_priority` from such a helper still faults "has no task here" and
 * a Domain cannot open (both shapes decline natively). */
static inline velo_messaging_task_header_t *
vm_task_owner(const vm_state_t *vm)
{
    return vm->gen_floor > 0 ? NULL : vm->owner;
}

/* vm_state_t::cchain's values. CUT is the cut's phase:
 * the callee frames above the cut floor run their chains while the
 * task is NOT being cancelled — it goes on to fault at the call site. */
enum { VM_CCHAIN_NONE = 0, VM_CCHAIN_RUNNING, VM_CCHAIN_DONE, VM_CCHAIN_CUT };

/* A frame whose cancel chain has run (CANCEL_END), or which owes none: the
 * cursor joins its still-open scopes and pops it. */
#define VM_CCHAIN_RAN_PC ((size_t)-1)

/* One step's outcome: the chunk finished (check state->status), or it suspended
 * — on a `sleep` (park for *out_sleep_ms) or a Domain join (park on the mailbox
 * until a child reports). */
typedef enum {
    VM_OUTCOME_DONE,
    VM_OUTCOME_SLEEP,
    VM_OUTCOME_JOIN,
    VM_OUTCOME_AWAIT, /* parked on a pending future (mailbox wake, like JOIN) */
    VM_OUTCOME_IO_WAIT, /* parked on an fd read (VELO_TASK_IO_WAIT on io_fd) */
    VM_OUTCOME_RECV_TIMEOUT,  /* select park with a deadline (*out_sleep_ms) */
    VM_OUTCOME_SELECT_IO,     /* a select with a `readable` arm
                                 parks on its fd (io_fd/io_events) OR a mailbox
                                 message (a child's completion) OR, when
                                 *out_sleep_ms is nonzero, that deadline —
                                 velo__io_wait_receive, re-polling on wake */
    VM_OUTCOME_SELECT_FUTURE, /* a select with a recv arm parks on its
                                 channel's wake future (recv_future) OR a
                                 mailbox message OR, when *out_sleep_ms is
                                 nonzero, that deadline —
                                 velo_future_await_receive, re-polling */
    VM_OUTCOME_FILE_JOB,      /* parked on a File's offloaded job
                                 (vm->recv_future, velo/offload.h) */
    VM_OUTCOME_EXTERN_WAIT,   /* parked on a dispatched runtime= extern job's
                                 completion future (vm->extern_future; the
                                 FUTURE registry, so the S6a poll wakes it) */
    VM_OUTCOME_CHAN_RECV,     /* parked on a channel's wake future — an empty
                                 recv OR a full bounded send (vm->recv_future is
                                 the generic park-on-future slot) */
    VM_OUTCOME_YIELD,         /* a coop loop spent its tick budget: cooperative
                                 reschedule */
    VM_OUTCOME_GEN_YIELD,     /* a generator frame yielded a value (latched in
                                 gen_yield): gen_run's own run, or a spawned
                                 generator's harness, ever sees it — no run_fn
                                 enters a generator chunk otherwise. */
    VM_OUTCOME_CANCEL_END,    /* a frame's cancel chain reached
                                 its CANCEL_END — only the cancel driver runs
                                 landings, and it advances to the next frame. */
    VM_OUTCOME_CUT_UNWIND,    /* a cut whose callee frames
                                 owe a cancel chain — vm_run_step runs the CUT
                                 phase, then the owner faults at its call site.
                                 Never seen by a run_fn. */
    VM_OUTCOME_PAUSE /* a debugger breakpoint stopped this task (D0 slice 2):
                        park on the debugger-owned future the session mints,
                        and `continue` is a velo_promise_fulfill on it. Needs
                        no new task state, no new signal and no new registry —
                        a future park is already in the terminate cancel set
                        and in all three scheduler finalizers, which is the
                        whole reason DEC-D0-STOP could be a mechanism rather
                        than an epic (docs/debugger-core.md §3.1). */
} vm_outcome_t;

/* A GENERATOR INSTANCE (DEC-568-4 (b);
 * docs/generators-design.md §4.2, §4.6): a RECORD, not a sub-VM. Its head is
 * the closure header (closure.h's three words: @c owner, @c layout,
 * @c fn), then the resume point, the operand span its last GEN_YIELD spilled,
 * its own live delegation instances and the trace record, then THE FRAME: the
 * locals block a called frame takes from the arena (frame_block_size), here
 * inside the record, so a resumed frame's `locals` points INTO it.
 *
 * A pull runs the frame on the CONSUMER's vm_state (gen_run): pushed above
 * the consumer's frames, the spilled span restored above the consumer's
 * operands; the GEN_YIELD spills the span back -- values AND their lane
 * stamps, a cell its two slots -- and pops the frame. What survives a
 * suspension is therefore exactly the frame (its locals, the compiler-hidden
 * slots among them: the handle copy, match subject temps, scope marks)
 * plus the span (the enclosing loops' cursors, a delegation's inner handle):
 * at a yield the generator frame is the TOP frame (every call its body made
 * has returned), the S0 assertion GEN_YIELD keeps.
 *
 * Owned by the minting vm_state's `gens` pool -- a task's own, or, while a
 * generator body runs, the running instance's @c kids (gen_run swaps them),
 * so a delegation's inner instance belongs to its outer one. Released to the
 * owner's per-chunk FREE LIST at every exit edge (gen_release; never
 * pool-arena retained, which would regress p21); a straggler -- a fault
 * mid-pull, a torn-down task -- is reaped at the fini. The internal value
 * kind VELO_LANG_GEN / VELO_VM_KIND_GEN: never a user value. */
typedef struct velo_lang_gen {
    /* The minting vm_state: the free list the record returns to. MUST be
     * first (the closure header's `owner` word). */
    struct vm_state_s *owner;
    /* The generator FRAME's layout (velo_chunk_t::gen_frame_layout): one
     * field per local row, interned once per generator chunk in the
     * program's layout table -- what the record's locals hold. RESERVED:
     * only the mint's assert reads it today; it is the closure-header word
     * a first-class Gen[T] crossing (DEC-ITER-6) will copy by. */
    const velo_lang_struct_layout_t *layout;
    velo_lang_fn_t fn; /* the generator's function-table index */
    /* The pool's link (the minting vm_state's gens, or a parent record's
     * kids), or the free list's while @c free_listed. */
    struct velo_lang_gen *next;
    /* THIS instance's live delegation instances (the inner instances its
     * body minted), newest first -- its gens pool, swapped in while its
     * frame runs. Empty at every completion and every exit edge but a
     * fault's. */
    struct velo_lang_gen *kids;
    uint32_t nkids;
    uint32_t nstack;    /* operand slots spilled at the last yield */
    uint32_t spill_cap; /* capacity of spill[] / spill_stamps[] */
    bool done;          /* completed (exhausted / failed): never resumed */
    bool free_listed;   /* on its owner's free list (a stale handle's tell) */
    size_t pc; /* the resume point: past its last GEN_YIELD; 0 = unpulled */
    int64_t *spill;        /* the spilled operand span, bottom first */
    uint8_t *spill_stamps; /* their lane stamps (Debug; NULL in Release) */
    int64_t *locals;       /* the frame's locals: inside @c block */
    velo_gen_trace_t tr;   /* --trace-gen; zero = untraced */
    /* The frame block (frame_block_size of the chunk): written bitmap,
     * locals, scope marks, Debug lane. */
    int64_t block[];
} velo_lang_gen_t;

_Static_assert(offsetof(velo_lang_gen_t, owner) ==
                       offsetof(struct velo_lang_closure, owner) &&
                   offsetof(velo_lang_gen_t, layout) ==
                       offsetof(struct velo_lang_closure, layout) &&
                   offsetof(velo_lang_gen_t, fn) ==
                       offsetof(struct velo_lang_closure, fn),
               "a generator record opens with the closure header's three "
               "words (closure.h), in its order");
_Static_assert(offsetof(velo_lang_gen_t, block) <= 136,
               "a generator record's header stays small (gitea #568 S6: "
               "~240 B per suspended instance; a sub-VM was ~68 KB)");

/* --trace-gen: write @p g's `free why=@p why` -- after its
 * still-live delegation instances' (the inner instances its own body
 * minted), innermost first, since an instance's end ends every level it is
 * still pulling. A no-op on an untraced or already-freed record, so every
 * path that may end an instance calls it. The native twin is the emitted
 * `velo_gen_<g>___I___tclose` (codegen_async_gen.c). Never called on a record
 * whose pool gen_run / gen_close has swapped in (its @c kids would be
 * stale): no such path ends the instance it is running. */
static void
gen_trace_close(velo_lang_gen_t *g, int why)
{
    if (g->tr.inst == 0 || g->tr.freed) {
        return;
    }
    if (!g->done) {
        for (velo_lang_gen_t *c = g->kids; c != NULL; c = c->next) {
            gen_trace_close(c, why);
        }
    }
    velo_gen_trace_free(&g->tr, why);
}

/* Context of the VM's render-ops record (velo_lang_render_ops_t;
 * vm_render_open): a struct is stringified by running its `__str__`
 * method synchronously in a fresh sub-VM (see vm_render_struct). Carries the
 * program's function table (to find the method) plus a fault slot the
 * OP_PRINT / CALL_NATIVE site drains after the render. Lives on that site's
 * stack frame for the duration of one render. */
typedef struct {
    const velo_lang_program_t *program;
    velo_error_code_t err;
    /* The opening VM's call depth: a dunder's sub-VM counts its frames from
     * here (vm_state_t::depth_base). */
    size_t depth;
    /* The fault's message, and where the dunder's own sub-VM faulted:
     * zero line = it carried no position, so the enclosing statement
     * is blamed instead (vm_sub_fault_propagate). Its `error` is NOT read:
     * `err` above is the fault's code. */
    velo_lang_eval_diag_t fault;
} vm_render_ctx_t;

/* vm_par.inc: a par_fill CALL's chunks on several cores. */
static bool vm_par_call(const velo_lang_program_t *program,
                        const velo_lang_function_t *callee, const int64_t *args,
                        const uint8_t *stamps, size_t depth,
                        velo_lang_eval_diag_t *fault);
static bool vm_render_struct(void *vctx, velo_lang_render_sink_t *out,
                             const velo_lang_render_desc_t *d, const void *obj);
static bool vm_render_enum(void *vctx, velo_lang_render_sink_t *out,
                           const velo_lang_render_desc_t *d, int64_t v);
static const char *vm_render_obj_name(void *vctx, const void *obj,
                                      uint32_t *len);
static bool vm_render_faulted(const void *vctx);
static void vm_render_run(vm_render_ctx_t *rctx, const velo_lang_function_t *fn,
                          velo_lang_type_kind_t self_kind,
                          velo_lang_value_t self, velo_lang_render_sink_t *out);
/* The derived-dunder short-circuits (defined after the keyed
 * callbacks, read by vm_call_dunder and the CALL_METHOD arm). */
static bool fn_is_derived_dunder(const velo_lang_function_t *fn);
static bool vm_struct_carried(const struct velo_lang_struct *s);
static const velo_lang_function_t *
vm_method_fn(const velo_lang_program_t *program, const velo_ast_node_t *decl,
             const char *name, size_t name_len);
static bool vm_derived_eq(vm_render_ctx_t *rctx,
                          const struct velo_lang_struct *a,
                          const struct velo_lang_struct *b);
static int64_t vm_derived_hash(vm_render_ctx_t *rctx,
                               const struct velo_lang_struct *s);
static bool vm_derived_method_call(vm_render_ctx_t *rctx,
                                   const velo_lang_function_t *fn,
                                   const struct velo_lang_struct *self,
                                   const struct velo_lang_struct *other,
                                   velo_lang_string_pool_t *pool,
                                   velo_lang_value_t *out);

/* Context for a keyed container's struct `__hash__`/`__eq__`:
 * a struct element's dunder runs synchronously in a fresh sub-VM (like
 * vm_render_struct), latching any fault/suspension here for the enclosing
 * opcode to drain. Mirrors vm_render_ctx_t. */
typedef struct {
    const velo_lang_program_t *program;
    velo_error_code_t err;
    size_t depth; /* see vm_render_ctx_t */
    /* The fault's message and position; see vm_render_ctx_t. */
    velo_lang_eval_diag_t fault;
} vm_keyed_ctx_t;

static bool vm_keyed_hash(void *vctx, int64_t slot, int64_t *out);
static bool vm_keyed_eq(void *vctx, int64_t stored, int64_t query, bool *out);

/* The render and keyed ops records, the sub-VM boundary. */
#include "velo/lang/vm_subvm.inc"

/* Frame locals, the slot codec and the push helpers. */
#include "velo/lang/vm_frame.inc"

/* The one concatenation of the @p n str slots at @p parts, minted in @p pool
 * (CONCAT_STR_N into the pass's pool, LL_CONCAT into the long-lived one);
 * NULL on OOM. */
static struct velo_lang_string *
vm_concat_slots(velo_lang_string_pool_t *pool, const int64_t *parts, size_t n)
{
    size_t total = 0;
    for (size_t i = 0; i < n; i++) {
        total += velo_lang_str_len(VM_SLOT_STR(parts[i]));
    }
    char *out = NULL;
    struct velo_lang_string *s = velo_lang_string_alloc(pool, total, &out);
    if (s == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        const struct velo_lang_string *p = VM_SLOT_STR(parts[i]);
        size_t len = velo_lang_str_len(p);
        memcpy(out, velo_lang_str_bytes(p), len);
        out += len;
    }
    return s;
}

/* A spawned child: a VM-task running one task's chunk with bound args. It is a
 * real resumable task — it may `sleep`, park on a channel or an fd, and
 * open its OWN `with Domain()` and spawn GRANDCHILDREN, which is
 * why its header is the MESSAGING one: a Domain owner joins on its mailbox.
 *
 * It is nevertheless initialised LIGHT and promoted at DOMAIN_OPEN — most
 * children never open a Domain, and the ring is kilobytes. The promotion is
 * self-inflicted and in-run_fn, per velo_task_promote_messaging's contract; the
 * mailbox STRUCT is embedded either way, so nothing is reallocated.
 *
 * lang_vm_child_run is defined below — it is mutually recursive with
 * vm_run_until_suspend via VELO_OP_SPAWN. */
typedef struct {
    velo_messaging_task_header_t header;
    vm_state_t vm;
    /* Fulfilled with the child's result on completion so an `await` yields it.
     * Borrowed — the parent's future pool owns it and joins every child before
     * it is freed. */
    velo_future_t *result_future;
    /* A SPAWNED generator collects at the spawn boundary: a task's result is
     * its whole List[T] (laziness is the for-in pull, not a cross-task
     * protocol). Minted (child-pool, possibly empty) at spawn when the
     * callee's chunk is the yield form; each GEN_YIELD outcome appends the
     * latch here — same vm, same pools, no copy — and the DONE path uses it
     * as the result. NULL for an ordinary child. */
    struct velo_lang_list *gen_acc;
    /* --trace-gen: a spawned generator's trace record and
     * its backend-neutral name (the callee chunk's, borrowed); minted at the
     * child's first run, closed at its finish. */
    velo_gen_trace_t gen_trace;
    const char *gen_trace_decl;
    /* An OWNER-child's cleanup state — a child that opened a Domain runs the
     * same cancel-and-join cleanup the top-level task does, and that cleanup
     * may park:
     *   - unwind_deadline: the cleanup-wait budget, stamped by
     *     velo_task_unwind_park on the FIRST suspension so it bounds total
     *     WAITING rather than each individual wait (lang_vm_task_t's twin);
     *   - cancelled: this child was TERMINATED rather than run to completion,
     * so its result future must be BROKEN, not fulfilled with the zeroed result
     *     an `await` would otherwise read as a silent 0.
     *
     * There is deliberately no `abandoned` twin. The top-level task needs one
     * because its CALLER (velo_lang_vm_run) does a belt-and-braces fini it must
     * be told to skip; a child has no such caller, so on the give-up edge the
     * never-dropped reference IS the whole mechanism, and a flag nobody reads
     * would only look like state. */
    uint64_t unwind_deadline;
    bool cancelled;
    /* The `spawn` that made this child (the chunk's row, program lifetime):
     * the callee's name and the spawn's line, read when the child faults to
     * say WHICH child failed at its Domain's join, and carried in its failed
     * future. Never NULL once spawned. */
    const velo_lang_spawn_site_t *site;
} lang_vm_child_t;

static velo_task_status_t lang_vm_child_run(velo_task_header_t *self);
static uint32_t io_deadline_remaining_ms(uint64_t deadline_ns);

/* The scope stack and vm_state_init. */
#include "velo/lang/vm_scope.inc"

/* Copy-on-write and the deep and shallow copies. */
#include "velo/lang/vm_cow.inc"

/* Release the nursery (if a Domain is still open on the error/terminate paths),
 * the growable operand/frame buffers, the per-task locals arena, and the list
 * pool. Idempotent (called at DONE, in velo_lang_vm_run cleanup, and on
 * TERMINATE): free(NULL) / velo_arena_fini / pool_free all no-op the 2nd time.
 */
static void gen_record_drop(velo_lang_gen_t *g);
static void gen_free_lists_fini(vm_state_t *vm);

static void
vm_state_fini(vm_state_t *vm)
{
    for (size_t i = 0; i < vm->ncarry; i++) {
        free(vm->carry[i].bytes);
    }
    vm->ncarry = 0;
    velo_lang_offload_abandon(&vm->oslot); /* a park torn down */
    if (vm->served != NULL) {
        velo_future_release(vm->served); /* a served op torn down parked */
        vm->served = NULL;
    }
    if (vm->extern_future != NULL) {
        /* Torn down while parked on a dispatched complex extern — the
         * child-cancel edge (an owner's Domain deadline cancels a child
         * whose EXTERN_WAIT never resumes; review-measured as a 928-byte
         * LSan pair, the job + its future — 760 + 168, re-measured
         * 2026-08-23; the 920 recorded here earlier was wrong). The R1
         * abandon contract, verbatim: drop the caller's two references;
         * the job cannot be cancelled and survives on its own until the
         * raw call returns. Safe against the tier thread by the same
         * discipline as the deadline abandon — the deep-copied str args
         * mean the job borrows nothing from the pools freed below. */
        velo_lang_extern_dispatch_abandon(vm->extern_job, vm->extern_future);
        vm->extern_future = NULL;
        vm->extern_job = NULL;
    }
    if (vm->nscopes > 0) {
        /* DISOWN the children, then release the registry slot. Cancelling and
         * JOINING them belongs to the exiting TASK (lang_vm_cleanup_join),
         * which can park; this function cannot, and a fini alone does not join
         * them.
         *
         * Only a task with an OWNER can hold a live nursery: DOMAIN_OPEN
         * refuses without one and vm_state_init memsets, so the generator and
         * dunder sub-VMs, the OP_SPAWN failure unwinds and the engine-less sync
         * path are nursery-free by construction. Two vm_states now have an
         * owner — the top-level task's and a SPAWNED CHILD's —
         * and every exit edge of both runs the cleanup join before arriving
         * here. So the branch is DEAD for every caller today; it was measured
         * so (an abort() in it survived the whole suite) when only the
         * top-level task could own.
         *
         * A caller that does reach it has already abandoned its children, so
         * make that abandonment SAFE rather than silent. velo_nursery_fini
         * unregisters the owner and the registry recycles ids with no
         * generation counter, so a child still carrying this id would report
         * into whatever unrelated task lands in the slot next. Clearing the
         * back-links first is the same two lines the give-up edge takes, for
         * the same reason.
         *
         * EVERY open scope, innermost first, not just the innermost one: a task
         * can now hold several, and a scope left un-abandoned is
         * exactly the recycled-slot report this arm exists to prevent. */
        while (vm->nscopes > 0) {
            velo_nursery_abandon(&vm_scope_top(vm)->nursery);
            vm_scope_pop(vm);
        }
    }
    /* The scope array itself outlives the scopes; the loop above freed each
     * scope, this frees what held them. */
    free((void *)vm->scopes);
    vm->scopes = NULL;
    vm->scopes_cap = 0;
    velo_arena_fini(&vm->locals_arena);
    velo_memory_budget_free(vm->stack);
    vm->stack = NULL;
    velo_memory_budget_free(vm->stamps);
    vm->stamps = NULL;
    vm->stack_cap = 0;
    vm->sp = 0;
    velo_memory_budget_free(vm->frames);
    vm->frames = NULL;
    vm->frames_cap = 0;
    vm->nframes = 0;
    /* Reap generator instances FIRST (records, each holding
     * its own live delegation instances in its @c kids, released with it).
     * Every escape out of a consuming loop releases its instance eagerly;
     * a straggler (a fault mid-pull, or a parked
     * task torn down) is reaped here, then the free lists go. */
    while (vm->gens != NULL) {
        struct velo_lang_gen *g = vm->gens;
        vm->gens = g->next;
        vm->n_gens--;
        /* A straggler's trace ends here (--trace-gen; a no-op when an exit
         * edge already freed it). Native has no reaper: parity drops these
         * lines (docs/generators-design.md §3.2). */
        gen_trace_close(g, VELO_GEN_TRACE_WHY_TASK_END);
        gen_record_drop(g);
    }
    gen_free_lists_fini(vm);
    velo_lang_future_pool_free(&vm->futures);
    /* Fail what this task still owes and drop its in-flight ask.
     * Every task end reaches here — return, fault, cancel, the
     * scheduler-teardown unwind — which is the obligation's whole contract. */
    velo_lang_reqstate_fini(&vm->rq);
    velo_lang_list_pool_free(&vm->pool);
    velo_lang_array_pool_free(&vm->array_pool);
    velo_lang_struct_pool_free(&vm->struct_pool);
    velo_lang_string_pool_free(&vm->string_pool);
    velo_lang_string_pool_free(&vm->ll_string_pool);
    velo_lang_string_pool_free(&vm->ll_frame_pool);
    velo_lang_struct_pool_free(&vm->ll_struct_pool);
    vm_ll_frame_structs_free(vm);
    velo_lang_dict_pool_free(&vm->dict_pool);
    velo_lang_set_pool_free(&vm->set_pool);
    /* Emit envelopes and the host's registry slot go first: by the
     * documented order the program's loops have quit (nothing fires the
     * stub any more), and an envelope names a chan the pool free below
     * would otherwise leave dangling in it. */
    velo_lang_emit_ctx_fini(&vm->emit_ctx);
    /* Freed after the nursery join above, so no child still borrows a channel
     * or a future. */
    velo_chan_pool_free(&vm->chan_pool);
    velo_lang_range_pool_free(&vm->range_pool);
    velo_lang_file_pool_free(&vm->file_pool);
    velo_lang_socket_pool_free(&vm->socket_pool);
}

/* THE SETTLE RELEASE of a spawned child (docs/async-terminate.md section
 * 9.1): run by the runtime at the child's last reference, once a settle has
 * proved nothing of the run can execute again, for a child torn down without
 * its finish (gated before its TERMINATE, or parked in its cleanup join).
 * vm_state_fini's owner-private half only: the frames, stack and locals
 * arena, the future pool and the value pools a grandchild may borrow, plus
 * the child's reference on its result future, each idempotent. Never the
 * scopes, channels, files, sockets or the reply obligations: those reach
 * registries and other tasks, which a teardown may still read. */
static void
lang_vm_child_settle(velo_task_header_t *self)
{
    lang_vm_child_t *ch = VELO_CONTAINER_OF(self, lang_vm_child_t, header.base);
    vm_state_t *vm = &ch->vm;
    /* The child's own reference on its result future, unsettled: a release
     * without a resolve wakes nobody. */
    if (ch->result_future != NULL) {
        velo_future_release(ch->result_future);
        ch->result_future = NULL;
    }
    velo_arena_fini(&vm->locals_arena);
    velo_memory_budget_free(vm->stack);
    vm->stack = NULL;
    velo_memory_budget_free(vm->stamps);
    vm->stamps = NULL;
    vm->stack_cap = 0;
    vm->sp = 0;
    velo_memory_budget_free(vm->frames);
    vm->frames = NULL;
    vm->frames_cap = 0;
    vm->nframes = 0;
    velo_lang_future_pool_free(&vm->futures);
    velo_lang_list_pool_free(&vm->pool);
    velo_lang_array_pool_free(&vm->array_pool);
    velo_lang_struct_pool_free(&vm->struct_pool);
    velo_lang_string_pool_free(&vm->string_pool);
    velo_lang_string_pool_free(&vm->ll_string_pool);
    velo_lang_string_pool_free(&vm->ll_frame_pool);
    velo_lang_struct_pool_free(&vm->ll_struct_pool);
    vm_ll_frame_structs_free(vm);
    velo_lang_dict_pool_free(&vm->dict_pool);
    velo_lang_set_pool_free(&vm->set_pool);
    velo_lang_range_pool_free(&vm->range_pool);
}

/* Structural equality by static kind. */
#include "velo/lang/vm_eq.inc"

/* Generator instances. */
#include "velo/lang/vm_gen.inc"

/* THE ONE READING of a velo_lang_array_store_t. Both element-
 * store opcodes (SETINDEX's Array arm and TENSOR_INDEX_SET) call it, so the
 * code and the wording of a refused store cannot drift between them; the
 * POSITION comes from the instruction, as it does for every other fault here.
 *
 * The message names WHICH non-finite was trapped, because on the VM a message
 * channel exists and "your program stored a NaN" is the whole point of the
 * guard. Natively there is no such channel and the error CODE carries it —
 * which is why the trap has a code of its own rather than reusing
 * VELO_ERROR_LANG_RUNTIME.
 *
 * @return VELO_SUCCESS for a store that happened; @p msg is then untouched. */
static velo_error_code_t
array_store_report(velo_lang_array_store_t st, char *msg, size_t msgcap)
{
    switch (st) {
    case VELO_LANG_ARRAY_STORE_OK:
        return VELO_SUCCESS;
    case VELO_LANG_ARRAY_STORE_NAN:
    case VELO_LANG_ARRAY_STORE_INF:
        vm_fault_text(msg, msgcap,
                      st == VELO_LANG_ARRAY_STORE_NAN
                          ? VELO_LANG_FAULT_TENSOR_TRAP_NAN
                          : VELO_LANG_FAULT_TENSOR_TRAP_INF);
        return VELO_ERROR_TRAP_NUMERIC;
    case VELO_LANG_ARRAY_STORE_RANGE:
    default:
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_INDEX_RANGE);
        return VELO_ERROR_LANG_RUNTIME;
    }
}

/* THE ONE READING of a velo_tensor_kern_t — the kernel twin of
 * array_store_report above, and deliberately its shape: all four kernel
 * opcodes call it, so a trapped element reported from `a * b` and one reported
 * from `t[i] = v` carry the same code and the same wording.
 *
 * The message says "element" rather than naming the kernel because the POSITION
 * already names the statement, and both backends agree the granularity is the
 * statement (T2b).
 *
 * @return VELO_SUCCESS when the kernel completed; @p msg is then untouched. */
static velo_error_code_t
tensor_kern_report(velo_tensor_kern_t st, char *msg, size_t msgcap)
{
    switch (st) {
    case VELO_TENSOR_KERN_OK:
        return VELO_SUCCESS;
    case VELO_TENSOR_KERN_NAN:
    case VELO_TENSOR_KERN_INF:
        vm_fault_text(msg, msgcap,
                      st == VELO_TENSOR_KERN_NAN
                          ? VELO_LANG_FAULT_TENSOR_TRAP_NAN
                          : VELO_LANG_FAULT_TENSOR_TRAP_INF);
        return VELO_ERROR_TRAP_NUMERIC;
    case VELO_TENSOR_KERN_INDEX:
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_INDEX_RANGE);
        return VELO_ERROR_LANG_RUNTIME;
    case VELO_TENSOR_KERN_EMPTY:
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_TENSOR_EMPTY);
        return VELO_ERROR_LANG_RUNTIME;
    case VELO_TENSOR_KERN_K_RANGE:
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_TENSOR_TOP_K_RANGE);
        return VELO_ERROR_LANG_RUNTIME;
    case VELO_TENSOR_KERN_DIVZERO:
        /* THE SCALAR OPERATOR'S OWN WORDING AND CODE: the same
         * `VELO_ERROR_LANG_RUNTIME` + "division by zero" VELO_OP_DIV_FLOAT
         * raises, because it IS the same fault — one operator, one answer,
         * whether its operands are `float`s or `F32` elements. */
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_DIV_ZERO);
        return VELO_ERROR_LANG_RUNTIME;
    case VELO_TENSOR_KERN_MODZERO:
        /* `%`'s own scalar wording, for the same reason. */
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_MOD_ZERO);
        return VELO_ERROR_LANG_RUNTIME;
    case VELO_TENSOR_KERN_SHAPE:
    default:
        /* Reachable from TWO program shapes, both the half of a shape rule
         * the compiler cannot see: two DYNAMIC `Array[T]` operands whose
         * run-time lengths differ (DEC-4-FAULT-SEAM), and
         * a RUN-TIME `axis=` value outside
         * `0..rank-1` on `sum(axis=)`/`mean(axis=)` (a literal one out of
         * range is a compile error, `check_tensor_kernel`). Every other
         * disagreement is a compile error. */
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_TENSOR_SHAPE);
        return VELO_ERROR_LANG_RUNTIME;
    }
}

/* `IoError{path: "", code}` for a raw socket op (sock_read/sock_write):
 * unlike connect/listen there is no "address attempted" to
 * report against an ALREADY-OPEN socket, so the path field is always the
 * empty string (mirrors cgsock.h's per-program velo_cgsock_read_eu/_write_eu
 * wrappers on the native side). Used at both the generic CALL_NATIVE
 * eu-construction (sock_write, VELO_NAT_RET_INT_EU_IO) and the dedicated
 * VELO_OP_SOCK_READ opcode below (which parks, so it cannot go through
 * CALL_NATIVE at all). @p chunk's eu_ioerror decl must already be baked
 * (compiler.c) -- both call sites check that themselves before reaching
 * here. Returns false + sets *rcp/msg on OOM, matching CALL_NATIVE's own
 * OOM handling so both report identically. */
/* The layout a struct minted BY DECL at run time is stamped with:
 * the decl's non-generic layout the program interned eagerly
 * (compile_program). The VM's five native error mints -- `IoError`,
 * `ValueError`, `TlsError`, every one a non-generic decl named through
 * `chunk->sdecls` -- take it from here; NULL only on the program-less path
 * (velo_lang_vm_exec), which never reaches a native error mint. The mints
 * do not NULL-check the result: compile_program interns every non-generic
 * STRUCT_DECL EAGERLY, so a decl `sdecls` names is always in the table
 * (velo_lang_struct_new Debug-asserts it; a Release build would cr on a
 * missing entry -- that eager intern is the dependency). */
static const velo_lang_struct_layout_t *
vm_layout_of_decl(const vm_state_t *root, const velo_ast_node_t *decl)
{
    return root->program != NULL
               ? velo_lang_struct_layouts_find(&root->program->layouts, decl)
               : NULL;
}

/* A child's fault in its failed future: the detail, its settle, the child
 * line and the fault value (`await h ! TaskFault`). */
#include "velo/lang/vm_child_fault.inc"

/* A timed channel wait's expiry (CHAN_RECV_TIMED, CHAN_ASK_TIMED): the
 * `TimeoutError(waited)` cell, @p waited the timeout in ms, into @p out.
 * VELO_SUCCESS, else the fault's code with @p msg filled. */
static velo_error_code_t
vm_timeout_error_cell(vm_state_t *root, const velo_chunk_t *chunk,
                      int64_t waited, velo_lang_cell_t *out, char *msg,
                      size_t msgsz)
{
    if (chunk->eu_timeouterror < 0) {
        snprintf(msg, msgsz, "a channel wait timed out");
        return VELO_ERROR_LANG_RUNTIME;
    }
    struct velo_lang_struct *e = velo_lang_struct_new(
        &root->struct_pool,
        vm_layout_of_decl(root, chunk->sdecls[chunk->eu_timeouterror]));
    if (e == NULL) {
        vm_fault_text(msg, msgsz, VELO_LANG_FAULT_OOM);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_lang_struct_set_cell(
        e, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(waited)));
    *out = velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(e));
    return VELO_SUCCESS;
}

/* A timed channel wait about to park at @p now, before its deadline
 * (vm->io_deadline_ns): bound the park to the nearer of that deadline,
 * rounded up so a wake never comes early, and an enclosing Domain's
 * (vm->chan_wait_ms, 0 = none). None (UINT64_MAX) adds no bound. */
static void
vm_chan_wait_bound(vm_state_t *vm, uint64_t now)
{
    if (vm->io_deadline_ns == UINT64_MAX) {
        return;
    }
    uint64_t own = (vm->io_deadline_ns - now + 999999ULL) / 1000000ULL;
    if (vm->chan_wait_ms == 0 || own < vm->chan_wait_ms) {
        vm->chan_wait_ms = (uint32_t)own;
    }
}

static bool
vm_sock_ioerror_at(vm_state_t *root, const velo_chunk_t *chunk,
                   velo_error_code_t orc, const char *path,
                   velo_lang_cell_t *out, velo_error_code_t *rcp, char *msg,
                   size_t msgcap)
{
    struct velo_lang_string *ps =
        velo_lang_string_new(&root->string_pool, path, strlen(path));
    if (ps == NULL) {
        *rcp = VELO_ERROR_OUT_OF_MEMORY;
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_OOM);
        return false;
    }
    struct velo_lang_struct *e = velo_lang_struct_new(
        &root->struct_pool,
        vm_layout_of_decl(root, chunk->sdecls[chunk->eu_ioerror]));
    if (e == NULL) {
        *rcp = VELO_ERROR_OUT_OF_MEMORY;
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_OOM);
        return false;
    }
    velo_lang_struct_set_cell(
        e, 0,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(ps)));
    velo_lang_struct_set_cell(
        e, 1, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int((int64_t)orc)));
    *out = velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(e));
    return true;
}

/* vm_sock_ioerror_at for an op with no address to report. */
static bool
vm_sock_ioerror(vm_state_t *root, const velo_chunk_t *chunk,
                velo_error_code_t orc, velo_lang_cell_t *out,
                velo_error_code_t *rcp, char *msg, size_t msgcap)
{
    return vm_sock_ioerror_at(root, chunk, orc, "", out, rcp, msg, msgcap);
}

/* `TlsError{msg, detail}` for a TLS op: @p what names the
 * operation that failed and @p detail supplies the detail text. TWO str
 * fields rather than the ambient `{path, code}` pair, because `TlsError` is
 * NOT ambient -- it is an ordinary `error struct` declared by stdlib/
 * tls.velo, so its shape is whatever that module says and both backends read
 * it from the same declaration.
 *
 * @p detail is an explicit PARAMETER, not always `velo_tls_error_string()`
 * read internally: a genuine TLS failure's
 * detail is the backend's own last message (the ONE caller below passes
 * exactly that), but a DEADLINE expiry
 * is not a backend failure at all -- nothing called into OpenSSL this step,
 * so `velo_tls_error_string()` would read a STALE message from whatever
 * earlier failure last set it (or an empty string). The timeout caller
 * passes `velo_tlslang_timeout_detail()` instead -- ONE fixed string shared
 * with the C backend's identical build (cgtls.h's own timeout builder) --
 * so a program's `TlsError` reads identically on both backends.
 *
 * The C backend's mirror is the emitted `velo_new_TlsError(arena, msg, detail)`
 * call in emit_async_tls_park (codegen_async_net.c); the two must build the
 * same two fields in the same order, which is what the codegen-parity cases
 * compare.
 *
 * @p chunk's eu_tlserror must already be baked (compiler.c) -- the ONE caller
 * checks that itself before reaching here, exactly as the SOCK_READ arm does.
 * Returns false + sets *rcp/msg on OOM. */
static bool
vm_tls_error(vm_state_t *root, const velo_chunk_t *chunk, const char *what,
             const char *detail, velo_lang_cell_t *out, velo_error_code_t *rcp,
             char *msg, size_t msgcap)
{
    struct velo_lang_string *ws =
        velo_lang_string_new(&root->string_pool, what, strlen(what));
    struct velo_lang_string *ds =
        velo_lang_string_new(&root->string_pool, detail, strlen(detail));
    struct velo_lang_struct *e =
        (ws != NULL && ds != NULL)
            ? velo_lang_struct_new(
                  &root->struct_pool,
                  vm_layout_of_decl(root, chunk->sdecls[chunk->eu_tlserror]))
            : NULL;
    if (e == NULL) {
        *rcp = VELO_ERROR_OUT_OF_MEMORY;
        vm_fault_text(msg, msgcap, VELO_LANG_FAULT_OOM);
        return false;
    }
    velo_lang_struct_set_cell(
        e, 0,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(ws)));
    velo_lang_struct_set_cell(
        e, 1,
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(ds)));
    *out = velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(e));
    return true;
}

/* THE DISPATCH SWITCH'S BODY LIVES IN FRAGMENTS. The 142
 * case labels' bodies are src/velo/lang/vm_ops_*.inc, #included INSIDE the
 * switch below, so they keep this function's locals and labels; the move was
 * mechanical (one helper aside: the keyed-ops span helper,
 * vm_keyed_open/vm_keyed_drain). They are grouped by the
 * RUNTIME LIBRARY an arm calls, not by spec family -- the spec
 * (include/velo/lang/vm_ops.spec) owns opcode NUMBERS, the fragments only
 * the bodies, and a case label's position in the switch is free:
 *
 *   scalar  the operand stack, typed int/float ops, EQ_REF/NE_REF, I2F/B2I
 *   str     the str/bytes library
 *   list    list + range, and the per-kind dispatchers whose fallback arm is
 *           the list: INDEX, SET_INDEX, SLICE, FOR_ITER, IN
 *   keyed   EVERY set/dict arm: the dict/set cases whole, and the set/dict
 *           ARM of FOR_ITER/INDEX/SET_INDEX/IN, re-included by VM_KEYED_ARM
 *   tensor  the Array/Tensor library
 *   struct  struct values, COW_LOCAL/COW_VALUE, EQ_VALUE
 *   chan    the channel library
 *   io      files, sockets, TLS, PRINT
 *   call    the call family, CALL_NATIVE and the FFI
 *   async   sleep/priority/coop, spawn, await, select, Domain scopes
 *   gen     lazy generators
 *   control jumps, scope marks, HALT, the debugger's BREAK
 *
 * VM_OP(NAME) is the case label and VM_NEXT the end of an instruction (the
 * dispatch switch's `break`): EVERY break that leaves the dispatch switch is
 * spelled VM_NEXT, so a bare `break` in a fragment always belongs to an
 * inner loop or switch, and a different dispatcher only redefines
 * these two. An arm that ends otherwise (`goto done`, `continue`, a
 * `return VM_OUTCOME_*`, `goto dispatch`) keeps that ending verbatim.
 *
 * TWO DISPATCHERS, chosen at compile time by
 * VELO_VM_COMPUTED_GOTO (CMake VELO_VM_DISPATCH, see src/CMakeLists.txt):
 *
 *   switch  (0, the reference) VM_OP is the case label, VM_NEXT the break.
 *           ISO C11; the only dispatcher on MSVC and on a compiler that is
 *           not GCC/clang.
 *   goto    (1, GCC/clang only) the SAME switch, unchanged, with every arm
 *           also carrying a label `vm_op_<NAME>` -- and VM_NEXT, instead of
 *           breaking to the loop top, runs the loop top's fast path inline
 *           and jumps through a label table to the next arm ("threaded"
 *           dispatch: one indirect jump per arm, which the branch predictor
 *           learns per arm). Its slow path IS the loop top: when the
 *           operand stack needs growing, the frame ran off its chunk, or a
 *           macro's fuel is metered (g_velo_macro_fuel >= 0), VM_NEXT
 *           `continue`s exactly as the switch's break would, and an opcode
 *           outside the table enters the switch at `dispatch` (its default
 *           arm, "bad opcode"). Everything else -- the switch, every other
 *           ending, `dispatch` (the debugger's BREAK re-entry), a bare
 *           `break` -- is the switch dispatcher's own code, so a fragment
 *           means the same thing under both.
 *
 * The label table (in vm_run_until_suspend) is generated from vm_ops.spec,
 * THE opcode source: one `[VELO_OP_<NAME>] = &&vm_op_<NAME>` row per opcode,
 * so an opcode without an arm is an undefined label (a compile error) and the
 * numbering cannot drift; vm_goto_check.c compiles this file that way in
 * every GCC/clang build, so the guard holds on a switch build too. VM_NEXT's
 * `continue` is sound only because every VM_NEXT leaves the dispatch switch
 * itself -- never an inner loop or switch -- which S2 classified from the
 * clang AST and S3 re-derived (159 VM_NEXT breaks leave the dispatch switch,
 * the 32 bare breaks an inner one); a VM_NEXT moved into an inner loop would
 * break that loop under the switch and restart the dispatch loop under goto. */
#if !defined(VELO_VM_COMPUTED_GOTO)
#define VELO_VM_COMPUTED_GOTO 0
#endif
#if VELO_VM_COMPUTED_GOTO && !defined(__GNUC__)
#error "VELO_VM_COMPUTED_GOTO needs GCC or clang (labels as values)"
#endif
#if VELO_VM_COMPUTED_GOTO
#define VM_OP(NAME)                                                            \
    case VELO_OP_##NAME:                                                       \
        vm_op_##NAME:
/* Under -Wpedantic `goto *` is a GNU extension; the function that uses it
 * silences that one warning (see the push/pop around vm_run_until_suspend).
 * Several statements, and no do/while(0) wrapper (its `continue` must reach
 * the dispatch loop): VM_NEXT is only ever a statement of its own inside a
 * braced block, never the body of a brace-less if/else. */
#if defined(NDEBUG)
#define VM_NEXT                                                                \
    if (sp + VM_STACK_HEADROOM > stack_cap || pc >= chunk->count ||            \
        g_velo_macro_fuel >= 0) {                                              \
        continue;                                                              \
    }                                                                          \
    in = &chunk->code[pc++];                                                   \
    if (in->op >= VELO_OP_COUNT) {                                             \
        goto dispatch;                                                         \
    }                                                                          \
    goto *vm_op_labels[in->op]
#else
/* A Debug build runs the shadow-kind lane at the loop top before EVERY
 * instruction, so the direct threaded jump is taken only in
 * Release; `continue` is sound here for the reason the comment above gives
 * (every VM_NEXT leaves the dispatch switch itself). */
#define VM_NEXT continue
#endif
#else
#define VM_OP(NAME) case VELO_OP_##NAME:
#define VM_NEXT break
#endif
/* THE OPERAND MACROS the arm fragments read and write the slot stack through:
 * every push names the kind it pushes (the
 * lane's stamp, VM_STAMP_AT; nothing in Release), every pop reads by the
 * opcode's kind. A pointer kind's slot is the pointer (0 = None), a str's
 * its body (slot.h), a float its bits, a bool 0/1, a cell its inline pair.
 * The loop top (and the goto fast path) ensures VM_STACK_HEADROOM free
 * slots per instruction (defined above the dispatch macros). */
/* Re-read the dispatch loop's cached operand-stack, stamp-lane and frame
 * buffers from @c vm: after a growth, and after anything that RUNS bytecode
 * on this same vm_state -- a generator pull, collect or close (gen_run),
 * which may grow either array under the cached pointers. */
#define VM_RELOAD_BUFFERS()                                                    \
    do {                                                                       \
        stack = vm->stack;                                                     \
        stamps = vm->stamps;                                                   \
        stack_cap = vm->stack_cap;                                             \
        frames = vm->frames;                                                   \
    } while (0)
/* Reserve a callee frame's whole operand depth (vm_frame_need) above
 * @p floor, its stack_base-to-be, before the frame is pushed: an
 * out-of-memory faults the call, and nothing in the callee's body grows the
 * stack. */
#define VM_RESERVE_FRAME(ch, floor)                                            \
    do {                                                                       \
        int vm__need = (floor) + vm_frame_need(ch);                            \
        if (vm__need > stack_cap) {                                            \
            if (!vm_stack_reserve(vm, vm__need)) {                             \
                rc = VELO_ERROR_OUT_OF_MEMORY;                                 \
                goto done;                                                     \
            }                                                                  \
            VM_RELOAD_BUFFERS();                                               \
        }                                                                      \
    } while (0)
/* Hand the dispatch loop's cursors to @c vm before such a run: the run
 * pushes its frame at vm->nframes and its operands at vm->sp. */
#define VM_SYNC_FOR_GEN()                                                      \
    do {                                                                       \
        frames[nframes - 1].pc = pc;                                           \
        vm->sp = sp;                                                           \
        vm->nframes = nframes;                                                 \
    } while (0)
#define VM_PUSH_INT(v)                                                         \
    do {                                                                       \
        stack[sp] = (v);                                                       \
        VM_STAMP_AT(stamps, sp, VELO_LT_INT);                                  \
        sp++;                                                                  \
    } while (0)
#define VM_PUSH_BOOL(b)                                                        \
    do {                                                                       \
        stack[sp] = (b) ? 1 : 0;                                               \
        VM_STAMP_AT(stamps, sp, VELO_LT_BOOL);                                 \
        sp++;                                                                  \
    } while (0)
#define VM_PUSH_F64(d)                                                         \
    do {                                                                       \
        stack[sp] = VM_F64_SLOT(d);                                            \
        VM_STAMP_AT(stamps, sp, VELO_LT_FLOAT);                                \
        sp++;                                                                  \
    } while (0)
#define VM_PUSH_NONE()                                                         \
    do {                                                                       \
        stack[sp] = 0;                                                         \
        VM_STAMP_AT(stamps, sp, VELO_LT_NONE);                                 \
        sp++;                                                                  \
    } while (0)
#define VM_PUSH_PTR(k, p)                                                      \
    do {                                                                       \
        stack[sp] = VM_PTR_SLOT(p);                                            \
        VM_STAMP_AT(stamps, sp, (k));                                          \
        sp++;                                                                  \
    } while (0)
#define VM_PUSH_STR(s) VM_PUSH_PTR(VELO_LT_STRING, velo_lang_string_body(s))
#define VM_PUSH_BARE(k, v) vm_push_value(stack, stamps, &sp, (k), (v))
#define VM_PUSH_CELL(c) vm_push_cell(stack, stamps, &sp, (c))
#define VM_PUSH_CELL_AS(k, c) vm_push_cell_as(stack, stamps, &sp, (k), (c))
#define VM_PUSH_RESULT_AS(k, c) vm_push_result_as(stack, stamps, &sp, (k), (c))
#define VM_POP_INT() (stack[--sp])
#define VM_POP_BOOL() (stack[--sp] != 0)
#define VM_POP_F64() VM_SLOT_F64(stack[--sp])
#define VM_POP_PTR(T) VM_SLOT_PTR(T, stack[--sp])
#define VM_POP_STR() VM_SLOT_STR(stack[--sp])
/* The BARE value of static kind k at stack[i]. */
#define VM_BARE_AT(i, k) velo_lang_slot_value(stack[(i)], (k))
/* The CELL whose pair is stack[i], stack[i + 1], copied out. */
#define VM_CELL_AT(i) velo_lang_cell_load_inline(&stack[(i)])
/* The VIEW (DEC-72-S5-1) of the value of static kind k whose first slot is
 * stack[i]: a bare kind's value, a cell kind's borrowed pointer to its pair
 * (valid until those slots are written). */
#define VM_VIEW_AT(i, k)                                                       \
    (velo_lang_slot_is_cell(k)                                                 \
         ? velo_lang_cell_view((const velo_lang_cell_t *)&stack[(i)])          \
         : VM_BARE_AT((i), (k)))
/* Pop a BARE value of static kind k. */
#define VM_POP_BARE_INTO(k, v)                                                 \
    do {                                                                       \
        velo_lang_type_kind_t vm__pk = (k);                                    \
        sp -= 1;                                                               \
        (v) = VM_BARE_AT(sp, vm__pk);                                          \
    } while (0)
/* Pop a CELL (its pair). */
#define VM_POP_CELL_INTO(c)                                                    \
    do {                                                                       \
        sp -= 2;                                                               \
        (c) = VM_CELL_AT(sp);                                                  \
    } while (0)
/* Pop a value of static kind k as a CELL, whichever its width (a bare one
 * widened by k). */
#define VM_POP_AS_CELL_INTO(k, c)                                              \
    do {                                                                       \
        velo_lang_type_kind_t vm__pk = (k);                                    \
        if (velo_lang_slot_is_cell(vm__pk)) {                                  \
            VM_POP_CELL_INTO(c);                                               \
        } else {                                                               \
            sp -= 1;                                                           \
            (c) = velo_lang_cell_of_slot(stack[sp], vm__pk);                   \
        }                                                                      \
    } while (0)
/* The frame's locals pointer and their stamps move together. */
#define VM_SET_LOCALS(ch, l)                                                   \
    do {                                                                       \
        locals = (l);                                                          \
        lstamps = frame_lstamps((ch), (l));                                    \
    } while (0)
/* The selectors vm_ops_keyed.inc's arm sections are chosen by. */
#define VM_KEYED_ARM_FOR_ITER 1
#define VM_KEYED_ARM_INDEX 2
#define VM_KEYED_ARM_SET_INDEX 3
#define VM_KEYED_ARM_IN 4

/* The chain head keyed for a frame suspended at @p pc in @p ch, or
 * VELO_CANCEL_HEAD_END; @p *found says whether the pc was keyed at all. */
static uint32_t
vm_cancel_head_at(const velo_chunk_t *ch, size_t pc, bool *found)
{
    size_t lo = 0;
    size_t hi = ch->ncancel_heads;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if ((size_t)ch->cancel_heads[mid].resume_pc < pc) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    *found =
        lo < ch->ncancel_heads && (size_t)ch->cancel_heads[lo].resume_pc == pc;
    return *found ? ch->cancel_heads[lo].landing_pc : VELO_CANCEL_HEAD_END;
}

/* The chain head frame @p f owes when the cursor reaches it:
 * the head its saved pc keys — a park's resume pc for the frame that
 * was suspended, the pc past its CALL for a caller frame — or
 * VELO_CANCEL_HEAD_END (a chunk with no `defer` has no table; a frame whose
 * chain already ran is marked VM_CCHAIN_RAN_PC). @p strict: an unkeyed pc in
 * a keyed chunk is a park emitted around emit_park — loud in Debug (S2's
 * rule, now for every frame); the CUT's top frame may have stopped at an op
 * that is no park at all, so it asks leniently. */
static uint32_t
vm_cchain_head_of(const vm_frame_t *f, bool strict)
{
    if (f->pc == VM_CCHAIN_RAN_PC || f->chunk->ncancel_heads == 0) {
        return VELO_CANCEL_HEAD_END;
    }
    bool found = false;
    uint32_t head = vm_cancel_head_at(f->chunk, f->pc, &found);
    assert(found || !strict || f->pc == 0);
    (void)strict;
    return head;
}

/* The chain head a FAULT runs for frame @p f (§10): the fault-head row
 * covering the instruction before its saved pc — the faulting op for the
 * frame that faulted (`done:` saved the pc past it), the CALL for a caller
 * frame — or VELO_CANCEL_HEAD_END. */
static uint32_t
vm_fchain_head_of(const vm_frame_t *f)
{
    const velo_chunk_t *ch = f->chunk;
    if (f->pc == VM_CCHAIN_RAN_PC || f->pc == 0 || ch->nfault_heads == 0) {
        return VELO_CANCEL_HEAD_END;
    }
    size_t at = f->pc - 1;
    size_t lo = 0;
    size_t hi = ch->nfault_heads;
    while (lo < hi) { /* the first row starting past `at` */
        size_t mid = lo + (hi - lo) / 2;
        if ((size_t)ch->fault_heads[mid].resume_pc <= at) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo == 0 ? VELO_CANCEL_HEAD_END : ch->fault_heads[lo - 1].landing_pc;
}

/* Does a task that just FAULTED owe a fault chain (§10)? Every frame runs
 * its own, top first, as on a cancel; a generator frame's fault is its
 * consumer's to raise, and a chain already taken never runs twice. */
static bool
vm_fchain_owed(const vm_state_t *vm)
{
    if (vm->status == VELO_SUCCESS || vm->cchain != VM_CCHAIN_NONE ||
        vm->gen_floor != 0) {
        return false;
    }
    for (int i = vm->nframes - 1; i >= 0; i--) {
        if (vm_fchain_head_of(&vm->frames[i]) != VELO_CANCEL_HEAD_END) {
            return true;
        }
    }
    return false;
}

/* Does some frame above @p floor (of the @p nframes in @p frames) owe a
 * cancel chain? Asked BEFORE the cursor touches anything, so a task whose
 * frames owe nothing unwinds exactly as without defers. */
static bool
vm_cchain_owes(const vm_frame_t *frames, int nframes, int floor)
{
    for (int i = nframes - 1; i >= floor && i >= 0; i--) {
        if (vm_cchain_head_of(&frames[i], i != nframes - 1) !=
            VELO_CANCEL_HEAD_END) {
            return true;
        }
    }
    return false;
}

/* Run @p vm until it completes or suspends on `sleep`. On DONE it finalises
 * vm->result/status/diag; on SLEEP it saves the resume point into the top frame
 * and returns the duration in *out_sleep_ms. Re-entrant: a subsequent call
 * resumes exactly where the sleep left off. */
#if VELO_VM_COMPUTED_GOTO
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
static vm_outcome_t
vm_run_until_suspend(vm_state_t *vm, uint32_t *out_sleep_ms)
{
#if VELO_VM_COMPUTED_GOTO
    /* The goto dispatcher's arm table, one row per vm_ops.spec opcode (an
     * opcode with no arm is an undefined label, so this cannot drift). */
#define VELO_OP(NAME, POPS, PUSHES, ARG, DOC) [VELO_OP_##NAME] = &&vm_op_##NAME,
    static const void *const vm_op_labels[] = {
#include "velo/lang/vm_ops.spec"
    };
#undef VELO_OP
    _Static_assert(sizeof(vm_op_labels) / sizeof(vm_op_labels[0]) ==
                       VELO_OP_COUNT,
                   "the goto dispatcher's table must cover every opcode");
#endif
    const velo_lang_program_t *program = vm->program;
    int64_t *stack = vm->stack;
    uint8_t *stamps = vm->stamps; /* NULL in Release */
    int stack_cap = vm->stack_cap;
    vm_frame_t *frames = vm->frames;
    /* The vm_state whose pools this run mints into: itself (a generator frame
     * runs on its consumer's vm_state, so no vm_state aliases another's pools).
     */
    vm_state_t *root = vm;
    velo_lang_list_pool_t *pool = &root->pool;
    int sp = vm->sp;
    int nframes = vm->nframes;
    const velo_chunk_t *chunk = frames[nframes - 1].chunk;
    size_t pc = frames[nframes - 1].pc;
    int64_t *locals = frames[nframes - 1].locals;
    uint8_t *lstamps = frame_lstamps(chunk, locals);
    (void)lstamps;

    velo_lang_cell_t result = velo_lang_cell_none();
    velo_error_code_t rc = VELO_SUCCESS;
    char msg[VELO_LANG_EVAL_ERROR_MAX] = {0};
    /* The value a `raise` threw (else the built-in error's message is used);
     * read by the unwinder at `done` when routing to a handler. */
    /* Set by vm_sub_fault_propagate when a faulted generator pull already
     * carried its own position — tells `done:` below to
     * keep it rather than overwrite it with THIS frame's own chunk/pc. */
    bool gen_diag_latched = false;

    /* resuming INSIDE a sync call whose enclosing block's deadline
     * has run out (the callee's cut-short sleep, an fd wait, or any park whose
     * expiry already cancelled the block). Natively that call's implicit child
     * is cancelled and never runs again, so neither does a VM callee frame:
     * fault the caller at its call site (`done:` repositions it). */
    /* Neither check applies while a cancel chain runs: the
     * landings are cleanup, which a deadline never bounds — and a CUT
     * phase's relabel is already decided (cut_relabel). */
    /* A generator frame's run (gen_floor > 0) is never a
     * resume after a park -- its frame cannot park -- so neither applies
     * there either. */
    bool cut_at_entry = false;
    if (vm->cut_relabel && vm->gen_floor == 0) {
        rc = VELO_LANG_SYNC_CALL_CUT_CODE;
        goto done;
    }
    if (vm->cchain == VM_CCHAIN_NONE && vm->gen_floor == 0) {
        vm_sync_call_poll(vm, nframes);
        if (vm_sync_call_cut_scope(vm, nframes) >= 0) {
            rc = VELO_LANG_SYNC_CALL_CUT_CODE;
            cut_at_entry = true;
            goto done;
        }
    }

    /* Operand-stack room: every frame's whole depth was reserved when it
     * was entered (vm_frame_need), so the loop top (and the goto fast path,
     * which reads the same constant) only CHECKS that VM_STACK_HEADROOM
     * free slots remain -- an arm pushes at most that many -- and never
     * grows the stack: growth here could fail with out of memory at a
     * statement the checker proves cannot fault (fault_plan.h).
     * STORE/POP/binop underflow is trusted because the in-process compiler
     * emits balanced code; that trust ends once a chunk can be deserialized
     * — then underflow + jump/call-target bounds need a guard or a
     * load-time verifier. */
    /* A RETURN's value: one slot, or a cell's pair (RETURN_W; HALT and the
     * fall-off-the-end return push the chunk's return width, ret_wide). */
    int64_t ret_val[2] = {0, 0};
    int ret_w = 1;
    uint8_t ret_stamp = 0; /* the lane stamp a one-slot return carries */
    for (;;) {
        if (sp + VM_STACK_HEADROOM > stack_cap) {
            vm_depth_breach(chunk, pc, sp - frames[nframes - 1].stack_base);
        }
        if (pc >= chunk->count) {
            /* fell off the end == return None, at the chunk's return width */
            ret_val[0] = 0;
            ret_val[1] = 0;
            ret_w = chunk->ret_wide ? 2 : 1;
            goto frame_return;
        }
#ifndef NDEBUG
        /* THE SHADOW-KIND LANE (vm_kinds.h):
         * before every instruction, this frame's live operand span's STAMPS
         * (what the pushing arms claimed) against the kind walk's map for
         * this pc (what the compiler claimed) -- depth, and each slot's
         * stamp admitted by the map's static kind -- and the touched locals'
         * stamps against their rows. A mismatch aborts: an arm and the
         * compiler disagree about a slot's kind, the wrong value an 8-byte
         * slot carries silently. Release carries neither the map nor this. */
        velo_lang_vm_kinds_lane_check(
            chunk, pc, stamps + frames[nframes - 1].stack_base,
            (size_t)(sp - frames[nframes - 1].stack_base), lstamps, locals);
#endif
        const velo_instr_t *in = &chunk->code[pc++];
        /* Macro system S3's FUEL (docs/macros-design.md DEC-MACRO-7 point 1):
         * unconditional, once per dispatched instruction, the
         * VELO_CONFIG_COOP_TICKS shape — but disabled (negative) everywhere
         * but a macro run, so this is one always-true branch for every other
         * caller. THREAD-LOCAL, not `vm->`, so a NESTED vm_state_t this
         * dispatch loop spins up mid-macro (a generator pull, a struct
         * dunder's sub-VM) shares the SAME budget rather than getting a
         * fresh -1 of its own — see g_velo_macro_fuel's own doc comment for
         * why a per-instance field cannot make this promise. A
         * non-terminating macro body (however many sub-VMs deep) fails
         * HERE, cleanly and deterministically, rather than hanging the
         * compiler (or the memory-cage the harness wraps it in) — see
         * velo_lang_macro_run. */
        if (g_velo_macro_fuel >= 0) {
            if (g_velo_macro_fuel == 0) {
                rc = VELO_ERROR_LANG_RUNTIME;
                snprintf(msg, sizeof(msg),
                         "macro exceeded its compile-time step budget (%lld "
                         "steps) — it may not be terminating",
                         (long long)g_velo_macro_fuel_initial);
                goto done;
            }
            g_velo_macro_fuel--;
        }
        /* THE ONE RE-ENTRY INTO THE SWITCH, and it exists for exactly one
         * caller: VELO_OP_BREAK runs the instruction it displaced by pointing
         * `in` at the debugger's saved copy and coming back here. It costs the
         * hot path NOTHING — `in` was already a pointer variable — and it is
         * why the patch mechanism needs no second dispatcher. The loop-top
         * checks are correctly skipped: the headroom test covers ONE
         * instruction and a BREAK pushes nothing, so the displaced instruction
         * inherits the room that was just ensured. */
    dispatch:
        switch (in->op) {
#include "velo/lang/vm_ops_async.inc"
#include "velo/lang/vm_ops_call.inc"
#include "velo/lang/vm_ops_chan.inc"
#include "velo/lang/vm_ops_control.inc"
#include "velo/lang/vm_ops_gen.inc"
/* Cleanup of a task already ending: it runs no_park and owes no reader. */
#define VM_TASK_ENDING(vm)                                                     \
    ((vm)->no_park && (vm)->owner != NULL &&                                   \
     ((vm)->owner->base.sched_state == VELO_TASK_STATUS_TERMINATING ||         \
      velo_task_is_unwinding(&(vm)->owner->base)))

/* The pipe latch. A bare chunk has no program, and no pipe. */
#define VM_HAS_PIPE (program != NULL && program->has_pipe)

/* This File operation parks: under the pipe latch, or a FILE PARK SITE
 * (velo/lang/file_park_plan.h, flagged by the compiler from the plan). A
 * context that cannot park does its regular file's I/O in place. */
#define VM_FILE_PARKS (VM_HAS_PIPE || (in->flags & VELO_INSTR_FILE_PARK) != 0)
#define VM_FILE_OFFLOAD (VM_FILE_PARKS && !vm->no_park)

/* This opcode re-runs to collect the job it parked on: its bytes are staged
 * already. */
#define VM_FILE_RESUMING(f)                                                    \
    ((f)->job != NULL && vm->file_wait == velo_lang_file_job_future(f))

/* Before a write: a job a cancelled park left out on @p f lands first. */
#define VM_FILE_SETTLE(f, fault)                                               \
    do {                                                                       \
        if (!VM_FILE_RESUMING(f) && !velo_lang_file_settle(f)) {               \
            rc = VELO_ERROR_LANG_RUNTIME;                                      \
            vm_fault_text(msg, sizeof(msg), (fault));                          \
            goto done;                                                         \
        }                                                                      \
    } while (0)

/* Park this opcode on @p f's offloaded job, or on @p fd for @p events. */
#define VM_FILE_PARK_WAIT(f, fd, events)                                       \
    do {                                                                       \
        frames[nframes - 1].pc = pc - 1;                                       \
        vm->sp = sp;                                                           \
        vm->nframes = nframes;                                                 \
        if ((f)->job != NULL) {                                                \
            vm->file_wait = velo_lang_file_job_future(f);                      \
            return VM_OUTCOME_FILE_JOB;                                        \
        }                                                                      \
        vm->io_fd = (fd);                                                      \
        vm->io_events = (events);                                              \
        return VM_OUTCOME_IO_WAIT;                                             \
    } while (0)

/* With no pipe latch a write is no park, here as natively: it waits in place.
 */
#define VM_FILE_WRITE_NO_LATCH_WAIT(f, step)                                   \
    do {                                                                       \
        while ((step) == VELO_FILE_WOULDBLOCK && !VM_FILE_PARKS &&             \
               velo_lang_file_wait_writable((f)->writer.fd)) {                 \
            (step) = velo_lang_file_write_step(f);                             \
        }                                                                      \
    } while (0)

/* A write to a pipe in such a cleanup is dropped, staged bytes and all. */
#define VM_FILE_WRITE_ENDING(f, step)                                          \
    do {                                                                       \
        if ((step) != VELO_FILE_DONE && (f)->pipe && VM_TASK_ENDING(vm)) {     \
            (f)->writer.sent = (f)->writer.len;                                \
            (step) = VELO_FILE_DONE;                                           \
        }                                                                      \
    } while (0)

/* A context that cannot park (a generator body, a dunder sub-VM) at a pipe that
 * would block: suspending it is not a park site this machine has. */
#define VM_PIPE_NO_PARK_FAULT(f)                                               \
    do {                                                                       \
        if (vm->no_park && (f)->pipe) {                                        \
            rc = VELO_ERROR_LANG_RUNTIME;                                      \
            vm_fault_text(msg, sizeof(msg),                                    \
                          VELO_LANG_FAULT_PIPE_FULL_NO_PARK);                  \
            goto done;                                                         \
        }                                                                      \
    } while (0)

/* A write that found its reader gone ends the task as a cancellation does, at
 * this opcode. Without the pipe latch a print is no cancel position, so no
 * defer is armed for one: that write takes the fault edge, as natively. So does
 * a context that cannot be cancelled. */
#define VM_PIPE_BROKEN_ENDS_WRITER(broken)                                     \
    do {                                                                       \
        if (broken) {                                                          \
            if (vm->no_park || vm->owner == NULL || !VM_HAS_PIPE) {            \
                rc = VELO_ERROR_LANG_RUNTIME;                                  \
                vm_fault_text(msg, sizeof(msg),                                \
                              VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK);            \
                goto done;                                                     \
            }                                                                  \
            velo_task_terminate_self(&vm->owner->base);                        \
            frames[nframes - 1].pc = pc - 1;                                   \
            vm->sp = sp;                                                       \
            vm->nframes = nframes;                                             \
            return VM_OUTCOME_YIELD;                                           \
        }                                                                      \
    } while (0)

/* What a write to a descriptor slot came to: on past DONE, otherwise park,
 * end the writer or fault. The opcode re-runs on a resume. A task already
 * ending has no line left to promise: its cleanup's print is dropped. */
#define VM_SLOT_WRITE_SETTLE(step)                                             \
    do {                                                                       \
        if ((step) != VELO_STDIO_DONE && VM_TASK_ENDING(vm)) {                 \
            velo_stdio_pending_clear();                                        \
            break;                                                             \
        }                                                                      \
        if ((step) == VELO_STDIO_WOULDBLOCK) {                                 \
            if (vm->no_park) {                                                 \
                velo_stdio_pending_clear();                                    \
                rc = VELO_ERROR_LANG_RUNTIME;                                  \
                vm_fault_text(msg, sizeof(msg),                                \
                              VELO_LANG_FAULT_PIPE_FULL_NO_PARK);              \
                goto done;                                                     \
            }                                                                  \
            vm->io_fd = velo_stdio_pending_fd();                               \
            vm->io_events = VELO_IO_WRITE;                                     \
            frames[nframes - 1].pc = pc - 1;                                   \
            vm->sp = sp;                                                       \
            vm->nframes = nframes;                                             \
            return VM_OUTCOME_IO_WAIT;                                         \
        }                                                                      \
        VM_PIPE_BROKEN_ENDS_WRITER((step) == VELO_STDIO_BROKEN);               \
        if ((step) == VELO_STDIO_ERROR) {                                      \
            rc = VELO_ERROR_LANG_RUNTIME;                                      \
            vm_fault_text(msg, sizeof(msg),                                    \
                          VELO_LANG_FAULT_FILE_PRINT_WRITE_ERROR);             \
            goto done;                                                         \
        }                                                                      \
    } while (0)

#include "velo/lang/vm_ops_io.inc"
#include "velo/lang/vm_ops_keyed.inc"
#include "velo/lang/vm_ops_list.inc"
#include "velo/lang/vm_ops_scalar.inc"
#include "velo/lang/vm_ops_shared.inc"
#include "velo/lang/vm_ops_str.inc"
#include "velo/lang/vm_ops_struct.inc"
#include "velo/lang/vm_ops_tensor.inc"
        default:
            rc = VELO_ERROR_LANG_RUNTIME;
            snprintf(msg, sizeof(msg), "bad opcode %u", (unsigned)in->op);
            goto done;
        }
        continue;

    frame_return:
        /* Rewind the operand stack to this frame's floor, discarding anything
         * it left pushed — notably a FOR_ITER iterator pair when the body
         * `return`s mid-loop. Rewind the locals arena to this frame's mark
         * (frees its locals LIFO). Then unwind one frame; the entry frame's
         * return ends the run. */
        vm_frame_ll_adopt(vm, &frames[nframes - 1]);
        sp = frames[nframes - 1].stack_base;
        velo_arena_rewind(&vm->locals_arena, frames[nframes - 1].locals_mark);
        nframes--;
        if (nframes == vm->gen_floor) {
            /* The entry's result -- or, above a generator frame floor
             * (gen_run), the generator frame's COMPLETION --
             * decoded by its return kind: the pair for a cell-kinded return
             * (RETURN_W), the bare kind otherwise -- a GENERATOR's result is
             * its error struct or None (gen_pull's completion test), one
             * pointer slot. */
            result = chunk->ret_wide
                         ? velo_lang_cell_load_inline(ret_val)
                         : velo_lang_cell_of_slot(ret_val[0],
                                                  chunk->is_generator
                                                      ? VELO_LT_STRUCT
                                                      : vm->entry_ret_kind);
            goto done;
        }
        chunk = frames[nframes - 1].chunk;
        VM_SET_LOCALS(chunk, frames[nframes - 1].locals);
        pc = frames[nframes - 1].pc;
        /* the call's value, where its args were, at the callee's width */
        stack[sp] = ret_val[0];
        stack[sp + 1] = ret_val[1];
        VM_STAMP_AT(stamps, sp, ret_w == 2 ? VELO_VM_KIND_CELL : ret_stamp);
        VM_STAMP_AT(stamps, sp + 1, VELO_VM_KIND_HI);
        sp += ret_w;
    }

done:
    /* Nothing unwinds HERE (docs/lang/error-model.md slice 4): a FAULT
     * kills the task with its record, and `raise` and the handler opcodes
     * are gone. The frames stay as they stopped, so the unwind can run the
     * armed defers from where each one stands (the fault chain, §10 of
     * docs/defer-on-cancel-design.md). rc + msg fall through to the failure
     * report below. */
    if (rc != VELO_SUCCESS) {
        /* a fault while a sync call made from a bounded block's
         * body is CUT — the entry check above, or an expiry path that fails
         * outright (a recv/send/extern wait) — is the CALLER's await of a
         * cancelled child: "awaited task failed" at the call site, exactly
         * what the C backend reports. The callee frames are that cancelled
         * child, so they are discarded (a fault does not unwind; vm_state_fini
         * releases their locals wholesale), and the position below is read
         * from the caller's saved pc, which points just past its CALL. */
        int floor = -1;
        if (vm->gen_floor > 0) {
            /* A generator frame's fault: the consumer's
             * pull raises it; the cut belongs to the consumer's own run. */
        } else if (vm->cut_relabel) {
            /* The CUT phase ran the callee frames' chains;
             * the relabel below is the rest of the cut, unchanged. */
            vm->cut_relabel = false;
            floor = vm->cchain_floor;
        } else if (vm->cchain == VM_CCHAIN_NONE) {
            int cut = vm_sync_call_cut_scope(vm, nframes);
            if (cut >= 0) {
                floor = vm->scopes[cut]->open_depth;
                /* The callee frames are a cancelled CHILD natively:
                 * if any of them owes a cancel chain, hand off to
                 * the CUT phase (vm_run_step), which runs their chains top
                 * first and comes back here through cut_relabel. The top
                 * frame is keyed on where it stopped: its saved resume pc
                 * on a resume, the faulting park op otherwise. A cut whose
                 * frames owe nothing takes the relabel at once, as before. */
                frames[nframes - 1].pc = cut_at_entry ? pc : pc - 1;
                if (vm_cchain_owes(frames, nframes, floor)) {
                    vm->sp = sp;
                    vm->nframes = nframes;
                    vm->cchain_floor = floor;
                    return VM_OUTCOME_CUT_UNWIND;
                }
            }
        }
        if (floor >= 0) {
            nframes = floor;
            sp = frames[nframes].stack_base;
            chunk = frames[nframes - 1].chunk;
            pc = frames[nframes - 1].pc;
            rc = VELO_LANG_SYNC_CALL_CUT_CODE;
            vm_fault_text(msg, sizeof(msg), VELO_LANG_FAULT_DEADLINE_CANCELLED);
            gen_diag_latched = false;
        }
    }
    if (rc != VELO_SUCCESS && nframes > 0) {
        /* Where the fault stopped the top frame: a fault chain (§10) looks
         * its head up from here. */
        frames[nframes - 1].pc = pc;
    }
    /* Sync the cursors back so the vm reflects where execution stopped (a
     * suspend already did this for the SLEEP/JOIN paths). vm_state_fini frees
     * the operand/frame buffers and arena-fini's all frame locals wholesale, so
     * it needs no per-frame walk. */
    vm->sp = sp;
    vm->nframes = nframes;
    /* A future/chan result is a borrowed ref-counted cell that cannot escape
     * its task — reject it here (both entry and child). A mutable compound
     * (list/struct/dict/set/string) MAY now be returned: a spawned child deep-
     * copies it into the parent's pools (lang_vm_child_run)
     * and the ENTRY result is rejected separately in velo_lang_vm_run (it
     * would escape to C, where there is no pool). */
    const char *escaping =
        vm->gen_floor > 0 ? NULL /* a generator frame's completion */
                          : escaping_ref_name(vm->entry_ret_kind,
                                              velo_lang_cell_payload(result));
    if (rc == VELO_SUCCESS && escaping != NULL) {
        /* A BELT: the checker refuses a future / Chan result of
         * a spawned task (spawn_result_ok) and of the entry task (the entry
         * return rule), and a sync call shares its frame -- so no checked
         * program reaches here. Debug aborts, Release keeps error 1304. */
        assert(false && "checker rule drifted: a task returned a future / "
                        "channel (typecheck_expr.c spawn_result_ok)");
        rc = VELO_ERROR_LANG_RUNTIME;
        snprintf(msg, sizeof(msg), "returning a %s is not supported", escaping);
    }
    int64_t budget_limit = 0;
    if (rc == VELO_ERROR_OUT_OF_MEMORY &&
        velo_memory_budget_refused_take(&budget_limit)) {
        /* An allocation a Domain's memory budget refused: native's twin is
         * cgrt.h's velo_cgfault_budget. */
        char size[32];
        velo_lang_size_text(budget_limit, size, sizeof size);
        rc = VELO_ERROR_MEMORY_BUDGET;
        snprintf(msg, sizeof(msg), VELO_LANG_FAULT_MEMORY_BUDGET_FMT, size);
    }
    vm->status = rc;
    vm->result = rc == VELO_SUCCESS ? result : velo_lang_cell_none();
    if (rc != VELO_SUCCESS) {
        vm->diag.error = rc;
        /* WHERE the fault happened (T2b). Every `goto done` in the dispatch
         * loop arrives with `chunk` and `pc` still on the faulting frame — a
         * fault does not unwind — and `pc` was advanced past the instruction at
         * fetch, so the site is `pc - 1`. One lookup here therefore positions
         * EVERY fault site in the dispatch loop at once, which is why the
         * position rides the chunk rather than each raise. (No count: the
         * census that would date is a grep for `goto done`.)
         *
         * A frame-less arrival (the entry frame already returned) or a chunk
         * with no table leaves the position at zero, and the reporter then
         * prints the old position-less form — never a fabricated one.
         *
         * EXCEPT when gen_diag_latched: a faulted generator
         * pull already positioned itself at its OWN frame's fault (the
         * yield statement, or — one delegation level down — the `yield from`
         * that is itself a fault source), and overwriting that with THIS
         * frame's own chunk/pc is exactly the bug this slice fixes — it
         * would name the GEN_NEXT/GEN_COLLECT call site (the consumer's `for`
         * or binding) instead of where the generator itself faulted. */
        if (gen_diag_latched) {
            /* vm->diag.line/col/path already set by vm_sub_fault_propagate.
             */
        } else {
            vm->diag.line = 0;
            vm->diag.col = 0;
            vm->diag.path = NULL;
            if (nframes > 0 && chunk != NULL && pc > 0) {
                uint32_t fline = 0;
                uint32_t fcol = 0;
                const char *fpath = NULL;
                bool found =
                    !chunk->frameless &&
                    velo_chunk_position(chunk, pc - 1, &fline, &fcol, &fpath);
                /* A frame with no row (a lambda's chunk records none: its body
                 * is written where it is used, but a lambda is a plain C
                 * function natively with no fault sites of its own), or a
                 * FRAMELESS one (a prelude body, fault_plan.h), is blamed
                 * on the statement that CALLS it: the nearest caller frame
                 * with a row, read at its saved pc, which points just past
                 * its CALL (DEC-544-1 sub-choice (a)).
                 * Native names the same call statement. */
                /* (Never below a generator frame floor: the generator
                 * frame itself is the outermost a pull's fault reads.) */
                for (size_t fi = nframes - 1;
                     !found && fi > (size_t)vm->gen_floor; fi--) {
                    size_t cpc = frames[fi - 1].pc;
                    found = cpc > 0 && !frames[fi - 1].chunk->frameless &&
                            velo_chunk_position(frames[fi - 1].chunk, cpc - 1,
                                                &fline, &fcol, &fpath);
                }
                if (found) {
                    vm->diag.line = fline;
                    vm->diag.col = fcol;
                    vm->diag.path = fpath;
                }
            }
        }
        /* A FAILURE MUST SAY SOMETHING. Most `goto done` sites set msg, but the
         * allocation ones (about thirty of them) fail with rc alone — and the
         * CLI prints the diagnostic verbatim, so those surfaced as the bare
         * `velo: error:` with nothing after it. That is what a Windows
         * `print(…, file=f)` looked like for as long as the render was
         * POSIX-only: a real defect reported as an empty line. Naming the code
         * here covers every such site at once, rather than thirty edits that
         * the thirty-first would not inherit. */
        if (msg[0] == '\0' && rc == VELO_ERROR_OUT_OF_MEMORY) {
            /* The allocation sites fail with rc alone; native says this. */
            snprintf(vm->diag.msg, sizeof(vm->diag.msg), "%s",
                     velo_lang_fault_text(VELO_LANG_FAULT_OOM));
        } else if (msg[0] == '\0') {
            snprintf(vm->diag.msg, sizeof(vm->diag.msg),
                     "the task failed with no detail recorded (error %d)",
                     (int)rc);
        } else {
            snprintf(vm->diag.msg, sizeof(vm->diag.msg), "%s", msg);
        }
        /* A plain call native runs as a child future carries the fault's
         * text cut to a child's bound; the VM runs the call in this frame
         * stack, so it cuts the line at the same bound when any call frame
         * on it is such a callee (the entry frame, index 0, is not one). */
        for (size_t fi = 1; fi < nframes; fi++) {
            if (frames[fi].chunk->native_waits) {
                char cut[VELO_LANG_FAULT_CARRY_TEXT_MAX];
                velo_lang_fault_text_cut(cut, sizeof cut, vm->diag.msg);
                snprintf(vm->diag.msg, sizeof(vm->diag.msg), "%s", cut);
                break;
            }
        }
    }
    return VM_OUTCOME_DONE;
}
#if VELO_VM_COMPUTED_GOTO
#pragma GCC diagnostic pop
#endif
#undef VM_KEYED_ARM_IN
#undef VM_KEYED_ARM_SET_INDEX
#undef VM_KEYED_ARM_INDEX
#undef VM_KEYED_ARM_FOR_ITER
#undef VM_NEXT
#undef VM_OP
#undef VM_RELOAD_BUFFERS
#undef VM_SYNC_FOR_GEN

/* Struct dunders and the render callbacks. */
#include "velo/lang/vm_render.inc"

/* A par_fill CALL's chunks in sub-VMs (vm_par.inc). */
#include "velo/lang/vm_par.inc"

velo_error_code_t
velo_lang_vm_exec(const velo_chunk_t *chunk, velo_lang_cell_t *out_result,
                  velo_lang_eval_diag_t *diag)
{
    if (out_result != NULL) {
        *out_result = velo_lang_cell_none();
    }
    if (chunk == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* The synchronous path: a single leaf chunk, no program table (a stray CALL
     * errors) and no engine — so a `sleep` cannot park and is a clean error. */
    vm_state_t *vm = calloc(1, sizeof(*vm));
    if (vm == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = vm_state_init(vm, NULL, chunk);
    if (rc == VELO_SUCCESS) {
        uint32_t sleep_ms = 0;
        /* A coop loop's cooperative YIELD is a fairness hint, not a real park:
         * with no engine there is nothing else to run, so resume immediately.
         * Loop until the chunk completes (or hits a real park). */
        vm_outcome_t oc;
        while ((oc = vm_run_until_suspend(vm, &sleep_ms)) == VM_OUTCOME_YIELD) {
            /* resume at the saved back-edge */
        }
        if (oc == VM_OUTCOME_SLEEP || oc == VM_OUTCOME_GEN_YIELD) {
            /* GEN_YIELD: a bare generator chunk run directly (only reachable
             * through velo_lang_compile_task on a generator) has no driver —
             * fail loudly rather than fall through with a half-run chunk. */
            rc = VELO_ERROR_LANG_RUNTIME;
            if (diag != NULL) {
                diag->error = rc;
                diag->line = 0;
                diag->col = 0;
                diag->path = NULL;
                snprintf(diag->msg, sizeof(diag->msg),
                         oc == VM_OUTCOME_SLEEP
                             ? "sleep is only supported when run on the engine"
                             : "a generator chunk needs a pulling driver");
            }
        } else {
            rc = vm->status;
            /* A compound result borrows this task's pool (freed below), so it
             * cannot escape to the C host — reject it (the entry-task rule). */
            if (rc == VELO_SUCCESS &&
                result_borrows_pool(vm->entry_ret_kind, vm->entry_ret_type,
                                    vm->result)) {
                rc = VELO_ERROR_LANG_RUNTIME;
                if (diag != NULL) {
                    diag->error = rc;
                    diag->line = 0;
                    diag->col = 0;
                    diag->path = NULL;
                    snprintf(diag->msg, sizeof(diag->msg),
                             "returning a compound from the top-level task is "
                             "not supported");
                }
            } else if (rc == VELO_SUCCESS && out_result != NULL) {
                *out_result = vm->result;
            } else if (rc != VELO_SUCCESS && diag != NULL) {
                *diag = vm->diag;
            }
        }
    }
    vm_state_fini(vm);
    free(vm);
    return rc;
}

/* The macro evaluator. */
#include "velo/lang/vm_macro.inc"

/* The VM task, spawned children and their cleanup chains. */
#include "velo/lang/vm_task.inc"

/* The debugger's read accessors. */
#include "velo/lang/vm_debug.inc"

/* The entry points: run, prepare and the run_vm drivers. */
#include "velo/lang/vm_run.inc"

// NOLINTEND(readability-function-cognitive-complexity,readability-function-size)
