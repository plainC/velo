/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/module_command.h"

#include <stddef.h>
#include <stdint.h>

#include "velo/lang/print_stream.h"
#include "velo/module.h"
#include "velo/task.h"
#include "velo/text_out.h"
#include "velo/types.h"

/* The traits that mean "this task may PARK", and therefore that it must not be
 * handed to a driver with nothing to resume it.
 *
 * VELO_TASK_FLAG_BLOCKING_IO is deliberately NOT in the set: it declares
 * synchronous, potentially slow I/O — stdio — which is exactly what a
 * command's output IS. Refusing it would refuse the whole use case while
 * proving nothing, since a blocking write completes within the slice. The
 * others each name a mechanism that suspends.
 *
 * A `velo --emit-module` task that lowers to a state machine declares
 * VELO_TASK_FLAG_SUSPENDS, so for a generated module this is the guarantee. For
 * a hand-written C module it stays advisory: a task that parks without
 * declaring a flag still parks. */
#define VELO_APPS_MODULE_PARKS                                                 \
    ((uint32_t)(VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING |       \
                VELO_TASK_FLAG_IO_WAITER | VELO_TASK_FLAG_PERIODIC |           \
                VELO_TASK_FLAG_SUSPENDS))

/* The one drive. @p capture installs @p out as the print stream around the
 * task; without it the caller's own slots stand and @p out takes refusals. */
