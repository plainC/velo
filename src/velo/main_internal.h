/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main_internal.h
 * @brief Executable seam: what main.c, main_lang.c and main_emit.c call
 * across files.
 *
 * main.c is the entry point (the cluster and shell modes, mode dispatch),
 * main_lang.c the language front end, plan dumps and run modes, and
 * main_emit.c the C emission, link-libs and include-flags modes, and
 * main_emit_exe.c --emit-exe. All of them link into the executable only.
 */

#ifndef VELO_MAIN_INTERNAL_H
#define VELO_MAIN_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "velo/cli.h"
#include "velo/lang/ast.h"
#include "velo/lang/loader.h"

/* Defined in main_emit.c: the C identifier a source path's stem gives. */
bool lib_prefix_from_path(const char *path, char *out, size_t cap);

/* Defined in main_lang.c. */
bool lang_front_end(const CliConfig *cli, velo_lang_loaded_t *loaded);
bool open_decline_report_if_requested(const CliConfig *cli);
int run_ast_roundtrip(const CliConfig *cli);
int run_why_not_rewind(const CliConfig *cli);
int run_why_pinned(const CliConfig *cli);
int run_why_parallel(const CliConfig *cli);
int run_dump_cancel_plan(const CliConfig *cli);
int run_dump_exit_plan(const CliConfig *cli);
int run_dump_fault_plan(const CliConfig *cli);
int run_dump_gen_plan(const CliConfig *cli);
int run_dump_extern_plan(const CliConfig *cli);
int run_dump_capture_plan(const CliConfig *cli);
int run_dump_bytecode(const CliConfig *cli);
int run_query(const CliConfig *cli);
int run_lang_file(const CliConfig *cli);
int run_dap(const CliConfig *cli);
int run_dump_tokens(const CliConfig *cli);

/* Defined in main_emit.c. */
/* The rows --link-libs / --include-flags print for the PRUNED program @p unit
 * (velo_lang_prune_apply; @p prog for the include rows), one argv token per
 * line, to @p out. @p emitted:
 * the C backend has just emitted @p unit, so its used-kernel and used-TLS
 * bits are this program's. */
void emit_link_rows(FILE *out, const velo_ast_node_t *unit, bool emitted);
void emit_include_rows(FILE *out, const velo_ast_node_t *prog);
#if defined(_MSC_VER) || !defined(_WIN32)
FILE *emit_tmpfile(char *path, size_t cap, const char *mode);
int emit_cc_run(char **argv, int n, const char *mode, const char *fail_what,
                const char *hint);
#endif
int run_link_libs(const CliConfig *cli);
int run_include_flags(const CliConfig *cli);
int run_emit_lib(const CliConfig *cli);
int run_emit_module(const CliConfig *cli);
int run_emit_c(const CliConfig *cli);

/* Defined in main_test.c: `velo --test [path...]`. */
int run_tests(const CliConfig *cli);

/* Defined in main_emit_exe.c. */
int run_emit_exe(const CliConfig *cli);
#if defined(_MSC_VER) || !defined(_WIN32)
/* Build @p loaded (checked; @p src_path names it in messages) into the
 * executable @p out; @p mode names the flag in messages. A @p hash_level of
 * 0 or more is the program's default hash level (velo_hash_level_t), which
 * VELO_HASH overrides when it runs; -1 leaves velo_hash_init's level
 * (VELO_HASH, else PROCESS). A @p profile of 0 or more is the program's
 * default run profile (velo_profile_t), which VELO_PROFILE overrides; -1
 * leaves VELO_PROFILE's (else `default`). With @p declines the
 * C backend's decline report goes there and a refusal returns 2, unreported;
 * else 0 built, 1 failed (reported). */
int emit_exe_build(velo_lang_loaded_t *loaded, const char *src_path,
                   bool print_result, int hash_level, int profile,
                   const char *out, const char *mode, FILE *declines);
#endif

#endif /* VELO_MAIN_INTERNAL_H */
