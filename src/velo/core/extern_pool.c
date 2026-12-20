/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/extern_pool.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "velo/config.h" /* VELO_CONFIG_PAYLOAD_MAX — the ret_size bound */
#include "velo/core/sync.h"
#include "velo/future.h" /* the complex job's completion future */
#include "velo/qsbr.h"
#include "velo/ref.h"           /* the job's own future reference */
#include "velo/scheduler.h"     /* the dispatch primitive's queue target */
#include "velo/task.h"          /* the noreturn job task */
#include "velo/task_pipeline.h" /* g_velo_schedulers */
#include "velo/utils/log.h"     /* the mislabeled-return warning */

/*
 * One process-global pool, mirroring g_velo_schedulers: dedicated ids are a
 * property of THE cluster, and the boot is the only initialiser. The stack
 * holds idle ids; in_pool[] guards release against ids we do not own and
 * against double-release (either would put a duplicate on the stack, and
 * two acquirers would then share one dedicated scheduler — the collision
 * the pool exists to prevent).
 */
static struct {
    velo_mutex_t *lock;
    uint32_t *stack; /* idle ids, top at [top - 1] */
    bool *in_pool;   /* in_pool[i] = stack currently holds first_id + i */
    bool *noreturn;  /* noreturn[i] = first_id + i claimed forever by a
                        runtime="noreturn" extern (teardown skips its
                        thread's join — see extern_tier.c) */
    uint32_t top;
    uint32_t count;
    uint32_t first_id;
} g_extern_pool = {0};

/* velo_extern_pool_noreturn_claims' sticky count: OUTSIDE g_extern_pool
 * because velo_extern_pool_fini zeroes that, and the reader (the VM's
 * program teardown) asks AFTER the tier's teardown has fini'd the pool.
 * Relaxed is enough: the writer is a core scheduler the reader's
 * cluster teardown has already joined. */
static atomic_uint g_noreturn_claims;

/* The ONE range-test spelling (call under the lock): four sites spelled
 * `id >= first_id && id < first_id + count` inline before this existed
 * (release, mark_noreturn, id_noreturn, id_dedicated) — the named-
 * predicate rule. */
static bool
pool_owns_id(uint32_t id)
{
    return id >= g_extern_pool.first_id &&
           id < g_extern_pool.first_id + g_extern_pool.count;
}

bool
velo_extern_pool_init(uint32_t first_id, uint32_t count)
{
    if (g_extern_pool.lock != NULL) {
        return false; /* already initialised */
    }
    g_extern_pool.lock = velo_mutex_create();
    if (g_extern_pool.lock == NULL) {
        return false;
    }
    g_extern_pool.stack = NULL;
    g_extern_pool.in_pool = NULL;
    if (count > 0) {
        g_extern_pool.stack = malloc(count * sizeof(*g_extern_pool.stack));
        g_extern_pool.in_pool = malloc(count * sizeof(*g_extern_pool.in_pool));
        g_extern_pool.noreturn = calloc(count, sizeof(*g_extern_pool.noreturn));
        if (g_extern_pool.stack == NULL || g_extern_pool.in_pool == NULL ||
            g_extern_pool.noreturn == NULL) {
            velo_extern_pool_fini();
            return false;
        }
    }
    /* Push in reverse so the LOWEST dedicated id is on top: the first
     * acquire lands next to the ordinary cores. */
    for (uint32_t i = 0; i < count; i++) {
        g_extern_pool.stack[i] = first_id + (count - 1u - i);
        g_extern_pool.in_pool[i] = true;
    }
    g_extern_pool.top = count;
    g_extern_pool.count = count;
    g_extern_pool.first_id = first_id;
    return true;
}

int
velo_extern_pool_acquire(void)
{
    if (g_extern_pool.lock == NULL) {
        return -1;
    }
    int id = -1;
    velo_mutex_lock(g_extern_pool.lock);
    if (g_extern_pool.top > 0) {
        g_extern_pool.top--;
        uint32_t got = g_extern_pool.stack[g_extern_pool.top];
        g_extern_pool.in_pool[got - g_extern_pool.first_id] = false;
        id = (int)got;
    }
    velo_mutex_unlock(g_extern_pool.lock);
    return id;
}

