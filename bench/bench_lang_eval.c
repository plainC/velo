/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_lang_eval.c
 * @brief Compare the domain.velo backends: the stackless bytecode VM
 *        (velo_lang_compile_program + velo_lang_vm_run, vm.c) and the native
 *        C code generator (velo_lang_codegen_c, codegen.c). (The VM is the
 *        production interpreter.)
 *
 * Each benchmark parses one program once, then runs the SAME AST through the
 * VM and, where the C backend lowers it, through a native build (-O2) of the
 * generated C; "n/a" marks a program the C backend cannot compile natively.
 *
 * THE METHOD is docs/bench-method.md (bench method 2): engine boot, the
 * engine's run of one task and its shutdown are timed once, phase by phase, in
 * their own section; process start is probed by spawning; every row's program
 * runs wrapped (BENCH_WRAPPER) so its work repeats K times INSIDE ONE engine,
 * after calibration and warm-up, in time-based batches, reported as the median
 * and the min of the batches with their CV. Row 3 keeps the per-run floor
 * (one whole engine life) as its own lines.
 *
 * Benchmarks (see docs/lang/README.md):
 *   1. straight-line — M sequential `t += <lit>` statements, no loop/call:
 *                  isolates raw expression dispatch (the VM's clearest win —
 *                  flat bytecode + pre-parsed constants).
 *   2. compute   — nested `for` loops calling a small helper (sum of squares):
 *                  loop + call heavy. FOR_ITER + bump-allocated frame locals
 *                  put the VM ahead here (it trailed before those; see
 *                  backlog §10 for the before/after).
 *   3. run rate  — a trivial `task bench_main(): return 1`, measured as whole
 *                  engine lives (the per-run floor every program pays once):
 *                  this row has no steady state.
 *   4. spawn/join— `with Domain()` spawning N children and joining: the
 *                  structured-concurrency / messaging path (cooperative,
 *                  single-core — the lang runtime is not parallel).
 *   5. ackermann — ack(3,n) (recursion + `if`): the "language is real" kernel.
 *                  Deep recursion (ack(3,5)=253; peak recursion depth tracks
 *                  the result, past the old 128 cap) on the VM's growable frame
 *                  stack.
 *   6-9.  classic kernels as velo programs, in lockstep with
 *         examples/<name>.velo: bubblesort (list index r/w), mandelbrot
 *         (float kernel), n-queens (backtracking + list mutation), binary
 *         trees (recursive struct alloc).
 *
 *   10-16. feature coverage, each mirroring its examples/<name>.velo, sized up:
 *         comprehensions (list/set/dict), list ops, dict ops, set ops (dict and
 *         set are hashed), pattern matching (sum dispatch + guards),
 *         channels (producer/consumer), strings (concat/convert/case).
 *
 *   17-23. gitea #189 prep — release-coverage benchmarks for the features
 *         this release is about, added to keep the suite in lockstep with
 *         what shipped: HTTP server throughput (`http.serve` + a real
 *         loopback client, mirroring examples/http_hello.velo), an HTTPS
 *         (TLS) round trip over the fixture certs (mirroring
 *         examples/tls_echo.velo), the text classifier's training loop and
 *         its per-message prediction rate (both over the vendored corpus in
 *         examples/data/, mirroring examples/classifier_train.velo +
 *         classifier_serve.velo's predict()), a fixed-size F32 matmul on
 *         the pure-C kernel and — guarded on VELO_LANG_HAVE_CBLAS — the
 *         BLAS-accelerated one (`.matmul()` vs `.matmul_accel()`), and a
 *         JSON parse of a fixed document. HTTP/TLS are POSIX-only (real
 *         loopback sockets); the rest build everywhere this file does.
 *
 * Each row's program is a file, bench/programs/<row>_<name>.velo, whose entry
 * task is `bench_main`. A size the harness varies (the scaling suite's n) or
 * a fixture path is a `@param`, which a row sets as `velo --param` would. The
 * files are ordinary velo, so velofmt and the compiler queries read them; they
 * have no `main`, so only the harness runs them.
 *
 * Every benchmark runs on the VM (plus the native-C column where the program
 * codegen's) and warns on a result mismatch.
 *
 * On glibc both columns keep the heap steady across runs (bench_steady_heap):
 * no trim of the heap top, no mmap of a large block. Compare rows only with
 * runs taken under the same heap policy.
 *
 * Usage: bench_lang_eval [--quick] [--only <title prefix>]
 *   --quick (or VELO_BENCH_QUICK=1) runs every program once per backend: the
 *   ladder's exit-status gate. Knobs: VELO_BENCH_MIN_MS, VELO_BENCH_WARM_MS,
 *   VELO_BENCH_BATCHES, VELO_BENCH_CC (docs/bench-method.md).
 */

/* pipe2, for the wakeup-pipe primitive spelled as io.c spells it. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <fcntl.h>    /* the wakeup-pipe primitive's flags */
#include <sys/mman.h> /* the heap first-touch primitive */
#include <unistd.h>   /* unlink, close, pipe */
#if defined(__APPLE__)
#include <pthread/qos.h> /* the timed threads ask the fast core tiers */
#endif
#else
#include <process.h> /* _getpid: the native column's temporary names */
#endif
#if defined(__GLIBC__)
#include <malloc.h> /* mallopt: bench_steady_heap */
#endif

#if defined(_WIN32)
#include "velo/config.h" /* VELO_CONFIG_SCHEDULER_STACK_BYTES (cl's /STACK) */
#endif
#include "velo/core/lang_cluster.h" /* the engine-phase boot and join */
#include "velo/core/thread.h"       /* the thread spawn+join primitive */
#include "velo/engine.h"
#include "velo/hashkey.h"      /* rows 39-41: the hash levels */
#include "velo/lang/ast.h"     /* velo_ast_node_t */
#include "velo/lang/codegen.h" /* velo_lang_codegen_c (native C backend) */
#include "velo/lang/loader.h"  /* velo_lang_load_source_diags */
#include "velo/lang/param.h"   /* the programs' sizes and paths */
#include "velo/lang/type.h"    /* velo_lang_type_kind_t (main's result kind) */
#include "velo/lang/typecheck.h" /* velo_lang_typecheck_types (typed compile) */
#include "velo/lang/value.h"     /* velo_lang_cell_t, velo_lang_cell_none */
#include "velo/lang/vm.h"
#include "velo/os_env.h"    /* velo_os_set_args: K as the one argument */
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */
#include "velo/task.h"
#include "velo/task_pipeline.h" /* velo_worker_attach */
#include "velo/timer.h" /* velo_clock_now_ns: a nanosecond clock on every platform */

#include "bench_batch.h"  /* the method's batches, statistics, start probe */
#include "bench_daemon.h" /* the daemon section */

/* The native-C column needs the compiler wired in by CMake (VELO_CC /
 * VELO_CG_INCLUDE / VELO_CG_LIBS): on POSIX, and on Windows under MSVC
 * (VELO_CG_MSVC), whose cl builds it. Absent those it degrades to the
 * two-evaluator comparison. */
#if defined(VELO_CC) && (!defined(_WIN32) || defined(VELO_CG_MSVC))
#define VELO_HAVE_C_BACKEND 1
#else
#define VELO_HAVE_C_BACKEND 0
#endif

/* gitea #189 prep: the fixed corpus / TLS-fixture paths the added feature
 * benchmarks below pass as their programs' `@param`s, baked in by CMake as
 * absolute paths (so the programs run correctly regardless of this binary's
 * CWD). The fallback here only fires when this file is compiled outside the
 * CMake build — VELO_BENCH_CORPUS is defined unconditionally by
 * bench/CMakeLists.txt (the classifier's file read works on every platform this
 * file builds on); VELO_TLS_CERT/VELO_TLS_KEY are POSIX-only, matching VELO_CC
 * above. */
#ifndef VELO_BENCH_CORPUS
#define VELO_BENCH_CORPUS "examples/data/sms_sample.tsv"
#endif
/* Where the rows' programs live: bench/programs, by CMake's absolute path. */
#ifndef VELO_BENCH_PROGRAMS
#define VELO_BENCH_PROGRAMS "bench/programs"
#endif
#if !defined(_WIN32)
#ifndef VELO_TLS_CERT
#define VELO_TLS_CERT "tests/fixtures/tls/localhost.cert.pem"
#endif
#ifndef VELO_TLS_KEY
#define VELO_TLS_KEY "tests/fixtures/tls/localhost.key.pem"
#endif
#endif

/* The runtime's monotonic clock: nanoseconds on every platform (macOS's
 * CLOCK_MONOTONIC ticks in whole microseconds, too coarse for an engine
 * phase). */
static uint64_t
now_ns(void)
{
    return velo_clock_now_ns();
}

/* The run's method knobs (docs/bench-method.md), set once in main: a batch of
 * 20 ms, 50 ms of warm-up, 10 measured batches, so >= 200 ms measured per row
 * and backend. */
static bench_cfg_t g_cfg = {20e6, 50e6, 10, 0};
/* Quick mode: every program once per backend, no warm-up, no probes. */
static bool g_quick = false;
/* Process-start probes per native row and for the harness. */
static int g_probes = 10;
/* --only <prefix>: run only the rows whose title starts with it. */
static const char *g_only = NULL;

static bool
row_selected(const char *title)
{
    return g_only == NULL || strncmp(title, g_only, strlen(g_only)) == 0;
}

/* THE STEADY-STATE WRAPPER (docs/bench-method.md, "Steady state"): every
 * program in bench/programs names its entry `bench_main`, and this `main`,
 * appended to the program's text, calls it K times inside ONE engine. K is the
 * program's ONE argument, in decimal (`sys.args()`, read once, set_reps), so
 * reading it costs the same at any K: an `args` parameter would hand every
 * task an arena, and a spawn per run would compile the program's tasks for a
 * spawned tree, so either would change the code being measured. Not a host
 * @extern of velo_os_argc: an MSVC image exports only the stdlib's host
 * @externs (cmake/VeloHostExports.cmake), so the VM cannot resolve any other
 * host symbol there; and not sys's `argc` row, which only a standard module
 * may bind. */
static const char *const BENCH_WRAPPER =
    "\n\nfrom sys import args as _bench_args\n"
    "\n"
    "task main() -> int:\n"
    "    \"\"\"Calls bench_main K times; K is the one argument.\"\"\"\n"
    "    mut reps: int = 0\n"
    "    match int(_bench_args()[0]):\n"
    "        case ValueError(text, code):\n"
    "            reps = 0\n"
    "        case n:\n"
    "            reps = n\n"
    "    mut r: int = 0\n"
    "    mut k: int = 0\n"
    "    while k < reps:\n"
    "        r = bench_main()\n"
    "        k += 1\n"
    "    return r\n";

/* One row's program: bench/programs/<name>.velo, as written (the front-end
 * figures) and with BENCH_WRAPPER appended (the runs). Both are loaded through
 * the module loader at the file's own path, so its imports resolve as `velo`
 * resolves them, and each `--param name=value` in @p params (NULL-terminated,
 * or NULL) is folded into both. */
typedef struct {
    velo_lang_loaded_t front;
    velo_lang_loaded_t wrapped;
} bench_prog_t;

/* A program file's bytes, NUL-terminated; exits on any failure. A row's
 * program is source, so anything past BENCH_PROGRAM_MAX is a wrong path. */
#define BENCH_PROGRAM_MAX (16L * 1024 * 1024)

static char *
read_program(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "bench: cannot open %s\n", path);
        exit(1);
    }
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        size = ftell(f);
    }
    if (size < 0 || size > BENCH_PROGRAM_MAX || fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "bench: cannot size %s\n", path);
        exit(1);
    }
    char *buf = calloc((size_t)size + 1, 1); /* zeroed: the NUL is there */
    if (buf == NULL || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        fprintf(stderr, "bench: cannot read %s\n", path);
        exit(1);
    }
    (void)fclose(f);
    *len = (size_t)size;
    return buf;
}

