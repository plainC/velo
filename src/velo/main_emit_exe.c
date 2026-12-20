/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file main_emit_exe.c
 * @brief Executable: `--emit-exe`, a .velo program built into a native
 * executable.
 *
 * One translation unit holds the program's emitted C and THE program entry,
 * tests/system/codegen_driver.c (embedded at build time), which every parity
 * harness links too: the executable runs the `main` the suite pins. The host
 * C compiler compiles it and links the runtime archives of the build tree this
 * velo comes from, plus the program's --include-flags and --link-libs rows.
 */

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/cli.h"
#include "velo/file.h"    /* velo_file_stat: the build-tree runtime probe */
#include "velo/hashkey.h" /* velo_hash_state: --hash, the baked level */
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/loader.h"
#include "velo/lang/prune.h" /* velo_lang_prune_apply: the rows' program */
#include "velo/profile.h"    /* velo_profile_current: the baked --profile */
#include "velo/text_out.h"

#include "main_internal.h"

#if defined(_MSC_VER) || !defined(_WIN32)

#include "velo_program_main.inc" /* velo_program_main_src */

/* A compiler command line under construction: each entry owned. */
typedef struct {
    char **v;
    int n;
    int cap;
    bool oom;
} exe_argv_t;

static void
exe_argv_push(exe_argv_t *a, const char *s)
{
    if (a->oom) {
        return;
    }
    if (a->n + 2 > a->cap) {
        int cap = a->cap == 0 ? 64 : a->cap * 2;
        char **v = (char **)realloc((void *)a->v, (size_t)cap * sizeof *v);
        if (v == NULL) {
            a->oom = true;
            return;
        }
        a->v = v;
        a->cap = cap;
    }
    size_t len = strlen(s);
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        a->oom = true;
        return;
    }
    memcpy(copy, s, len + 1);
    a->v[a->n++] = copy;
    a->v[a->n] = NULL;
}

static void
exe_argv_free(exe_argv_t *a)
{
    for (int i = 0; i < a->n; i++) {
        free(a->v[i]);
    }
    free((void *)a->v);
}

/* A separator between CFLAGS words (C's isspace in the C locale). */
static bool
exe_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
}

/* The whitespace-separated words of $@p name, by make's convention for
 * CFLAGS / LDFLAGS (no quoting: a word is never split by a shell here). */
static void
exe_argv_push_env_words(exe_argv_t *a, const char *name)
{
    const char *v = getenv(name);
    if (v == NULL) {
        return;
    }
    size_t len = strlen(v);
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        a->oom = true;
        return;
    }
    memcpy(copy, v, len + 1);
    char *p = copy;
    while (*p != '\0') {
        while (exe_is_space(*p)) {
            p++;
        }
        char *word = p;
        while (*p != '\0' && !exe_is_space(*p)) {
            p++;
        }
        bool last = *p == '\0';
        *p = '\0';
        if (word != p) {
            exe_argv_push(a, word);
        }
        if (!last) {
            p++;
        }
    }
    free(copy);
}

/* Each line of @p rows (one argv token per line, the --link-libs and
 * --include-flags contract) as one argument. */
static void
exe_argv_push_rows(exe_argv_t *a, FILE *rows)
{
    char line[4096];
    if (fseek(rows, 0L, SEEK_SET) != 0) {
        a->oom = true;
        return;
    }
    while (fgets(line, sizeof line, rows) != NULL) {
        size_t len = strcspn(line, "\r\n");
        line[len] = '\0';
        if (len > 0) {
            exe_argv_push(a, line);
        }
    }
}

#if defined(VELO_EMIT_EXE_MACRO_PREFIX_MAP)
/* `-fmacro-prefix-map=<from>=<to>`: a __FILE__ starting with @p from starts
 * with @p to instead. A path too long for the option is left absolute, which
 * costs only the binary's path independence. */
static void
exe_argv_push_prefix_map(exe_argv_t *a, const char *from, const char *to)
{
    char opt[VELO_FILE_PATH_MAX + 32];
    int n = snprintf(opt, sizeof opt, "-fmacro-prefix-map=%s=%s", from, to);
    if (n > 0 && (size_t)n < sizeof opt) {
        exe_argv_push(a, opt);
    }
}
#endif

/* The default output: the program's stem in the current directory, with
 * `.exe` on Windows. False when the path has no stem. */
