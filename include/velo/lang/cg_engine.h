/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cg_engine.h
 * @brief The async engine driver the C code-generation backend relies on.
 *
 * The C backend (codegen.c) is native-only: it lowers a domain.velo program to
 * boxing-free C over concrete C types (int64_t / double / bool / generated
 * struct + container types), never the tagged `velo_lang_value_t`. The legacy
 * boxed lowering (which emitted calls to a family of `velo_cg_*` value helpers)
 * was removed. The remaining runtime helpers are velo_cg_run_task, which
 * hosts a generated *suspending* (`sleep`/async) `main` on an engine so the
 * timer heap that wakes a parked task is actually driven — one core by
 * default, `VELO_CORES` cores on request — and
 * velo_cg_place, where an emitted remote-safe child is placed.
 */
#ifndef VELO_LANG_CG_ENGINE_H
#define VELO_LANG_CG_ENGINE_H

#include "velo/types.h" /* velo_error_code_t */

struct velo_task_header; /* velo/task.h — the generated task's header */

/** Run @p task to completion on a fresh engine (the timer heap the engine
 * drains is what wakes a `sleep`-parked task): `VELO_CORES` ordinary
 * schedulers (default 1 — the historical single-core engine) plus
 * `VELO_EXTERN_SCHEDULERS` dedicated ones, booted by velo_lang_cluster_boot
 * exactly as the VM boots them. Encapsulates the scheduler / engine
 * lifecycle so a generated program needs no private runtime headers. A
 * refused boot is reported on stderr and returns non-success with @p task
 * never queued. A DEADLOCK (the run ended with @p task still
 * parked and nothing able to wake it) is reported here too — the VM's
 * `velo: runtime error: deadlock: ...` line on stderr — and returns
 * VELO_ERROR_LANG_DEADLOCK: @p task never finished, so its result must NOT
 * be read (single-core it was cancelled and drained). On VELO_SUCCESS the
 * caller reads any result off the task struct; either way it then
 * velo_task_destroy()s @p task. */
velo_error_code_t velo_cg_run_task(struct velo_task_header *task);

/**
 * @brief Where an emitted REMOTE-SAFE child goes: the
 *        scheduler an emitted `velo__nursery_spawn_on` names.
 *
 * The generated unit's spelling of velo_lang_cluster_place (the core's
 * placement policy, round-robin over the cores velo_cg_run_task booted
 * from VELO_CORES) — that header is private to the runtime
 * (src/velo/core/lang_cluster.h pulls the private thread.h) and an
 * emitted program compiles against the public headers alone, the same
 * reason velo_cg_run_task hosts the boot. NULL ("the current scheduler",
 * the historical local spawn) on a single-core run. Only on a scheduler
 * thread of the booted run (a spawner's home).
 */
velo_scheduler_t *velo_cg_place(void);

#endif /* VELO_LANG_CG_ENGINE_H */
