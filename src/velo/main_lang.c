/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main_lang.c
 * @brief Executable: the language front end, plan dumps and run modes.
 *
 * The shared front end (lang_front_end), the AST round trip, the
 * --why-not-* and --dump-* plan modes, running a .velo file, the DAP server
 * mode and the token dump.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <limits.h>
#include <unistd.h>
#endif

#include "velo/apps/daemon.h" /* the daemon's program cache */
#include "velo/apps/debug_dap.h"
#include "velo/apps/debug_repl.h"
#include "velo/cli.h"
#include "velo/core/extern_tier.h"  /* the lang boot's dedicated tier (Q3b) */
#include "velo/core/lang_cluster.h" /* --cores for a .velo run */
#include "velo/engine.h" /* velo_engine_restart_epoch (a cached run) */
#include "velo/lang/ast_roundtrip.h" /* --ast-roundtrip */
#include "velo/lang/astvalue.h"      /* ditto: velo_astvalue_decls_collect */
#include "velo/lang/bytecode_dump.h" /* --dump-bytecode */
#include "velo/lang/cancel_plan.h"   /* --dump-cancel-plan */
#include "velo/lang/capture_plan.h"  /* --dump-capture-plan */
#include "velo/lang/cgkeyed.h"       /* velo_cg_f64_to_slot (a float result) */
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/escape.h"      /* --why-not-rewind */
#include "velo/lang/exit_plan.h"   /* --dump-exit-plan */
#include "velo/lang/extern_plan.h" /* --dump-extern-plan */
#include "velo/lang/facts.h"       /* @facts contracts */
#include "velo/lang/fault_plan.h"  /* --dump-fault-plan */
#include "velo/lang/fault_print.h" /* velo_lang_fault_print */
#include "velo/lang/faultmsg.h"    /* velo_lang_fault_is_broken_pipe */
#include "velo/lang/front_stack.h" /* run_query */
#include "velo/lang/gen_plan.h"    /* --dump-gen-plan */
#include "velo/lang/lexer.h"       /* --dump-tokens */
#include "velo/lang/loader.h"
#include "velo/lang/par_verdict.h"  /* --why-parallel */
#include "velo/lang/param.h"        /* --param */
#include "velo/lang/placement.h"    /* --why-pinned */
#include "velo/lang/print_stream.h" /* velo_lang_print_text */
#include "velo/lang/query.h"        /* --outline, --slice, --facts */
#include "velo/lang/render.h"       /* velo_lang_render_result_line */
#include "velo/lang/type.h"         /* velo_lang_type_kind_t (result print) */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/os_env.h"
#include "velo/stop_signal.h"
#include "velo/task_stdio.h" /* velo_stdio_entry_broken */
#include "velo/text_out.h"
#include "velo/timer.h" /* velo_clock_set_virtual: --virtual-time */
#include "velo/types.h" /* velo_task_status_t, velo_message_envelope_t */

#include "main_internal.h"

/* Print a scalar task result at the C-host boundary (`--print-result`).
 * Driven by the entry's STATIC return-type kind (@p rk, handed back by the
 * VM), not the value's runtime tag (de-box Phase 4) — the value is read as
 * the 8-byte slot of its declared type and rendered by THE walker
 * (velo_lang_render_result_line), the same call the native
 * driver (tests/system/codegen_driver.c) makes: an enum as its integer, a
 * float as its shortest round-trip repr, a char as its UTF-8. The checker
 * rejects a non-scalar entry result, so only int/float/bool/char/enum/none
 * reach here; any other kind is refused loudly, never read off the value's
 * tag. */
static void
print_lang_value(velo_lang_type_kind_t rk, const velo_lang_cell_t *v)
{
    int64_t slot = 0;
    switch (rk) {
    case VELO_LT_FLOAT:
        slot = velo_cg_f64_to_slot(v->as.f);
        break;
    case VELO_LT_BOOL:
        slot = v->as.b ? 1 : 0;
        break;
    case VELO_LT_NONE:
        break;
    default: /* int, enum, char: the integer in as.i */
        slot = v->as.i;
        break;
    }
    char stk[64];
    velo_lang_render_sink_t sink;
    velo_lang_render_sink_init_stack(&sink, stk, sizeof stk);
    if (!velo_lang_render_result_line(&sink, rk, slot)) {
        velo_text_printf(stderr, "velo: unsupported result type kind %d\n",
                         (int)rk);
    } else if (!sink.velo__oom) {
        char scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
        char *owned;
        size_t n;
        const char *text =
            velo_lang_print_text(sink.velo__buf, sink.velo__len, scratch,
                                 sizeof(scratch), &owned, &n);
        if (text != NULL) {
            (void)fwrite(text, 1, n, stdout);
        }
        free(owned);
    }
    velo_lang_render_sink_release(&sink);
}

/* Fold the program's `@param`s with the `--param` values, before the check
 * (param.h). An error goes into @p diags: one in the program at its position,
 * one about the command line (a malformed or unknown `--param`) with none. */
static velo_error_code_t
lang_apply_params(const CliConfig *cli, velo_lang_loaded_t *loaded,
                  velo_lang_diag_list_t *diags)
{
    velo_lang_params_t params;
    velo_lang_params_init(&params);
    velo_lang_eval_diag_t pd = {0};
    velo_error_code_t rc = VELO_SUCCESS;
    for (int i = 0; i < cli->param.count && rc == VELO_SUCCESS; i++) {
        rc = velo_lang_params_add(&params, cli->param.items[i], &pd);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_params_apply(loaded->merged, &params, &pd);
    }
    velo_lang_params_destroy(&params);
    if (rc != VELO_SUCCESS) {
        velo_lang_diag_add_in(diags, pd.path, VELO_LANG_SEVERITY_ERROR, rc,
                              pd.line, pd.col, "%s", pd.msg);
    }
    return rc;
}

