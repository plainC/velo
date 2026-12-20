/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task.c
 * @brief Task initialization and error handling implementations.
 */

#include "velo/task.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/config.h" /* VELO_CONFIG_MAX_SCHEDULERS */
#include "velo/macros.h" /* VELO_TASK_SCHED_ID */
#include "velo/qsbr.h"
#include "velo/scheduler.h"
#include "velo/task_pipeline.h" /* uses: VELO_SCHEDULER_ID_NONE */
#include "velo/task_stdio.h"

/* Info-query seam (see task.h). The query task is a light header in the INFO
 * sched_state; a VELO_TASK_INFO + VELO_TASK_ENTRY_* task answers from its
 * dispatch without running its body, leaving a pointer here. */
VELO_THREAD_LOCAL const velo_task_info_t *tl_velo_task_info = NULL;

const velo_task_info_t *
velo_task_request_info(velo_task_header_t *task)
{
    tl_velo_task_info = NULL;
    if (task != NULL && task->run_fn != NULL) {
        velo_task_header_t query = {0};
        query.sched_state = VELO_TASK_STATUS_INFO;
        (void)task->run_fn(&query);
    }
    return tl_velo_task_info;
}

/* Spec-driven per-task storage (docs/task-storage-spec.md). The block is cached
 * here for the running task; the scheduler sets it around dispatch and
 * velo_task_storage_ensure refreshes it after first-run provisioning. */
VELO_THREAD_LOCAL velo_task_storage_block_t *tl_velo_task_storage = NULL;

/* The active exception frame the running task writes (see
 * task-storage-spec.md): the scheduler points it at the task's retained frame
 * (if it declared one) or leaves it NULL for the per-thread fallback below.
 * NULL outside any dispatch (e.g. a directly-driven task in a test) —
 * velo_task_exception_frame then uses the fallback, so VELO_RAISE/SET_ERROR
 * always have somewhere to write. */
VELO_THREAD_LOCAL velo_task_error_t *tl_velo_exception_frame = NULL;
static VELO_THREAD_LOCAL velo_task_error_t tl_exception_fallback;

velo_task_error_t *
velo_task_exception_frame(void)
{
    return tl_velo_exception_frame != NULL ? tl_velo_exception_frame
                                           : &tl_exception_fallback;
}

velo_task_error_t *
velo_task_exception(velo_task_header_t *task)
{
    /* A task that opted into a retained frame keeps its last error in its
     * storage block (inspectable after it ran); otherwise the active frame
     * (valid while/just after it runs) holds it. */
    if (task != NULL && task->storage != NULL &&
        task->storage->exception != NULL) {
        return task->storage->exception;
    }
    return velo_task_exception_frame();
}

/* True iff a spec asks for any storage (an arena, stacks, or a retained
 * exception frame). The single
 * place that defines "declares storage", so a later storage kind updates one
 * site; also lets velo_task_storage_ensure skip the provision call on the
 * dispatch hot path for the common no-storage task. */
static bool
storage_declared(const velo_task_storage_t *spec)
{
    return spec != NULL && (spec->arena_chunk_size != 0 ||
                            spec->stack_count != 0 || spec->exception);
}

static size_t
align_up(size_t v, size_t a)
{
    return (v + (a - 1)) & ~(a - 1);
}

/* Allocate a storage block for a declaring spec: one allocation holding the
 * block header plus each declared stack's initial buffer (aligned), with the
 * arena inited from arena_chunk_size (the arena also backs stack growth, so a
 * stacks-only spec still gets one). NULL if the spec declares nothing or on
 * OOM. Internal to task.c; reached through velo_task_storage_ensure. */