static bool
exe_default_output(const char *script, char *out, size_t cap)
{
    const char *base = script;
    for (const char *p = script; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    const char *dot = strrchr(base, '.');
    size_t len = dot != NULL ? (size_t)(dot - base) : strlen(base);
#if defined(_WIN32)
    const char *ext = ".exe";
#else
    const char *ext = "";
#endif
    if (len == 0 || len > (size_t)INT_MAX) {
        return false;
    }
    int n = snprintf(out, cap, "%.*s%s", (int)len, base, ext);
    return n > 0 && (size_t)n < cap;
}

/* The include dir and archives this velo was built with exist. They are
 * build-tree paths: an installed velo whose tree is gone cannot build an
 * executable yet, and says so rather than linking something else. */
static bool
exe_runtime_present(const char *mode)
{
    static const char *const files[] = {VELO_EMIT_EXE_ARCHIVE_LANG_RT,
                                        VELO_EMIT_EXE_ARCHIVE_LIB,
                                        VELO_EMIT_EXE_ARCHIVE_CORE};
    velo_file_info_t info;
    if (velo_file_stat(VELO_CHECK_INCLUDE_DEFAULT, &info) != VELO_SUCCESS ||
        !info.is_dir) {
        velo_text_printf(stderr,
                         "velo: %s: cannot find velo's include directory %s: "
                         "%s needs the build tree this velo was built in (an "
                         "installed velo cannot build executables yet)\n",
                         mode, VELO_CHECK_INCLUDE_DEFAULT, mode);
        return false;
    }
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        if (velo_file_stat(files[i], &info) != VELO_SUCCESS || !info.is_file) {
            velo_text_printf(stderr,
                             "velo: %s: cannot find the runtime library %s: "
                             "%s needs the build tree this velo was built in "
                             "(an installed velo cannot build executables "
                             "yet)\n",
                             mode, files[i], mode);
            return false;
        }
    }
    return true;
}

/* The program's C followed by the program entry, into @p cf. With
 * @p print_result the entry prints main's result as `velo --print-result`
 * does; without it the executable's stdout is the program's alone. With
 * @p declines the gates' decline report goes there and a refusal is the
 * caller's to report (*@p declined set); without it the refusal is printed
 * against @p src_path. */
static bool
exe_write_unit(velo_lang_loaded_t *loaded, const char *src_path,
               bool print_result, int hash_level, int profile, const char *mode,
               FILE *declines, bool *declined, FILE *cf)
{
    velo_lang_eval_diag_t diag = {0};
    if (declines != NULL) {
        velo_lang_codegen_decline_report_set_stream(declines, src_path);
        velo_lang_codegen_decline_report_mods(true);
    }
    velo_error_code_t rc = velo_lang_codegen_c(loaded->merged, cf, &diag);
    velo_lang_codegen_decline_report_close();
    if (rc != VELO_SUCCESS) {
        if (declines != NULL) {
            *declined = true;
        } else {
            velo_lang_diag_print(stderr, src_path, VELO_LANG_SEVERITY_ERROR,
                                 diag.line, diag.col, diag.msg);
        }
        return false;
    }
    fprintf(cf, "\n#define VELO_CG_MAIN_PRINT_RESULT %d\n",
            print_result ? 1 : 0);
    if (hash_level >= 0) {
        fprintf(cf, "#define VELO_CG_MAIN_HASH_LEVEL %d\n", hash_level);
    }
    if (profile >= 0) {
        fprintf(cf, "#define VELO_CG_MAIN_PROFILE %d\n", profile);
    }
    (void)fwrite(velo_program_main_src, 1, sizeof velo_program_main_src - 1,
                 cf);
    if (fflush(cf) != 0 || ferror(cf)) {
        velo_text_printf(stderr, "velo: %s: cannot write the temp file\n",
                         mode);
        return false;
    }
    return true;
}

/* The compile-and-link command for the unit at @p cpath. @p inc_rows and
 * @p link_rows hold the program's --include-flags / --link-libs answer. */
