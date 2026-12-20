/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file lang_codegen_harness.h
 * @brief The private interface of the test_lang_codegen_* binaries.
 *
 * The C-backend differential suite is split by concern into several
 * binaries (tests/unit/test_lang_codegen_<concern>.c, one ctest case each);
 * every one links lang_codegen_harness.c, whose drivers and assert_codegen*
 * family are declared here, together with the few helpers several parts
 * call (moved into the harness by the split). Not a public header:
 * tests/unit only.
 */
#ifndef VELO_TEST_LANG_CODEGEN_HARNESS_H
#define VELO_TEST_LANG_CODEGEN_HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"    /* velo_ast_node_t */
#include "velo/lang/loader.h" /* velo_lang_loaded_t */
#include "velo/types.h"       /* velo_error_code_t */

#include "unity.h"

/* THE INSTRUMENTED-BUILD LINK FLAG (the ledger's last exclusion, paid):
 * under build-asan the archives VELO_CG_LIBS names are ASan-instrumented,
 * and a harness link line WITHOUT -fsanitize=address dies on __asan_init —
 * which is why this binary sat on asan_runtime_tier's exclusion list as a
 * "build limitation". Detect instrumentation the same way the compiler
 * does and splice the flag into every system() link, so the whole suite
 * runs in the tier.
 *
 * THREAD SANITIZER NEEDS THE IDENTICAL TREATMENT, and not having it is what
 * made this binary the one red row in a TSan tree with NO RACE ATTACHED:
 * under build-tsan the same archives are TSan-instrumented, so an
 * un-spliced link died on __tsan_* with `generated C failed to compile /
 * ld returned 1`. That reads like a codegen defect and is a build-config
 * mismatch — the Q1b slice 2 "gates in a TSan tree" question, answered:
 * the gates SHOULD run there, and this is what makes them able to.
 * A build can only be one of the two (the sanitizers are mutually
 * exclusive), so the arms cannot both fire. */
#if defined(__SANITIZE_ADDRESS__)
#define VELO_CG_SAN " -fsanitize=address"
#define VELO_CG_SANITIZED 1
#elif defined(__SANITIZE_THREAD__)
#define VELO_CG_SAN " -fsanitize=thread"
#define VELO_CG_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VELO_CG_SAN " -fsanitize=address"
#define VELO_CG_SANITIZED 1
#elif __has_feature(thread_sanitizer)
#define VELO_CG_SAN " -fsanitize=thread"
#define VELO_CG_SANITIZED 1
#else
#define VELO_CG_SAN ""
#define VELO_CG_SANITIZED 0
#endif
#else
#define VELO_CG_SAN ""
#define VELO_CG_SANITIZED 0
#endif

/* Every compile command below is assembled with snprintf, which TRUNCATES
 * silently — and a truncated command is a compile of the wrong thing that
 * reads as an emitter defect. The flag string grew by ~250 bytes when this
 * file started reading the shared file, so the margin that used to be
 * comfortable no longer is. Check it, once, at every site. */
#define CG_CMD_FITS(n, buf)                                                    \
    TEST_ASSERT_TRUE_MESSAGE((n) > 0 && (size_t)(n) < sizeof(buf),             \
                             "compile command truncated")

/* Where the differential runs: every POSIX host, and Windows when the tests
 * are built with MSVC, whose cl then compiles the generated C (VELO_CG_MSVC,
 * from tests/unit/CMakeLists.txt). A MinGW build keeps the stub. A case or a
 * helper that needs POSIX itself (a fork, a socket pair, a shared object)
 * keeps its own `!defined(_WIN32)` guard inside this one. */
#if !defined(_WIN32) || defined(VELO_CG_MSVC)
#define VELO_CG_RUNS 1
#else
#define VELO_CG_RUNS 0
#endif

/* The spellings that differ between the two shells the harness spawns
 * through (sh, cmd): the null device a child's stdin comes from and a built
 * program's suffix; and the longest path a temporary file of the harness
 * takes. */
#if defined(_WIN32)
#define CG_DEVNULL "nul"
#define CG_EXE_SUFFIX ".exe"
#else
#define CG_DEVNULL "/dev/null"
#define CG_EXE_SUFFIX ".x"
#endif
#define CG_PATH_MAX 512

#if VELO_CG_RUNS

/* The harness (lang_codegen_harness.c): shared state, drivers and the
 * assert_codegen* family. Each definition carries its own doc comment. */
extern const char *g_cg_expect_out;
extern char *const *g_cg_argv;
extern int g_cg_argc;
int cg_system(const char *cmd);
FILE *cg_popen(const char *cmd);
int cg_pclose(FILE *p);
FILE *cg_temp_file(char *path, size_t cap, const char *suffix);
int cg_compile_cmd(char *cmd, size_t cap, const char *cpath, const char *exe);
void cg_remove_build(const char *cpath, const char *exe);
const char *cg_cflags(void);
extern const char *const DRIVER;
extern const char *const SIGNAL_DRIVER;
extern const char *const POSITION_DRIVER;
extern const char *const STATUS_DRIVER;
extern bool g_cg_expect_set;
extern int64_t g_cg_expect;
void codegen_compile_run_driver(const velo_ast_node_t *prog, const char *driver,
                                char *line, size_t cap);
void codegen_compile_expect_fail(const velo_ast_node_t *prog,
                                 const char *driver, char *out, size_t cap);
int count_occurrences(const char *hay, const char *needle);
void codegen_compile_run_capture_stderr(const velo_ast_node_t *prog, char *err,
                                        size_t errcap);
