/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen.h
 * @brief The C code-generation backend for domain.velo.
 *
 * The C backend, alongside the bytecode VM (compiler.c + vm.c): it lowers a
 * checked program to readable C source over
 * the Velo runtime. Each `task` becomes a `static velo_lang_value_t` function;
 * operators become @c velo_cg_* calls (cgrt.h). User identifier names and
 * source comments are preserved, compiler temporaries are named for their
 * purpose, and the emitted text is byte-deterministic BY CONSTRUCTION: the
 * printer alone shapes it (4-space indent, one statement per line), with no
 * formatting pass, no external tool, and no dependence on what is or is not
 * installed on PATH. Run it through your own `clang-format` (or any other
 * formatter) afterward if you want one — that is not this backend's job, and it
 * is also why you may want to: the printer does NO LINE WRAPPING — a long
 * expression or a reflowed comment can run well past 80 columns, which
 * clang-format would paper over on a dev box that had it on PATH.
 *
 * The target is the **non-suspending scalar core**, built up incrementally.
 * Lowered so far: scalars (int/float/bool/None), arithmetic / bitwise / shift /
 * ordering / equality / unary operators, locals (`let` + `=`/`+=`/`-=`,
 * function-scoped), `if`/`elif`/`else`, `while`, `return`, user-task **calls**
 * (incl. recursion), and **for-in-`range`**. Not yet lowered — reported as an
 * unsupported-construct error (VELO_ERROR_LANG_UNSUPPORTED): `and`/`or`,
 * chained comparisons, and every compound / suspending construct.
 */
#ifndef VELO_LANG_CODEGEN_H
#define VELO_LANG_CODEGEN_H

#include <stdbool.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */
#include "velo/types.h"      /* velo_error_code_t */

/**
 * @brief Emit C for a checked @p program to @p out.
 *
 * @p program must already have passed the type checker. On an unsupported
 * construct, returns a non-success code and fills @p diag (may be NULL). The
 * output is the printer's raw text — always, on every platform and
 * regardless of what tools are installed: no formatting pass
 * runs over it, so the same program emits the same bytes everywhere.
 */
velo_error_code_t velo_lang_codegen_c(const velo_ast_node_t *program, FILE *out,
                                      velo_lang_eval_diag_t *diag);

/**
 * @brief Write `--why-not-rewind`'s scope trace (velo_lang_scope_trace's rows)
 *        of the unit the NATIVE backend lowers, to @p out: the program after
 *        the recording check, the reachability prune and the nested park
 *        hoist, which is the tree the exit plan judges its loops on. Runs the
 *        backend's own pipeline up to its native gate and emits nothing.
 *
 * @return true when the trace was written; false when the program does not
 * lower natively (or does not check). Either way @p program may have been
 * rewritten the way velo_lang_codegen_c leaves it (the hoist is permanent),
 * so a caller that wants the plain checked tree loads the program again.
 */
bool velo_lang_codegen_scope_trace(const velo_ast_node_t *program, FILE *out);

/**
 * @brief True iff the C emitted by the most recent @ref velo_lang_codegen_c
 *        (or @ref velo_lang_codegen_lib) call on this thread contains a call
 *        that can reach `tensoraccel.o`'s CBLAS delegate: cgarray.h's
 *        `velo_cgtensor_binop` or `velo_cgtensor_matmul` (DEC-T6-5(a)
 *        refinement). Those two are the ONLY tensor kernels that ever call a
 *        `velo_tensor_accel_*` entry point — `velo_cgtensor_relu` and
 *        `velo_cgtensor_sum_f`/`_sum_i` call none, so a program using only
 *        `.relu()`/`.sum()` leaves this false, correctly: it never reaches
 *        the delegate, so it must not be told to link it. The bit is set at
 *        the exact emission sites, never re-derived by a second AST walk.
 *        Undefined before any codegen call and after a call that returned a
 *        non-success code (no C was actually emitted, so there is nothing
 *        for it to describe); the compile path is single-threaded per
 *        program, the same posture @ref velo_lang_codegen_trace_declines
 *        documents.
 */
bool velo_lang_codegen_used_tensor_kernel(void);

/**
 * @brief Whether the last successful codegen call emitted C that binds
 *        `velo/tls.h`, so its link needs OpenSSL whichever way the program
 *        reached it: the `tls` module's `@extern` rows, or only the parking
 *        `handshake_tls`/`read_tls`/`write_tls` natives, which leave no
 *        `@extern` for a declaration walk to see. Same validity as
 *        @ref velo_lang_codegen_used_tensor_kernel.
 */
bool velo_lang_codegen_used_tls(void);