/* Compile-time front end for a .velo program: LOAD it (with its `from … import`
 * dependencies), CHECK it (the type checker + the `@` meta layer), report every
 * diagnostic the two raised — errors, warnings and notes alike, each with its
 * source position — and say whether the program may proceed. @p loaded is
 * filled on success (the caller frees it).
 *
 * Both phases report into ONE list, because both raise diagnostics: a
 * `from <deprecated-module> import …` warning can only come from the loader (it
 * alone sees the import graph), while everything else comes from the check. One
 * list means one report, in source order, from one renderer.
 *
 * This all runs BEFORE the program does, which is the point: a compile-time
 * report must not land on stderr after the program's own output. The backends
 * (velo_lang_run_vm / velo_lang_codegen_c) type-check again — they are
 * self-sufficient by contract and take any AST — so the program is checked
 * twice, one AST pass, which is not worth an entry point that trusts its input.
 *
 * The policy (--warnings-as-errors / --notes-as-errors) is applied here, in the
 * driver: the front end raises diagnostics and holds no policy. */
bool
lang_front_end(const CliConfig *cli, velo_lang_loaded_t *loaded)
{
    const velo_lang_diag_policy_t policy = {
        .warnings_as_errors = cli->warnings_as_errors,
        .notes_as_errors = cli->notes_as_errors,
    };
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_eval_diag_t diag = {0};

    velo_error_code_t rc =
        velo_lang_load_file_diags(cli->script_path, loaded, &diags, &diag);
    if (rc == VELO_SUCCESS && (cli->emit_lib || cli->emit_module)) {
        /* A library or module unit's bare `__name__` is its own name (the
         * file's stem), not "__main__": two such units in one process get
         * distinct logger names. */
        char stem[VELO_LANG_CODEGEN_LIB_PREFIX_MAX];
        if (lib_prefix_from_path(cli->script_path, stem, sizeof stem)) {
            loaded->merged->unit_name =
                velo_ast_own_text(loaded->merged, stem, strlen(stem));
            if (loaded->merged->unit_name == NULL) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                snprintf(diag.msg, sizeof diag.msg, "out of memory");
            }
        }
    }
    if (rc == VELO_SUCCESS) {
        rc = lang_apply_params(cli, loaded, &diags);
    }
    if (rc == VELO_SUCCESS) {
        /* The RECORDING check (out_types) — the one every backend runs. Several
         * rules fire only while types are being recorded, so checking without
         * it would leave this gate WEAKER than the compile that follows, and
         * those errors would surface later, out of the runtime channel and
         * without the file path. The recorded types are dropped: each backend
         * records its own. */
        velo_lang_typeinfo_t *types = NULL;
        rc = velo_lang_typecheck_diags(loaded->merged, &diag, &diags, &policy,
                                       &types);
        /* `@facts` contracts are checked where the facts are decided: by a
         * C-backend compile, inside this check's window. */
        if (rc == VELO_SUCCESS && (cli->emit_c || cli->emit_lib ||
                                   cli->emit_module || cli->emit_exe)) {
            size_t bad =
                velo_lang_facts_check(loaded->merged, cli->script_path, &diags);
            if (bad == (size_t)-1) {
                rc = VELO_ERROR_OUT_OF_MEMORY;
                snprintf(diag.msg, sizeof diag.msg,
                         "the @facts contracts could not be checked (out of "
                         "memory, or no temporary file)");
            } else if (bad != 0) {
                rc = VELO_ERROR_LANG_TYPE;
            }
        }
        velo_lang_typeinfo_free(types);
    }
    velo_lang_diag_report(&diags, &policy, cli->script_path, stderr);
    /* A CHECK error is in the list too, so the report above already printed it.
     * What is left to print is an error the list does not carry — a LOAD error
     * (the loader reports through `diag`), or one the list could not hold under
     * OOM — and never a policy rejection, which leaves `diag` empty because the
     * diagnostic it rejected on was reported from the list. */
    bool in_list = velo_lang_diag_has_error(&diags);
    velo_lang_diag_list_destroy(&diags);
    if (rc != VELO_SUCCESS) {
        if (!in_list && diag.msg[0] != '\0') {
            velo_lang_diag_print(stderr, cli->script_path,
                                 VELO_LANG_SEVERITY_ERROR, diag.line, diag.col,
                                 diag.msg);
        }
        /* velo_lang_load_file_diags already released a partial load. */
        velo_lang_loaded_free(loaded);
        return false;
    }
    return true;
}

/* Opens `--decline-report` if the caller asked for one, the same
 * "no effect on any other run mode" posture `--why-not-native` already has —
 * called from each of the three run_emit_* paths that actually reach the C
 * backend's gates, right beside their own velo_lang_codegen_trace_declines
 * call so the two switches are configured together.
 *
 * Returns true when there is nothing to do (no report requested) OR the
 * report opened; false (having already printed the one diagnostic this can
 * raise) when the path could not be opened, mirroring --emit-lib-header's own
 * "cannot write" phrasing so the two failure modes read the same way. */
bool
open_decline_report_if_requested(const CliConfig *cli)
{
    if (cli->decline_report == NULL) {
        return true;
    }
    if (!velo_lang_codegen_decline_report_open(cli->decline_report,
                                               cli->script_path)) {
        velo_text_printf(stderr, "velo: --decline-report: cannot write '%s'\n",
                         cli->decline_report);
        return false;
    }
    return true;
}

#if !defined(_WIN32)
/* qsort comparator: by velo_ast_kind_t, so two runs over the same program
 * diff cleanly (the census array's own order is otherwise first-seen, from
 * whichever node the sweep happened to reach first). */
static int
census_entry_cmp(const void *pa, const void *pb)
{
    const velo_ast_roundtrip_census_entry_t *a =
        (const velo_ast_roundtrip_census_entry_t *)pa;
    const velo_ast_roundtrip_census_entry_t *b =
        (const velo_ast_roundtrip_census_entry_t *)pb;
    if (a->ast_kind < b->ast_kind) {
        return -1;
    }
    if (a->ast_kind > b->ast_kind) {
        return 1;
    }
    return 0;
}