static void
load_one(const char *path, const char *text, size_t len,
         const char *const *params, velo_lang_loaded_t *out)
{
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_load_source_diags(path, text, len, out, NULL, &diag);
    velo_lang_params_t set;
    velo_lang_params_init(&set);
    for (size_t i = 0; rc == VELO_SUCCESS && params != NULL && params[i]; i++) {
        rc = velo_lang_params_add(&set, params[i], &diag);
    }
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_params_apply(out->merged, &set, &diag);
    }
    velo_lang_params_destroy(&set);
    if (rc != VELO_SUCCESS) {
        fprintf(stderr, "bench: %s:%u:%u: %s\n",
                diag.path != NULL ? diag.path : path, diag.line, diag.col,
                diag.msg);
        exit(1);
    }
}

/* @p front false skips the as-written load, for a row with no front-end
 * figures (the scaling suite); p->front is then left empty. */
static void
bench_prog_load(const char *name, const char *const *params, bool front,
                bench_prog_t *p)
{
    *p = (bench_prog_t){0};
    char path[512];
    int pn =
        snprintf(path, sizeof path, "%s/%s.velo", VELO_BENCH_PROGRAMS, name);
    if (pn < 0 || (size_t)pn >= sizeof path) {
        fprintf(stderr, "bench: program path too long: %s\n", name);
        exit(1);
    }
    size_t len = 0;
    char *text = read_program(path, &len);
    if (front) {
        load_one(path, text, len, params, &p->front);
    }
    size_t wlen = strlen(BENCH_WRAPPER);
    char *wrapped = malloc(len + wlen + 1);
    if (wrapped == NULL) {
        fprintf(stderr, "bench: out of memory loading %s\n", path);
        exit(1);
    }
    memcpy(wrapped, text, len);
    memcpy(wrapped + len, BENCH_WRAPPER, wlen + 1); /* with its NUL */
    load_one(path, wrapped, len + wlen, params, &p->wrapped);
    free(wrapped);
    free(text);
}

static void
bench_prog_free(bench_prog_t *p)
{
    velo_lang_loaded_free(&p->wrapped);
    velo_lang_loaded_free(&p->front);
}

/* K, as the one decimal argument both columns read (BENCH_WRAPPER).
 * velo_os_set_args borrows the vector, so it lives here. */
static char g_reps_text[24];
static char *g_reps_argv[1] = {g_reps_text};

static void
set_reps(long k)
{
    snprintf(g_reps_text, sizeof g_reps_text, "%ld", k);
    velo_os_set_args(1, g_reps_argv);
}

/* Samples behind each row's front-end figures. Only the first check sees a
 * fresh AST; the rest re-check it, and a cold sample reads whatever heap state
 * the row before it left. So a row reports the first check and the best of
 * each. */
#define FRONT_SAMPLES 7

typedef struct vm_front {
    double first_check_ns; /* the first velo_lang_typecheck_types */
    double check_ns;       /* the best of FRONT_SAMPLES checks */
    double compile_ns;     /* the best velo_lang_compile_program */
} vm_front_t;

/* Type-check and compile @p prog FRONT_SAMPLES times, each step timed alone,
 * keeping the last compile in @p program and its type arena in @p types
 * (free both after the runs: a chunk's print_types borrows the arena). */
static void
vm_compile(const velo_ast_node_t *prog, velo_lang_program_t *program,
           velo_lang_typeinfo_t **types, vm_front_t *front)
{
    /* The recorded static types (node->rtype) drive the VM's de-boxed
     * typed-opcode selection, so every compile follows a check. A sample
     * frees its predecessor only once its own stamps replaced those that
     * pointed into it. */
    *types = NULL;
    front->check_ns = 0.0;
    front->compile_ns = 0.0;
    for (int s = 0; s < FRONT_SAMPLES; s++) {
        velo_lang_typeinfo_t *fresh = NULL;
        uint64_t k0 = now_ns();
        if (velo_lang_typecheck_types(prog, NULL, &fresh) != VELO_SUCCESS) {
            fprintf(stderr, "bench: typecheck error\n");
            exit(1);
        }
        double check = (double)(now_ns() - k0);
        velo_lang_program_t next;
        uint64_t c0 = now_ns();
        if (velo_lang_compile_program(prog, &next, NULL) != VELO_SUCCESS) {
            fprintf(stderr, "bench: compile error\n");
            exit(1);
        }
        double compile = (double)(now_ns() - c0);
        if (s == 0) {
            front->first_check_ns = check;
        }
        if (s == 0 || check < front->check_ns) {
            front->check_ns = check;
        }
        if (s == 0 || compile < front->compile_ns) {
            front->compile_ns = compile;
        }
        if (s > 0) {
            velo_lang_program_free(program);
            velo_lang_typeinfo_free(*types);
        }
        *program = next;
        *types = fresh;
    }
}

/* One engine life of the wrapped program on the VM; exits on a VM error. */
static void
vm_run_once(const velo_lang_program_t *program, int64_t *out_i)
{
    velo_lang_cell_t out = velo_lang_cell_none();
    velo_lang_type_kind_t out_kind = VELO_LT_NONE;
    velo_scheduler_reset_ids();
    velo_error_code_t rc =
        velo_lang_vm_run(program, "main", &out, &out_kind, NULL);
    if (rc != VELO_SUCCESS) {
        fprintf(stderr, "bench: vm error %d\n", rc);
        exit(1);
    }
    if (out_i != NULL) {
        /* By main's STATIC return kind, never the value's tag (gitea #72
         * S3d): an int, enum or char result is .as.i. */
        *out_i = out_kind == VELO_LT_INT || out_kind == VELO_LT_ENUM ||
                         out_kind == VELO_LT_CHAR
                     ? out.as.i
                     : 0;
    }
}

typedef struct vm_batch_ctx {
    const velo_lang_program_t *program;
    bool floor;     /* K engine lives of zero runs, else one life of K runs */
    int64_t result; /* the last steady batch's result */
} vm_batch_ctx_t;

/* bench_batch_fn for the VM column. */
static double
vm_batch(void *vctx, long k)
{
    vm_batch_ctx_t *ctx = (vm_batch_ctx_t *)vctx;
    if (ctx->floor) {
        set_reps(0);
        uint64_t t0 = now_ns();
        for (long i = 0; i < k; i++) {
            vm_run_once(ctx->program, NULL);
        }
        return (double)(now_ns() - t0);
    }
    set_reps(k);
    uint64_t t0 = now_ns();
    vm_run_once(ctx->program, &ctx->result);
    return (double)(now_ns() - t0);
}

/* One backend's measured figures. */
typedef struct bench_series {
    bool ok;
    long k;
    int n;
    double samples[BENCH_MAX_BATCHES];
    int64_t result;
    int probes;
    double start_ns[BENCH_MAX_BATCHES];
    double exit_ns[BENCH_MAX_BATCHES];
} bench_series_t;

static void
vm_series(const velo_lang_program_t *program, const bench_cfg_t *cfg,
          bool floor, bench_series_t *out)
{
    vm_batch_ctx_t ctx = {program, floor, 0};
    memset(out, 0, sizeof *out);
    out->n = bench_measure(cfg, vm_batch, &ctx, &out->k, out->samples);
    out->ok = out->n > 0;
    out->result = ctx.result;
}

#if VELO_HAVE_C_BACKEND
/* Appended after the generated C: a self-timing driver that runs the wrapped
 * program on velo_cg_run_task (the SAME engine life as the VM's) under
 * bench_batch.h's calibration, the one the VM column uses.
 *
 *   ./prog S|F <fixed_k> <batch_ns> <warm_ns> <batches> <probes>
 *
 * S: a batch is one engine life running K iterations (K the one decimal
 * argument BENCH_WRAPPER reads); F: a batch is K engine lives running none (the
 * per-run floor). Prints
 * "k K", one "b ns_per_unit" per measured batch, "r result" (the last steady
 * run's, a numeric sanity value: a char main reads as its code point) and
 * one "p start_ns exit_ns" per process-start probe. Each engine life resets
 * the scheduler-id space (else it exhausts after ~MAX_SCHEDULERS runs) and
 * velo_task_destroy frees the calloc'd task (drops the last ref). */