void assert_codegen_stderr_count(const char *name, int expect);
void assert_codegen_stderr_needle_count(const char *name, const char *needle,
                                        int expect);
void assert_codegen_contained_warning_count(const char *name, int expect);
void assert_child_fault_lines(const char *name, const char *want);
void assert_codegen_stderr_is(const char *name, const char *want);
void assert_codegen_exit_fault_line(const char *name, const char *needle,
                                    const char *msg);
void assert_codegen_prog(const velo_ast_node_t *prog, const char *name);
void emit_c_text(const velo_ast_node_t *prog, char *buf, size_t cap);
void assert_codegen_in_group(const char *group, const char *name);
void assert_codegen(const char *name);
void assert_codegen_args(const char *name, char *const *words, int nwords);
void assert_codegen_tls_args_value(const char *name, char *const *words,
                                   int nwords, int64_t expect);
void assert_codegen_tls_value(const char *name, int64_t expect);
void assert_case_vm_int(const char *name, int64_t expect);
void assert_case_vm_fails(const char *name);
void assert_codegen_declines(const char *name, int64_t expect);
void assert_codegen_gate_declines(const char *name, int64_t expect);
void assert_codegen_value(const char *name, int64_t expect);
void assert_codegen_loaded(const char *name);
void assert_codegen_loaded_out(const char *name, const char *out);
void assert_codegen_loaded_args(const char *name, char *const *words,
                                int nwords);
void assert_codegen_loaded_args_out(const char *name, char *const *words,
                                    int nwords, const char *out);
void assert_codegen_loaded_pure(const char *name);
void assert_codegen_loaded_pure_out(const char *name, const char *out);
void assert_codegen_loaded_pure_value(const char *name, int64_t expect);

/* Shared helpers several parts call (each was a static in the one
 * test_lang_codegen.c before the split; doc comments at the definitions). */
char *emit_program_text(const char *src);
char *scope_case_text(const char *name);
int64_t refine_case_vm_result_in(const char *group, const char *name);
int64_t refine_case_vm_result(const char *name);
void assert_fault_position(const char *name, const char *needle);
void assert_fault_position_msg(const char *name, const char *needle,
                               const char *msg);
void assert_fault_position_msg_after(const char *name, const char *needle,
                                     const char *out_before, const char *msg);
void assert_fault_position_after(const char *name, const char *needle,
                                 const char *out_before);
void assert_fault_position_impl(const char *name, const char *needle,
                                const char *out_before, bool vm_position);
void assert_fault_position_in(const char *name, const char *src_text,
                              const char *want_path, const char *needle,
                              const char *out_before, bool vm_position,
                              const char *want_msg);
bool codegen_program_checks_clean(const velo_ast_node_t *program, char *msg,
                                  size_t msg_cap);
void codegen_load_two_files(const char *tag, const char *mod_src,
                            const char *main_src, velo_lang_loaded_t *out);
void assert_codegen_out(const char *name, const char *out);
void assert_main_error_render_oom(const char *name, const char *want);
/* The generator trace pins (gitea #568 S0; lang_codegen_harness.c). */
void assert_codegen_trace(const char *name, const char *out);
void assert_codegen_trace_has(const char *name, const char *needle);
void assert_codegen_trace_vm(const char *name, const char *out,
                             velo_error_code_t want_rc);

#if defined(VELO_TLS_FIXTURE_DIR)
/* The checked-in TLS certificate/key pair as an argument line
 * (lang_codegen_harness.c). */
extern char *const g_tls_fixture_words[];
#endif

#endif /* VELO_CG_RUNS */

#if defined(_WIN32)
/* What a binary whose cases are compiled out on Windows runs instead
 * (lang_codegen_harness.c). */
void test_codegen_posix_only(void);
#endif

/* SHARDING (2026-10-02): this binary WAS the verify ladder's wall-clock floor
 * -- ~1586 cases run one after another, many of them loopback cases whose
 * deadlines and stalled peers SLEEP, so their time adds up in series
 * (measured ~190 s standalone, 243 s in a loaded ladder, and 286 s again in
 * asan_runtime_tier, which runs this same binary under ASan). With
 * VELO_CG_SHARD=K/N in the environment the binary runs only every Nth
 * RUN_TEST in source order, starting at the Kth, so N ctest cases (see
 * tests/unit/CMakeLists.txt) run the whole suite exactly once between them.
 * Unset, it runs everything -- a by-hand run, teeth_run.sh and every tool
 * that invokes the binary directly are unchanged. A malformed value is
 * FATAL rather than read as "everything": a shard that silently ran the
 * whole suite would pass while costing what sharding exists to save.
 *
 * THE CONCERN SPLIT (2026-10-13) replaced the four shards: the one binary is
 * now the test_lang_codegen_<concern> binaries, each its own ctest case, so
 * ctest runs them in parallel. Every part still honours VELO_CG_SHARD
 * through this override (main() calls cg_shard_from_env): the two parts whose
 * loopback/TLS cases sleep ARE sharded (tests/unit/CMakeLists.txt), and any
 * part that grows into the floor again joins them without touching the C. */
extern unsigned g_cg_shard_k;
extern unsigned g_cg_shard_n;
extern unsigned g_cg_case_ix;

bool cg_shard_from_env(void);

#undef RUN_TEST
#define RUN_TEST(func)                                                         \
    do {                                                                       \
        if (g_cg_case_ix++ % g_cg_shard_n == g_cg_shard_k) {                   \
            velo_test_run(func, #func, __LINE__);                              \
        }                                                                      \
    } while (0)

#endif /* VELO_TEST_LANG_CODEGEN_HARNESS_H */