/* --ast-roundtrip: reflect/reify every TASK_DECL in the
 * program (top-level and struct/enum methods -- see ast_roundtrip.h) through
 * the curated `ast` stdlib module and compare the reified tree against the
 * original, structurally. Front-end only: it needs a successfully checked
 * PROGRAM and nothing the C backend's gates decide, so it runs independently
 * of --emit-c/--emit-lib/--emit-module, exactly like --link-libs above.
 *
 * The `ast` module's own struct decls are resolved from a throwaway HARNESS
 * program (`from ast import *`), not from the target program itself:
 * astvalue.h's velo_astvalue_decls_collect needs them resolved from SOME
 * checked program that imported the module, and an ordinary corpus program
 * (an examples/ or apps-velo/ program) has no reason to import `ast` on its
 * own account.
 * POSIX-only (mkstemps for the harness's own throwaway file), the same
 * posture --check already has for the same reason; every corpus gate this
 * flag feeds (tools/ast_census.sh) is itself registered UNIX-only. */
int
run_ast_roundtrip(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }

    /* A small text file, not a repo copy or a build dir -- CLAUDE.md's
     * scratch-root rule does not apply; $TMPDIR honoured for a sandbox that
     * grants only it, same as --check's own temp file. */
    const char *tdir = getenv("TMPDIR");
    if (tdir == NULL || tdir[0] == '\0') {
        tdir = "/tmp";
    }
    char hpath[PATH_MAX];
    if (snprintf(hpath, sizeof hpath,
                 "%s/velo_ast_roundtrip_harness_XXXXXX.velo",
                 tdir) >= (int)sizeof hpath) {
        velo_text_printf(stderr,
                         "velo: --ast-roundtrip: $TMPDIR path is too long\n");
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    int hfd = mkstemps(hpath, 5); /* ".velo" suffix */
    if (hfd < 0) {
        velo_text_printf(
            stderr,
            "velo: --ast-roundtrip: cannot create a harness temp file\n");
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    static const char k_harness_src[] =
        "\"\"\"harness: import ast so its struct decls exist in the merged "
        "program.\"\"\"\n"
        "from ast import *\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"unused; the harness exists only to merge ast's decls "
        "in.\"\"\"\n"
        "    return 0\n";
    ssize_t wn = write(hfd, k_harness_src, sizeof k_harness_src - 1);
    close(hfd);
    if (wn != (ssize_t)(sizeof k_harness_src - 1)) {
        velo_text_printf(
            stderr,
            "velo: --ast-roundtrip: cannot write the harness temp file\n");
        (void)remove(hpath);
        velo_lang_loaded_free(&loaded);
        return 1;
    }

    CliConfig harness_cli = *cli;
    harness_cli.script_path = hpath;
    harness_cli.param.count = 0; /* the --param values are the program's */
    velo_lang_loaded_t harness;
    bool harness_ok = lang_front_end(&harness_cli, &harness);
    (void)remove(hpath);
    if (!harness_ok) {
        velo_text_printf(
            stderr,
            "velo: --ast-roundtrip: the internal harness program failed "
            "to check (astvalue.c and ast.velo have drifted)\n");
        velo_lang_loaded_free(&loaded);
        return 1;
    }

    velo_astvalue_decls_t decls;
    if (!velo_astvalue_decls_collect(harness.merged, &decls)) {
        velo_text_printf(stderr,
                         "velo: --ast-roundtrip: could not resolve the `ast` "
                         "module's struct decls\n");
        velo_lang_loaded_free(&harness);
        velo_lang_loaded_free(&loaded);
        return 1;
    }

    /* The PRINT leg's carrier: the harness, COMPILED, so `task_to_source`
     * (and everything it calls) is reachable by name through
     * velo_lang_macro_run -- see ast_roundtrip.h's own doc on this
     * parameter. A compile failure degrades to "no print leg" rather than
     * failing the whole command: the round-trip/census halves need nothing
     * from it, and astvalue.c/ast.velo drifting enough to fail THIS compile
     * (as opposed to the front end above, which already proved `ast.velo`
     * type-checks) would be surprising enough to say so once, not fail the
     * run outright. */
    velo_lang_eval_diag_t pdiag = {0};
    /* MUST outlive `printer_program`: the compiled program's functions hold
     * `velo_lang_type *` pointers INTO this typeinfo arena (element types,
     * parameter types, ...), read by the VM's own copy-on-write machinery
     * (lang_cow_value/lang_value_deepcopy) on every velo_lang_macro_run call
     * below -- freeing it first is a use-after-free that free()'s own
     * poisoning does not always corrupt loudly (review-caught:
     * a build that freed `ptypes` right after compiling crashed
     * intermittently, deep in the VM, only once the harness was called
     * enough times for the freed arena to be reused for something with a
     * different layout). `typecheck_macro.c`'s own `macro_sub_compiled`
     * path keeps its typeinfo alive the identical way, for the identical
     * reason. */
    velo_lang_typeinfo_t *ptypes = NULL;
    velo_lang_program_t printer_program;
    bool have_printer = false;
    if (cli->ast_print_roundtrip) {
        if (velo_lang_typecheck_types(harness.merged, &pdiag, &ptypes) ==
            VELO_SUCCESS) {
            if (velo_lang_compile_program(harness.merged, &printer_program,
                                          &pdiag) == VELO_SUCCESS) {
                /* run through velo_lang_macro_run, which requires it */
                printer_program.compile_time = true;
                have_printer = true;
            }
        }
        if (!have_printer) {
            velo_text_printf(
                stderr,
                "velo: --ast-print-roundtrip: could not compile the "
                "printer harness (%s); skipping the print leg\n",
                pdiag.msg);
            velo_lang_typeinfo_free(ptypes);
        }
    }

    velo_ast_roundtrip_report_t report = {0};
    /* No bridge leg here, by choice: `velo` now links the opaque_census
     * library, whose TaskDecl shape table would serve, but
     * running the leg in the CLI is its own behaviour change
     * (docs/lang/passes.md "Follow-ups"); tests/integration/
     * test_lang_astexport.c runs that leg over the corpus with astpass's. */
    bool ok = velo_ast_roundtrip_check_program(
        loaded.merged, &decls, stderr, have_printer ? &printer_program : NULL,
        NULL,
        strcmp(cli->ast_census_impl, "c") == 0 ? VELO_AST_ROUNDTRIP_CENSUS_C
                                               : VELO_AST_ROUNDTRIP_CENSUS_VELO,
        &report);
    velo_text_printf(stderr,
                     "ast-roundtrip: %zu ok, %zu mismatch, %zu declined, %zu "
                     "tolerated, %zu error\n",
                     report.ok, report.mismatch, report.declined,
                     report.tolerated, report.error);
    velo_text_printf(
        stderr,
        "ast-roundtrip-census: %zu tasks by the velo pass, %zu by the C "
        "hook\n",
        report.census_tasks_by_pass, report.census_tasks_by_hook);
    if (have_printer) {
        velo_text_printf(stderr,
                         "ast-roundtrip-print: %zu ok, %zu mismatch, %zu "
                         "skipped, %zu error\n",
                         report.print_ok, report.print_mismatch,
                         report.print_skipped, report.print_error);
        velo_lang_program_free(&printer_program);
        velo_lang_typeinfo_free(ptypes);
    }

    if (cli->ast_census != NULL) {
        FILE *cf = fopen(cli->ast_census, "w");
        if (cf == NULL) {
            velo_text_printf(stderr, "velo: --ast-census: cannot write '%s'\n",
                             cli->ast_census);
            ok = false;
        } else {
            qsort(report.census, report.census_count, sizeof(*report.census),
                  census_entry_cmp);
            for (size_t i = 0; i < report.census_count; i++) {
                fprintf(cf, "%s %zu\n",
                        velo_ast_kind_name(report.census[i].ast_kind),
                        report.census[i].count);
            }
            fclose(cf);
        }
    }

    velo_ast_roundtrip_report_destroy(&report);
    velo_astvalue_decls_fini(&decls);
    velo_lang_loaded_free(&harness);
    velo_lang_loaded_free(&loaded);
    return ok ? 0 : 1;
}
#endif /* !_WIN32 */

/* --why-not-rewind: the scoped-pool escape
 * predicate's verdict for every loop-iteration and generator-instance scope,
 * one line each, on stdout. A program that lowers natively is judged on the
 * unit the native plan reads (velo_lang_codegen_scope_trace); any other on
 * the checked tree, whose RECORDING check this runs itself (lang_front_end
 * drops its recorded types) and keeps alive while the trace reads
 * node->rtype. A report, not a gate: exit 0 whatever the verdicts, 1 only
 * when the program does not check. */
int
run_why_not_rewind(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    /* A program that lowers natively is judged on the unit the native plan
     * reads (pruned, park-hoisted), the one copy of that rule. */
    if (velo_lang_codegen_scope_trace(loaded.merged, stdout)) {
        velo_lang_loaded_free(&loaded);
        return 0;
    }
    /* The attempt may have left the park hoist's rewrite in the tree: judge
     * a freshly loaded one. */
    velo_lang_loaded_free(&loaded);
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    (void)velo_lang_scope_trace(loaded.merged, 0, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return 0;
}

/* --why-pinned: the placement classification's verdict for
 * every spawn site — remote-safe (placed across the cores under --cores N)
 * or pinned to its spawner's core, with the rule — one line each, on stdout.
 * Front-end only, exactly as --why-not-rewind: the `parallel for` desugar
 * whose spawns it reports runs in the RECORDING check, so this runs that
 * check itself. A report, not a gate: exit 0 whatever the verdicts, 1 only
 * when the program does not check. */
int
run_why_pinned(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    (void)velo_lang_placement_trace(loaded.merged, 0, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return 0;
}

/* --why-parallel: the parallel verdict of every list
 * comprehension of the main module (velo/lang/par_verdict.h): eligible, or
 * the first rule that keeps it sequential, one line each (one JSON object
 * with --json), on stdout. Front-end only, exactly as --why-pinned: an Array
 * binding's comprehension is judged on the fill loop the RECORDING check
 * rewrites it into, so this runs that check itself. A report, not a gate:
 * exit 0 whatever the verdicts, 1 only when the program does not check (or
 * on an allocation failure). */
int
run_why_parallel(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    size_t n = velo_lang_par_trace(loaded.merged, 0, cli->json, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    if (n == (size_t)-1) {
        velo_text_puts("velo: out of memory\n", stderr);
        return 1;
    }
    return 0;
}

/* --dump-cancel-plan: the shared cancel plan
 * of every main-module task and method — each point a cancel can land at and
 * the ordered cleanup owed there — one line per park, on stdout. Front-end
 * only, exactly as --why-not-rewind: the plan reads the checked AST, so this
 * runs the RECORDING check itself and keeps its typeinfo alive while the
 * trace reads node->rtype. A report: exit 0 whatever it prints, 1 only when
 * the program does not check (or on an allocation failure). */
int
run_dump_cancel_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    size_t n = velo_lang_cancel_plan_trace(loaded.merged, 0, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    if (n == (size_t)-1) {
        velo_text_puts("velo: out of memory\n", stderr);
        return 1;
    }
    return 0;
}

/* --dump-exit-plan: the shared exit plan of every
 * main-module task and method — each escape and the ordered obligations it
 * runs — one line per escape, on stdout. Front-end only, exactly as
 * --dump-cancel-plan (the plan reads the checked AST while the recording
 * check's typeinfo is alive). Exit 0 whatever it prints, 1 only when the
 * program does not check (or on an allocation failure). */
int
run_dump_exit_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    size_t n = velo_lang_exit_plan_trace(loaded.merged, 0, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    if (n == (size_t)-1) {
        velo_text_puts("velo: out of memory\n", stderr);
        return 1;
    }
    return 0;
}

/* --dump-fault-plan: the shared fault-site plan of every
 * main-module task and method — each statement, head and lambda and the
 * position a fault under it is blamed on — one line per site, on stdout.
 * Front-end only, exactly as --dump-exit-plan. Exit 0 whatever it prints,
 * 1 only when the program does not check (or on an allocation failure). */
int
run_dump_fault_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    size_t n = velo_lang_fault_plan_trace(loaded.merged, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    if (n == (size_t)-1) {
        velo_text_puts("velo: out of memory\n", stderr);
        return 1;
    }
    return 0;
}

/* --dump-gen-plan: the shared generator plan of every
 * main-module generator, and of every body pulling one lazily -- each resume
 * point and what is live across it, each instance's storage -- on stdout.
 * Front-end only, exactly as --dump-exit-plan. Exit 0 whatever it prints,
 * 1 only when the program does not check (or on an allocation failure). */
int
run_dump_gen_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    size_t n = velo_lang_gen_plan_trace(loaded.merged, stdout);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    if (n == (size_t)-1) {
        velo_text_puts("velo: out of memory\n", stderr);
        return 1;
    }
    return 0;
}

/* --dump-extern-plan: the recorded `@extern` plan of every
 * main-module `@extern` function -- each C argument slot and the return, as
 * both backends marshal them -- on stdout. Front-end only, exactly as
 * --dump-fault-plan. Exit 0 whatever it prints, 1 when the program does not
 * check or the plan refuses it (the same refusal both backends report), or
 * on an allocation failure. */
int
run_dump_extern_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    velo_lang_extern_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t rc =
        velo_lang_extern_plan_create(loaded.merged, &plan, &bad);
    int status = 0;
    if (rc == VELO_SUCCESS) {
        velo_lang_extern_plan_print(plan, stdout);
    } else if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        velo_text_puts("velo: out of memory\n", stderr);
        status = 1;
    } else {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             bad != NULL ? bad->line : 0,
                             bad != NULL ? bad->col : 0,
                             "internal: the extern plan refused this "
                             "'@extern' declaration");
        status = 1;
    }
    velo_lang_extern_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return status;
}