static velo_task_storage_block_t *
storage_provision(const velo_task_storage_t *spec)
{
    if (!storage_declared(spec)) {
        return NULL;
    }
    /* Over-declaring is a task misconfiguration: trap it in debug, and cap
     * defensively in release so the fixed-size descriptor array can't overrun.
     */
    assert(spec->stack_count <= VELO_CONFIG_MAX_TASK_STACKS);
    uint8_t nstacks = spec->stack_count;
    if (nstacks > VELO_CONFIG_MAX_TASK_STACKS) {
        nstacks = VELO_CONFIG_MAX_TASK_STACKS;
    }
    /* Size = header + Σ aligned(depth · element_size) + optional exception
     * frame (aligned). */
    size_t total = sizeof(velo_task_storage_block_t);
    for (uint8_t i = 0; i < nstacks; i++) {
        total = align_up(total, VELO_ARENA_ALIGN);
        total += (size_t)spec->stacks[i].depth * spec->stacks[i].element_size;
    }
    if (spec->exception) {
        total = align_up(total, VELO_ARENA_ALIGN);
        total += sizeof(velo_task_error_t);
    }
    velo_task_storage_block_t *block = malloc(total);
    if (block == NULL) {
        return NULL;
    }
    velo_arena_init(&block->arena, spec->arena_chunk_size);
    block->stack_count = nstacks;
    block->exception = NULL;
    size_t off = sizeof(velo_task_storage_block_t);
    for (uint8_t i = 0; i < nstacks; i++) {
        off = align_up(off, VELO_ARENA_ALIGN);
        size_t bytes =
            (size_t)spec->stacks[i].depth * spec->stacks[i].element_size;
        char *base = (char *)block + off;
        block->stacks[i].base = base;
        block->stacks[i].top = base;
        block->stacks[i].max = base + bytes;
        block->stacks[i].element_size = spec->stacks[i].element_size;
        off += bytes;
    }
    if (spec->exception) {
        off = align_up(off, VELO_ARENA_ALIGN);
        block->exception = (velo_task_error_t *)((char *)block + off);
        memset(block->exception, 0, sizeof(*block->exception));
    }
    return block;
}

/* Free a storage block (arena chunks included). NULL-safe. */
static void
storage_free(velo_task_storage_block_t *block)
{
    if (block == NULL) {
        return;
    }
    velo_arena_fini(&block->arena);
    free(block);
}

void
velo_task_storage_release(velo_task_header_t *task)
{
    if (task == NULL || task->storage == NULL) {
        return;
    }
    storage_free(task->storage);
    task->storage = NULL;
}

void
velo_task_storage_ensure(velo_task_header_t *self, const velo_task_info_t *info)
{
    if (self == NULL) {
        return;
    }
    /* The info-probe runs the run_fn with a light query header; never provision
     * onto it, and don't disturb the cached pointer of an outer running task.
     */
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        return;
    }
    /* Provision once, and only for a task that actually declares storage — a
     * no-storage task keeps storage==NULL but must not call provision on every
     * dispatch. */
    if (self->storage == NULL && info != NULL &&
        storage_declared(&info->storage)) {
        self->storage = storage_provision(&info->storage);
    }
    tl_velo_task_storage = self->storage;
    /* Refresh the active exception frame to the (possibly just-provisioned)
     * retained frame, so a raise during this run lands there; NULL ⇒ the
     * per-thread fallback. */
    tl_velo_exception_frame =
        self->storage != NULL ? self->storage->exception : NULL;
}

velo_arena_t *
velo_task_arena_self(void)
{
    return tl_velo_task_storage != NULL ? &tl_velo_task_storage->arena : NULL;
}

bool
velo_task_stack_grow(velo_task_stack_t *stack)
{
    if (stack == NULL || tl_velo_task_storage == NULL) {
        return false;
    }
    size_t used = (size_t)(stack->top - stack->base);
    size_t cap = (size_t)(stack->max - stack->base);
    /* Double the slot count (whole slots, so max-base stays a slot multiple);
     * seed an empty stack at 8 slots. The arena never frees the old buffer, so
     * a few doublings strand < the new size — bounded for a task-lifetime
     * arena. */
    size_t newcap = (cap != 0) ? cap * 2 : (size_t)stack->element_size * 8;
    char *nbuf = velo_arena_alloc(&tl_velo_task_storage->arena, newcap);
    if (nbuf == NULL) {
        return false;
    }
    memcpy(nbuf, stack->base, used);
    stack->base = nbuf;
    stack->top = nbuf + used;
    stack->max = nbuf + newcap;
    return true;
}

