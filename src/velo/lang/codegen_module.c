/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_module.c
 * @brief The `--emit-module` surface of a unit: its gate (module_entry_ok)
 * and the factories, task table, result reader and manifest
 * (emit_module_surface). Split out of codegen_program.c; the seam is
 * codegen_stmt_internal.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"    /* the async run/type names */
#include "velo/lang/codegen_classify_internal.h" /* task_is_owner_shape */
#include "velo/lang/codegen_feature_internal.h"  /* program_has_emit */
#include "velo/lang/codegen_internal.h"          /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"     /* the entry predicates */

/* ---------------------------------------------------------------------------
 * `--emit-module` — the MODULE surface (EMB3)
 *
 * A velo source packaged as a `velo_module_manifest_t`, so the loader that
 * already exists (docs/modules.md) accepts it: statically linked through the
 * `VELO_MODULES` CMake option, or `dlopen`ed as a plugin — the same unit both
 * ways, because `VELO_MODULE` itself emits the fixed `velo_module_entry`
 * export under `VELO_MODULE_SHARED` and nothing here has to know which.
 *
 * WHAT A FACTORY OWES, AND WHY THE ENTRY TASK ALREADY PAYS IT. A
 * `velo_module_task_fn_t` returns a `velo_task_header_t *` with refcount 1,
 * ready to queue, whose lifetime the CALLER owns. The driver's boot
 * (tests/system/codegen_driver.c) brings a generated program up in exactly
 * three steps before it reaches an engine — calloc the entry task struct, init
 * its header, mark it READY — and everything the task needs at run time is a
 * MEMBER of that struct (the arena, the file/chan/socket pools, the error
 * latch), created by the run_fn's prologue and freed by its epilogue. So the
 * factory IS those three steps, and the fourth (`velo_cg_run_task`: a
 * scheduler, attaching it to this thread, a one-core engine, a tick loop) is
 * deliberately absent:
 * the caller's engine is the one that runs it, which is the whole point of a
 * module. Proven end to end before any of this was written — a hand-written
 * factory over an unmodified `--emit-c` unit minted, ran and freed cleanly
 * under LSan on a host-owned engine, for a sync AND an async entry.
 * ------------------------------------------------------------------------ */

/* THE `--emit-module` GATE. Two refusals the checker cannot make. The first is
 * an `@export` in the same unit. `--emit-lib` is the mode for a C-callable
 * function; carrying both surfaces in one unit would put the export boot's
 * `<stem>_init`/`_fini` pair beside a factory whose task creates the very same
 * arena and pools per instance, i.e. two lifetimes for one set of resources.
 * Split the file, or pick a mode.
 *
 * A `main` that parks is admitted, unless the unit uses `Emit`: it declares
 * VELO_TASK_FLAG_SUSPENDS, a host engine runs it, and the shell's engine-less
 * synchronous `run` seam refuses it by name (velo_apps_module_command_run).
 * That `Emit` refusal is the second.
 *
 * A C-name clash with an entry is the third.
 *
 * Reports through cg_fail (so `--emit-module` fails loudly), never
 * CG_DECLINE: the program lowers — the author asked for a packaging this mode
 * cannot give. */
bool
module_entry_ok(cg_t *cg)
{
    /* UNREACHABLE, and it still reports. Module mode is not library mode, so
     * the entry rule above has already refused a file with no `main` — and its
     * wording ("the C backend needs a `main` task to compile") is the right
     * one either way, because in this mode `main` IS the module's task. A
     * bare `return false` here would exit the emitter with nothing written and
     * nothing said, which is the one outcome this file must never have. */
    const velo_ast_node_t *entry = find_main_task(cg);
    if (entry == NULL) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                "`--emit-module` packages a program's `main` as the module's "
                "task: this file has none");
        return false;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (is_export_task(d)) {
            cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                    "`--emit-module` and `@export` are two different "
                    "packagings of one file: a module mints a TASK for an "
                    "engine to run, `--emit-lib` emits a C function the host "
                    "calls. Split the file, or drop one");
            return false;
        }
    }
    /* The Emit host and envelope chain are file-scope, one set per process in a
     * driver. Instances of a parking task overlap, and so may those of several
     * entries; the first to finish would tear the set down under the others. */
    if (program_has_emit(cg)) {
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind != VELO_AST_TASK_DECL || !is_entry_task(cg, d)) {
                continue;
            }
            if (task_emits_async_run(cg, d) || !is_main_task(d)) {
                cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                        "`--emit-module` cannot package a parking or second "
                        "entry in a program using `Emit`: its host is one per "
                        "unit and live instances of the task would share it");
                return false;
            }
        }
    }
    return true;
}