/* --dump-capture-plan: the shared capture plan of every
 * main-module task and method holding a lambda — each lambda's captured
 * locals, name and type, in closure order — on stdout. Front-end only,
 * exactly as --dump-fault-plan. Exit 0 whatever it prints, 1 when the
 * program does not check or the plan refuses it (a lambda capturing more
 * than the limit: the same refusal both backends report), or on an
 * allocation failure. */
int
run_dump_capture_plan(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
        VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    velo_lang_capture_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t rc =
        velo_lang_capture_plan_create(loaded.merged, &plan, &bad);
    int status = 0;
    if (rc == VELO_SUCCESS) {
        velo_lang_capture_plan_print(plan, 0, stdout);
    } else if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        velo_text_puts("velo: out of memory\n", stderr);
        status = 1;
    } else {
        char msg[96];
        snprintf(msg, sizeof msg,
                 rc == VELO_ERROR_LANG_RUNTIME
                     ? "lambda captures too many variables (the limit is %d)"
                     : "internal: the capture plan refused a lambda (%d)",
                 rc == VELO_ERROR_LANG_RUNTIME ? VELO_LANG_MAX_CAPTURES
                                               : (int)rc);
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             bad != NULL ? bad->line : 0,
                             bad != NULL ? bad->col : 0, msg);
        status = 1;
    }
    velo_lang_capture_plan_destroy(plan);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return status;
}