bool
velo_task_spawn_declared(const velo_task_info_t *info,
                         velo_task_run_fn_t run_fn)
{
    if (info == NULL || run_fn == NULL) {
        return false;
    }
    for (uint16_t i = 0; i < info->spawn_count; i++) {
        if (info->spawns[i].run_fn == run_fn) {
            return true;
        }
    }
    return false;
}

bool
velo_task_io_allowed(const velo_task_info_t *info, int events)
{
    if (info == NULL || info->io_count == 0) {
        return false;
    }
    int allowed = 0;
    for (uint16_t i = 0; i < info->io_count; i++) {
        allowed |= info->io[i].access;
    }
    /* Every requested event bit must be covered by the declared access. */
    return (events & ~allowed) == 0;
}

bool
velo_task_abi_compatible(const velo_task_info_t *info)
{
    if (info == NULL) {
        return false;
    }
    /* Compare the declared floor against the authoritative runtime version (a
     * value the task cannot forge): compatible iff runtime >= min_velo,
     * lexicographically. A 0.0.0 floor accepts any runtime. */
    const velo_version_t rt = VELO_VERSION_CURRENT;
    const velo_version_t min = info->min_velo;
    if (rt.major != min.major) {
        return rt.major > min.major;
    }
    if (rt.minor != min.minor) {
        return rt.minor > min.minor;
    }
    return rt.patch >= min.patch;
}

void
velo_task_header_init(velo_task_header_t *hdr, uint8_t type,
                      velo_task_status_t (*run_fn)(velo_task_header_t *))
{
    if (!hdr) {
        return;
    }
    memset(hdr, 0, sizeof(*hdr));
    atomic_store(&hdr->refc.refcount, 1);
    hdr->type = type;
    hdr->run_fn = run_fn;
    /* NO HOME YET, said in the one spelling every reader compares against.
     *
     * The home lives in the upper 16 bits of task_id and is stamped when the
     * task is first QUEUED; the memset leaves those bits 0, which is scheduler
     * 0 — a perfectly real id. So a registered-but-never-queued task was
     * indistinguishable from one homed on scheduler 0, and the aliasing had
     * two consequences, one paid for and one still live when this landed:
     * teardown's stray sweep claimed such a task as its own (worked around by
     * skipping VELO_TASK_STATUS_INIT rather than by fixing this), and a send
     * to it resolved home 0 and QUEUED IT THERE.
     *
     * Both dissolve here, and nothing downstream needed editing: every routing
     * site already bounds-checks the home against VELO_CONFIG_MAX_SCHEDULERS,
     * so an out-of-range sentinel fails closed at each of them instead of
     * naming a scheduler. velo_task_register preserves these bits, so "unset"
     * survives registration — which is exactly the state that must not read as
     * scheduler 0. */
    hdr->task_id = VELO_TASK_MAKE_ID(0, VELO_SCHEDULER_ID_NONE);
    hdr->sched_state = VELO_TASK_STATUS_INIT;
    velo_task_stdio_inherit(hdr);
    /* priority stays at memset's 0 DELIBERATELY: the band bits are signed
     * (types.h's encoding), so zero IS VELO_PRIORITY_NORMAL — the default
     * falls out of the representation instead of needing this init to
     * remember it (the old unsigned mapping put 0 = the highest band, and
     * an unconfigured task silently outranked everything unless this line
     * ran). */
}

bool
velo_task_is_unwinding(const velo_task_header_t *self)
{
    return self != NULL && self->unwinding != 0;
}

void
velo_task_release_unwinding(velo_task_header_t *task)
{
    if (task == NULL || !task->unwinding) {
        return;
    }
    /* Clearing the flag is what makes the release EXACTLY ONCE, and both halves
     * of that matter:
     *
     * - velo_task_destroy is legitimately called twice on a task whose creator
     *   keeps its own reference (the codegen host driver does this with `main`:
     *   the scheduler's terminal arm destroys it, then the host does), and
     * - a task parked on BOTH a timer and an fd waiter is released by two
     *   different scheduler finalizers.
     *
     * A second decrement in either case would free the task a reference early.
     * The flag has no readers left by this point — velo_task_apply_signal only
     * consults it on a live, pre-terminal task. */
    task->unwinding = 0;
    velo_task_release(task);
}