static void
exe_build_argv(exe_argv_t *a, const char *cpath, const char *objpath,
               const char *out, FILE *inc_rows, FILE *link_rows)
{
    const char *cc = getenv("VELO_CC");
    if (cc == NULL || cc[0] == '\0') {
        cc = getenv("CC");
    }
#if defined(_MSC_VER)
    char opt[VELO_FILE_PATH_MAX + 8];
    exe_argv_push(a, (cc != NULL && cc[0] != '\0') ? cc : "cl");
    exe_argv_push(a, "/nologo");
    exe_argv_push(a, "/std:c11");
    exe_argv_push(a, "/experimental:c11atomics");
    exe_argv_push(a, "/O2");
    /* /O2 implies /Gy; with /Gw the link's default /OPT:REF drops what the
     * program never reaches (the runtime archives are built the same way). */
    exe_argv_push(a, "/Gw");
    exe_argv_push(a, VELO_EMIT_EXE_MSVC_CRT);
    exe_argv_push(a, "/D_CRT_SECURE_NO_WARNINGS");
    exe_argv_push(a, "/D_CRT_NONSTDC_NO_DEPRECATE");
    exe_argv_push_env_words(a, "CFLAGS");
    exe_argv_push(a, "/I");
    exe_argv_push(a, VELO_CHECK_INCLUDE_DEFAULT);
    exe_argv_push_rows(a, inc_rows);
    exe_argv_push(a, cpath);
    /* Both paths fit: run_emit_exe bounds them by VELO_FILE_PATH_MAX. */
    (void)snprintf(opt, sizeof opt, "/Fe:%s", out);
    exe_argv_push(a, opt);
    (void)snprintf(opt, sizeof opt, "/Fo:%s", objpath);
    exe_argv_push(a, opt);
    /* /WX: a CRT mix (LNK4098) fails rather than putting two CRTs in one
     * process, as tests/system's MSVC link does. */
    exe_argv_push(a, "/link");
    exe_argv_push(a, "/WX");
    exe_argv_push_env_words(a, "LDFLAGS");
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_LANG_RT);
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_LIB);
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_CORE);
    exe_argv_push_rows(a, link_rows);
#else
    (void)objpath;
    exe_argv_push(a, (cc != NULL && cc[0] != '\0') ? cc : "cc");
    exe_argv_push(a, "-std=c11");
    exe_argv_push(a, "-O2");
    /* A section per function and object, and the link keeps only the ones
     * the program reaches; the runtime archives are built the same way. */
    exe_argv_push(a, "-ffunction-sections");
    exe_argv_push(a, "-fdata-sections");
#if defined(VELO_EMIT_EXE_MACRO_PREFIX_MAP)
    /* __FILE__ in the runtime headers names include/velo/<h>, in the unit
     * one fixed name, as the runtime archives' own __FILE__ is repo-relative:
     * the binary is the same wherever the tree and $TMPDIR live (gate
     * `bin_size`). Only for the default `cc`, the build's compiler family,
     * which configure probed: a compiler named by VELO_CC or CC gets the
     * flags it got before. */
    if (cc == NULL || cc[0] == '\0') {
        exe_argv_push_prefix_map(a, cpath, "velo_emit.c");
        exe_argv_push_prefix_map(a, VELO_CHECK_INCLUDE_DEFAULT "/", "include/");
    }
#endif
    exe_argv_push_env_words(a, "CFLAGS");
    exe_argv_push(a, "-I");
    exe_argv_push(a, VELO_CHECK_INCLUDE_DEFAULT);
    exe_argv_push_rows(a, inc_rows);
    exe_argv_push(a, cpath);
    exe_argv_push(a, "-o");
    exe_argv_push(a, out);
#if defined(__APPLE__)
    exe_argv_push(a, "-Wl,-dead_strip");
#else
    exe_argv_push(a, "-Wl,--gc-sections");
#endif
    exe_argv_push_env_words(a, "LDFLAGS");
    /* The archives refer to each other; Apple's linker has no groups and
     * needs none (tools/runtime_archives.sh --link, the shell copy). */
#if !defined(__APPLE__)
    exe_argv_push(a, "-Wl,--start-group");
#endif
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_LANG_RT);
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_LIB);
    exe_argv_push(a, VELO_EMIT_EXE_ARCHIVE_CORE);
#if !defined(__APPLE__)
    exe_argv_push(a, "-Wl,--end-group");
#endif
    exe_argv_push_rows(a, link_rows);
    exe_argv_push(a, "-lm");
    exe_argv_push(a, "-lpthread");
#endif
}