typedef struct {
    velo_query_kind_t kind;
    const char *spec;
    const char *from; /* --from: the importer a fact is judged in */
    velo_query_scan_opts_t scan;
    int rc;
} query_call_t;

static void
query_call(void *arg)
{
    query_call_t *call = arg;
    call->rc =
        call->kind >= VELO_QUERY_USES
            ? velo_lang_query_scan(call->kind, call->spec, &call->scan, stdout,
                                   stderr)
            : velo_lang_query_run(call->kind, call->spec, call->scan.json,
                                  call->from, stdout, stderr);
}

/* The query family: on the compiler's stack, like every mode that walks a
 * tree. Exactly one is answered; two together are a usage error. */
int
run_query(const CliConfig *cli)
{
    const struct {
        velo_query_kind_t kind;
        const char *spec;
    } asks[] = {
        {VELO_QUERY_OUTLINE, cli->outline}, {VELO_QUERY_SLICE, cli->slice},
        {VELO_QUERY_FACTS, cli->facts},     {VELO_QUERY_USES, cli->uses},
        {VELO_QUERY_CALLERS, cli->callers}, {VELO_QUERY_MATCH, cli->match},
    };
    query_call_t call = {.rc = VELO_QUERY_EXIT_REFUSED};
    int asked = 0;
    for (size_t i = 0; i < sizeof(asks) / sizeof(asks[0]); i++) {
        if (asks[i].spec != NULL) {
            asked++;
            call.kind = asks[i].kind;
            call.spec = asks[i].spec;
        }
    }
    if (asked != 1) {
        velo_text_puts("velo: a query is one at a time\n", stderr);
        return VELO_QUERY_EXIT_REFUSED;
    }
    call.from = cli->from;
    call.scan = (velo_query_scan_opts_t){.roots = cli->scan_in,
                                         .json = cli->json,
                                         .count = cli->count,
                                         .limit = cli->limit};
    velo_lang_front_stack_call(query_call, &call);
    return call.rc;
}