void
velo_extern_pool_release(uint32_t id)
{
    if (g_extern_pool.lock == NULL) {
        return;
    }
    velo_mutex_lock(g_extern_pool.lock);
    if (!pool_owns_id(id)) {
        velo_mutex_unlock(g_extern_pool.lock);
        return; /* not an id this pool owns */
    }
    uint32_t slot = id - g_extern_pool.first_id;
    if (!g_extern_pool.in_pool[slot]) {
        g_extern_pool.in_pool[slot] = true;
        g_extern_pool.stack[g_extern_pool.top] = id;
        g_extern_pool.top++;
    }
    velo_mutex_unlock(g_extern_pool.lock);
}

uint32_t
velo_extern_pool_idle_count(void)
{
    if (g_extern_pool.lock == NULL) {
        return 0;
    }
    velo_mutex_lock(g_extern_pool.lock);
    uint32_t n = g_extern_pool.top;
    velo_mutex_unlock(g_extern_pool.lock);
    return n;
}

void
velo_extern_pool_mark_noreturn(uint32_t id)
{
    if (g_extern_pool.lock == NULL) {
        return;
    }
    velo_mutex_lock(g_extern_pool.lock);
    if (pool_owns_id(id)) {
        g_extern_pool.noreturn[id - g_extern_pool.first_id] = true;
        atomic_fetch_add_explicit(&g_noreturn_claims, 1u, memory_order_relaxed);
    }
    velo_mutex_unlock(g_extern_pool.lock);
}

uint32_t
velo_extern_pool_noreturn_claims(void)
{
    return (uint32_t)atomic_load_explicit(&g_noreturn_claims,
                                          memory_order_relaxed);
}

bool
velo_extern_pool_id_noreturn(uint32_t id)
{
    if (g_extern_pool.lock == NULL) {
        return false;
    }
    velo_mutex_lock(g_extern_pool.lock);
    bool nr =
        pool_owns_id(id) && g_extern_pool.noreturn[id - g_extern_pool.first_id];
    velo_mutex_unlock(g_extern_pool.lock);
    return nr;
}

bool
velo_extern_pool_id_dedicated(uint32_t id)
{
    if (g_extern_pool.lock == NULL) {
        return false;
    }
    velo_mutex_lock(g_extern_pool.lock);
    bool in = pool_owns_id(id);
    velo_mutex_unlock(g_extern_pool.lock);
    return in;
}

void
velo_extern_pool_fini(void)
{
    if (g_extern_pool.lock != NULL) {
        velo_mutex_destroy(g_extern_pool.lock);
    }
    free(g_extern_pool.stack);
    free(g_extern_pool.in_pool);
    free(g_extern_pool.noreturn);
    g_extern_pool.lock = NULL;
    g_extern_pool.stack = NULL;
    g_extern_pool.in_pool = NULL;
    g_extern_pool.noreturn = NULL;
    g_extern_pool.top = 0;
    g_extern_pool.count = 0;
    g_extern_pool.first_id = 0;
}

/* In-flight extern jobs (S6a). Atomic and OUTSIDE the pool's lifecycle
 * on purpose: the dispatcher's begin runs on the caller's thread, the
 * end on a dedicated tier thread, and the engine's idle arms read it —
 * three threads, no lock wanted on the engine's path. See the header. */
static _Atomic uint32_t g_extern_jobs_pending;

void
velo_extern_job_begin(void)
{
    atomic_fetch_add_explicit(&g_extern_jobs_pending, 1u, memory_order_relaxed);
}

void
velo_extern_job_end(void)
{
    /* RELEASE, and the reader's load is ACQUIRE: the engine's idle arm
     * exits only when it reads 0 here AND sees no ready future — the
     * release/acquire pair is what guarantees that a 0 it observes
     * carries the fulfil that preceded this end on the tier thread, so
     * the future_any_ready re-check cannot miss it (a relaxed pair
     * would allow "0 observed, resolve not yet visible": an exit with
     * the caller resolved-but-abandoned). */
    uint32_t prev = atomic_fetch_sub_explicit(&g_extern_jobs_pending, 1u,
                                              memory_order_release);
    assert(prev > 0 && "extern job end without a begin");
    (void)prev;
}