static const char *const CBENCH_DRIVER =
    "\n#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include \"bench_batch.h\"\n"
    "#include \"velo/os_env.h\"\n"
    "#include \"velo/task.h\"\n"
    "#if defined(__GLIBC__)\n#include <malloc.h>\n#endif\n"
    "#if defined(__APPLE__)\n#include <pthread/qos.h>\n#endif\n"
    "#ifndef VELO_CG_MAIN_MESSAGING\n#define VELO_CG_MAIN_MESSAGING 0\n#endif\n"
    "velo_error_code_t velo_cg_run_task(velo_task_header_t *task);\n"
    "void velo_scheduler_reset_ids(void);\n"
    "static char cbench_k[24];\n"
    "static char *cbench_argv[1] = {cbench_k};\n"
    "static long long cbench_last;\n"
    "static int cbench_floor;\n"
    "static void cbench_run(void){\n"
    "    velo_scheduler_reset_ids();\n"
    "    velo_user_main___I___task_t *t = calloc(1, sizeof *t);\n"
    "    if (t == NULL) { fprintf(stderr, \"cbench: out of memory\\n\"); "
    "exit(1); }\n"
    "#if VELO_CG_MAIN_MESSAGING\n"
    "    velo_task_header_t *hdr = &t->velo__header.base;\n"
    "    velo_messaging_task_header_init(&t->velo__header, 'U', "
    "velo_user_main___I___run);\n"
    "#else\n"
    "    velo_task_header_t *hdr = &t->velo__header;\n"
    "    velo_task_header_init(&t->velo__header, 'U', "
    "velo_user_main___I___run);\n"
    "#endif\n"
    "    hdr->sched_state = VELO_TASK_STATUS_READY;\n"
    "    if (velo_cg_run_task(hdr) != VELO_SUCCESS) {\n"
    "        fprintf(stderr, \"cbench: the run failed\\n\"); exit(1); }\n"
    "#if VELO_CG_MAIN_KIND == 'N'\n"
    "    cbench_last = 0;\n"
    "#else\n"
    "    cbench_last = (long long)t->velo__result;\n"
    "#endif\n"
    "    velo_task_destroy(hdr);\n"
    "}\n"
    "static double cbench_batch(void *ctx, long k){\n"
    "    (void)ctx;\n"
    "    long reps = cbench_floor ? 0L : k;\n"
    "    snprintf(cbench_k, sizeof cbench_k, \"%ld\", reps);\n"
    "    velo_os_set_args(1, cbench_argv);\n"
    "    long long t0 = (long long)bench_clock_ns();\n"
    "    if (cbench_floor) { for (long i = 0; i < k; i++) cbench_run(); }\n"
    "    else { cbench_run(); }\n"
    "    return (double)((long long)bench_clock_ns() - t0);\n"
    "}\n"
    "int main(int argc, char **argv){\n"
    "    bench_start_probe_answer(argc, argv);\n"
    "#if defined(__APPLE__)\n"
    "    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);\n"
    "#endif\n"
    "#if defined(__GLIBC__)\n"
    "    (void)mallopt(M_TRIM_THRESHOLD, 512 * 1024 * 1024);\n"
    "    (void)mallopt(M_MMAP_THRESHOLD, 32 * 1024 * 1024);\n"
    "#endif\n"
    "    if (argc < 7) { fprintf(stderr, \"cbench: usage\\n\"); return 2; }\n"
    "    bench_cfg_t cfg;\n"
    "    cbench_floor = argv[1][0] == 'F';\n"
    "    cfg.fixed_k = atol(argv[2]);\n"
    "    cfg.batch_ns = atof(argv[3]);\n"
    "    cfg.warm_ns = atof(argv[4]);\n"
    "    cfg.batches = atoi(argv[5]);\n"
    "    int probes = atoi(argv[6]);\n"
    "    if (probes > BENCH_MAX_BATCHES) probes = BENCH_MAX_BATCHES;\n"
    "    double s[BENCH_MAX_BATCHES];\n"
    "    long k = 0;\n"
    "    int n = bench_measure(&cfg, cbench_batch, NULL, &k, s);\n"
    "    if (n < 0) return 1;\n"
    "    printf(\"k %ld\\n\", k);\n"
    "    for (int i = 0; i < n; i++) printf(\"b %.3f\\n\", s[i]);\n"
    "    printf(\"r %lld\\n\", cbench_last);\n"
    "    if (probes > 0) {\n"
    "        double st[BENCH_MAX_BATCHES], ex[BENCH_MAX_BATCHES];\n"
    "        int got = bench_start_probe(argv[0], probes, st, ex);\n"
    "        for (int i = 0; i < got; i++) printf(\"p %.0f %.0f\\n\", st[i], "
    "ex[i]);\n"
    "    }\n"
    "    return 0;\n"
    "}\n";

/* THE PER-CHILD MEMORY CAGE, the same one tests/unit/lang_codegen_harness.c and
 * tools/memcap.sh carry, for the same reason: every clock here bounds TIME,
 * and the failure that takes the box is an ALLOCATION runaway measured at
 * 3.1 GB in 2.2 SECONDS (2026-08-14) — a compiler over a pathological
 * generated TU, or a benchmark program a miscompile turned into an unbounded
 * loop. This harness is exactly where such a program is manufactured and run.
 *
 * 2 GiB per child: generous on purpose, so no legitimate program meets it.
 * TWO separate `ulimit` calls, never `ulimit -v X -c 0` — dash, which
 * system()/popen() hand this to, rejects the combined form and swallows the
 * complaint under a redirect.
 *
 * It adds an `sh -c` to the TIMED compile (~1 ms). That is immaterial here
 * and would be even if it were not: this bench's numbers are already
 * documented as untrustworthy inside a parallel ctest, and its ladder gate
 * (`bench_lang_eval_runs`) checks the EXIT STATUS, never a timing.
 *
 * Returns @p out, or the original on truncation — which cannot happen for
 * the two call sites (4096+40 < 4200, 768+40 < 1024) and is handled rather
 * than asserted, because this TU does not link Unity. It still SAYS SO on
 * stderr: falling back to the uncaged command is the exact "silently
 * uncapped" shape the rest of this work removes, so it must never be
 * quiet.
 *
 * UNDER -DVELO_TENSOR_ACCEL=ON IT IS THE CGROUP'S RSS CAP INSTEAD, decided at
 * COMPILE time by VELO_LANG_HAVE_CBLAS. Every program this harness builds links
 * velo_lang, and under that option velo_lang links a threaded OpenBLAS that
 * reserves its buffer pool in an ELF CONSTRUCTOR: MEASURED 2026-09-03, such a
 * binary needs more than 4 GiB of ADDRESS SPACE to reach `main` (ok at
 * 6144 MB, fails at 4096) with peak RSS unchanged at ~85 MB. `ulimit -v` — and
 * `ulimit -d`, measured out for the same reason — therefore kills it before
 * it can be benchmarked at all, which would show up here as the C column
 * quietly reading "n/a". Same 2 GiB, on the resource a runaway actually
 * consumes. The reasoning in full is in tests/unit/lang_codegen_harness.c's
 * cg_cage and tools/memcap.sh; this is the same decision, not a second one. */
#if !defined(VELO_LANG_HAVE_CBLAS)
#define VELO_LANG_HAVE_CBLAS 0
#endif

#if VELO_LANG_HAVE_CBLAS && !defined(_WIN32)
/* The command travels in the environment, so the string handed to system() is
 * a compile-time literal and no quoting can go wrong inside the nested
 * `sh -c`. MemorySwapMax=0 and OOMPolicy=continue are the two properties
 * tools/memcap.sh measured to be load-bearing. */
#define BENCH_SCOPE_CAGE(policy)                                               \
    "ulimit -c 0; exec systemd-run --user --scope --quiet "                    \
    "-p MemoryMax=2097152K -p MemorySwapMax=0 " policy                         \
    " -- /bin/sh -c 'eval \"$VELO_BENCH_INNER\"'"

static const char *
bench_scope_cage(void)
{
    /* -1 unprobed, 0 unavailable, 1 with the policy, 2 without. Probed by
     * RUNNING one: `--user` needs a session bus, whose absence no `command -v`
     * would see, and an old systemd rejects OOMPolicy on a scope outright. */
    static int probe = -1;
    if (probe < 0) {
        probe = 0;
        /* NOLINTNEXTLINE(cert-env33-c): a fixed probe command */
        if (system("systemd-run --user --scope --quiet -p MemoryMax=64M"
                   " -p OOMPolicy=continue -- true >/dev/null 2>&1") == 0) {
            probe = 1;
        } else if (/* NOLINTNEXTLINE(cert-env33-c): fixed probe */
                   system("systemd-run --user --scope --quiet"
                          " -p MemoryMax=64M -- true >/dev/null 2>&1") == 0) {
            probe = 2;
        } else {
            fprintf(stderr,
                    "bench: WARNING no cgroup cage here (no systemd user "
                    "session), and this build's CBLAS cannot live under "
                    "'ulimit -v' — the children below run UNCAPPED\n");
        }
    }
    if (probe == 1) {
        return BENCH_SCOPE_CAGE("-p OOMPolicy=continue");
    }
    if (probe == 2) {
        return BENCH_SCOPE_CAGE("");
    }
    return NULL;
}
#endif

static const char *
bench_cage(const char *cmd,
           char *out, /* NOLINT(readability-non-const-parameter):
                         written on the ulimit path */
           size_t cap)
{
#if defined(_WIN32)
    /* system() and _popen() run `cmd /c <string>`, which strips the first and
     * last quote of a string starting with one: an extra pair keeps the quoted
     * names whole. The memory cage is the Job object the harness runs in
     * (ctest's launcher, tools/bench_report.py). */
    int n = snprintf(out, cap, "\"%s\"", cmd);
    if (n <= 0 || (size_t)n >= cap) {
        fprintf(stderr, "bench: the command does not fit\n");
        return cmd;
    }
    return out;
#elif VELO_LANG_HAVE_CBLAS
    const char *cage = bench_scope_cage();
    (void)out;
    (void)cap;
    if (cage == NULL || setenv("VELO_BENCH_INNER", cmd, 1) != 0) {
        fprintf(stderr, "bench: WARNING the memory cage could not be armed; "
                        "running the child UNCAPPED\n");
        return cmd;
    }
    return cage;
#else
    int n = snprintf(out, cap, "ulimit -v 2097152; ulimit -c 0; exec %s", cmd);
    if (n <= 0 || (size_t)n >= cap) {
        fprintf(stderr,
                "bench: WARNING the memory cage did not fit the command; "
                "running it UNCAPPED\n");
        return cmd;
    }
    return out;
#endif
}

/* The compiler of the native column: VELO_BENCH_CC when set (the clang
 * comparison in docs/bench-method.md), else the one CMake built with. One
 * path or name, quoted as one word on the compile line: it carries no flags. */
static const char *
bench_cc(void)
{
    const char *cc = getenv("VELO_BENCH_CC");
    return cc != NULL && cc[0] != '\0' ? cc : VELO_CC;
}

/* A built native program: its C file and executable, both unlinked by
 * c_build_free. */
typedef struct c_build {
    char cpath[512];
    char exe[520];
    double compile_ns;
} c_build_t;

static void
c_build_free(c_build_t *b)
{
    (void)remove(b->cpath);
    (void)remove(b->exe);
#if defined(_WIN32)
    char obj[sizeof b->cpath + 8];
    int n = snprintf(obj, sizeof obj, "%s.obj", b->cpath);
    if (n > 0 && (size_t)n < sizeof obj) {
        (void)remove(obj);
    }
#endif
}

/* A new temporary C file for c_build, opened for writing, its name in
 * @p b->cpath; NULL when none can be made. */
static FILE *
c_build_open(c_build_t *b)
{
#if defined(_WIN32)
    /* This process's id and a counter that advances on every attempt; "x"
     * opens only a file that does not exist yet. */
    static unsigned seq = 0;
    const char *dir = getenv("TEMP");
    if (dir == NULL || dir[0] == '\0') {
        dir = ".";
    }
    for (int attempt = 0; attempt < 64; attempt++) {
        int n = snprintf(b->cpath, sizeof b->cpath, "%s\\velo_cgbench_%d_%u.c",
                         dir, _getpid(), seq++);
        if (n <= 0 || (size_t)n >= sizeof b->cpath) {
            return NULL;
        }
        FILE *f = fopen(b->cpath, "wx");
        if (f != NULL) {
            return f;
        }
    }
    return NULL;
#else
    snprintf(b->cpath, sizeof b->cpath, "/tmp/velo_cgbench_XXXXXX.c");
    int fd = mkstemps(b->cpath, 2);
    if (fd < 0) {
        return NULL;
    }
    FILE *cf = fdopen(fd, "w");
    if (cf == NULL) {
        close(fd);
        unlink(b->cpath);
    }
    return cf;
#endif
}