/* --dump-bytecode: compile the program exactly as
 * a run does (velo_lang_run_vm: the recording check, then
 * velo_lang_compile_program) and print every chunk instead of running it
 * (bytecode_dump.h has the format). Exit 0 on a listing, 1 when the program
 * does not check or compile. */
int
run_dump_bytecode(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_program_t compiled;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) !=
            VELO_SUCCESS ||
        velo_lang_compile_program(loaded.merged, &compiled, &diag) !=
            VELO_SUCCESS) {
        velo_lang_diag_print(stderr, cli->script_path, VELO_LANG_SEVERITY_ERROR,
                             diag.line, diag.col, diag.msg);
        velo_lang_typeinfo_free(types);
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    (void)velo_lang_bytecode_dump(&compiled, stdout);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return 0;
}

/* In one of the daemon's program processes (docs/daemon-design.md, "The
 * program cache"): checks and compiles the front-ended program, hands it with
 * the bytes of every file of its module graph to the daemon, and returns in
 * each run's child with that run's own program arguments in @p cli. A program
 * that cannot be cached declines (the process exits). */
static void
daemon_cache_serve(CliConfig *cli, velo_lang_loaded_t *loaded,
                   velo_lang_typeinfo_t **types, velo_lang_program_t *compiled)
{
    velo_lang_eval_diag_t diag = {0};
    if (velo_lang_vm_prepare(loaded->merged, types, compiled, &diag) !=
        VELO_SUCCESS) {
        velo_apps_daemon_program_decline();
    }
    size_t n = loaded->merged->nmod_paths;
    size_t na = velo_lang_loaded_absent_count(loaded);
    if (!velo_lang_loaded_absent_complete(loaded)) {
        velo_apps_daemon_program_decline();
    }
    /* Borrowed by the program process for its life, and by no run. */
    static const char **absent_paths;
    static bool *absent_dirs;
    absent_paths = (const char **)calloc(na + 1, sizeof *absent_paths);
    absent_dirs = calloc(na + 1, sizeof *absent_dirs);
    if (absent_paths == NULL || absent_dirs == NULL) {
        velo_apps_daemon_program_decline();
    }
    for (size_t i = 0; i < na; i++) {
        absent_paths[i] = velo_lang_loaded_absent(loaded, i, &absent_dirs[i]);
    }
    static const char **paths;
    static const char **sources;
    static size_t *lens;
    paths = (const char **)calloc(n + 1, sizeof *paths);
    sources = (const char **)calloc(n + 1, sizeof *sources);
    lens = calloc(n + 1, sizeof *lens);
    if (paths == NULL || sources == NULL || lens == NULL) {
        velo_apps_daemon_program_decline();
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (i > UINT16_MAX) {
            velo_apps_daemon_program_decline();
        }
        const char *path = loaded->merged->mod_paths[i];
        const velo_token_list_t *toks =
            velo_lang_loaded_tokens(loaded, (uint16_t)i);
        if (path == NULL || toks == NULL) {
            velo_apps_daemon_program_decline();
        }
        /* An embedded module is the binary's, which the daemon's HELLO
         * pins. */
        if (path[0] == '<') {
            continue;
        }
        paths[k] = path;
        sources[k] = toks->source;
        lens[k] = toks->source_len;
        k++;
    }
    int prog_argc = 0;
    char **prog_argv = NULL;
    velo_apps_daemon_program_serve(cli->prog_argc, k, paths, sources, lens, na,
                                   absent_paths, absent_dirs, &prog_argc,
                                   &prog_argv);
    cli->prog_argc = prog_argc;
    cli->prog_argv = prog_argv;
    /* The run's uptime counts from its own start, as a direct run's does. */
    velo_engine_restart_epoch();
}

/* Frees a run's program. A cached run's child leaves it: the program is
 * its program process's, shared copy-on-write, and freeing it would copy
 * every page it touches just before the process exits. */
static void
lang_file_release(velo_lang_loaded_t *loaded, bool prepared)
{
    if (!prepared) {
        velo_lang_loaded_free(loaded);
    }
}

/* Run a domain.velo program from a file: load + check it (reporting every
 * compile-time diagnostic), then compile + run its `main` task on the bytecode
 * VM. The result is printed. */