uint32_t
velo_extern_jobs_pending(void)
{
    return atomic_load_explicit(&g_extern_jobs_pending, memory_order_acquire);
}

/* --- the NATIVE noreturn dispatch (scheduler-scale S7a) -------------------
 *
 * The emitted C's sibling of extern_ffi.c's VM job: no libffi — the
 * emitted velo_extnrt_ wrapper packs typed arguments into a heap block
 * and hands a plain trampoline here. Lives beside the pool because
 * acquire/mark/dispatch is one indivisible story: a marked-but-unposted
 * scheduler would be stranded, so the mark happens only after every
 * other step cannot fail. */

typedef struct extern_nrt_job {
    velo_task_header_t header;
    void (*fn)(void *);
    void *arg;
    const char *name; /* the extern's symbol, for the mislabeled warning */
} extern_nrt_job_t;

static velo_task_status_t
extern_nrt_job_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    extern_nrt_job_t *j = VELO_CONTAINER_OF(self, extern_nrt_job_t, header);

    /* LEAVE THE QSBR PARTICIPANT SET BEFORE A CALL THAT NEVER RETURNS.
     * qsbr_safe_epoch takes the MINIMUM local epoch over every ONLINE
     * participant, so a scheduler that stops reporting quiescent pins it
     * forever and NOTHING in the process can reclaim again. This thread is
     * about to stop reporting permanently (and tier_teardown skips
     * velo_scheduler_destroy for a noreturn id, so it never goes offline
     * there either).
     *
     * That stall predates task-header retirement, but retirement widened its
     * blast radius from the opt-in ptrie GC to EVERY task's header, mailbox
     * ring and storage block for the process lifetime. Going offline here is
     * the same move engine.c makes around each of its blocking waits, and it
     * is safe: the queue's reference pins `j`, and this thread holds no other
     * QSBR-protected pointer. */
    velo_qsbr_offline((unsigned)VELO_TASK_SCHED_ID(self->task_id));

    j->fn(j->arg); /* never returns, by declaration */
    /* A mislabeled symbol RETURNED: log BY NAME, free the arg block —
     * provably dead now that fn returned (halves the LSan finding on
     * this path, review-measured) — and let SUCCESS free the job (the
     * queue's reference is the only live one — fire-and-forget). The
     * scheduler stays claimed: by declaration it was forever. */
    VELO_WARNING("@extern '%s' is runtime=\"noreturn\" but returned",
                 j->name != NULL ? j->name : "?");
    free(j->arg);
    j->arg = NULL;
    VELO_TASK_SUCCEED(self);
}

terminate:
    /* Unreachable for the same reasons as the VM job's label
     * (extern_ffi.c): never registered, owned by no nursery, and the
     * teardown drain destroys rather than signals. */
    return VELO_TASK_STATUS_SUCCESS;
}

bool
velo_extern_pool_dispatch_noreturn(void (*fn)(void *), void *arg,
                                   const char *name)
{
    if (fn == NULL) {
        return false;
    }
    int id = velo_extern_pool_acquire();
    if (id < 0) {
        return false;
    }
    extern_nrt_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        velo_extern_pool_release((uint32_t)id);
        return false;
    }
    velo_scheduler_t *target = g_velo_schedulers[id];
    if (target == NULL) {
        velo_extern_pool_release((uint32_t)id);
        free(j);
        return false;
    }
    /* Every fallible step is behind us: mark, post, let go. */
    velo_extern_pool_mark_noreturn((uint32_t)id);
    j->fn = fn;
    j->arg = arg;
    j->name = name;
    velo_task_header_init(&j->header, VELO_EXTERN_NRT_TASK_TYPE,
                          extern_nrt_job_run);
    j->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(target, &j->header);
    velo_task_release(&j->header); /* fire-and-forget: the queue's
                                      reference is the only live one */
    return true;
}

/* --- the NATIVE complex dispatch (scheduler-scale S7b) --------------------
 *
 * The noreturn primitive's sibling with a completion future: the job
 * computes into the caller's arg block (ret-first layout), releases its
 * scheduler BEFORE fulfilling (a resumed caller may re-acquire it — the
 * S6b-reviewed order), fulfils with the result (8 raw bytes for every
 * scalar/handle return; up to VELO_CONFIG_PAYLOAD_MAX for a Slice B
 * native struct return — @ref velo_extern_pool_dispatch_complex's own
 * doc), frees the block, releases its own future reference, and ends
 * the in-flight count LAST (the release/acquire pairing the engine's
 * keep-alive arm reads). Task type 'Z'. */