/* One entry's factory.
 *
 * AN ENTRY IS NAMED BY ITS VELO NAME, not an invented one. A lookup key nobody
 * wrote is a second spelling of the entry rule, and the entry rule is the one
 * thing a reader of the .velo can already see. */
static void
emit_module_entry_factory(cg_t *cg, cx_node_t *seq,
                          const velo_ast_node_t *entry)
{
    cx_push(cg, seq, cx_text(cg, "static velo_task_header_t *\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo__module_%s_%.*s_make(const char *velo__args)\n{\n",
                     cg->module_name, (int)entry->text_len, entry->text));
    /* THE ARGUMENT LINE CROSSES BY COPY, or not at all (EMB5).
     *
     * `main()` still ignores it — that is the compatible form and the one
     * vhello uses — and it says `(void)` rather than dropping the parameter
     * silently. `main(args: str)` receives it, and the copy is MANDATORY, not
     * defensive: `velo_module_make`'s @p args is BORROWED for the call, and a
     * caller may hand it a pointer into a STACK LOCAL — dead the moment the
     * factory returns, long before the task runs. Aliasing it would be a
     * use-after-free that prints the right answer whenever the stack happens
     * not to have been reused, which is the class an ASan pin exists for.
     *
     * The copy rides in the TASK'S OWN ALLOCATION (one calloc, sized
     * `sizeof *velo__t + n + 1`, the bytes laid out immediately after the
     * struct) rather than in a second malloc, so it has exactly the task's
     * lifetime and `free(task)` — wherever that happens, terminate or not —
     * reclaims it. See the struct member's comment for the destroy paths that
     * made a separate allocation the wrong answer.
     *
     * NULL normalizes to "", the same reading `cmd_echo` gives a bare `echo`:
     * the shell passes NULL when nothing follows the command word, and an entry
     * that asked for a line should see an empty one, never a null. */
    const velo_ast_node_t *args_param = entry_args_param(cg, entry);
    if (args_param == NULL) {
        cx_push(cg, seq,
                cx_text(cg,
                        "    /* This entry takes no arguments: the caller's "
                        "line is not passed through. */\n"
                        "    (void)velo__args;\n"));
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, lower_async_type_name(cg, entry));
        cx_push(cg, seq,
                cx_text(cg, " *velo__t = "
                            "calloc(1, sizeof *velo__t);\n"
                            "    if (velo__t == NULL) {\n"
                            "        return NULL;\n"
                            "    }\n"));
    } else {
        cx_push(cg, seq,
                cx_text(cg,
                        "    /* The caller's argument line, copied into the "
                        "task's own\n"
                        "     * allocation: it is BORROWED for this call only "
                        "(velo/module.h),\n"
                        "     * so it must not be aliased. NULL reads as the "
                        "empty line. */\n"
                        "    const char *velo__src = velo__args != NULL ? "
                        "velo__args : \"\";\n"
                        "    size_t velo__n = strlen(velo__src);\n    "));
        cx_push(cg, seq, lower_async_type_name(cg, entry));
        cx_push(cg, seq,
                cx_text(cg,
                        " *velo__t =\n"
                        "        calloc(1, sizeof *velo__t + velo__n + 1);\n"
                        "    if (velo__t == NULL) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    char *velo__buf = (char *)(velo__t + 1);\n"
                        "    memcpy(velo__buf, velo__src, velo__n + 1);\n"
                        "    velo__t->velo__args = velo__buf;\n"));
    }
    /* A Domain-owning main is messaging-tier: its header is a
     * velo_messaging_task_header_t with the runnable base at `header.base`,
     * exactly as tests/system/codegen_driver.c's VELO_CG_MAIN_MESSAGING arm
     * spells it.
     *
     * Type `'U'` — the SAME discriminator that driver stamps on this very
     * struct, and the one codegen_async.c gives a spawned child. The factory
     * and the driver are two boots of one task, so a task that reported a
     * different type in `ps`/`proc` depending on how it was packaged would be
     * one fact with two answers. */
    bool messaging = task_is_owner_shape(cg, entry->mod_id, entry);
    cx_push(cg, seq,
            cx_text(cg, messaging ? "    velo_messaging_task_header_init("
                                    "&velo__t->velo__header, 'U', "
                                  : "    velo_task_header_init("
                                    "&velo__t->velo__header, 'U', "));
    cx_push(cg, seq, lower_async_run_name(cg, entry));
    cx_push(cg, seq,
            cx_text(cg, messaging
                            ? ");\n"
                              "    velo__t->velo__header.base.sched_state = "
                              "VELO_TASK_STATUS_READY;\n"
                              "    return &velo__t->velo__header.base;\n}\n\n"
                            : ");\n"
                              "    velo__t->velo__header.sched_state = "
                              "VELO_TASK_STATUS_READY;\n"
                              "    return &velo__t->velo__header;\n}\n\n"));
}