void
velo_task_set_priority(velo_task_header_t *hdr, velo_task_priority_t priority)
{
    if (!hdr) {
        return;
    }
    /* Clamp to the SIGNED band range [-4, +3] (types.h): the documented
     * out-of-range behavior is nearest-valid, and CRITICAL's reservation is
     * convention, not enforcement. */
    if ((int)priority < VELO_PRIORITY_CRITICAL) {
        priority = VELO_PRIORITY_CRITICAL;
    }
    if ((int)priority > VELO_PRIORITY_DEFERRED) {
        priority = VELO_PRIORITY_DEFERRED;
    }
    hdr->priority = VELO_PRIORITY_ENCODE(priority);
}

void
velo_messaging_task_header_init(
    velo_messaging_task_header_t *hdr, uint8_t type,
    velo_task_status_t (*run_fn)(velo_task_header_t *))
{
    if (!hdr) {
        return;
    }
    velo_task_header_init(&hdr->base, type, run_fn);
    /* velo_task_header_init zeroes only the BASE, and not every concrete task
     * is calloc'd — clear the nursery-stack head explicitly, or a malloc'd
     * owner's first velo_nursery_init would push onto garbage. */
    hdr->nurseries = NULL;
    /* The tier is raised only if the ring is really there — the same order
     * velo_task_promote_messaging uses, and for the same reason: a MESSAGING
     * tier over a NULL ring hands every sender a mailbox with no storage behind
     * it, whereas a task left LIGHT merely REJECTS sends. This init cannot
     * report failure (its ~20 callers have no error path and treat the
     * allocation as infallible — the assert in velo_task_mailbox_init is their
     * guard), so the ordering is what keeps the release-build outcome a clean
     * rejection instead of a crash on first send. */
    if (velo_task_mailbox_init(&hdr->mailbox)) {
        hdr->base.tier = VELO_TASK_TIER_MESSAGING;
    }
}

bool
velo_task_promote_messaging(velo_messaging_task_header_t *hdr)
{
    if (hdr == NULL) {
        return false;
    }
    if (hdr->base.tier >= VELO_TASK_TIER_MESSAGING) {
        return true; /* idempotent: already has its mailbox */
    }
    /* Raise the tier only once the ring is really there: a MESSAGING tier over
     * a NULL ring is worse than a light task, since velo_task_mailbox_of would
     * then hand every sender a mailbox with no storage behind it. Left light,
     * the caller's error path is the only consequence. */
    if (!velo_task_mailbox_init(&hdr->mailbox)) {
        return false;
    }
    /* Same reason as in velo_messaging_task_header_init: the task was born
     * LIGHT, so nothing has initialised the messaging-tier fields beyond the
     * base. Cleared before the tier is raised, so no reader can observe the
     * stack head before it is valid. */
    hdr->nurseries = NULL;
    hdr->base.tier = VELO_TASK_TIER_MESSAGING;
    return true;
}

velo_task_header_t *
velo_task_create(uint8_t type,
                 velo_task_status_t (*run_fn)(velo_task_header_t *))
{
    velo_task_header_t *task =
        (velo_task_header_t *)malloc(sizeof(velo_task_header_t));
    if (!task) {
        return NULL;
    }
    velo_task_header_init(task, type, run_fn);
    return task;
}

/* THE ONE PLACE A TASK'S MEMORY DIES. Every release path funnels here when
 * the last reference drops — velo_task_release below, and through it
 * velo_task_destroy, velo_task_release_unwinding, the park finalizers, the
 * teardown sweeps and every creation-reference drop. Before the must-check
 * velo_ref_dec this free lived INSIDE ref.c as a bare `free()`, which could
 * not know about the mailbox ring or the task storage — so a task whose last
 * reference dropped anywhere but velo_task_destroy leaked both (the #64
 * bare-free residue). Static on purpose: nothing may free a task while
 * references are outstanding, so the only legal entry is the release. */
static void
velo_task_free(velo_task_header_t *task)
{
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(task);
    if (mbox) {
        velo_task_mailbox_drain(mbox);
        velo_task_mailbox_destroy(mbox);
    }
    velo_task_storage_release(task);
    velo_task_stdio_release(task);
    free(task);
}