static int
module_command_drive(const char *module, const char *task, FILE *out,
                     const char *args, velo_module_result_t *result,
                     bool capture)
{
    if (out == NULL) {
        return -1;
    }
    if (module == NULL || task == NULL) {
        velo_text_printf(out,
                         "velo: module command: no module or task named\n");
        return -1;
    }
    if (velo_module_find(module) == NULL) {
        /* Told apart from a bad task name on purpose: "the module is not in
         * this build" and "the module has no such task" are different things
         * to go and fix, and a module command is exactly the surface whose
         * module may legitimately be absent (a build that did not select it).
         */
        velo_text_printf(out, "%s: module not loaded\n", module);
        return -1;
    }
    /* From before the make: a task takes its table where it is made, and a
     * dispatcher running with a stream of its own would hand it that one. */
    FILE *prev_stream = capture ? velo_lang_set_print_stream(out) : NULL;
    velo_task_header_t *t = velo_module_make(module, task, args);
    if (t == NULL) {
        if (capture) {
            (void)velo_lang_set_print_stream(prev_stream);
        }
        velo_text_printf(out, "%s: cannot create task '%s'\n", module, task);
        return -1;
    }
    /* The INFO query BEFORE the run, on the real instance: the info path reads
     * only the run_fn's static const record (the same seam `help <command>`
     * uses on a stub header), so it cannot disturb the task it is about to
     * run. Asking after would be asking a task that had already parked. */
    const velo_task_info_t *info = velo_task_request_info(t);
    if (info != NULL && (info->flags & VELO_APPS_MODULE_PARKS) != 0) {
        velo_text_printf(out,
                         "%s: task '%s' declares that it suspends; a command's "
                         "synchronous handler has no engine to resume it\n",
                         module, task);
        velo_task_destroy(t);
        if (capture) {
            (void)velo_lang_set_print_stream(prev_stream);
        }
        return -1;
    }
    /* velo_task_drive, NOT a bare `t->run_fn(t)` — it is the sanctioned
     * engine-less driver (task.h), and the three differences are each a real
     * case this surface has:
     *   - it LOOPS ON YIELD. Yielding is not parking and no flag describes it,
     *     so the guard above cannot see it; a single entry would report such a
     *     task as unfinished and then tear it down mid-body, skipping its
     *     `terminate:`.
     *   - it installs the driven task's own STORAGE and EXCEPTION FRAME in the
     *     thread-locals for each entry, which scheduler dispatch would have
     *     done and a bare call does not — so a VELO_RAISE_EXCEPTION inside the
     *     task lands in the task's own frame instead of the thread fallback.
     *   - a task that BLOCKS becomes a named refusal
     *     (VELO_ERROR_TASK_BLOCKED) rather than an unexplained status number.
     * Budget 0 = unbounded: a step ceiling is the command's own sense, not a
     * number this bridge could pick, and the flag guard above is what keeps a
     * task that could never finish from getting here.
     *
     * WRAPPED IN THE PRINT STREAM (EMB4), which is what makes this a shell
     * command rather than a program that happens to run here. A velo task says
     * "output" with `print`, and both backends resolve that to
     * velo_lang_print_stream() — so installing @p out for the duration of the
     * drive puts the program's text exactly where every C builtin puts its
     * own, so a caller reading @p out gets a velo-written command's text.
     *
     * SAVE AND RESTORE, never "set then clear". The slot is per-thread and
     * outlives this call; leaving it installed would send the NEXT command's
     * output — and any later velo program on this thread — into a stream the
     * dispatcher has since closed. Restoring the previous value also makes the
     * call nest, which a clear-to-NULL would not.
     *
     * THE BYTES ARE COPIED, and nothing is aliased: `fwrite` puts them in the
     * caller's stream, so no pointer into the task's arena or string pool ever
     * crosses this boundary and the arena may be (and is) torn down at
     * `terminate:` a few instructions later. That is the copy-not-alias rule
     * the struct-invariant conversions settled, obtained here for free.
     *
     * A FAULT MID-PRINT keeps what it already wrote: the bytes are in @p out
     * the moment the fwrite returns, and the emitted task's fault edge jumps to
     * its terminate rather than unwinding anything. So a command that printed
     * three lines and then divided by zero shows three lines — what a C
     * builtin that returned early would show. The fault itself crosses in the
     * task's result slot, read below. */
    velo_task_status_t st = velo_task_drive(t, 0);
    if (capture) {
        (void)velo_lang_set_print_stream(prev_stream);
    }
    if (st != VELO_TASK_STATUS_SUCCESS) {
        velo_text_printf(
            out, "%s: task '%s' did not run to completion (status %d)\n",
            module, task, (int)st);
        /* RELEASE, not destroy, on THIS arm. velo_task_destroy is the terminal
         * gut path — it eagerly drains and destroys the mailbox and releases
         * storage — and a task that came back BLOCKED is still registered with
         * the scheduler's io/timer/future registry, which holds its own
         * reference. Gutting it here would strip a task that is still live, so
         * this drops only OUR reference, which is what task.h's contract asks
         * of cleanup code. */
        velo_task_release(t);
        return -1;
    }
    /* Copied out: the record is inside the task, freed just below. */
    const velo_module_result_t *r = NULL;
    int have = velo_module_task_result(module, t, &r);
    if (have == 1 && result != NULL) {
        velo_module_result_copy(result, r);
    }
    /* The creation reference is ours and nothing else took one — the task ran
     * to completion and was never queued, so no scheduler holds one either.
     * This is the same drop tests/system/codegen_driver.c makes after
     * velo_cg_run_task, and leaving it out leaks the whole task struct
     * (measured under LSan, and replanted as this file's teeth-check). */
    velo_task_destroy(t);
    return have == 1 ? 1 : 0;
}

int
velo_apps_module_command_run_result(const char *module, const char *task,
                                    FILE *out, const char *args,
                                    velo_module_result_t *result)
{
    return module_command_drive(module, task, out, args, result, true);
}

int
velo_apps_module_command_run_streams(const char *module, const char *task,
                                     FILE *diag, const char *args,
                                     velo_module_result_t *result)
{
    return module_command_drive(module, task, diag, args, result, false);
}

bool
velo_apps_module_command_run(const char *module, const char *task, FILE *out,
                             const char *args)
{
    (void)velo_apps_module_command_run_result(module, task, out, args, NULL);
    return false;
}

bool
velo_apps_module_command_report(const char *module, const char *task, FILE *out,
                                const char *args)
{
    velo_module_result_t result;
    if (velo_apps_module_command_run_result(module, task, out, args, &result) ==
            1 &&
        result.status != 0 && result.text[0] != '\0') {
        velo_text_printf(out, "%s\n", result.text);
    }
    return false;
}
