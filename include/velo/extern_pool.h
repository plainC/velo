/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file extern_pool.h
 * @brief The free pool of DEDICATED scheduler ids (scheduler-scale S4).
 *
 * `--extern-schedulers=N` boots N dedicated schedulers at the indices above
 * the ordinary cores. They are excluded from work-stealing and receive work
 * only by explicit dispatch: a COMPLEX (long-running) or NEVER-RETURNING
 * `@extern` is sent to one so it cannot stall an ordinary velo scheduler. This
 * pool tracks which of those ids are idle.
 *
 * A LIFO under a mutex, deliberately: acquire/release happen once per
 * complex-extern DISPATCH, not per call step — rare, cold operations where
 * a lock is honest and the LIFO keeps the hottest scheduler (warm caches,
 * likely awake) first.
 *
 * Exhaustion is the CALLER's error to surface (the spec: "error if none
 * available", naming --extern-schedulers). There is no silent inline
 * fallback anywhere in this design — a mainloop extern run inline stalls a
 * velo scheduler forever, which is the exact failure the pool exists to
 * prevent.
 */

#ifndef VELO_EXTERN_POOL_H
#define VELO_EXTERN_POOL_H

#include <stdbool.h>
#include <stddef.h> /* size_t */
#include <stdint.h>

#include "velo/macros.h" /* VELO_MUST_CHECK */

/**
 * @brief Initialise the (process-global) pool with the id range
 * [@p first_id, @p first_id + @p count). Boot-time, before any acquirer
 * runs; count 0 is a valid empty pool (every acquire fails). Returns false
 * on allocation failure or if already initialised.
 */
VELO_MUST_CHECK bool velo_extern_pool_init(uint32_t first_id, uint32_t count);

/**
 * @brief Take an idle dedicated scheduler id, LIFO. Returns -1 when the
 * pool is exhausted (or was never initialised) — the caller surfaces that
 * as an error naming --extern-schedulers, never as an inline fallback.
 * MUST_CHECK: an ignored acquire silently consumes a dedicated scheduler
 * for the process lifetime — nothing else can release it.
 */
VELO_MUST_CHECK int velo_extern_pool_acquire(void);

/**
 * @brief Return an acquired id to the pool. Ignores ids the pool
 * does not own and double-releases (each guarded — a release must not be
 * able to corrupt the free list). A NEVER-RETURNING extern's id is, by
 * definition, never released.
 */
void velo_extern_pool_release(uint32_t id);

/** @brief Idle ids currently in the pool (diagnostics / tests). */
uint32_t velo_extern_pool_idle_count(void);

/**
 * @brief Mark an ACQUIRED id as claimed by a runtime="noreturn" extern:
 * its thread is inside a C call that never returns, so the tier's
 * teardown must SKIP joining it (the thread dies with the process — a
 * deliberate leak, recorded in extern_tier.c). Never released.
 */
void velo_extern_pool_mark_noreturn(uint32_t id);

/**
 * @brief How many dedicated ids were EVER marked never-returning in this
 * process. STICKY: never decremented and NOT reset by
 * velo_extern_pool_fini (the per-id marks are freed there, this count is
 * not), so a caller can snapshot it before a run and compare after the
 * tier's teardown. A change means a noreturn job is still executing on a
 * leaked thread and may still read anything its caller handed it — the
 * VM's program teardown reads it to decide to RETAIN the compiled
 * program instead of freeing it.
 */
uint32_t velo_extern_pool_noreturn_claims(void);

/**
 * @brief Is @p id a DEDICATED scheduler (in the tier's id range)?
 *
 * False when no tier was booted. Read by the cooperative watchdog (R4):
 * a dedicated scheduler's whole purpose is to block inside a declared
 * long-running C call, so the slice budget does not apply there — a
 * per-job overrun warning is the watchdog crying wolf, and the
 * saturating overrun count would misrepresent declared blocking as
 * misbehaviour in ps/proc. The exemption is EXACT because a dedicated
 * scheduler steals nothing (steal_domain 0) and is only ever handed
 * extern jobs by explicit dispatch — a change that queues an ordinary
 * task there widens this exemption to it. One teardown exposure,
 * documented not closed: a MISLABELED noreturn symbol that returns
 * after tier teardown reaches the watchdog's next check against a
 * fini'd pool (a destroyed mutex) — inside the residue extern_tier.c
 * already names for that path.
 */
bool velo_extern_pool_id_dedicated(uint32_t id);

/** @brief Whether @p id was marked never-returning (teardown reads it). */
bool velo_extern_pool_id_noreturn(uint32_t id);

/** The NATIVE noreturn job's task type ('Y'; the VM's ffi job is 'X'). */
#define VELO_EXTERN_NRT_TASK_TYPE 0x59

/**
 * @brief Dispatch a fire-and-forget NATIVE noreturn job (S7a): acquire a
 * dedicated scheduler, mark it never-returning, and post a task that
 * calls @p fn(@p arg) — which by declaration never returns (a return is
 * logged and the scheduler stays claimed). The EMITTED C's velo_extnrt_
 * wrappers are the callers: @p arg is a heap-packed argument block the
 * job owns forever (the deliberate noreturn leak posture).
 *
 * @p name is the extern's symbol name for diagnostics (a static string
 * the emitted C bakes in; the mislabeled-return warning names it — a
 * nameless warning identifies nothing once several noreturn externs
 * exist, the review's point).
 *
 * @return false when @p fn is NULL, no dedicated scheduler is free (the
 * caller surfaces the no-inline-fallback error), or on allocation
 * failure — with everything unwound, nothing marked.
 */