/* THE OPAQUE CALL. Inside BENCH_WRAPPER's loop `bench_main()` takes no
 * argument, so when its lowering is a plain C function the compiler may prove
 * it const and hoist it out of the K loop: one run then serves K (measured:
 * the mandelbrot row read 0.00 us). Every direct call of it in the generated
 * C is routed through a volatile function pointer, which no compiler can see
 * through, so each iteration runs the body. A body lowered as a coroutine
 * (a parking one) is reached through the scheduler and needs nothing.
 * Rewrites @p path in place; false on an I/O failure. */
static bool
c_make_call_opaque(const char *path)
{
    static const char name[] = "velo_user_bench_main(";
    static const char ptr[] = "(*velo_bench_main_p)(";
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    char *src = NULL;
    size_t len = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long end = ftell(f);
        if (end > 0 && fseek(f, 0, SEEK_SET) == 0) {
            src = malloc((size_t)end + 1);
            len = src != NULL ? fread(src, 1, (size_t)end, f) : 0;
        }
    }
    fclose(f);
    if (src == NULL || len == 0) {
        free(src);
        return false;
    }
    /* len <= end, and the buffer holds end + 1 bytes. */
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
    src[len] = '\0';
    /* The prototype: `RET velo_user_bench_main(PARAMS);` on one line. */
    char *proto = strstr(src, name);
    char *proto_line = proto;
    while (proto_line != NULL && proto_line > src && proto_line[-1] != '\n') {
        proto_line--;
    }
    char *proto_end = proto != NULL ? strchr(proto, '\n') : NULL;
    if (proto == NULL || proto == proto_line || proto_end == NULL ||
        proto_end[-1] != ';') {
        free(src); /* no plain-function lowering: nothing to hide */
        return true;
    }
    size_t ret_len = (size_t)(proto - proto_line);
    const char *params = proto + strlen(name);
    size_t params_len = (size_t)(proto_end - 1 - params); /* "...)" */
    size_t cap = len + 2 * (ret_len + params_len) + 4096;
    char *out = malloc(cap);
    if (out == NULL) {
        free(src);
        return false;
    }
    size_t o = 0;
    size_t head = (size_t)(proto_end + 1 - src);
    memcpy(out, src, head);
    o = head;
    o += (size_t)snprintf(out + o, cap - o,
                          "static %.*s(*volatile velo_bench_main_p)(%.*s = "
                          "velo_user_bench_main;\n",
                          (int)ret_len, proto_line, (int)params_len, params);
    /* Every later occurrence that is not a definition (one starting its
     * line) is a call. */
    const char *r = proto_end + 1;
    int calls = 0;
    for (const char *hit; (hit = strstr(r, name)) != NULL;
         r = hit + strlen(name)) {
        size_t chunk = (size_t)(hit - r);
        bool definition = hit == src || hit[-1] == '\n';
        if (o + chunk + sizeof ptr + 1 > cap) {
            free(src);
            free(out);
            return false;
        }
        memcpy(out + o, r, chunk);
        o += chunk;
        calls += definition ? 0 : 1;
        size_t repl_len = definition ? sizeof name - 1 : sizeof ptr - 1;
        memcpy(out + o, definition ? name : ptr, repl_len);
        o += repl_len;
    }
    size_t tail = strlen(r);
    if (o + tail + 1 > cap) {
        free(src);
        free(out);
        return false;
    }
    memcpy(out + o, r, tail + 1);
    o += tail;
    free(src);
    if (calls == 0) {
        /* A prototype with no call left: the emitter's shape moved under
         * this rewrite, and the loop would run unhidden. */
        fprintf(stderr, "bench: no call of velo_user_bench_main to hide in "
                        "the generated C\n");
        free(out);
        return false;
    }
    f = fopen(path, "wb");
    bool ok = f != NULL && fwrite(out, 1, o, f) == o;
    if (f != NULL && fclose(f) != 0) {
        ok = false;
    }
    free(out);
    return ok;
}

/* What c_build made of a program. A DECLINE is the C backend's verdict; a
 * FAILURE is this harness's own (I/O, the opaque-call rewrite, the compile),
 * which must never read as a decline. */
typedef enum c_build_rc {
    C_BUILD_OK,
    C_BUILD_DECLINED,
    C_BUILD_FAILED
} c_build_rc_t;

/* Codegen @p prog (already wrapped) to native C plus CBENCH_DRIVER and
 * compile it (-O2). */
static c_build_rc_t
c_build(const velo_ast_node_t *prog, c_build_t *b)
{
    b->exe[0] = '\0';
    FILE *cf = c_build_open(b);
    if (cf == NULL) {
        return C_BUILD_FAILED;
    }
    velo_lang_eval_diag_t diag = {0};
    if (velo_lang_codegen_c(prog, cf, &diag) != VELO_SUCCESS) {
        fclose(cf);
        (void)remove(b->cpath);
        return C_BUILD_DECLINED;
    }
    fputs(CBENCH_DRIVER, cf);
    fclose(cf);
    if (!c_make_call_opaque(b->cpath)) {
        (void)remove(b->cpath);
        return C_BUILD_FAILED;
    }

#if defined(_WIN32)
    snprintf(b->exe, sizeof b->exe, "%s.exe", b->cpath);
#else
    snprintf(b->exe, sizeof b->exe, "%s.x", b->cpath);
#endif
    char cmd[4096];
    /* -std=gnu11: match how velo itself is built (CMAKE_C_STANDARD 11 + the
     * default GNU extensions), which is what exposes clock_gettime and
     * posix_spawn for the self-timing driver. -O2 so the native column
     * reflects a real build. -pedantic-errors: THE ONE SITE THAT COMPILES
     * EMITTED C WITHOUT READING tools/codegen_parity.cflags (the other six —
     * both parity scripts, perf_smoke_run, run_tests.py, `velo --emit-c
     * --check` and the unit harness — all do), deliberately: this bench needs
     * -std=gnu11 for the POSIX calls its driver makes, which the shared file
     * cannot carry, and its ctest gate checks the harness's EXIT STATUS, not
     * warning classes. It is therefore also the one that silently rots, so it
     * holds the same line by hand: the generated C must be ISO C11. gcc
     * diagnoses against the BASE standard of a gnu* dialect, so this still
     * rejects a GNU extension in the emitted C while keeping the POSIX calls
     * the driver needs (plain -std=c11 would hide them). */
#if defined(_WIN32)
    /* cl: the dialect and /O2 by hand, as above (the driver's Windows calls
     * need nothing past C11); the CRT the runtime libraries were built with;
     * core 0's stack as `velo --link-libs` gives it. cl reports on stdout. */
    int n = snprintf(
        cmd, sizeof cmd,
        "\"%s\" /nologo /std:c11 /experimental:c11atomics /O2 "
        "/D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE " VELO_CG_CRT
        " /I \"%s\" /I \"%s\" \"%s\" /Fe:\"%s\" "
        "/Fo:\"%s.obj\" /link /WX /STACK:%u %s >nul 2>&1",
        bench_cc(), VELO_CG_INCLUDE, VELO_BENCH_DIR, b->cpath, b->exe, b->cpath,
        (unsigned)VELO_CONFIG_SCHEDULER_STACK_BYTES, VELO_CG_LIBS);
#else
    int n =
        snprintf(cmd, sizeof cmd,
                 "\"%s\" -std=gnu11 -pedantic-errors -O2 -I \"%s\" -I \"%s\" "
                 "\"%s\" %s -lm -lpthread -o \"%s\" 2>/dev/null",
                 bench_cc(), VELO_CG_INCLUDE, VELO_BENCH_DIR, b->cpath,
                 VELO_CG_LIBS, b->exe);
#endif
    if (n <= 0 || (size_t)n >= sizeof cmd) {
        fprintf(stderr, "bench: the compile line does not fit\n");
        (void)remove(b->cpath);
        return C_BUILD_FAILED;
    }
    char caged[4200];
    uint64_t c0 = now_ns();
    /* The harness runs its own compile line; VELO_BENCH_CC is the caller's
     * own choice of compiler. */
    // NOLINTNEXTLINE(cert-env33-c,clang-analyzer-optin.taint.GenericTaint)
    int crc = system(bench_cage(cmd, caged, sizeof caged));
    b->compile_ns = (double)(now_ns() - c0);
    if (crc != 0) {
        c_build_free(b);
        return C_BUILD_FAILED;
    }
    return C_BUILD_OK;
}

/* Run @p b's driver once (`S`teady or `F`loor, @p cfg's knobs, @p probes
 * process-start probes) and read its report into @p out. */
static void
c_series(const c_build_t *b, const bench_cfg_t *cfg, bool floor, int probes,
         bench_series_t *out)
{
    memset(out, 0, sizeof *out);
    char runcmd[768];
    snprintf(runcmd, sizeof runcmd, "\"%s\" %c %ld %.0f %.0f %d %d", b->exe,
             floor ? 'F' : 'S', cfg->fixed_k, cfg->batch_ns, cfg->warm_ns,
             cfg->batches, probes);
    char cagedrun[1024];
#if defined(_WIN32)
    FILE *p = _popen(bench_cage(runcmd, cagedrun, sizeof cagedrun), "r");
#else
    /* NOLINTNEXTLINE(cert-env33-c): the harness runs its own binary */
    FILE *p = popen(bench_cage(runcmd, cagedrun, sizeof cagedrun), "r");
#endif
    if (p == NULL) {
        return;
    }
    bool got_k = false;
    bool got_r = false;
    char line[128];
    while (fgets(line, sizeof line, p) != NULL) {
        char *end = NULL;
        if (line[0] == 'k' && line[1] == ' ') {
            out->k = strtol(line + 2, &end, 10);
            got_k = end != line + 2;
        } else if (line[0] == 'b' && line[1] == ' ' &&
                   out->n < BENCH_MAX_BATCHES) {
            out->samples[out->n++] = strtod(line + 2, NULL);
        } else if (line[0] == 'r' && line[1] == ' ') {
            out->result = (int64_t)strtoll(line + 2, &end, 10);
            got_r = end != line + 2;
        } else if (line[0] == 'p' && line[1] == ' ' &&
                   out->probes < BENCH_MAX_BATCHES) {
            out->start_ns[out->probes] = strtod(line + 2, &end);
            out->exit_ns[out->probes] = strtod(end, NULL);
            out->probes++;
        }
    }
#if defined(_WIN32)
    int rc = _pclose(p);
#else
    int rc = pclose(p);
#endif
    out->ok = rc == 0 && got_k && got_r && out->n > 0;
}
#endif /* VELO_HAVE_C_BACKEND */

/* Per-unit statistics of @p s, each sample divided by @p divisor. */
static bench_stats_t
series_stats(const bench_series_t *s, double divisor)
{
    double scaled[BENCH_MAX_BATCHES];
    for (int i = 0; i < s->n; i++) {
        scaled[i] = s->samples[i] / divisor;
    }
    return bench_summarise(scaled, s->n);
}

/* One steady (or floor) line: median, min, CV, K and the batch count; the
 * throughput of @p work_per_run per second (by the median) when > 0. */