/** The longest `--emit-lib` symbol prefix (a source file's stem). Public
 *  because the CLI derives the prefix and the emitter builds the header guard
 *  from it: ONE bound, so a prefix the CLI accepted always fits the buffer the
 *  emitter folds to upper case. */
#define VELO_LANG_CODEGEN_LIB_PREFIX_MAX 128

/**
 * @brief Emit @p program as a C LIBRARY (`--emit-lib`, EMB1): the same native
 *        C, minus the driver `main`, plus a C entry point per `@export` task.
 *
 * The unit goes to @p out and the ABI that declares it to a host goes to
 * @p header. @p prefix is the C symbol prefix every exported name carries —
 * the source file's stem, so `add` in `mathx.velo` is `mathx_add` and the
 * header's guard is `VELO_EXPORT_MATHX_H`. It must be a valid C identifier;
 * the caller checks that (it is a property of the path it chose, and the
 * diagnostic wants to name the file).
 *
 * @p header_name is the spelling the emitted unit `#include`s — the header
 * file's BASENAME, which the caller knows and this does not
 * (`--emit-lib-header` may relocate AND rename it). Compiling the unit
 * therefore needs the header's directory on the include path, which is what
 * makes a declaration that disagrees with its definition a compile error rather
 * than a miscall at run time; passing a name that is not the file actually
 * written turns that guarantee into a missing-file error in the HOST's build.
 *
 * The two outputs are ONE artifact and are committed together: a declined
 * program writes neither (POSIX; see the platform note in codegen.c).
 *
 * Refused with a non-success code and a filled @p diag: a program with a
 * `main` (a library has no entry point), one with no `@export` at all, an
 * `@export` on an imported module's task, and an `@export` on a task that does
 * not lower to a plain C function. What may CROSS the boundary is the
 * checker's rule, not this one — see `check_export_task` (typecheck.c).
 */
velo_error_code_t velo_lang_codegen_lib(const velo_ast_node_t *program,
                                        FILE *out, FILE *header,
                                        const char *prefix,
                                        const char *header_name,
                                        velo_lang_eval_diag_t *diag);

/**
 * @brief Emit @p program as a loadable/linkable velo MODULE (`--emit-module`,
 *        EMB3): the same native C `--emit-c` emits, plus a
 *        @c velo_module_manifest_t whose single task factory mints the
 *        program's `main`.
 *
 * The unit goes to @p out and there is NO second output: a module's whole ABI
 * is the manifest the loader already knows (`velo/module.h`), reached as the
 * symbol @c velo_module_<name> when statically linked or through the fixed
 * @c velo_module_entry export when built as a plugin (`VELO_MODULE_SHARED`).
 * The same unit serves both, because @ref VELO_MODULE itself emits the entry.
 *
 * @p name is the module's registry name AND the manifest symbol's suffix, so
 * it must be a valid C identifier; the caller checks that (it derives the name
 * from a path it chose, and the diagnostic wants to name the file). Each entry
 * (`main`, each `@module_task`) appears in the manifest under its velo name.
 *
 * Refused with a non-success code and a filled @p diag: a program with no
 * `main` (the module's task IS `main`), one carrying `@export` (that is
 * `--emit-lib`'s packaging), and one whose `main` lowers to an asynchronous
 * state machine — a manifest carries a factory and no channel on which a
 * caller could observe such a task finishing.
 */
velo_error_code_t velo_lang_codegen_module(const velo_ast_node_t *program,
                                           FILE *out, const char *name,
                                           velo_lang_eval_diag_t *diag);

/**
 * @brief Trace every gate DECLINE to stderr (`--why-not-native`).
 *
 * When enabled, each gate that refuses a construct reports
 * `decline: <declaration or binding>@<line>: <reason> (<file>:<line>)` as it
 * returns. That is the same information a hand-added `fprintf` gives — without
 * instrumenting throwaway copies of the tree just to learn WHICH task declined
 * and WHERE.
 *
 * The gates are the part of this backend one interrogates most and which
 * answers least: "the C backend cannot natively compile this program" names
 * neither the declaration nor the rule. Read the trace TOP-DOWN — the FIRST
 * line is usually the specific rule that fired, with the source location of the
 * gate that owns it, and each line after it is an enclosing scope reporting the
 * same refusal as it unwinds. The interesting line is the first, not the last:
 * the last one before the program-level refusal literally says "see the lines
 * above".
 *
 * Speculative declines are EXPECTED in the output. A gate is asked about
 * constructs that are then lowered another way (a sync call probed for the
 * async path, a task probed for the owner shape), so a decline is not by itself
 * a failure — only the final program-level refusal is.
 *
 * Process-wide and not synchronised; set it once from the driver before
 * compiling.
 *
 * @param enabled true to trace, false (the default) to stay silent.
 */