VELO_MUST_CHECK bool velo_extern_pool_dispatch_noreturn(void (*fn)(void *arg),
                                                        void *arg,
                                                        const char *name);

struct velo_future;

/**
 * @brief Dispatch a runtime="complex" NATIVE job (S7b): acquire a
 * dedicated scheduler and post a task that calls @p fn(@p arg) — the
 * trampoline computes its result into the FIRST @p ret_size BYTES of
 * @p arg (the arg block's ret-first layout) — then releases the
 * scheduler back to the pool, FULFILS @p f with those @p ret_size raw
 * bytes (the emitted await park's velo_future_get reads them into the
 * typed binding local — int64/double/pointer are all 8 on LP64, a
 * native struct result as many bytes as its own C type), frees @p arg,
 * releases the job's own future reference, and ends the in-flight count
 * last.
 *
 * @p ret_size is the emitted C's own `sizeof` of the arg block's `ret`
 * union — 8 for every scalar/handle return (scheduler-scale Slice A and
 * earlier), or a native struct member's size for Slice B's admitted
 * struct RESULT. The caller (codegen's emitted wrapper) computes it,
 * never this function. Two INDEPENDENT defenses keep it within
 * VELO_CONFIG_PAYLOAD_MAX, because the codegen GATE's own bound
 * (extern_native_struct_c_size, codegen_classify_call.c) is a MODEL over the
 * struct's DECLARED fields — DEC-CX-4 legitimately allows those to be a leading
 * prefix of a larger real C record, so the gate alone cannot see every
 * oversize case: the emitted wrapper's own `_Static_assert` on the real
 * header type's `sizeof` (emit_extern_cpx_wrappers) is the exact backstop,
 * since only a C compiler reading the header knows that size. This
 * function REFUSES (returns false, consuming nothing) rather than
 * truncating when @p ret_size exceeds the cap regardless — belt to that
 * assert's suspenders, for whatever reaches here despite both.
 *
 * @p f is CALLER-MINTED (the emitted program's future pool, exactly as
 * a spawn's future is) so the await machinery's recycle works
 * unchanged. THE JOB TAKES ITS OWN REFERENCE — which is also what makes
 * the pool recycle's single-core precondition hold here despite a
 * MULTI-CORE producer: the recycle drops only the pool's reference, so
 * the cell stays alive through the tier thread's post-store reads
 * inside the resolve (future_pool.h's recorded UAF window), and the
 * job's release after the fulfil fully returns is what frees.
 *
 * On false (@p fn NULL, no dedicated scheduler free — the caller
 * surfaces the no-inline-fallback error — allocation failure, or
 * @p ret_size over VELO_CONFIG_PAYLOAD_MAX) NOTHING is consumed: @p arg and
 * @p f stay the caller's to unwind and the in-flight count is untouched.
 */
VELO_MUST_CHECK bool velo_extern_pool_dispatch_complex(void (*fn)(void *arg),
                                                       void *arg,
                                                       struct velo_future *f,
                                                       const char *name,
                                                       size_t ret_size);

/**
 * @brief In-flight extern-job accounting (scheduler-scale S6a).
 *
 * A dispatched runtime= extern job calls _begin before it is posted to a
 * dedicated scheduler and _end after its promise resolves (the S6
 * dispatcher owns the pairing). The ENGINE reads the count: a PAIRLESS
 * host engine — the lang boots' core 0 — whose only pending work is a
 * future waiter would otherwise exit IDLE and abandon the parked caller
 * (the first extern_tier.h obligation). While jobs are pending its idle
 * arms POLL instead of exiting, which also discharges the second
 * obligation (the return wake): a resolve is observed by the next
 * pass's future poll, so no cond is needed on a pairless target. The
 * count is process-global and atomic — the incrementer and the reader
 * are different threads by construction; it is deliberately NOT part of
 * the pool's init/fini lifecycle (a job can be counted only while a
 * booted tier exists to run it).
 *
 * TWO CONTRACT TERMS the engine arm actually depends on (review, S6a):
 *
 *  1. THE CALLER MUST BE PARKED ON THE JOB'S FUTURE, on the dispatching
 *     engine, before the dispatching slice returns. The keep-alive arm
 *     is (pending || ready) AND has_future_waiters — the counter alone
 *     holds nothing alive: a fire-and-forget dispatch, or a caller
 *     parked on a mailbox instead, gets the historical IDLE exit and
 *     the tier thread then fulfils a future whose owner may be torn
 *     down.
 *  2. EVERY _begin IS MATCHED ON EVERY PATH, failed dispatches
 *     included. An unmatched begin leaves pending > 0 forever — a
 *     pairless host with any waiter then polls at 2 kHz indefinitely
 *     and run_cluster's staged join never completes. The _end assert
 *     catches only the opposite error, and only in Debug (an unpaired
 *     _end WRAPS in Release — the same eternal spin).
 */
void velo_extern_job_begin(void);

/** @brief End one in-flight extern job (see velo_extern_job_begin). */
void velo_extern_job_end(void);

/** @brief In-flight extern jobs right now (see velo_extern_job_begin). */
uint32_t velo_extern_jobs_pending(void);

/**
 * @brief Tear the pool down (teardown-time, after every engine thread
 * joined). Idempotent; a fresh init may follow (tests).
 */
void velo_extern_pool_fini(void);

#endif /* VELO_EXTERN_POOL_H */