/* The QSBR free callback: the whole of velo_task_free is deferred, not just the
 * final free().
 *
 * WHAT THE GRACE PERIOD ACTUALLY PROTECTS, stated precisely because an earlier
 * version of this comment overstated it: THE HEADER ALLOCATION, always -- and
 * the mailbox ring and storage block ONLY on a non-terminal last-reference
 * drop. The terminal path (velo_task_notify_owner -> velo_task_destroy) GUTS
 * the ring and the storage eagerly and only then releases, so by the time this
 * callback runs on that path those two are long gone.
 *
 * So a cross-thread consumer may read the HEADER BLOCK of a task it found
 * through g_velo_task_registry; it may NOT follow
 * velo_task_mailbox_of(task)->storage or the storage pointer. A consumer that
 * reads ->type and ->run_fn, or stores an atomic in the same allocation, is
 * header-only, which is why it is safe. */
static void
task_gc_free(void *ptr)
{
    velo_task_free((velo_task_header_t *)ptr);
}

/* The live keepalives (velo_task_keepalive), a process-wide intrusive list
 * under a spinlock: a holder's last release may run on any thread (a
 * finalizer, or the engine's teardown on the setup thread), not only on the
 * scheduler that took it, so a per-scheduler table would need the same lock.
 * Entries are few (one per frame borrow in flight) and the critical sections a
 * few pointer writes. g_task_keepalive_count lets velo_task_release skip the
 * lock with one load while no keepalive is live; while any is live anywhere,
 * every task's last release takes the lock and walks the list. */
static atomic_flag g_task_keepalive_lock = ATOMIC_FLAG_INIT;
static velo_task_keepalive_t *g_task_keepalives;
static _Atomic size_t g_task_keepalive_count;

static void
keepalive_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_task_keepalive_lock,
                                             memory_order_acquire)) {
    }
}

static void
keepalive_unlock(void)
{
    atomic_flag_clear_explicit(&g_task_keepalive_lock, memory_order_release);
}

void
velo_task_keepalive(velo_task_keepalive_t *ka, velo_task_header_t *holder,
                    velo_task_header_t *kept)
{
    velo_ref_inc(&kept->refc);
    ka->holder = holder;
    ka->kept = kept;
    ka->prev = NULL;
    keepalive_lock();
#ifndef NDEBUG
    unsigned held = 0;
    for (const velo_task_keepalive_t *p = g_task_keepalives; p != NULL;
         p = p->next) {
        assert(p != ka && "a keepalive is taken once");
        held += p->holder == holder ? 1u : 0u;
    }
    assert(held < VELO_TASK_KEEPALIVES_PER_HOLDER_MAX &&
           "a holder holds a bounded set of keepalives");
#endif
    ka->next = g_task_keepalives;
    if (g_task_keepalives != NULL) {
        g_task_keepalives->prev = ka;
    }
    g_task_keepalives = ka;
    atomic_fetch_add_explicit(&g_task_keepalive_count, 1, memory_order_release);
    keepalive_unlock();
}

void
velo_task_keepalive_drop(velo_task_header_t *holder)
{
    if (holder == NULL || atomic_load_explicit(&g_task_keepalive_count,
                                               memory_order_acquire) == 0) {
        return;
    }
    /* Every entry of the holder, unlinked under the lock onto a private
     * list; released only after unlocking, since a release may reach a last
     * release that drops another holder's keepalives. */
    velo_task_keepalive_t *dropped = NULL;
    keepalive_lock();
    velo_task_keepalive_t *p = g_task_keepalives;
    while (p != NULL) {
        velo_task_keepalive_t *next = p->next;
        if (p->holder == holder) {
            if (p->prev != NULL) {
                p->prev->next = next;
            } else {
                g_task_keepalives = next;
            }
            if (next != NULL) {
                next->prev = p->prev;
            }
            p->holder = NULL;
            p->prev = NULL;
            p->next = dropped;
            dropped = p;
            atomic_fetch_sub_explicit(&g_task_keepalive_count, 1,
                                      memory_order_relaxed);
        }
        p = next;
    }
    keepalive_unlock();
    /* Exactly once: only the caller that unlinked an entry releases it. */
    while (dropped != NULL) {
        velo_task_keepalive_t *next = dropped->next;
        velo_task_header_t *kept = dropped->kept;
        dropped->kept = NULL;
        dropped->next = NULL;
        velo_task_release(kept);
        dropped = next;
    }
}