/* One arm of the reader: the entries are told apart by run_fn, so a table of
 * several needs no change to the manifest. */
static void
emit_module_entry_result_arm(cg_t *cg, cx_node_t *seq,
                             const velo_ast_node_t *entry)
{
    bool messaging = task_is_owner_shape(cg, entry->mod_id, entry);
    cx_push(cg, seq, cx_text(cg, "    if (velo__task->run_fn == "));
    cx_push(cg, seq, lower_async_run_name(cg, entry));
    cx_push(cg, seq, cx_text(cg, ") {\n        "));
    cx_push(cg, seq, lower_async_type_name(cg, entry));
    cx_push(cg, seq,
            cx_text(cg, " *velo__t =\n            VELO_CONTAINER_OF("
                        "velo__task, "));
    cx_push(cg, seq, lower_async_type_name(cg, entry));
    cx_push(cg, seq,
            cx_textf(cg,
                     ", velo__header%s);\n"
                     "        return velo_module_result_read(&velo__t->"
                     "velo__module_result);\n"
                     "    }\n",
                     messaging ? ".base" : ""));
}

/* The module surface, emitted LAST (after the fault-site table, which the
 * entry tasks' own epilogues read): the factories, the task table, the result
 * reader and the manifest. */
void
emit_module_surface(cg_t *cg)
{
    if (cg->failed) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* The module surface (`--emit-module`, EMB3): a "
                        "factory per entry task above,\n"
                        " * and the manifest the loader registers. The caller "
                        "owns what a factory\n"
                        " * returns (refcount 1, ready to queue) — see "
                        "velo/module.h. */\n"));
    size_t nentries = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_entry_task(cg, d)) {
            emit_module_entry_factory(cg, seq, d);
            nentries++;
        }
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "static const velo_module_result_t *\n"
                     "velo__module_%s_result(velo_task_header_t *velo__task)\n"
                     "{\n",
                     cg->module_name));
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_entry_task(cg, d)) {
            emit_module_entry_result_arm(cg, seq, d);
        }
    }
    cx_push(cg, seq, cx_text(cg, "    return NULL;\n}\n\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "static const velo_module_task_t velo__module_%s_tasks[] "
                     "= {\n",
                     cg->module_name));
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_entry_task(cg, d)) {
            cx_push(cg, seq,
                    cx_textf(cg, "    {\"%.*s\", velo__module_%s_%.*s_make},\n",
                             (int)d->text_len, d->text, cg->module_name,
                             (int)d->text_len, d->text));
        }
    }
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_push(cg, seq,
            cx_textf(cg,
                     "VELO_MODULE(%s, 0, 1, 0, \"%s\",\n"
                     "            \"Generated from %s.velo by the C backend\","
                     "\n"
                     "            .tasks = velo__module_%s_tasks, "
                     ".task_count = %zu,\n"
                     "            .task_result = velo__module_%s_result);\n",
                     cg->module_name, cg->module_name, cg->module_name,
                     cg->module_name, nentries, cg->module_name));
    cx_write(cg, seq);
}