static void
print_series(const char *label, const bench_series_t *s, double divisor,
             const char *per, const char *unit, long work_per_run)
{
    bench_stats_t st = series_stats(s, divisor);
    bool fine = divisor > 1.0;
    printf("  %s: median %10.*f us/%s  min %10.*f us/%s  cv %5.1f%%  "
           "(K=%ld x %d)",
           label, fine ? 3 : 2, st.median / 1000.0, per, fine ? 3 : 2,
           st.min / 1000.0, per, st.cv_pct, s->k, s->n);
    if (work_per_run > 0 && st.median > 0.0 && s->k < BENCH_MAX_K) {
        printf("  %.0f %s/s", (double)work_per_run * 1e9 / st.median, unit);
    }
    if (s->k >= BENCH_MAX_K) {
        printf("  [K at its cap: the C compiler folded the work away]");
    }
    printf("\n");
}

/* A cfg for one row: the run's knobs, or K = 1 and one batch in quick
 * mode. */
static bench_cfg_t
row_cfg(void)
{
    bench_cfg_t cfg = g_cfg;
    if (g_quick) {
        cfg.fixed_k = 1;
        cfg.batches = 1;
    }
    return cfg;
}

/* Measure one wrapped program @p prog on both backends and print the row
 * (docs/bench-method.md). The front-end figures are @p front_prog's, the
 * program as written (the wrapper is the harness's, not the row's).
 * @p divisor > 1 reports per kernel of a main that repeats one. @p floor
 * measures whole engine lives instead of the steady state (row 3: a batch is
 * K engine lives running zero iterations). @p work_per_run > 0 adds a
 * throughput figure. */
static void
bench_row(const char *title, const velo_ast_node_t *front_prog,
          const velo_ast_node_t *prog, const char *unit, long work_per_run,
          long divisor, bool floor)
{
    bench_cfg_t cfg = row_cfg();
    const char *per = divisor > 1 ? "kernel" : "run";
    double div = (double)divisor;
    velo_lang_program_t program;
    velo_lang_typeinfo_t *types = NULL;
    vm_front_t front;
    vm_compile(front_prog, &program, &types, &front);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    vm_front_t unused;
    vm_compile(prog, &program, &types, &unused);

    printf("%s\n", title);
    bench_series_t vm;
    vm_series(&program, &cfg, floor, &vm);
    print_series(floor ? "VM floor    " : "bytecode VM ", &vm, div, per, unit,
                 work_per_run);
    printf("                (first check %.1f us; best of %d: check %.1f us, "
           "bytecode compile %.1f us)\n",
           front.first_check_ns / 1000.0, FRONT_SAMPLES,
           front.check_ns / 1000.0, front.compile_ns / 1000.0);
#if VELO_HAVE_C_BACKEND
    {
        c_build_t b;
        bench_series_t c;
        c_build_rc_t built = c_build(prog, &b);
        if (built == C_BUILD_DECLINED) {
            printf("  native C    :   n/a (not natively compilable)\n");
        } else if (built == C_BUILD_FAILED) {
            printf("  native C    :   n/a (the native build failed)\n");
            if (g_quick) {
                fprintf(stderr,
                        "bench_lang_eval: '%s': the native build failed\n",
                        title);
                exit(1);
            }
        } else {
            c_series(&b, &cfg, floor, g_quick ? 0 : g_probes, &c);
            if (!c.ok) {
                printf("  native C    :   n/a (the native run failed)\n");
            } else {
                if (!floor && c.result != vm.result) {
                    printf("  !! result mismatch: native-C=%lld vm=%lld\n",
                           (long long)c.result, (long long)vm.result);
                }
                print_series(floor ? "native floor" : "native C    ", &c, div,
                             per, unit, work_per_run);
                printf("                (");
                if (c.probes > 0) {
                    bench_stats_t ps = bench_summarise(c.start_ns, c.probes);
                    bench_stats_t pe = bench_summarise(c.exit_ns, c.probes);
                    printf("process: start %.1f us, exit %.1f us; ",
                           ps.median / 1000.0, pe.median / 1000.0);
                }
#if defined(_WIN32)
                const char *opt = "/O2";
#else
                const char *opt = "-O2";
#endif
                printf("compile+link %.0f ms, %s, %s)\n", b.compile_ns / 1e6,
                       opt, bench_cc());
                bench_stats_t vs = series_stats(&vm, div);
                bench_stats_t cs = series_stats(&c, div);
                if (c.k >= BENCH_MAX_K || vm.k >= BENCH_MAX_K) {
                    printf("  C speedup   :   n/a (work folded away)\n");
                } else {
                    printf("  C speedup   : %6.2fx vs VM (medians)\n",
                           cs.median > 0.0 ? vs.median / cs.median : 0.0);
                }
            }
            c_build_free(&b);
        }
    }
#endif
    printf("\n");
    fflush(stdout);
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(
        types); /* after the runs: print_types borrowed it */
}

/* Run one benchmark end-to-end and print the comparison. @p work_per_run, if
 * > 0, is reported as a per-logical-op figure (e.g. loop iterations or child
 * completions per run). @p params are its `--param` values (NULL: none). */
static void
run_bench_floor(const char *title, const char *name, const char *unit,
                long work_per_run, bool floor, const char *const *params)
{
    if (!row_selected(title)) {
        return;
    }
    bench_prog_t p;
    bench_prog_load(name, params, true, &p);
    bench_row(title, p.front.merged, p.wrapped.merged, unit, work_per_run, 1,
              floor);
    bench_prog_free(&p);
}

static void
run_bench(const char *title, const char *name, const char *unit,
          long work_per_run)
{
    run_bench_floor(title, name, unit, work_per_run, false, NULL);
}

/* Set VELO_HASH for the native column's child (its own process reads it at
 * load); NULL unsets it. */
static void
bench_set_hash_env(const char *word)
{
#if defined(_WIN32)
    (void)_putenv_s("VELO_HASH", word != NULL ? word : "");
#else
    if (word != NULL) {
        (void)setenv("VELO_HASH", word, 1);
    } else {
        (void)unsetenv("VELO_HASH");
    }
#endif
}

/* Rows 39-41: three keyed programs at each hash level, the VM column through
 * velo_hash_set_level (this process; nothing it hashed survives a row) and
 * the native column through VELO_HASH. The process's state and VELO_HASH are
 * put back after. */
static void
run_bench_hash_levels(void)
{
    static const struct {
        velo_hash_level_t level;
        const char *word;
    } levels[] = {{VELO_HASH_FAST, "fast"},
                  {VELO_HASH_PROCESS, "process"},
                  {VELO_HASH_CONTAINER, "container"}};
    static const char *const n10k[] = {"n=10000", NULL};
    const velo_hash_state_t saved = velo_hash_state;
    const char *env = getenv("VELO_HASH");
    char *prev = env != NULL ? strdup(env) : NULL;
    for (size_t i = 0; i < sizeof levels / sizeof levels[0]; i++) {
        char title[3][128];
        (void)snprintf(title[0], sizeof title[0],
                       "%zu. hash %s: Dict[int, int] (row 31, n=10k)", 39 + i,
                       levels[i].word);
        (void)snprintf(title[1], sizeof title[1],
                       "%zu. hash %s: Dict[K, int] hand __hash__ (row 27, "
                       "n=10k)",
                       39 + i, levels[i].word);
        (void)snprintf(title[2], sizeof title[2],
                       "%zu. hash %s: Dict[str, int] (row S4, n=10k)", 39 + i,
                       levels[i].word);
        velo_hash_set_level(levels[i].level);
        bench_set_hash_env(levels[i].word);
        run_bench(title[0], "31_keyed_dict_int", NULL, 0);
        run_bench(title[1], "27_keyed_dict_hand", NULL, 0);
        run_bench_floor(title[2], "s4_dict_str", NULL, 0, false, n10k);
    }
    velo_hash_state = saved;
    bench_set_hash_env(prev);
    free(prev);
}

/* Floor-amortized variant. The program @p name's `bench_main` repeats a kernel
 * @p repeat times (threading an accumulator so the compute genuinely re-runs
 * each iteration — a data dependency -O2 cannot hoist/CSE, which would
 * otherwise let the native column skip the work). It runs through the same
 * batches as every row; the per-run time is divided by @p repeat, so the figure
 * is per KERNEL. */
static void
run_bench_amortized(const char *title, const char *name, long repeat)
{
    if (!row_selected(title)) {
        return;
    }
    bench_prog_t p;
    bench_prog_load(name, NULL, true, &p);
    char full[160];
    snprintf(full, sizeof full, "%s  (%ld kernels per run)", title, repeat);
    bench_row(full, p.front.merged, p.wrapped.merged, NULL, 0, repeat, false);
    bench_prog_free(&p);
}

/* ---- SIZE-SCALING collections suite (gitea #415) -------------------------
 * One program per collection shape, its element count the `@param("n")` the
 * harness sets per size, run at 10^3, 10^4, 10^5 (and 10^6 where the cost is
 * flat enough to fit). Reported as ns per logical op so the GROWTH is the thing
 * you read: a flat column is O(1) per op, a column that grows ~10x per decade
 * is a linear scan. Each program FAULTS (1 // 0) on a wrong count, and this
 * harness additionally exits 1 if either backend declines it or answers
 * non-zero, so the bench_lang_eval_runs gate (EXIT STATUS only, never these
 * numbers) sees a broken collection, a stale template or a native decline -- a
 * declined native column here would otherwise read as a benign "n/a". The runs
 * of one size share one engine life (the steady-state wrapper), so the figure
 * carries one boot and shutdown per size. */

static void
scaling_fail(const char *title, long n, const char *why)
{
    fprintf(stderr, "bench_lang_eval: scaling row '%s' n=%ld: %s\n", title, n,
            why);
    exit(1);
}

/* One size of one shape: one engine life running the program @p iters times
 * (no calibration: the sizes, not a steady time, are the point). @p ops_x2 is
 * the logical op count per run, doubled (so a half-count slice can be
 * expressed in integers). */
static void
run_scaling_one(const char *title, const char *name, long n, long ops_x2,
                long iters)
{
    char nparam[48];
    snprintf(nparam, sizeof nparam, "n=%ld", n);
    const char *const params[] = {nparam, NULL};
    bench_prog_t p;
    bench_prog_load(name, params, false, &p);
    const velo_ast_node_t *prog = p.wrapped.merged;
    double ops = (double)ops_x2 / 2.0;
    bench_cfg_t cfg = g_cfg;
    cfg.fixed_k = iters;
    cfg.batches = 1;

    velo_lang_program_t program;
    velo_lang_typeinfo_t *types = NULL;
    vm_front_t front;
    vm_compile(prog, &program, &types, &front);
    bench_series_t vm;
    vm.result = -1;
    vm_series(&program, &cfg, false, &vm);
    if (!vm.ok || vm.result != 0) {
        scaling_fail(title, n, "VM answered non-zero");
    }
    double vm_ns = vm.samples[0];
    printf("  n=%-8ld VM %10.1f ns/op", n, vm_ns / ops);
#if VELO_HAVE_C_BACKEND
    {
        c_build_t b;
        if (c_build(prog, &b) != C_BUILD_OK) {
            scaling_fail(title, n,
                         "native backend declined or failed to "
                         "compile");
        }
        bench_series_t c;
        c_series(&b, &cfg, false, 0, &c);
        c_build_free(&b);
        if (!c.ok) {
            scaling_fail(title, n, "native run faulted");
        }
        if (c.result != 0) {
            scaling_fail(title, n, "native answered non-zero");
        }
        double c_ns = c.samples[0];
        printf("   native %10.1f ns/op   (%.2fx)", c_ns / ops, vm_ns / c_ns);
    }
#endif
    printf("\n");
    fflush(stdout);

    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    bench_prog_free(&p);
}