/* The settle releases (velo_task_settle_register): a small process-wide table
 * keyed by run_fn, filled once per task kind and read only while the settle
 * proof is set, so the hot release path pays one relaxed load. */
#define TASK_SETTLE_RELEASES_MAX 1024

typedef struct {
    velo_task_run_fn_t run_fn;
    velo_task_settle_release_fn_t release;
} task_settle_entry_t;

static atomic_flag g_task_settle_lock = ATOMIC_FLAG_INIT;
static task_settle_entry_t g_task_settle[TASK_SETTLE_RELEASES_MAX];
static size_t g_task_settle_count;
/* The proof, one bit per scheduler id, and whether any bit is set (the hot
 * path's one relaxed load). */
#define TASK_SETTLE_WORDS ((VELO_CONFIG_MAX_SCHEDULERS + 63u) / 64u)
static _Atomic uint64_t g_task_settle_mask[TASK_SETTLE_WORDS];
static atomic_bool g_task_settle_proved;

static void
settle_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_task_settle_lock,
                                             memory_order_acquire)) {
    }
}

static void
settle_unlock(void)
{
    atomic_flag_clear_explicit(&g_task_settle_lock, memory_order_release);
}

bool
velo_task_settle_register(velo_task_run_fn_t run_fn,
                          velo_task_settle_release_fn_t release)
{
    if (run_fn == NULL || release == NULL) {
        return false;
    }
    bool ok = false;
    settle_lock();
    for (size_t i = 0; i < g_task_settle_count; i++) {
        if (g_task_settle[i].run_fn == run_fn) {
            g_task_settle[i].release = release;
            ok = true;
            break;
        }
    }
    if (!ok && g_task_settle_count < TASK_SETTLE_RELEASES_MAX) {
        g_task_settle[g_task_settle_count].run_fn = run_fn;
        g_task_settle[g_task_settle_count].release = release;
        g_task_settle_count++;
        ok = true;
    }
    settle_unlock();
    return ok;
}

void
velo_task_settle_set_proved(velo_scheduler_t *const *scheds, uint32_t n)
{
    uint64_t words[TASK_SETTLE_WORDS] = {0};
    bool any = false;
    for (uint32_t i = 0; scheds != NULL && i < n; i++) {
        if (scheds[i] == NULL) {
            continue;
        }
        uint64_t id = scheds[i]->header.task_id;
        if (id < VELO_CONFIG_MAX_SCHEDULERS) {
            words[id / 64u] |= UINT64_C(1) << (id % 64u);
            any = true;
        }
    }
    /* Clear first, mask, then raise: a reader that sees the flag sees the
     * mask that goes with it. */
    atomic_store_explicit(&g_task_settle_proved, false, memory_order_release);
    for (size_t w = 0; w < TASK_SETTLE_WORDS; w++) {
        atomic_store_explicit(&g_task_settle_mask[w], words[w],
                              memory_order_relaxed);
    }
    atomic_store_explicit(&g_task_settle_proved, any, memory_order_release);
}

bool
velo_task_settle_proved(void)
{
    return atomic_load_explicit(&g_task_settle_proved, memory_order_acquire);
}

/* At @p task's last reference, homed on a proved scheduler: its kind's
 * release. */
static void
task_settle_release(velo_task_header_t *task)
{
    if (!atomic_load_explicit(&g_task_settle_proved, memory_order_acquire)) {
        return;
    }
    uint32_t home = VELO_TASK_SCHED_ID(task->task_id);
    if (home >= VELO_CONFIG_MAX_SCHEDULERS ||
        (atomic_load_explicit(&g_task_settle_mask[home / 64u],
                              memory_order_relaxed) &
         (UINT64_C(1) << (home % 64u))) == 0) {
        return;
    }
    velo_task_settle_release_fn_t release = NULL;
    settle_lock();
    for (size_t i = 0; i < g_task_settle_count; i++) {
        if (g_task_settle[i].run_fn == task->run_fn) {
            release = g_task_settle[i].release;
            break;
        }
    }
    settle_unlock();
    if (release != NULL) {
        release(task);
    }
}