int
run_lang_file(const CliConfig *driver_cli)
{
    /* A cached run's child takes its own program arguments. */
    CliConfig run_cli = *driver_cli;
    const CliConfig *cli = &run_cli;
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (!lang_front_end(cli, &loaded)) {
        if (velo_apps_daemon_program_active()) {
            velo_apps_daemon_program_decline();
        }
        return 1;
    }
    velo_lang_typeinfo_t *types = NULL;
    velo_lang_program_t compiled;
    bool prepared = false;
    if (velo_apps_daemon_program_active()) {
        daemon_cache_serve(&run_cli, &loaded, &types, &compiled);
        prepared = true;
    }

    /* --extern-schedulers reaches the VM boot through this seam (Q3b):
     * ONLY the CLI path sets it, so an embedded velo_lang_run_vm — the
     * shell's eval session — never boots a tier (whose teardown requests
     * the process-global shutdown, which would stop a hosting cluster).
     * A NONZERO CLI value wins; VELO_EXTERN_SCHEDULERS is the fallback
     * (S7a) — ONE env contract shared with emitted binaries, which is
     * what lets tools/parity.sh configure BOTH backends with one
     * variable. NOTE the edge the review measured: an explicit
     * `--extern-schedulers 0` is indistinguishable from the default
     * here, so the env var still applies — "zero" cannot veto the env
     * (a was-set seam would; not worth one until someone needs the
     * veto). Still CLI-path-only: eval never routes through here. */
    uint32_t tier_n = (uint32_t)cli->extern_schedulers;
    if (tier_n == 0) {
        tier_n = velo_extern_tier_count_from_env();
    }
    velo_extern_tier_set_count(tier_n);
    /* --cores: a .velo program runs on ONE core
     * unless the flag (or VELO_CORES — the CLI's env alias) was GIVEN; the
     * spec's default 4 belongs to the cluster paths. Same CLI-path-only
     * seam as the tier's, for the same reason (an embedded eval must never
     * boot a cluster). --debug forces 1 (DEC-447-7): the debugger's session
     * is one process-global slot read on the debuggee's own thread, and
     * breakpoints patch shared bytecode in place — an all-stop protocol is
     * S5's. Said on stderr so a `--cores 8 --debug` user is not left
     * wondering why nothing scaled. */
    uint32_t lang_cores = cli->num_cores_given ? (uint32_t)cli->num_cores : 1u;
    if (cli->debug && lang_cores > 1) {
        velo_text_printf(
            stderr,
            "velo: --debug runs the program on one core (--cores %u "
            "ignored)\n",
            lang_cores);
        lang_cores = 1;
    }
    /* --virtual-time: one core, said like --debug's; the cluster boot
     * clamps it too. */
    if (cli->virtual_time) {
        if (lang_cores > 1) {
            velo_text_printf(stderr,
                             "velo: --virtual-time runs the program on one "
                             "core (--cores %u ignored)\n",
                             lang_cores);
            lang_cores = 1;
        }
        velo_clock_set_virtual(true);
    }
    velo_lang_cluster_set_cores(lang_cores);

    /* Hand the program its own command-line arguments (everything after the
     * script path) so the `sys` module's args() can surface them. */
    velo_os_set_args(cli->prog_argc, cli->prog_argv);

    /* --debug (D2 slice 1): attach the REPL as THE debug session BEFORE the
     * run, which is the only window there is — velo_lang_run_vm arms the
     * session and queues the debug controller from inside that call, so a
     * session attached later would miss both and a breakpoint could never be
     * installed before the debuggee's first instruction. The detach after is
     * normally a no-op (a quit, an EOF and a finished program all detach from
     * inside the poll hook); it covers the paths that never reach a poll. */
    if (cli->debug) {
        velo_apps_debug_repl_attach(stdin, stdout);
    }
    /* --debug and --dap keep the default action: their session owns the end
     * of the run, and a thread blocked reading the debugger's input would hold
     * every stop to its deadline. */
    if (!cli->debug) {
        (void)velo_stop_signal_install();
    }
    velo_lang_cell_t result = velo_lang_cell_none();
    velo_lang_type_kind_t result_kind = VELO_LT_NONE;
    velo_error_code_t rc =
        prepared
            ? velo_lang_run_vm_prepared(loaded.merged, &compiled, types, "main",
                                        &result, &result_kind, &diag)
            : velo_lang_run_vm(loaded.merged, "main", &result, &result_kind,
                               &diag);
    int stop_status = velo_stop_signal_finish();
    int exit_code = 0;
    if (velo_stop_signal_exit_status(&exit_code)) {
        /* exit(code): every task has run its cleanup; no answer, no fault. */
        lang_file_release(&loaded, prepared);
        return exit_code;
    }
    if (stop_status != 0) {
        /* A stopped run has no answer and no fault to report. */
        lang_file_release(&loaded, prepared);
        return stop_status;
    }
    if (cli->debug) {
        velo_apps_debug_repl_detach();
        if (velo_apps_debug_repl_quit_requested()) {
            /* THE USER ENDED THE SESSION, so the program has no result to
             * report — and reporting one anyway is the exact failure
             * docs/debugger-core.md §9 records for abandonment: a killed task's
             * zero-initialised `None`/0 reads as an ANSWER for a program that
             * never reached its `return`. The run's own guard cannot see this
             * one (a killed task unwinds properly and clears its own stop,
             * which is not abandonment), so the DRIVER's fact decides it here.
             * Nonzero, because "the program did not finish" is not success —
             * and on stderr, so a piped transcript keeps only the session. */
            velo_text_puts(
                "velo: debug session ended; the program did not finish\n",
                stderr);
            lang_file_release(&loaded, prepared);
            return 1;
        }
    }
    if (velo_stdio_entry_broken()) {
        /* main ended at a broken pipe: quiet, as a `yes | head` is. */
        lang_file_release(&loaded, prepared);
        return VELO_EXIT_BROKEN_PIPE;
    }
    if (rc == VELO_ERROR_LANG_MAIN_ERROR) {
        /* main returned its ERROR HALF (`-> T ! E`): the VM
         * already rendered it into diag.msg (its struct's __str__, else the
         * opaque #<Name> form) before its per-run pool was torn down.
         * DISTINCT stderr text from the runtime-fault report just below —
         * "error:" here, "runtime error" there — so the two can never be
         * misread as each other even though both currently exit 1, mirroring
         * an uncaught Python exception's posture. */
        velo_lang_main_error_print(stderr, diag.msg);
        lang_file_release(&loaded, prepared);
        return 1;
    }
    if (rc != VELO_SUCCESS && velo_lang_fault_is_broken_pipe(diag.msg)) {
        lang_file_release(&loaded, prepared);
        return VELO_EXIT_BROKEN_PIPE;
    }
    if (rc != VELO_SUCCESS) {
        /* The program passed the compile gate above, so this is a RUNTIME fault
         * — reported under its own label, not as an `error` severity, because
         * nothing raised it and no policy could promote it (T2b).
         *
         * Its position is a line in whichever module raised it, and `diag.path`
         * names that module — the entry file included, since the VM fills
         * module 0 too (a compile-time diagnostic leaves it for this reporter;
         * a fault cannot, because the native backend has no reporter and must
         * name the same file). The script-path fallback therefore covers only
         * a program with no path table, which the CLI never produces.
         *
         * A fault with no recorded position claims no file either: it prints
         * the old bare form rather than a real path with no line. */
        const char *fault_path = NULL;
        if (diag.line > 0) {
            fault_path = diag.path != NULL ? diag.path : cli->script_path;
        }
        velo_lang_fault_print(stderr, fault_path, diag.line, diag.col,
                              diag.msg);
        lang_file_release(&loaded, prepared);
        return 1;
    }
    /* The process exit status is ALWAYS main's result — a
     * general-purpose program's caller (a shell, `&&`/`||`, `$?`) needs that
     * signal unconditionally, not only under an opt-in flag (a filter-style
     * program like velofmt needs no special mode to get it). Printing the value
     * is the separate, orthogonal, opt-in half (--print-result, for
     * interactive/testing use): whether or not it prints, the exit status
     * derivation is identical. Any INTEGER-VALUED result — an int, an enum (its
     * integer value), or a char (its code point) — is masked to the OS's 0-255
     * (so velofmt's 0/1 convention maps directly). NOTE the char asymmetry,
     * deliberate: --print-result renders a char as its UTF-8 ENCODING
     * (print_lang_value's CHAR arm), while the EXIT STATUS is its masked code
     * point — a status is a number, not text. An enum reduces to its integer
     * value in both. A bool -> 0/1; a float/None result exits 0. The enum/char
     * values live in as.i.
     * --quiet-result is a deprecated no-op: it already named exactly this
     * default, so accepting it costs nothing and keeps every existing
     * caller (tools/velofmt_*.sh, tools/gi_bind.sh, ...) working unchanged. */
    if (cli->print_result) {
        print_lang_value(result_kind, &result);
    }
    lang_file_release(&loaded, prepared);
    if (result_kind == VELO_LT_INT || result_kind == VELO_LT_ENUM ||
        result_kind == VELO_LT_CHAR) {
        return (int)(result.as.i & 0xff);
    }
    if (result_kind == VELO_LT_BOOL) {
        return result.as.b ? 1 : 0;
    }
    return 0;
}

