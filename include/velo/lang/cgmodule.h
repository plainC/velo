/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgmodule.h
 * @brief What a `velo --emit-module` unit calls to fill its result slot.
 *
 * The slot's meaning is @ref velo_module_result_t; this is the one place a
 * generated task's exit state becomes that record. Out of line: it runs once
 * per task, and every built module should not freeze its logic.
 */
#ifndef VELO_LANG_CGMODULE_H
#define VELO_LANG_CGMODULE_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/cgrt.h" /* velo_cg_site_t */
#include "velo/module.h"    /* velo_module_result_cell_t */
#include "velo/types.h"     /* velo_error_code_t */

/**
 * @brief Record a module entry's exit and publish it. The LAST store a task
 *        makes to itself: a reader on another thread may release it after.
 *
 * @param velo__c    The task's own cell.
 * @param velo__ret  `main`'s int return; 1 for the error half; 0 otherwise.
 * @param velo__fault The latched runtime fault, or VELO_SUCCESS.
 * @param velo__err  The rendered error half, heap-owned, or NULL. Freed here,
 *                   since a module has no driver to read it.
 * @param velo__site Where the fault was, or NULL.
 * @param velo__msg  The fault's message, or NULL.
 * @param velo__cancelled The task was terminated rather than finishing.
 */
void velo_cgmodule_finish(velo_module_result_cell_t *velo__c, int64_t velo__ret,
                          velo_error_code_t velo__fault, char *velo__err,
                          const velo_cg_site_t *velo__site,
                          const char *velo__msg, bool velo__cancelled);

#endif /* VELO_LANG_CGMODULE_H */