void
velo_task_release(velo_task_header_t *task)
{
    if (task == NULL || !velo_ref_dec(&task->refc)) {
        return;
    }
    /* The last reference: a keepalive this task still holds goes now, while
     * its struct (where the keepalive lives) is intact and before the retire,
     * in a context that may itself retire (never inside a QSBR reclaim). */
    /* After a proved settle, the task's own release first: it frees only
     * what the task owns, and the keepalive drop below may free the task
     * whose frame this one borrowed. */
    task_settle_release(task);
    velo_task_keepalive_drop(task);

    /* RETIRE, do not free. A task header found through g_velo_task_registry is
     * read by consumers on other threads (the shell's kill and info), and the
     * slot load cannot make the DEREFERENCE safe: the task can complete and be
     * freed between them. Deferring the free by one QSBR grace period closes
     * that for every registry consumer at once -- reclamation advances only
     * after every participant has passed a quiescent state, and a scheduler
     * reports one at each slice boundary, so a consumer that resolves an id and
     * reads the header within a single slice can never observe reclaimed
     * memory.
     *
     * TWO WAYS THIS DEGRADES TO AN IMMEDIATE FREE, both deliberate: no
     * scheduler this thread OWNS (a bare test or tool thread, which is also not
     * a QSBR participant and therefore protects nobody -- or a setup thread
     * still bound to a scheduler an engine thread now runs), and a retire that
     * fails on allocation. Neither is worse than a bare free; a leak would be.
     *
     * OWNS, not merely attached (velo_scheduler_self_owned): the limbo is a
     * single-owner QSBR domain, and the engine thread reclaims it at its slice
     * boundaries. A shell command run on a setup thread that never unbound
     * (test_shell_nursery_kill's topology) retired into the runner's limbo
     * concurrently with that reclaim -- a real data race on the domain's
     * list, not a QSBR-protected access TSan cannot see.
     *
     * The immediate free on such a setup thread is SAFE, not merely no worse:
     * the tasks it drops there (a synchronously driven command task, a job it
     * reaps after joining the engine) are not reached through
     * g_velo_task_registry by any other thread -- the registry readers run on
     * that same thread. */
    /* No GC wake: the slice-boundary reclaim covers task headers, and a
     * release may run inside teardown, where re-queueing the GC task is
     * wrong. A failed domain creation is one shot (see the accessor). */
    velo_qsbr_domain_t *limbo = velo_scheduler_qsbr_domain();
    if (limbo != NULL && velo_qsbr_retire(limbo, task, task_gc_free) == 0) {
        return;
    }
    velo_task_free(task);
}

void
velo_task_destroy(velo_task_header_t *task)
{
    if (!task) {
        return;
    }
    /* THE GUT IS EAGER HERE, deliberately, and velo_task_free repeats it as
     * the net. Destroy is the TERMINAL path: "the runtime releases what it
     * provisioned when the task terminates" is a stronger contract than
     * "...when the last observer lets go", and a STACK or EMBEDDED task has
     * no last observer — its count never reaches zero, so a deferred-only gut
     * releases nothing for it. That shipped in the first cut of the
     * must-check slice and leaked ring/storage/arena across six test binaries
     * (up to a 65 KB arena chunk) that were ASan-clean before; a review
     * caught it against the HEAD baseline. Both halves are idempotent
     * (mailbox destroy and storage release each NULL what they free), so the
     * double path — eager here, again at the last release — is safe, and the
     * last-release net still covers every NON-destroy drop (the #64
     * bare-free class). */
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(task);
    if (mbox) {
        velo_task_mailbox_drain(mbox);
        velo_task_mailbox_destroy(mbox);
    }
    velo_task_storage_release(task);
    /* Here and not at the last release: a pipe end closes when the task
     * exits, whoever still holds a reference on the header. */
    velo_task_stdio_release(task);
    /* Two releases at most, both the task's own (see task.h): the unwinding
     * reference if a suspending cleanup holds one, then the caller's. */
    velo_task_release_unwinding(task);
    /* The analyzer explores the unwinding release freeing the task and this
     * second release then touching freed memory. That path is infeasible
     * HERE: destroy's contract requires the caller's own reference to still
     * be outstanding (task.h), so the unwinding release can never be the
     * last — the same invariant the old body spelled "never the last one".
     * The suppression moved with the free: ref.c carried its sibling while
     * the free lived there. */
    // NOLINTNEXTLINE(clang-analyzer-unix.Malloc)
    velo_task_release(task);
}