#define VELO_EXTERN_CPX_TASK_TYPE 0x5A

typedef struct extern_cpx_job {
    velo_task_header_t header;
    void (*fn)(void *);
    void *arg;
    velo_future_t *f;
    size_t ret_size; /* bytes of `arg` the fulfil publishes (scheduler-scale
                         Slice B: 8 for scalar/handle, or a native struct's
                         real size — always <= VELO_CONFIG_PAYLOAD_MAX,
                         asserted at dispatch). */
    uint32_t pool_id;
} extern_cpx_job_t;

static velo_task_status_t
extern_cpx_job_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    extern_cpx_job_t *j = VELO_CONTAINER_OF(self, extern_cpx_job_t, header);
    j->fn(j->arg); /* BLOCKS this dedicated thread — the tier's purpose */
    velo_extern_pool_release(j->pool_id);
    (void)velo_promise_fulfill(j->f, j->arg, j->ret_size);
    free(j->arg); /* the block: args dead, result copied into the cell */
    j->arg = NULL;
    velo_future_release(j->f); /* the job's own reference — dropped only
                                  AFTER the fulfil fully returned, which
                                  is what keeps the pool recycle's UAF
                                  window closed (see the header) */
    j->f = NULL;
    velo_extern_job_end();
    VELO_TASK_SUCCEED(self);
}

terminate:
    /* Unreachable, same argument as the noreturn job's label above. */
    return VELO_TASK_STATUS_SUCCESS;
}

bool
velo_extern_pool_dispatch_complex(void (*fn)(void *), void *arg,
                                  velo_future_t *f, const char *name,
                                  size_t ret_size)
{
    if (fn == NULL || f == NULL) {
        return false;
    }
    /* Defensive, not the primary fence: the codegen GATE
     * (extern_native_struct_c_size, codegen_classify_call.c) bounds a MODEL
     * over the struct's DECLARED fields, and the emitted wrapper's own
     * `_Static_assert` on the real header type's `sizeof`
     * (emit_extern_cpx_wrappers) is the backstop for the gap DEC-CX-4's
     * legal leading-prefix declarations leave in that model — so by the
     * time either caller reaches here, @p ret_size should already be
     * impossible to get wrong. Assert loudly in Debug (a caller that got
     * here anyway would have velo_promise_fulfill silently TRUNCATE
     * instead), and — since an assert compiles out under NDEBUG — REFUSE
     * cleanly in Release rather than let that silent clamp happen. */
    assert(ret_size <= VELO_CONFIG_PAYLOAD_MAX);
    if (ret_size > VELO_CONFIG_PAYLOAD_MAX) {
        return false;
    }
    int id = velo_extern_pool_acquire();
    if (id < 0) {
        return false;
    }
    extern_cpx_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        velo_extern_pool_release((uint32_t)id);
        return false;
    }
    velo_scheduler_t *target = g_velo_schedulers[id];
    if (target == NULL) {
        velo_extern_pool_release((uint32_t)id);
        free(j);
        return false;
    }
    /* Every fallible step is behind us. The job's OWN reference (the
     * caller/pool references stay the caller's): */
    velo_ref_inc(&f->rc);
    j->fn = fn;
    j->arg = arg;
    j->f = f;
    j->ret_size = ret_size;
    j->pool_id = (uint32_t)id;
    (void)name; /* reserved for diagnostics, kept for signature parity
                   with the noreturn twin (which warns by name on a
                   mislabeled return — a complex job has no such arm) */
    /* Counted BEFORE the post (the S6a contract). */
    velo_extern_job_begin();
    velo_task_header_init(&j->header, VELO_EXTERN_CPX_TASK_TYPE,
                          extern_cpx_job_run);
    j->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(target, &j->header);
    velo_task_release(&j->header); /* fire the job; SUCCESS + this leave
                                      the queue's reference the last */
    return true;
}