/* --dap: run a .velo program as a Debug Adapter Protocol
 * server over stdio. Loads and type-checks the program the SAME way
 * run_lang_file does (reporting every compile-time diagnostic to stderr, which
 * the DAP client never reads — v0 is launch-with-the-CLI-program, not
 * launch-from-the-request: a compile failure exits before a DAP session starts,
 * rather than becoming a failed `launch` response, which is a documented D3-S3
 * simplification), then hands the merged program to the driver, which owns the
 * protocol and the run (src/velo/apps/debug_dap.c). The driver forces the log
 * stream to stderr, so no engine chatter reaches the protocol stream. */
int
run_dap(const CliConfig *cli)
{
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_os_set_args(cli->prog_argc, cli->prog_argv);
    /* NOTE: run_lang_file's --extern-schedulers seam
     * (velo_extern_tier_set_count) is deliberately NOT mirrored here — a v0 DAP
     * debuggee is a single launched program on the VM's own single-core engine
     * (DEC-D3-LAUNCH), with no dedicated extern tier. If a --dap debuggee ever
     * needs the tier, wire the same seam in the same place run_lang_file does.
     * Likewise --cores: a DAP debuggee runs on one
     * core — the seam is never set here, so velo_lang_cluster_cores() reads
     * its zero — and a given --cores N is told so, like --debug. */
    if (cli->num_cores_given && cli->num_cores > 1) {
        velo_text_printf(stderr,
                         "velo: --dap runs the program on one core (--cores %d "
                         "ignored)\n",
                         cli->num_cores);
    }
    if (cli->virtual_time) {
        velo_text_puts("velo: --dap runs the program on the host clock "
                       "(--virtual-time ignored)\n",
                       stderr);
    }
    int rc = velo_apps_debug_dap_run(loaded.merged);
    velo_lang_loaded_free(&loaded);
    return rc;
}

/* Print @p text as velofmt's dump spelling: backslash, quote, newline, CR,
 * and tab escaped, everything else verbatim. */
static void
dump_escaped(const char *text, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        char ch = text[i];
        if (ch == '\\') {
            fputs("\\\\", stdout); /* text-eol: data */
        } else if (ch == '"') {
            fputs("\\\"", stdout); /* text-eol: data */
        } else if (ch == '\n') {
            fputs("\\n", stdout); /* text-eol: data */
        } else if (ch == '\r') {
            fputs("\\r", stdout); /* text-eol: data */
        } else if (ch == '\t') {
            fputs("\\t", stdout); /* text-eol: data */
        } else {
            fputc(ch, stdout); /* text-eol: data */
        }
    }
}

/* Lex a .velo file and dump its token stream to stdout (--dump-tokens), one
 * token per line in velofmt's format: <line>:<col> <KIND> "<lexeme>". The
 * velofmt parity test diffs this against the velo-written lexer's output
 * (with velofmt's extra COMMENT lines dropped — this lexer keeps comments out
 * of band). 1 on a lex error, after dumping the tokens up to it. */
int
run_dump_tokens(const CliConfig *cli)
{
    FILE *f = fopen(cli->script_path, "rb");
    if (f == NULL) {
        velo_text_printf(stderr, "velo: cannot open '%s'\n", cli->script_path);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize < 0) {
        fclose(f);
        velo_text_printf(stderr, "velo: cannot read '%s'\n", cli->script_path);
        return 1;
    }
    char *src = malloc(fsize > 0 ? (size_t)fsize : 1);
    if (src == NULL) {
        fclose(f);
        return 1;
    }
    size_t got = fread(src, 1, (size_t)fsize, f);
    fclose(f);
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, got, &list);
    for (size_t i = 0; i < list.count; i++) {
        const velo_token_t *t = &list.tokens[i];
        printf("%u:%u %s \"", t->line, t->col, /* text-eol: data */
               velo_token_kind_name(t->kind));
        if (t->lexeme != NULL) {
            dump_escaped(t->lexeme, t->length);
        }
        fputs("\"\n", stdout); /* text-eol: data */
    }
    velo_token_list_destroy(&list);
    free(src);
    return rc == VELO_SUCCESS ? 0 : 1;
}