velo_task_status_t
velo_task_drive(velo_task_header_t *task, uint64_t max_steps)
{
    if (task == NULL || task->run_fn == NULL) {
        VELO_RAISE_EXCEPTION(task, VELO_ERROR_INVALID_ARGUMENT,
                             "velo_task_drive: no drivable task");
        return VELO_TASK_STATUS_FAILURE;
    }
    /* The scheduler does NOT rewrite sched_state on re-queue: a yielded task
     * re-enters in YIELD (see the yield-resume notes in task.h). Promote only
     * the pre-start INIT, exactly as a creator does before queuing. */
    if (task->sched_state == VELO_TASK_STATUS_INIT) {
        task->sched_state = VELO_TASK_STATUS_READY;
    }
    /* Mirror scheduler dispatch's thread-local bracket: install the driven
     * task's storage + exception frame for the duration and restore the
     * caller's after — a run_fn may nest a drive, and the outer task's
     * pointers must survive. Re-installed per entry because the first ENTRY
     * dispatch may provision task->storage mid-loop. The refusal raise below
     * happens inside the bracket, so it lands in the driven task's frame. */
    velo_task_storage_block_t *prev_storage = tl_velo_task_storage;
    velo_task_error_t *prev_exc = tl_velo_exception_frame;
    /* A driven task with no table of its own runs on its driver's streams,
     * which may have been installed after it was made. */
    if (task->stdio == NULL) {
        velo_task_stdio_inherit(task);
    }
    velo_task_header_t *prev_running = velo_task_running_swap(task);
    velo_task_status_t result;
    uint64_t steps = 0;
    for (;;) {
        if (max_steps != 0 && steps == max_steps) {
            result = VELO_TASK_STATUS_YIELD;
            break;
        }
        steps++;
        tl_velo_task_storage = task->storage;
        tl_velo_exception_frame =
            task->storage != NULL ? task->storage->exception : NULL;
        velo_task_status_t st = task->run_fn(task);
        if (st == VELO_TASK_STATUS_YIELD) {
            continue;
        }
        if (st == VELO_TASK_STATUS_SUCCESS || st == VELO_TASK_STATUS_FAILURE) {
            result = st;
            break;
        }
        /* BLOCKED / BLOCKED_RECEIVE (with no scheduler there is no wakeup) or
         * a passive state leaking out of the run_fn: refuse loudly instead of
         * spinning or hanging. */
        VELO_RAISE_EXCEPTION(task, VELO_ERROR_TASK_BLOCKED,
                             "velo_task_drive: task returned a non-terminal "
                             "status — a driven task must not block");
        result = VELO_TASK_STATUS_FAILURE;
        break;
    }
    tl_velo_task_storage = prev_storage;
    tl_velo_exception_frame = prev_exc;
    (void)velo_task_running_swap(prev_running);
    return result;
}

void
velo_internal_raise_tiny(velo_task_error_t *err, int32_t code, const char *file,
                         uint32_t line)
{
    err->error_code = code;
    err->error_file = file;
    err->error_line = line;
}

#if !VELO_CONFIG_TINY
void
velo_internal_raise_full(velo_task_error_t *err, int32_t code, const char *file,
                         uint32_t line, const char *msg)
{
    err->error_code = code;
    err->error_file = file;
    err->error_line = line;
    if (msg) {
        snprintf(err->error_msg, sizeof(err->error_msg), "%s", msg);
    } else {
        err->error_msg[0] = '\0';
    }
}
#endif

const char *
velo_task_get_error_msg(velo_task_header_t *task)
{
    if (!task) {
        return "";
    }
#if VELO_CONFIG_TINY
    return "";
#else
    return velo_task_exception(task)->error_msg;
#endif
}