void velo_lang_codegen_trace_declines(bool enabled);

/**
 * @brief Emit the generator TRACE hooks (`--emit-c --trace-gen`).
 *
 * When on, every lazy, eager and spawned generator instance the emitted
 * program drives writes the `@g<inst>.<seq>:<ev>` lines of
 * velo/lang/gen_trace.h to the print stream, the VM's `--trace-gen` stream
 * line for line. Off (the default), the emitted C carries no hook at all:
 * shipped C pays nothing. Process-wide and not synchronised; set it once
 * from the driver before compiling.
 *
 * @param enabled true to emit the hooks.
 */
void velo_lang_codegen_trace_gen(bool enabled);

/**
 * @brief Machine-readable decline report (`--decline-report`).
 *
 * The twin of @ref velo_lang_codegen_trace_declines for tooling rather than a
 * human at a terminal: while open, every gate decline additionally appends
 * one JSON object to @p path, independent of whether the stderr trace is also
 * on — the two are separate switches and either, both, or neither may be set.
 * Written as JSON LINES (one `{...}` object per line, no enclosing `[]`), so
 * a census tool can concatenate several programs' reports or read one still
 * being written without waiting for a closing bracket.
 *
 * Each record: `{"file", "decl", "line", "rule", "gate_file", "gate_line",
 * "message"}`. `file` is @p source_path, echoed into every record so a
 * concatenated stream stays self-describing; `decl`/`line` are `null` when
 * the decline names no declaration / carries no source position (the same
 * two cases the stderr trace spells `?` / omits `@<line>`). `rule` is the
 * STABLE ID (`<enclosing C function>:<slug of the reason text>`) — see
 * codegen_internal.h's CG_DECLINE doc comment for why it, not `gate_file` +
 * `gate_line`, is the field to group or diff by across commits: a line
 * number moves whenever a gate file is edited above it (splitting codegen.c/
 * codegen_gate.c moves every decline below the split point), but a rule's ID
 * survives unless the rule itself — the function that raises it, or the wording
 * of why — actually changes. `gate_file`/`gate_line` still ride along for a
 * human who wants to jump to THIS build's exact call site.
 *
 * @param path path to (re)create and write the report to.
 * @param source_path the `.velo` file being compiled; lives at least as long
 *        as the report stays open (the caller's `cli->script_path` outlives
 *        the whole compile, which is the only caller today).
 * @return false if @p path could not be opened for writing (the caller
 *         decides what to tell the user); the report stays disabled.
 */
bool velo_lang_codegen_decline_report_open(const char *path,
                                           const char *source_path);

/**
 * @brief Testing seam for the decline report: an already-open stream.
 *
 * Same effect as @ref velo_lang_codegen_decline_report_open, but over a
 * caller-owned @c FILE* (a `tmpfile()`, typically) rather than a path this
 * function opens itself — so a pin never has to manage a temp path on either
 * platform, and never has to fight the scratch-root convention's "repo
 * copies and build dirs only" scope for what is, here, a few bytes of JSON.
 * The caller keeps ownership: @ref velo_lang_codegen_decline_report_close
 * flushes but does not `fclose` a stream handed in this way. Passing @p f as
 * NULL disables the report (equivalent to `_close`).
 *
 * Switching streams (a second call, or `_open`) closes whatever was open
 * first — an owned file is `fclose`d, a caller-owned one is merely
 * forgotten — so no caller of either function ever has to call `_close`
 * itself just to switch.
 */
void velo_lang_codegen_decline_report_set_stream(FILE *f,
                                                 const char *source_path);

/**
 * @brief Adds `"mod"` and `"decl_line"` to each decline record: the @c mod_id
 *        and line of the declaration it names. A record's name and site line
 *        do not tell two modules, or two generated methods, apart; `--facts`
 *        needs that. Off by default, so the report keeps its documented shape.
 *        Set it before compiling; closing the report clears it.
 *
 * @param enabled true to add the field.
 */
void velo_lang_codegen_decline_report_mods(bool enabled);

/**
 * @brief Closes whatever the decline report is currently writing to.
 *
 * Flushes always; additionally `fclose`s only a stream THIS module opened
 * (via `_open`) — a stream handed in via `_set_stream` is the caller's to
 * close. Safe to call with no report open (a no-op). Every caller of `_open`
 * must call this when the compile it opened for is done, success or
 * failure, the same bracket `velo_lang_codegen_trace_declines` does not need
 * (that switch is a bare bool with nothing to release).
 */
void velo_lang_codegen_decline_report_close(void);

#endif /* VELO_LANG_CODEGEN_H */