static void
run_scaling(const char *title, const char *name, long ops_x2_per_n, long max_n)
{
    if (!row_selected(title)) {
        return;
    }
    if (max_n < 1000) {
        scaling_fail(title, max_n, "max n below 1000 runs no rows");
    }
    printf("%s\n", title);
    for (long n = 1000; n <= max_n; n *= 10) {
        long iters = g_quick ? 1 : (n <= 1000 ? 20 : (n <= 10000 ? 5 : 1));
        run_scaling_one(title, name, n, ops_x2_per_n * n, iters);
    }
    printf("\n");
}

static void
run_scaling_suite(long max_flat_n, long max_n)
{
    printf("---- size scaling: collections, ns per op (flat = O(1), "
           "~10x per decade = linear) ----\n\n");

    /* append N, index-read N, index-write N, iterate N, slice N/2 elements. */
    run_scaling(
        "S1. List[int]: append, index read, index write, iterate, slice",
        "s1_list", 9, max_n);
    /* add N distinct, look each up. */
    run_scaling("S2. Set[int]: add, lookup (`in`)", "s2_set", 4, max_flat_n);
    run_scaling("S3. Dict[int, int]: set, get, `in`", "s3_dict_int", 6,
                max_flat_n);
    /* The key is built with str(i) each time: that conversion is part of
     * the op, identically on both backends and at every size. */
    run_scaling("S4. Dict[str, int]: set, get, `in` (key built by str(i))",
                "s4_dict_str", 6, max_flat_n);
    /* N appends, then split into N+1 parts, then join them back. The appends
     * share a buffer (velo_cgstr_append), so this runs at the full flat size.
     */
    run_scaling("S5. str: concat in a loop, split, join", "s5_str", 6,
                max_flat_n);
}

/* ---- engine phases and process start (docs/bench-method.md, "Phases") ---
 * Timed once per phase, never inside a steady batch. Nothing in the runtime
 * is instrumented: a phase is the runtime's own boot call, a sub-step the
 * same primitive called on its own. */

static velo_task_status_t
phase_task_run(velo_task_header_t *self)
{
    (void)self;
    return VELO_TASK_STATUS_SUCCESS;
}

enum {
    PH_SCHED_CREATE,
    PH_CLUSTER_BOOT,
    PH_RUN,
    PH_CLUSTER_JOIN,
    PH_SCHED_DESTROY,
    PH_BOOT_SHUTDOWN,
    PH_COUNT
};

static void
print_phase(const char *label, const double *samples, int n)
{
    bench_stats_t st = bench_summarise(samples, n);
    printf("  %-38s median %8.2f us  min %8.2f us\n", label, st.median / 1000.0,
           st.min / 1000.0);
}

/* Discarded lives (or primitive calls) before the samples: at least this
 * many, and for at least the run's warm-up time, so the first sample does not
 * meet a cold core (on the M6 mini the first ones ran on an efficiency core
 * at about twice the time). */
#define PHASE_WARMUP 16

/* Whether warm-up call @p done (counting from 1), begun at @p start, ends
 * the warm-up. */
static bool
phase_warm(int done, uint64_t start)
{
    double warm_ns = g_quick ? 0.0 : g_cfg.warm_ns;
    return done >= PHASE_WARMUP && (double)(now_ns() - start) >= warm_ns;
}

/* @p samples engine lives of the single-core boot both backends run (vm.c's
 * and cg_engine.c's "THE BOOT"), after the warm-up phase_warm ends, each
 * phase timed on its own. */
static void
report_engine_phases(int samples)
{
    double t[PH_COUNT][BENCH_MAX_BATCHES];
    int n = samples < BENCH_MAX_BATCHES ? samples : BENCH_MAX_BATCHES;
    uint64_t warm_start = now_ns();
    int warmed = 0;
    for (int c = -1; c < n;) {
        velo_scheduler_reset_ids();
        velo_task_header_t *task = calloc(1, sizeof *task);
        if (task == NULL) {
            exit(1);
        }
        velo_task_header_init(task, 'B', phase_task_run);
        task->sched_state = VELO_TASK_STATUS_READY;
        uint64_t t0 = now_ns();
        velo_scheduler_t *sched = velo_scheduler_create();
        uint64_t t1 = now_ns();
        velo_lang_cluster_t cluster = {0};
        if (sched == NULL || !velo_lang_cluster_boot(&cluster, sched, 1, 0)) {
            fprintf(stderr, "bench: engine boot failed\n");
            exit(1);
        }
        velo_worker_attach(sched);
        uint64_t t2 = now_ns();
        velo_lang_cluster_set_entry(&cluster, task);
        velo_scheduler_queue_task(sched, task);
        velo_engine_run(cluster.engines[0]);
        uint64_t t3 = now_ns();
        uint32_t parked = velo_lang_cluster_settle_deadlock(&cluster, task);
        parked += velo_lang_cluster_shutdown_join(&cluster);
        uint64_t t4 = now_ns();
        velo_scheduler_destroy(sched);
        velo_task_settle_set_proved(NULL, 0);
        uint64_t t5 = now_ns();
        velo_task_destroy(task);
        if (parked != 0) {
            fprintf(stderr, "bench: the phase task did not finish\n");
            exit(1);
        }
        if (c < 0) {
            c = phase_warm(++warmed, warm_start) ? 0 : -1;
            continue;
        }
        t[PH_SCHED_CREATE][c] = (double)(t1 - t0);
        t[PH_CLUSTER_BOOT][c] = (double)(t2 - t1);
        t[PH_RUN][c] = (double)(t3 - t2);
        t[PH_CLUSTER_JOIN][c] = (double)(t4 - t3);
        t[PH_SCHED_DESTROY][c] = (double)(t5 - t4);
        t[PH_BOOT_SHUTDOWN][c] = (double)((t2 - t0) + (t5 - t3));
        c++;
    }
    printf("---- engine phases (single core, %d engine lives after %d "
           "warm-up) ----\n",
           n, warmed);
    print_phase("boot: scheduler create", t[PH_SCHED_CREATE], n);
    print_phase("boot: cluster boot + worker attach", t[PH_CLUSTER_BOOT], n);
    print_phase("run: queue + run one trivial task", t[PH_RUN], n);
    print_phase("shutdown: settle + cluster join", t[PH_CLUSTER_JOIN], n);
    print_phase("shutdown: scheduler destroy", t[PH_SCHED_DESTROY], n);
    print_phase("boot + shutdown (no run)", t[PH_BOOT_SHUTDOWN], n);
}

#if !defined(_WIN32)
static void *
phase_thread_noop(void *arg)
{
    return arg;
}

/* One OS primitive under the boot: 0 the wakeup pipe velo_scheduler_create
 * makes (io.c's io_backend_wakeup_create) and its close, 1 a scheduler
 * thread's spawn and join (what `--cores N` adds per core), 2 a heap
 * mapping's first touch. */
static void
primitive_once(int which)
{
    if (which == 0) {
        int p[2];
#if defined(__linux__)
        int made = pipe2(p, O_NONBLOCK | O_CLOEXEC);
#else
        int made = pipe(p);
        for (int i = 0; made == 0 && i < 2; i++) {
            int fl = fcntl(p[i], F_GETFL, 0);
            (void)fcntl(p[i], F_SETFL, fl | O_NONBLOCK);
            int fd_flags = fcntl(p[i], F_GETFD, 0);
            (void)fcntl(p[i], F_SETFD, fd_flags | FD_CLOEXEC);
        }
#endif
        if (made == 0) {
            close(p[0]);
            close(p[1]);
        }
    } else if (which == 1) {
        velo_thread_t th;
        if (velo_thread_spawn(&th, phase_thread_noop, NULL) == 0) {
            (void)velo_thread_join(&th);
        }
    } else {
        size_t map_bytes = (size_t)256 * 1024;
        size_t page = (size_t)sysconf(_SC_PAGESIZE);
        unsigned char *m = mmap(NULL, map_bytes, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m != MAP_FAILED) {
            for (size_t off = 0; off < map_bytes; off += page) {
                m[off] = 1;
            }
            munmap(m, map_bytes);
        }
    }
}

/* Each primitive in its own loop (warmed up as phase_warm says), so
 * no primitive runs in the cache and TLB state another one left. */
static void
report_primitives(int samples)
{
    static const char *const labels[3] = {"wakeup pipe create + close",
                                          "thread spawn + join",
                                          "map + first touch + unmap 256 KiB"};
    int n = samples < BENCH_MAX_BATCHES ? samples : BENCH_MAX_BATCHES;
    printf("  primitives (each on its own):\n");
    for (int which = 0; which < 3; which++) {
        double t[BENCH_MAX_BATCHES];
        uint64_t warm_start = now_ns();
        int warmed = 0;
        for (int c = -1; c < n;) {
            uint64_t t0 = now_ns();
            primitive_once(which);
            uint64_t t1 = now_ns();
            if (c < 0) {
                c = phase_warm(++warmed, warm_start) ? 0 : -1;
                continue;
            }
            t[c++] = (double)(t1 - t0);
        }
        print_phase(labels[which], t, n);
    }
}

/* Process start of this harness, which is the VM column's process. */
static void
report_process_start(const char *self, int probes)
{
    double st[BENCH_MAX_BATCHES];
    double ex[BENCH_MAX_BATCHES];
    int got = bench_start_probe(self, probes, st, ex);
    if (got < 1) {
        printf("---- process start: n/a (the probe could not spawn %s) "
               "----\n\n",
               self);
        return;
    }
    printf("---- process start (this harness = the VM's process; %d spawns) "
           "----\n",
           got);
    print_phase("start: exec to main", st, got);
    print_phase("exit: main to the parent's waitpid", ex, got);
    printf("\n");
}
#endif /* !_WIN32 */

static double
env_ms(const char *name, double fallback)
{
    const char *v = getenv(name);
    if (v == NULL || v[0] == '\0') {
        return fallback;
    }
    double ms = strtod(v, NULL);
    return ms > 0.0 ? ms : fallback;
}