int
emit_exe_build(velo_lang_loaded_t *loaded, const char *src_path,
               bool print_result, int hash_level, int profile, const char *out,
               const char *mode, FILE *declines)
{
    if (!exe_runtime_present(mode)) {
        return 1;
    }
    char cpath[VELO_FILE_PATH_MAX];
    FILE *cf = emit_tmpfile(cpath, sizeof cpath, mode);
    if (cf == NULL) {
        return 1;
    }
    bool declined = false;
    bool ok = exe_write_unit(loaded, src_path, print_result, hash_level,
                             profile, mode, declines, &declined, cf);
    fclose(cf);
    FILE *inc_rows = NULL;
    FILE *link_rows = NULL;
    if (ok) {
        /* The rows are read off the PRUNED program, as --link-libs and
         * --include-flags read them; the emission above set the backend's
         * used-kernel and used-TLS bits. */
        velo_lang_prune_t prune = {0};
        inc_rows = tmpfile();
        link_rows = tmpfile();
        if (inc_rows == NULL || link_rows == NULL ||
            velo_lang_prune_apply(loaded->merged, &prune) != VELO_SUCCESS) {
            velo_text_printf(stderr,
                             "velo: %s: cannot compute the program's link "
                             "line\n",
                             mode);
            ok = false;
        } else {
            emit_include_rows(inc_rows, loaded->merged);
            emit_link_rows(link_rows, loaded->merged, true);
            velo_lang_prune_restore(loaded->merged, &prune);
        }
    }
    int rc = declined ? 2 : 1;
    char objpath[VELO_FILE_PATH_MAX];
    if (ok) {
        /* cl's object file beside the temp unit, never in the cwd. */
        size_t clen = strlen(cpath);
        int on = snprintf(objpath, sizeof objpath, "%.*s.obj",
                          (int)(clen > 2 ? clen - 2 : clen), cpath);
        exe_argv_t argv = {NULL, 0, 0, false};
        if (on > 0 && (size_t)on < sizeof objpath) {
            exe_build_argv(&argv, cpath, objpath, out, inc_rows, link_rows);
        } else {
            argv.oom = true;
        }
        if (argv.oom) {
            velo_text_printf(stderr, "velo: %s: out of memory\n", mode);
        } else {
            rc = emit_cc_run(argv.v, argv.n, mode,
                             "the C compiler failed to build the program",
#if defined(_MSC_VER)
                             "run from a Developer prompt, or set VELO_CC "
                             "or CC"
#else
                             "set VELO_CC or CC"
#endif
            );
        }
        exe_argv_free(&argv);
#if defined(_MSC_VER)
        (void)remove(objpath);
#endif
    }
    if (inc_rows != NULL) {
        fclose(inc_rows);
    }
    if (link_rows != NULL) {
        fclose(link_rows);
    }
    (void)remove(cpath);
    return rc;
}

int
run_emit_exe(const CliConfig *cli)
{
    char out[VELO_FILE_PATH_MAX];
    if (cli->output != NULL) {
        if (cli->output[0] == '\0' ||
            snprintf(out, sizeof out, "%s", cli->output) >= (int)sizeof out) {
            velo_text_printf(stderr,
                             "velo: --emit-exe: unusable --output path\n");
            return 1;
        }
    } else if (!exe_default_output(cli->script_path, out, sizeof out)) {
        velo_text_printf(stderr,
                         "velo: --emit-exe: no executable name derives from "
                         "%s; pass -o <path>\n",
                         cli->script_path);
        return 1;
    }
    if (!exe_runtime_present("--emit-exe")) {
        return 1;
    }
    velo_lang_loaded_t loaded;
    if (!lang_front_end(cli, &loaded)) {
        return 1;
    }
    velo_lang_codegen_trace_declines(cli->why_not_native);
    if (!open_decline_report_if_requested(cli)) {
        velo_lang_loaded_free(&loaded);
        return 1;
    }
    /* --hash and --profile are the program's defaults; VELO_HASH and
     * VELO_PROFILE override them when the program runs
     * (velo_hash_set_build_level, velo_profile_set_build). */
    int rc =
        emit_exe_build(&loaded, cli->script_path, cli->print_result,
                       cli->hash_level_given ? velo_hash_state.level : -1,
                       cli->profile_given ? (int)velo_profile_current() : -1,
                       out, "--emit-exe", NULL);
    velo_lang_codegen_decline_report_close();
    velo_lang_loaded_free(&loaded);
    return rc;
}

#else /* MinGW-built velo */

int
run_emit_exe(const CliConfig *cli)
{
    (void)cli;
    velo_text_printf(stderr, "velo: --emit-exe needs a POSIX or an MSVC build "
                             "of velo; on MinGW, compile `--emit-c` output "
                             "with tests/system/codegen_driver.c instead\n");
    return 1;
}

#endif