/* Every batch creates and destroys its engine, so the heap's top is handed
 * back to the kernel (glibc trims a free top over 128 KB, and serves a large
 * request by mmap) and faulted in again on the next run: a run then measures
 * the allocator's page traffic, which moves with whatever else the process
 * happens to hold, not the language. Keep the heap steady across runs on
 * glibc, in this process (the VM column) and in every native driver
 * (CBENCH_DRIVER repeats these two values; keep them the same). */
static void
bench_steady_heap(void)
{
#if defined(__GLIBC__)
    (void)mallopt(M_TRIM_THRESHOLD, 512 * 1024 * 1024);
    (void)mallopt(M_MMAP_THRESHOLD, 32 * 1024 * 1024);
#endif
}

int
main(int argc, char **argv)
{
#if !defined(_WIN32)
    bench_start_probe_answer(argc, argv);
#endif
#if defined(__APPLE__)
    /* This thread runs the timed single-core rows; the native driver asks
     * for the same class itself. After the probe answer, so a process-start
     * probe does not time the call. */
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    bench_steady_heap();
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quick") == 0) {
            g_quick = true;
        } else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc) {
            g_only = argv[++i];
        } else {
            fprintf(stderr, "usage: bench_lang_eval [--quick] [--only <title "
                            "prefix>]\n");
            return 2;
        }
    }
    const char *quick_env = getenv("VELO_BENCH_QUICK");
    if (quick_env != NULL && strcmp(quick_env, "1") == 0) {
        g_quick = true;
    }
    {
        double min_ms = env_ms("VELO_BENCH_MIN_MS", 200.0);
        double batches = env_ms("VELO_BENCH_BATCHES", 10.0);
        g_cfg.batches =
            batches > BENCH_MAX_BATCHES ? BENCH_MAX_BATCHES : (int)batches;
        if (g_cfg.batches < 1) {
            g_cfg.batches = 1;
        }
        g_cfg.batch_ns = min_ms * 1e6 / g_cfg.batches;
        g_cfg.warm_ns = env_ms("VELO_BENCH_WARM_MS", 50.0) * 1e6;
    }
    /* Largest n for the shapes that are linear/quadratic on a backend
     * (Set/Dict/str) and for List. */
    long scaling_flat_max = 100000;
    long scaling_list_max = 1000000;

    printf("domain.velo backend benchmark: bytecode VM vs native C\n");
    printf("============================================================\n");
    printf("bench method: 2 (docs/bench-method.md)\n");
    if (g_quick) {
        printf("QUICK MODE: every program once per backend; no number below "
               "is a measurement\n");
    } else {
        printf("steady state: >= %.0f ms per row and backend in %d batches, "
               "%.0f ms warm-up; median / min per run, cv = stddev/mean\n",
               g_cfg.batch_ns * g_cfg.batches / 1e6, g_cfg.batches,
               g_cfg.warm_ns / 1e6);
    }
    printf("\n");
    report_engine_phases(g_quick ? 2 : 64);
#if !defined(_WIN32)
    report_primitives(g_quick ? 2 : 64);
#endif
    printf("\n");
#if !defined(_WIN32)
    if (!g_quick) {
        report_process_start(argv[0], g_probes);
    }
#endif
    /* The velo binary this harness was built beside (VELO_BENCH_VELO wins). */
    const char *velo_bin = getenv("VELO_BENCH_VELO");
#if defined(VELO_BENCH_VELO_PATH)
    if (velo_bin == NULL || velo_bin[0] == '\0') {
        velo_bin = VELO_BENCH_VELO_PATH;
    }
#endif
    int daemon_rc = bench_daemon_report(velo_bin, g_quick);

    /* ---- 1. straight-line arithmetic: pure expression dispatch ----
     * 2000 sequential `t += <literal>` statements — no loop, no call.
     * Isolates the evaluator's core dispatch: the VM runs flat
     * CONST/ADD/STORE bytecode and the literals are pre-parsed into
     * constants, so no literal is re-parsed per run. */
    run_bench("1. straight-line arithmetic (2000 statements/run, no loop/call)",
              "01_straight_line", "stmts", 2000);

    /* ---- 2. compute: nested for-loops over a small list, calling sq() ----
     * 100^2 iterations/run; each does a CALL + arithmetic. The list is a
     * const, folded into a literal at each loop, as a written literal is. */
    run_bench("2. compute  (nested loop L=100 => 10000 iters/run, sq() call "
              "each)",
              "02_compute", "iters", 10000);

    /* ---- 3. trivial run rate: the per-run engine-setup floor ---- */
    run_bench_floor("3. run rate (trivial task: return 1) -- per-run floor, "
                    "one engine life per run",
                    "03_run_rate", NULL, 0, true, NULL);

    /* ---- 4. spawn/join: structured concurrency + messaging ---- */
    run_bench("4. spawn/join (8 children/run; cooperative, single core)",
              "04_spawn_join", "completions", 8);

    /* ---- 5. Ackermann: recursion + conditionals (the "language is real"
     * milestone). ack(3,5)=253; its peak recursion depth tracks the result, so
     * it needs both the VM's growable frame stack and `if`. ---- */
    run_bench("5. ackermann ack(3,5) (recursion + if)", "05_ackermann", NULL,
              0);

    /* ---- 6. bubblesort: O(n^2) list index read/write + swaps. ---- */
    run_bench("6. bubblesort (mutable list, n=120)", "06_bubblesort", NULL, 0);

    /* ---- 7. mandelbrot: tight float loops, no allocation. ---- */
    run_bench("7. mandelbrot (float kernel, 48x32)", "07_mandelbrot", NULL, 0);

    /* ---- 8. n-queens: backtracking recursion + shared mutable board. ---- */
    run_bench("8. n-queens (recursion + list mutation, n=9)", "08_n_queens",
              NULL, 0);

    /* ---- 9. binary trees: recursion + heavy struct allocation. A tree is a
     * recursive `Node` struct (a leaf is a null child), matching
     * examples/binary_trees.velo — statically typed, not an untyped nested
     * list. ---- */
    run_bench("9. binary trees (struct alloc, depth 13)", "09_binary_trees",
              NULL, 0);

    /* ---- 10. comprehensions: list + set + dict comprehension over a range,
     * summing the results. Mirrors examples/comprehensions.velo scaled up; the
     * dict/set builds exercise the hashed key lookup on every insert.
     * ---- */
    run_bench("10. comprehensions (list/set/dict comp over range(300))",
              "10_comprehensions", NULL, 0);

    /* ---- 11. list: append-build then index read/write + sum. ---- */
    run_bench("11. list ops (append/index read+write/len, n=3000)",
              "11_list_ops", NULL, 0);

    /* ---- 12. dict: build N entries then look each up. The dict is a linear-
     * scan array, so both the build and the lookups are O(n) per op. ---- */
    run_bench("12. dict ops (insert + lookup, n=400, hashed)", "12_dict_ops",
              NULL, 0);

    /* ---- 13. set: add-build (deduping) then membership tests. Also a linear-
     * scan array. ---- */
    run_bench("13. set ops (add + in, n=400, hashed)", "13_set_ops", NULL, 0);

    /* ---- 14. pattern matching: sum-type struct dispatch + literal/or/guard
     * match, in a tight loop. Mirrors examples/pattern_matching.velo. ---- */
    run_bench("14. pattern matching (sum dispatch + literal/or/guard, 2000x)",
              "14_pattern_matching", NULL, 0);

    /* ---- 15. channels: a producer/consumer over a Chan[int]; the consumer
     * recv-parks until each send arrives. Mirrors
     * examples/channels.velo, scaled up. ---- */
    run_bench("15. channels (producer/consumer, 500 send/recv)", "15_channels",
              "send/recv", 500);

    /* ---- 16. strings: build + measure + case-convert in a loop. Exercises
     * concat, int->str, len, .startswith(), .upper() (methods). No string
     * benchmark existed before — this fills that gap. ---- */
    run_bench("16. strings (concat/str/len/startswith/upper, 500x)",
              "16_strings", NULL, 0);

#if !defined(_WIN32)
    /* ---- 17. HTTP server throughput: `http.serve` + N sequential loopback
     * requests from a real client task, mirroring examples/http_hello.velo
     * (gitea #189 prep). `serve()` has no readiness hook to signal on (see
     * that example's own comment, and gitea #241), so only the FIRST
     * connect retries (up to 20 attempts, 20ms apart); the remaining N-1
     * requests connect directly since the server is by then definitely
     * accepting. POSIX-only: real loopback sockets
     * on an EPHEMERAL port (serve_ready(0, ...) sends the bound port on
     * its ready channel; no fixed port to collide across clones, gitea
     * #456). ---- */
    run_bench("17. HTTP server throughput (50 sequential GET / requests)",
              "17_http_server", "req", 50);

    /* ---- 18. HTTPS (TLS) round trip: a server and a client under one
     * Domain, N fresh TLS handshakes each carrying one write/read round
     * trip, over the tests/fixtures/tls dev certificate -- mirroring
     * examples/tls_echo.velo (gitea #189 prep). Uses the canonical
     * `Chan[int]` ready signal (docs/loopback-tests.md) since this program
     * owns its own listen(), unlike `serve()` above. Reads -1 on both
     * backends (same value, so no mismatch -- just nothing measured) when
     * this build has no TLS backend (`tls.available()` False). POSIX-only:
     * real loopback sockets, EPHEMERAL port (gitea #456). The cert and key
     * paths are its `@param`s, given CMake's absolute paths. ---- */
    {
        static const char *const tls[] = {"cert=" VELO_TLS_CERT,
                                          "key=" VELO_TLS_KEY, NULL};
        run_bench_floor("18. HTTPS/TLS round trip (30 fresh handshakes + "
                        "echo)",
                        "18_tls_round_trip", "handshake+roundtrip", 30, false,
                        tls);
    }
#endif /* !_WIN32 -- 17-18 run real loopback sockets */

    /* ---- 19. text classifier: train -- logistic regression, 60 fixed
     * epochs, on the vendored corpus (examples/data/sms_sample.tsv, the
     * same corpus and seed as examples/classifier_train.velo), mirroring
     * its training loop with the argparse/CLI surface stripped out (gitea
     * #189 prep). work_per_run=60 reports the epoch rate. The corpus path is
     * its `@param`, given CMake's absolute path. ---- */
    static const char *const corpus[] = {"corpus=" VELO_BENCH_CORPUS, NULL};
    run_bench_floor("19. text classifier: train (logistic regression, 60 "
                    "epochs)",
                    "19_text_classifier_train", "epoch", 60, false, corpus);

    /* ---- 20. text classifier: predict -- train once (60 epochs), then
     * score one fixed message 500 times, one message at a time (a batch of
     * 1, like a single live classify request -- mirroring
     * examples/classifier_serve.velo's classify()/predict()), the serving
     * half of the release's flagship feature (gitea #189 prep).
     * work_per_run=500 reports predictions/s; the one fixed training pass
     * is included in every run's time, which dilutes the rate slightly by
     * design -- a real serving process trains (or loads) its model once
     * too. ---- */
    run_bench_floor("20. text classifier: predict (single-message batches, "
                    "500x)",
                    "20_text_classifier_predict", "prediction", 500, false,
                    corpus);

    /* ---- 21. JSON parse: parse a fixed ~130-byte document and walk a few
     * fields (an object lookup, an array walk, a couple of scalar
     * conversions), 400 times (gitea #189 prep). ---- */
    run_bench("21. JSON parse (fixed document, 400x)", "21_json_parse", "parse",
              400);

    /* ---- 22. tensor matmul, pure-C kernel: a fixed 64x64 @ 64x64 F32
     * product via `a.matmul(b)` (gitea #189 prep, the "something relevant"
     * slot -- see docs/tensor-design.md for the kernel). `Tensor` needs no
     * stdlib import, so this stays on the plain run_bench path and builds
     * on every platform this file does. ---- */
    run_bench("22. tensor matmul 64x64 F32 (pure-C kernel)", "22_tensor_matmul",
              NULL, 0);

#if VELO_LANG_HAVE_CBLAS
    /* ---- 23. tensor matmul, CBLAS-accelerated kernel: the same 64x64
     * product via `a.matmul_accel(b)` (gitea #189 prep) -- compare against
     * #22 above for the delta this build's BLAS buys. Guarded on
     * VELO_LANG_HAVE_CBLAS (the same macro time_c_backend's memory cage
     * uses above): without a CBLAS this build has no accelerated kernel to
     * measure. ---- */
    run_bench("23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)",
              "23_tensor_matmul_accel", NULL, 0);
#else
    printf("23. tensor matmul 64x64 F32 (CBLAS-accelerated kernel)\n"
           "  n/a: this build has no CBLAS (VELO_LANG_HAVE_CBLAS=0)\n\n");
#endif

    /* ---- 24-28. KEYED containers at n=10k (gitea #412 S1, the design's
     * five probes, docs/vm-native-layouts-design.md §3): add n distinct
     * elements, then look every one up. Each program FAULTS (1 // 0) unless
     * every count is right, so the bench_lang_eval_runs gate (exit status
     * only, never these numbers) sees a wrong answer as well as a decline.
     * Before #412 the native column was a LINEAR scan (O(n) per probe, and
     * the @derive'd form compared every element with __eq__); since, both
     * backends run the VM's O(1) open-addressing probe (velo/lang/cgkeyed.h)
     * -- for struct keys since S1, for int-like keys (rows 26, 28) since
     * S2.
     * `control` builds the same K(i) per iteration but keys a Set[int] by
     * k.x: the struct cost without the dunders. ---- */
    run_bench("24. keyed: Set[K] hand-written __hash__/__eq__ (n=10k)",
              "24_keyed_set_hand", NULL, 0);
    run_bench("25. keyed: Set[K] @derive[eq, hash] (n=10k)",
              "25_keyed_set_derive", NULL, 0);
    run_bench("26. keyed: Set[int] baseline (n=10k)", "26_keyed_set_int", NULL,
              0);
    run_bench("27. keyed: Dict[K, int] hand-written dunders (n=10k)",
              "27_keyed_dict_hand", NULL, 0);
    run_bench("28. keyed: control -- K(i) built, Set[int] keyed by k.x (n=10k)",
              "28_keyed_control", NULL, 0);

    /* ---- 29/30. gitea #336 (pass 1): the language-level multi-core rows.
     * The harness runs ONE scheduler on both columns (velo_lang_run_vm and
     * velo_cg_run_task each spin a single-core engine), so these are
     * SINGLE-CONFIG rows -- the cost of the construct on one scheduler, the
     * baseline a scheduler-count sweep is read against. (Pass 2: row 30's
     * children send their results over a Chan and main checks their sum, so
     * a lost or wrong child fails the row, VM column.) The knob that sweeps
     * the scheduler count is the `velo` driver's `--cores N` / VELO_CORES
     * (cli_options.spec) -- which today does NOT widen a .velo program, see
     * tools/cores_sweep.sh; the engine-level sweep over 1..16 schedulers is
     * bench_multicore. ---- */
    run_bench("29. parallel for (CPU-bound, 2000 slots x 300-step LCG; single "
              "scheduler)",
              "29_parallel_for", "slots", 2000);
    run_bench(
        "30. spawn fan-out/join in a Domain (500 CPU-bound children; single "
        "scheduler)",
        "30_spawn_fan_out", "children", 500);

    /* ---- 31. gitea #412 S2: the INT-keyed dict at n=10k, row 26's twin
     * (Set[int]). Before S2 a native Set[int]/Dict[int, V] was a LINEAR scan
     * per probe (rows 26 and 28 were O(n^2) natively); since, both backends
     * run the shared O(1) probe with one int-key rule set (cgkeyed.h's
     * velo_cgkeyed_int_ops). FAULTS unless every value reads back. ---- */
    run_bench("31. keyed: Dict[int, int] baseline (n=10k)", "31_keyed_dict_int",
              NULL, 0);

    /* ---- 32/33. gitea #72 S4d: the VM's HOT SCALAR LOOPS, §R4's `hot_int`
     * / `hot_float` probes as report-only rows (there is no bench rung; the
     * bench_lang_eval_runs gate reads the EXIT STATUS, never these numbers).
     * Each is the probe at a tenth of its 20M iterations with its result
     * checked (the probe's own answer, taken on the VM and native: 63 and
     * int(acc) 999780355), so a miscompiled loop FAULTS the row. The VM
     * column is what the flip to 8-byte slots moved (§R4's table: -35% /
     * -46% wall on the spike; the landing's own figures are in §R7). ---- */
    run_bench("32. hot int loop (2M iterations: (s + i*3) % 1000003)",
              "32_hot_int_loop", "iters", 2000000);
    run_bench("33. hot float loop (2M iterations: recurrence + compare + "
              "accumulate)",
              "33_hot_float_loop", "iters", 2000000);

    run_scaling_suite(scaling_flat_max, scaling_list_max);

    /* ---- 34 / 35. `@derive[json]` encode of a fixed ~400-byte order (8
     * nested lines, a dict, an escaped string), 400 times: 34 builds the
     * Json tree and serializes it (`x.to_json()` + `json.serialize`), 35 is
     * `json.encode`, which writes through a JsonWriter with no tree. The two
     * rows side by side are the fast path's before/after. ---- */
    run_bench("34. JSON encode via to_json() + serialize (order, 400x)",
              "34_json_encode_to_json", "encode", 400);
    run_bench("35. JSON encode via json.encode, the writer path (order, 400x)",
              "35_json_encode_writer", "encode", 400);
    /* ---- 36. `html.render` of a 10k-row table (two cells and an id per
     * row, an escaped `<` in each): building the tree and rendering it
     * (about 590 KB), the cost a page cache would be weighed against. ---- */
    run_bench("36. HTML build + render (10k-row table)", "36_html_build_render",
              "rows", 10000);
    /* ---- 37 / 38. The same 2000-card page two ways: 37 is the hand-written
     * builder chain, 38 is `@template`, whose expansion is that chain, so
     * the two rows should agree. Both render the same bytes. ---- */
    run_bench("37. HTML 2000 cards, builder chain", "37_html_card_builder",
              "cards", 2000);
    run_bench("38. HTML 2000 cards, @template", "38_html_card_template",
              "cards", 2000);

    /* ---- 39-41. The hash levels (docs/security-hashing.md): rows 31 and 27
     * and S4 at n=10k under each of FAST, PROCESS (the default) and
     * CONTAINER, the cost of the key at each level. ---- */
    run_bench_hash_levels();

    /* ---- 42. TOML parse: a ~10 KB editor settings file (sections, inline
     * tables, an array of tables), parsed 20 times and one value read back
     * (docs/settings-design.md 4.4). ---- */
    run_bench("42. TOML parse (10 KB settings file, 20x)", "42_toml_parse",
              "parse", 20);

    /* ---- 43. svg build + render of a drawing of 10k rects (a fill and a
     * class each), about 720 KB of text (docs/svg-design.md 6.4). Its peak
     * RSS is pinned by tests/rss/svg_render_10k{,_vm}.velo. ---- */
    run_bench("43. SVG build + render (10k rects)", "43_svg_build_render",
              "rects", 10000);

    /* ---- 44-47. The 0.1.5 release's large features (gitea #189 step 3).
     * 44: a ~1 MB log text deflated at levels 6 (zlib) and 1 (gzip) and
     * inflated back, once one-shot and once through a streamed Inflater
     * (docs/zlib-design.md section 9); the codec is the same C on both
     * columns. 45: a ~510 KB catalog through xml.parse and a walk, then
     * through xml.reader as events (the velo-written tokenizer). 46: the
     * square wave as an AUTOMATIC parallel comprehension (`--why-parallel`:
     * eligible); one scheduler, so it runs inline and the row is the eligible
     * path's one-core cost; the speedup is tools/cores_sweep.sh's. 47: a
     * ~60 KB document through markdown.to_html. ---- */
    run_bench("44. zlib round trip (1 MB, levels 6 and 1, streamed inflate)",
              "44_zlib_round_trip", NULL, 0);
    run_bench("45. XML parse + walk, then reader events (510 KB)",
              "45_xml_parse", NULL, 0);
    run_bench("46. auto-parallel comprehension (square wave, 2000 x 100 "
              "harmonics; single scheduler)",
              "46_autopar_comprehension", "elements", 2000);
    run_bench("47. markdown to_html (60 KB document)", "47_markdown_to_html",
              NULL, 0);

    /* ---- Floor-amortized kernels: each `main` repeats the kernel many times
     * inside ONE engine spin, so the ~300us per-spin floor is divided away and
     * the number is per-KERNEL compute — the backends' true ratio. The
     * accumulator is threaded through each call (acc = f(acc) / acc + f(rep))
     * so the work genuinely re-runs (no -O2 hoisting of the native column).
     * ---- */
    printf("---- floor-amortized (per-kernel compute, engine floor divided "
           "out) ----\n\n");

    /* A1. integer: a 100-step LCG hash, threaded through acc. */
    run_bench_amortized("A1. integer hash (100-step LCG x repeat)",
                        "a1_integer_hash", 3000);

    /* A2. recursion: fib, arg varied by rep (prevents hoisting; ~fib(16)). */
    run_bench_amortized("A2. recursion (fibonacci x repeat)", "a2_recursion",
                        1000);

    /* A3. float: a Mandelbrot escape (<=100 iters), c-point varied by rep. */
    run_bench_amortized("A3. float kernel (mandelbrot escape x repeat)",
                        "a3_float_kernel", 3000);

    /* A4. list: build + sum a 50-element list, checksum threaded through acc.
     */
    run_bench_amortized("A4. list build+sum (50-element x repeat)",
                        "a4_list_build_sum", 2000);

    printf(
        "note: a steady figure is one call of the program's bench_main inside "
        "a running engine; the engine's boot and shutdown are the phases "
        "above, row 3 is one whole engine life per run.\n");
    printf("      first check is one sample of a fresh AST; the rest are the"
           " best of %d, later checks re-reading it. Loading is untimed.\n",
           FRONT_SAMPLES);
    return daemon_rc;
}
