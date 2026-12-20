/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_scaling.c
 * @brief The checker is linear in the declaration count (gitea #829, #1165,
 *        #1503) and in a nested min/max's and a property chain's depth
 *        (gitea #1277), and walks a generic struct's channels once per
 *        instance (gitea #1493).
 *
 * A cost pin that every ladder runs (a `# base:` of tools/nightly_set.txt).
 * The size ratio counts the user-space instructions the check retires (Linux
 * perf_event_open, macOS proc_pid_rusage), which load does not change: shared
 * caches, SMT and clock steps skew CPU time (a linear 4x was measured at 10x
 * under load). Where no counter opens (Windows, a container without perf) it
 * falls back to the least time of 7 interleaved runs and says so. The depth
 * pins count expression checks and allow one run 2 s of CPU (milliseconds when
 * linear). The deterministic half is
 * test_tc_name_lookup_is_constant_time_per_decl in
 * test_lang_typecheck_strings_scalars_consts.c, which counts index rows.
 * The scans this pins are spread over many helpers that no per-helper count
 * covers.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/resource.h> /* getrusage; Apple: rusage_info_v4 */
#endif
#if defined(__linux__)
#include <linux/perf_event.h> /* the instruction counter */
#include <sys/syscall.h>      /* SYS_perf_event_open */
#include <unistd.h>           /* syscall, read, close */
#elif defined(__APPLE__)
#include <libproc.h> /* proc_pid_rusage: ri_instructions */
#include <unistd.h>  /* getpid */
#endif

#include "velo/lang/ast.h"
#include "velo/lang/front_stack.h"
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h"
#include "velo/lang/parser.h"
#include "velo/lang/prune.h" /* velo_lang_prune_reachable */
#include "velo/lang/typecheck.h"
#include "velo/types.h"

#include "test_helpers.h" /* velo_get_monotonic_time; lean <windows.h> */
#include "unity.h"

/* This process's CPU seconds (user + system). A bound on the checker reads
 * this, never the wall clock: a loaded box queues the test without making the
 * checker do more work. The checks run on the calling thread. Windows counts
 * CPU time in ~15 ms ticks, finer than a 2 s bound but not than the ratio's
 * small run, so the ratio keeps the monotonic clock there (least of 7
 * interleaved runs). */
static double
cpu_seconds(void)
{
#if defined(_WIN32)
    return velo_get_monotonic_time();
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return 0.0;
    }
    return (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) +
           (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) * 1e-6;
#endif
}

/* A count of the user-space instructions this thread retires, opened on the
 * thread it counts. Linux: one perf counter per CPU PMU (a hybrid part has two,
 * cpu_core and cpu_atom, each counting only on its own cores). macOS: the
 * process's count; the other threads only wait while it is read. */
typedef struct {
    int fds[2];
    int nfds;
} insn_counter_t;

#if defined(__linux__)
/* The perf type of the hybrid PMU @p name, or -1 on a part without it. */
static long
hybrid_pmu_type(const char *name)
{
    char path[96];
    snprintf(path, sizeof path, "/sys/bus/event_source/devices/%s/type", name);
    FILE *f = fopen(path, "r");
    long type = -1;
    if (f != NULL) {
        if (fscanf(f, "%ld", &type) != 1) {
            type = -1;
        }
        fclose(f);
    }
    return type;
}

/* A user-space instruction counter for the calling thread on the PMU @p pmu
 * (-1: the default one); pinned, so it counts whenever the thread runs or
 * reads nothing, never a multiplexed estimate. -1 when perf refuses it. */
static int
open_insn_counter(long pmu)
{
    struct perf_event_attr a;
    memset(&a, 0, sizeof a);
    a.type = PERF_TYPE_HARDWARE;
    a.size = sizeof a;
    a.config = PERF_COUNT_HW_INSTRUCTIONS;
    if (pmu >= 0) {
        a.config |= (unsigned long long)pmu << 32; /* PERF_PMU_TYPE_SHIFT */
    }
    a.pinned = 1;
    a.exclude_kernel = 1;
    a.exclude_hv = 1;
    return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0UL);
}
#endif

/* Close @p c (no-op where nothing was opened). */
static void
insn_counter_close(insn_counter_t *c)
{
#if defined(__linux__)
    for (int i = 0; i < c->nfds; i++) {
        close(c->fds[i]);
    }
#endif
    c->nfds = 0;
}

/* Instructions counted so far by @p c, or -1 where it cannot count. */
static long long
insn_counter_read(const insn_counter_t *c)
{
#if defined(__linux__)
    long long sum = 0;
    for (int i = 0; i < c->nfds; i++) {
        unsigned long long v = 0;
        if (read(c->fds[i], &v, sizeof v) != (ssize_t)sizeof v) {
            return -1; /* a pinned counter that lost the PMU reads nothing */
        }
        sum += (long long)v;
    }
    return c->nfds > 0 ? sum : -1;
#elif defined(__APPLE__)
    (void)c;
    struct rusage_info_v4 ri;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri) != 0 ||
        ri.ri_instructions == 0) {
        return -1; /* an Intel Mac counts none */
    }
    return (long long)ri.ri_instructions;
#else
    (void)c;
    return -1;
#endif
}

/* Open a counter for the calling thread; false where the platform has none
 * (Windows, a container without perf, an Intel Mac). */
static bool
insn_counter_open(insn_counter_t *c)
{
    c->nfds = 0;
#if defined(__linux__)
    /* A hybrid part counts on every PMU or not at all: a part count would
     * depend on which cores the scheduler picked. */
    static const char *const hybrid[] = {"cpu_core", "cpu_atom"};
    bool is_hybrid = false;
    for (int i = 0; i < 2; i++) {
        long pmu = hybrid_pmu_type(hybrid[i]);
        int fd = pmu >= 0 ? open_insn_counter(pmu) : -1;
        if (pmu >= 0 && fd < 0) {
            insn_counter_close(c);
            return false;
        }
        is_hybrid = is_hybrid || pmu >= 0;
        if (fd >= 0) {
            c->fds[c->nfds++] = fd;
        }
    }
    if (!is_hybrid) {
        int fd = open_insn_counter(-1);
        if (fd >= 0) {
            c->fds[c->nfds++] = fd;
        }
    }
#endif
    if (insn_counter_read(c) < 0) {
        insn_counter_close(c);
        return false;
    }
    return true;
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* One check of a parsed program (or, with @c src, a load and check of the
 * source through the loader, which reads the modules it imports), run on the
 * front stack so the checker runs inline on the thread the counter is opened
 * on (a per-thread counter does not see the thread velo_lang_typecheck_types
 * would otherwise hop to). */
typedef struct {
    const velo_ast_node_t *prog;
    const char *src;
    /* count the prune's reachability walk of the checked tree too */
    bool prune;
    bool counted;
    double cost; /* instructions when counted, else CPU seconds; -1: no count */
    velo_error_code_t rc;
} shape_check_t;

static void
shape_check_on_front_stack(void *arg)
{
    shape_check_t *sc = arg;
    insn_counter_t ctr;
    bool counting = sc->counted && insn_counter_open(&ctr);
    velo_lang_typeinfo_t *types = NULL;
    long long i0 = counting ? insn_counter_read(&ctr) : -1;
    double t0 = cpu_seconds();
    velo_lang_loaded_t loaded = {0};
    if (sc->src != NULL) {
        velo_lang_eval_diag_t diag = {0};
        sc->rc = velo_lang_load_source_diags(NULL, sc->src, strlen(sc->src),
                                             &loaded, NULL, &diag);
        if (sc->rc == VELO_SUCCESS) {
            sc->rc = velo_lang_typecheck_types(loaded.merged, NULL, &types);
        }
    } else {
        sc->rc = velo_lang_typecheck_types(sc->prog, NULL, &types);
        bool *reached = sc->prune && sc->rc == VELO_SUCCESS
                            ? calloc(sc->prog->items.count + 1, sizeof(bool))
                            : NULL;
        if (reached != NULL) {
            sc->rc = velo_lang_prune_reachable(sc->prog, reached);
            free(reached);
        }
    }
    double t1 = cpu_seconds();
    long long i1 = counting ? insn_counter_read(&ctr) : -1;
    if (!sc->counted) {
        sc->cost = t1 - t0;
    } else {
        sc->cost = i0 < 0 || i1 < 0 ? -1.0 : (double)(i1 - i0);
    }
    if (counting) {
        insn_counter_close(&ctr);
    }
    velo_lang_typeinfo_free(types);
    if (sc->src != NULL) {
        velo_lang_loaded_free(&loaded);
    }
}

/* The shapes the checker is O(N) in declarations on, each one that hid a scan
 * per declaration or per use: a struct + a task per i that constructs it
 * (sig_of_decl, the sig table; gitea #829), a derived pair per i (the
 * derived-by-base scans, the constructor tables, RefineError probes), and
 * (gitea #1503) an enum per i read with `.of` (the qualifier lookup, the
 * minted task's name, the enum name tasks; then the prune's walk, which
 * found each enum's name tasks), a refinement per i read with
 * `.of` (the collision rules' tables), a const per i, a generic struct per i
 * instantiated once (the instance table), a protocol + the one struct with
 * its method + a call through it per i (the protocol's satisfiers), and,
 * through the loader, a task per i calling an imported module's member (the
 * module member tables). */
typedef enum {
    SHAPE_STRUCT_TASK,
    SHAPE_DERIVED,
    SHAPE_ENUM_OF,
    SHAPE_REFINE_OF,
    SHAPE_CONST,
    SHAPE_GENERIC,
    SHAPE_PROTOCOL,
    SHAPE_MODULE_MEMBER,
    SHAPE_COUNT
} shape_t;

static const char *const k_shape_names[SHAPE_COUNT] = {
    "struct+task", "derived", "enum .of", "refine .of",
    "const",       "generic", "protocol", "module member",
};

/* Append shape @p shape's declarations for index @p i to @p src. */
static size_t
shape_decls(char *src, size_t cap, size_t at, shape_t shape, int i)
{
    switch (shape) {
    case SHAPE_STRUCT_TASK:
    case SHAPE_DERIVED:
        at += (size_t)snprintf(
            src + at, cap - at,
            "struct B%d:\n    \"\"\"b\"\"\"\n    v: int\n\n\n", i);
        if (shape == SHAPE_DERIVED) {
            at += (size_t)snprintf(src + at, cap - at,
                                   "struct D%d = B%d where self.v > 0\n\n\n", i,
                                   i);
        }
        return at +
               (size_t)snprintf(src + at, cap - at,
                                "task t%d(x: int) -> int:\n    \"\"\"t\"\"\"\n"
                                "    b = B%d(x)\n    return b.v\n\n\n",
                                i, i);
    case SHAPE_ENUM_OF:
        return at + (size_t)snprintf(
                        src + at, cap - at,
                        "enum E%d:\n    A = 1\n    B = 2\n\n\n"
                        "task t%d(x: int) -> int ! ValueError:\n"
                        "    \"\"\"t\"\"\"\n    return int(E%d.of(x)!)\n\n\n",
                        i, i, i);
    case SHAPE_REFINE_OF:
        return at +
               (size_t)snprintf(src + at, cap - at,
                                "type R%d = int where self > 0\n\n\n"
                                "task t%d(x: int) -> int:\n    \"\"\"t\"\"\"\n"
                                "    match R%d.of(x):\n"
                                "        case RefineError(name, code):\n"
                                "            return 0\n"
                                "        case p:\n            return p\n\n\n",
                                i, i, i);
    case SHAPE_CONST:
        return at +
               (size_t)snprintf(src + at, cap - at,
                                "const C%d: int = %d\n\n\n"
                                "task t%d(x: int) -> int:\n    \"\"\"t\"\"\"\n"
                                "    return x + C%d\n\n\n",
                                i, i, i, i);
    case SHAPE_GENERIC:
        return at + (size_t)snprintf(
                        src + at, cap - at,
                        "struct G%d[T]:\n    \"\"\"g\"\"\"\n    v: T\n\n\n"
                        "task t%d(x: int) -> int:\n    \"\"\"t\"\"\"\n"
                        "    g = G%d[int](x)\n    return g.v\n\n\n",
                        i, i, i);
    case SHAPE_PROTOCOL:
        return at + (size_t)snprintf(
                        src + at, cap - at,
                        "protocol P%d:\n    \"\"\"p\"\"\"\n"
                        "    def f%d(self) -> int\n\n\n"
                        "struct A%d:\n    \"\"\"a\"\"\"\n    v: int\n\n"
                        "    def f%d(self) -> int:\n        \"\"\"f\"\"\"\n"
                        "        return self.v\n\n\n"
                        "task t%d(p: P%d) -> int:\n    \"\"\"t\"\"\"\n"
                        "    return p.f%d()\n\n\n",
                        i, i, i, i, i, i, i);
    case SHAPE_MODULE_MEMBER:
        return at +
               (size_t)snprintf(src + at, cap - at,
                                "task t%d(x: int) -> int:\n    \"\"\"t\"\"\"\n"
                                "    return bits.popcount(x)\n\n\n",
                                i);
    case SHAPE_COUNT:
        break;
    }
    return at;
}

/* The cost of one check of shape @p shape at @p n declarations, as
 * shape_check_t's. */
static double
cost_of_check_of_shape(int n, shape_t shape, bool counted)
{
    size_t cap = (size_t)n * 400 + 128;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t at = (size_t)snprintf(
        src, cap, "\"\"\"m\"\"\"\n%s",
        shape == SHAPE_MODULE_MEMBER ? "import bits\n\n\n" : "");
    for (int i = 0; i < n; i++) {
        at = shape_decls(src, cap, at, shape, i);
    }
    TEST_ASSERT_TRUE(at < cap);
    (void)snprintf(src + at, cap - at,
                   "task main() -> int:\n    \"\"\"m\"\"\"\n    return 0\n");
    shape_check_t sc = {NULL,    NULL, shape == SHAPE_ENUM_OF,
                        counted, 0.0,  VELO_SUCCESS};
    velo_token_list_t toks = {0};
    velo_ast_node_t *prog = NULL;
    if (shape == SHAPE_MODULE_MEMBER) {
        sc.src = src;
    } else {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        sc.prog = prog;
    }
    velo_lang_front_stack_call(shape_check_on_front_stack, &sc);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, sc.rc, k_shape_names[shape]);
    if (prog != NULL) {
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
    free(src);
    return sc.cost;
}

/* The least cost of @p reps interleaved checks at 1000 and at 4000
 * declarations; false when a counted run lost its counter. */
static bool
least_costs(shape_t shape, bool counted, int reps, double *c_small,
            double *c_big)
{
    *c_small = 1e30;
    *c_big = 1e30;
    for (int r = 0; r < reps; r++) {
        double s1 = cost_of_check_of_shape(1000, shape, counted);
        double b1 = cost_of_check_of_shape(4000, shape, counted);
        if (s1 < 0 || b1 < 0) {
            return false;
        }
        *c_small = s1 < *c_small ? s1 : *c_small;
        *c_big = b1 < *c_big ? b1 : *c_big;
    }
    return true;
}

static void
test_tc_check_time_is_linear_in_decl_count(void)
{
    /* Linear is ~4x for 4x the declarations (4.0x-4.1x in instructions on
     * every shape); the scans this pins were 4.5x-15x in instructions (gitea
     * #1489, #1503). A counted ratio is the same under any load, so 5x.
     * Without a counter, small and big runs alternate, so a load swing hits
     * both alike, each keeps its fastest of 7, and 10x is the bound: CPU
     * time grows with the working set, ~7x for linear on an idle box. */
    insn_counter_t probe;
    bool counted = insn_counter_open(&probe);
    if (counted) {
        insn_counter_close(&probe);
    }
    for (int shape = 0; shape < SHAPE_COUNT; shape++) {
        double c_small = 0;
        double c_big = 0;
        if (counted &&
            !least_costs((shape_t)shape, true, 3, &c_small, &c_big)) {
            counted = false;
        }
        if (!counted) {
            printf("test_tc_check_time_is_linear_in_decl_count: no "
                   "instruction counter; bounding the least CPU time of 7\n");
            (void)least_costs((shape_t)shape, false, 7, &c_small, &c_big);
        }
        char msg[160];
        if (counted) {
            snprintf(msg, sizeof msg,
                     "%s: 1000 decls %.2f M instructions, 4000 decls %.2f M "
                     "(%.2fx)",
                     k_shape_names[shape], c_small * 1e-6, c_big * 1e-6,
                     c_big / c_small);
        } else {
            snprintf(msg, sizeof msg,
                     "%s: 1000 decls %.1f ms, 4000 decls %.1f ms (CPU time)",
                     k_shape_names[shape], c_small * 1e3, c_big * 1e3);
        }
        printf("%s\n", msg);
        TEST_ASSERT_TRUE_MESSAGE(c_big < (counted ? 5.0 : 10.0) * c_small, msg);
    }
}

/* Seconds to load and check @p src through the loader (so it sees the
 * prelude, as a program does); it must check clean. */
static double
time_check_of_source(const char *src)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    double t0 = cpu_seconds();
    velo_error_code_t rc = velo_lang_load_source_diags(NULL, src, strlen(src),
                                                       &loaded, NULL, &diag);
    velo_lang_typeinfo_t *types = NULL;
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    }
    double dt = cpu_seconds() - t0;
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return dt;
}

/* A left-nested `min(min(...), x)` 24 deep, over ints and over an enum (gitea
 * #1277): each argument is checked once, so the check is linear in the depth;
 * checking one twice per level is 2^24 walks, minutes and gigabytes. */
static void
test_tc_nested_min_is_linear(void)
{
    static const char *const inner[] = {"1, 0", "Color.RED, Color.BLUE"};
    static const char *const outer[] = {"n", "c"};
    for (int k = 0; k < 2; k++) {
        char expr[2048];
        int at = snprintf(expr, sizeof expr, "min(%s)", inner[k]);
        for (int i = 0; i < 24; i++) {
            char prev[2048];
            memcpy(prev, expr, (size_t)at + 1);
            at = snprintf(expr, sizeof expr, "min(%s, %s)", prev, outer[k]);
        }
        char src[4096];
        (void)snprintf(
            src, sizeof src,
            "\"\"\"m\"\"\"\nenum Color:\n    RED = 2\n    BLUE = 1\n\n"
            "task main():\n    \"\"\"m\"\"\"\n    n: int = 3\n"
            "    c: Color = Color.RED\n    print(%s)\n",
            expr);
        double dt = time_check_of_source(src);
        char msg[96];
        snprintf(msg, sizeof msg, "%s: %.1f ms", outer[k], dt * 1e3);
        TEST_ASSERT_TRUE_MESSAGE(dt < 2.0, msg);
    }
}

/* A `@property` chain `n.nxt.nxt...` 24 deep (gitea #1277): the receiver of
 * each read is typed once, so the check is linear in the depth. */
static void
test_tc_property_chain_is_linear(void)
{
    char expr[512];
    int at = snprintf(expr, sizeof expr, "n");
    for (int i = 0; i < 24; i++) {
        at += snprintf(expr + at, sizeof expr - (size_t)at, ".nxt");
    }
    char src[1024];
    (void)snprintf(src, sizeof src,
                   "\"\"\"m\"\"\"\nstruct N:\n    \"\"\"n\"\"\"\n    v: int\n\n"
                   "    @property\n    def nxt(self) -> N:\n"
                   "        \"\"\"d\"\"\"\n        return N(self.v + 1)\n\n"
                   "task main():\n    \"\"\"m\"\"\"\n    n: N = N(0)\n"
                   "    print(%s.v)\n",
                   expr);
    double dt = time_check_of_source(src);
    char msg[64];
    snprintf(msg, sizeof msg, "%.1f ms", dt * 1e3);
    TEST_ASSERT_TRUE_MESSAGE(dt < 2.0, msg);
}

/* Gitea #1434: every builtin, prelude rewrite and dunder dispatch that takes
 * an expression argument checks it once, so nesting one inside itself is
 * linear in the depth. One row per callee shape: `@` in the wrapper is the
 * inner expression, nested from the seed; each wrapper keeps the seed's type.
 * The expression sits in main (locals below) or, for a `!`, in the fallible
 * task the context names. */
typedef enum {
    NEST_IN_MAIN,
    NEST_IN_STOP,  /* `-> int ! StopIteration`, params n: int, s: str */
    NEST_IN_VALUE, /* `-> str ! ValueError`, params n: int, s: str */
    /* NEST_IN_STOP after 40 statement-level `1 in xs` tests of a shared
     * List: each arms its operand outside any call, so an arming that
     * outlived its check would fill the armed stack before the nesting. */
    NEST_AFTER_SHARED
} nest_ctx_t;

typedef struct {
    const char *name;
    nest_ctx_t ctx;
    const char *seed;
    const char *wrap;
} nest_row_t;

static const nest_row_t k_nest_rows[] = {
    {"abs", NEST_IN_MAIN, "n", "abs(@)"},
    {"abs float", NEST_IN_MAIN, "f", "abs(@)"},
    {"min of two", NEST_IN_MAIN, "n", "min(@, n)"},
    {"max of two", NEST_IN_MAIN, "n", "max(@, n)"},
    {"min of floats", NEST_IN_MAIN, "f", "min(@, 1.0)"},
    {"min of enums", NEST_IN_MAIN, "c", "min(@, c)"},
    {"min of a list", NEST_IN_MAIN, "n", "min([@, n])"},
    {"max of a list", NEST_IN_MAIN, "n", "max([@])"},
    {"min key=", NEST_IN_MAIN, "n", "min([@], key=lambda v: v)"},
    {"min default=", NEST_IN_MAIN, "n", "min([@], default=0)"},
    {"max key= default=", NEST_IN_MAIN, "n",
     "max([@], key=lambda v: v, default=0)"},
    {"max of enums in a list", NEST_IN_MAIN, "c", "max([@, c])"},
    {"max of structs in a list", NEST_IN_MAIN, "q", "max([@, q])"},
    {"int", NEST_IN_MAIN, "n", "int(@)"},
    {"int of a bool", NEST_IN_MAIN, "b", "int(@) == 1"},
    {"int of an enum", NEST_IN_MAIN, "c", "Color.RED if int(@) == 1 else c"},
    {"int parse", NEST_IN_VALUE, "s", "str(int(@)!)"},
    {"float", NEST_IN_MAIN, "f", "float(@)"},
    {"round", NEST_IN_MAIN, "f", "float(round(@))"},
    {"round ndigits", NEST_IN_MAIN, "f", "round(@, 2)"},
    {"str", NEST_IN_MAIN, "s", "str(@)"},
    {"str of an int", NEST_IN_MAIN, "n", "len(str(@))"},
    {"str of an enum", NEST_IN_MAIN, "c",
     "Color.RED if str(@) == \"x\" else c"},
    {"str of a struct", NEST_IN_MAIN, "q", "Q(len(str(@)))"},
    {"str of a struct list", NEST_IN_MAIN, "q", "Q(len(str([@])))"},
    {"len of a list", NEST_IN_MAIN, "n", "len([@])"},
    {"len of a struct", NEST_IN_MAIN, "q", "Q(len(@))"},
    {"sum", NEST_IN_MAIN, "n", "sum([@], 0)"},
    {"sum of floats", NEST_IN_MAIN, "f", "sum([@], 0.0)"},
    {"hash", NEST_IN_MAIN, "n", "hash(@)"},
    {"divmod", NEST_IN_MAIN, "n", "divmod(@, 2)[0]"},
    {"divmod of floats", NEST_IN_MAIN, "f", "divmod(@, 2.0)[0]"},
    {"format", NEST_IN_MAIN, "n", "len(format(@, \"d\"))"},
    {"format of a str", NEST_IN_MAIN, "s", "format(@, \"s\")"},
    {"str.format", NEST_IN_MAIN, "s", "\"{}\".format(@)"},
    {"str.format first of two", NEST_IN_MAIN, "s", "\"{} {}\".format(@, n)"},
    {"str.format last of two", NEST_IN_MAIN, "s", "\"{} {}\".format(n, @)"},
    {"str.format of three", NEST_IN_MAIN, "s", "\"{}{}{}\".format(@, n, s)"},
    {"str.format numbered", NEST_IN_MAIN, "s", "\"{0} {1}\".format(@, n)"},
    {"str.format a chain", NEST_IN_MAIN, "s", "\"{} {}\".format(@ + s + s, n)"},
    {"str.format negated", NEST_IN_MAIN, "n", "len(\"{} {}\".format(-@, n))"},
    {"% one value", NEST_IN_MAIN, "s", "(\"%s\" % @)"},
    {"% first of two", NEST_IN_MAIN, "s", "(\"%s %d\" % (@, n))"},
    {"% last of two", NEST_IN_MAIN, "s", "(\"%d %s\" % (n, @))"},
    {"% a one-tuple", NEST_IN_MAIN, "s", "(\"%s\" % (@,))"},
    {"% a chain", NEST_IN_MAIN, "s", "(\"%s %d\" % (@ + s + s, n))"},
    {"% in str.format", NEST_IN_MAIN, "s",
     "\"{} {}\".format(\"%s %d\" % (@, n), n)"},
    {"str.format in %", NEST_IN_MAIN, "s",
     "(\"%s %d\" % (\"{} {}\".format(@, n), n))"},
    {"hex", NEST_IN_MAIN, "n", "len(hex(@))"},
    {"bin", NEST_IN_MAIN, "n", "len(bin(@))"},
    {"oct", NEST_IN_MAIN, "n", "len(oct(@))"},
    {"ord", NEST_IN_MAIN, "s", "str(ord(@))"},
    {"chr", NEST_IN_MAIN, "n", "ord(chr(@))"},
    {"sorted", NEST_IN_MAIN, "xs", "sorted(@)"},
    {"sorted reverse=", NEST_IN_MAIN, "xs", "sorted(@, reverse=True)"},
    {"sorted key=", NEST_IN_MAIN, "xs", "sorted(@, key=lambda v: v)"},
    {"sorted element", NEST_IN_MAIN, "n", "sorted([@])[0]"},
    {"sorted key= element", NEST_IN_MAIN, "n",
     "sorted([@], key=lambda v: -v)[0]"},
    {"sorted enums", NEST_IN_MAIN, "c", "sorted([@, c])[0]"},
    {"sorted structs", NEST_IN_MAIN, "q", "sorted([@, q])[0]"},
    {"list.copy", NEST_IN_MAIN, "xs", "@.copy()"},
    {"list.deepcopy", NEST_IN_MAIN, "xs", "@.deepcopy()"},
    {"list.index", NEST_IN_MAIN, "n", "[@].index(n)"},
    {"list.count", NEST_IN_MAIN, "n", "[@].count(n)"},
    {"list repeat", NEST_IN_MAIN, "n", "([@] * 2)[0]"},
    {"list concat", NEST_IN_MAIN, "n", "([@] + [1])[0]"},
    {"list ==", NEST_IN_MAIN, "b", "[@] == [True]"},
    {"list <", NEST_IN_MAIN, "b", "[@] < [True]"},
    {"reversed", NEST_IN_MAIN, "n", "[v for v in reversed([@])][0]"},
    {"enumerate", NEST_IN_MAIN, "n", "[v for i, v in enumerate([@])][0]"},
    {"zip", NEST_IN_MAIN, "n", "[a for a, b2 in zip([@], [1])][0]"},
    {"zip of three", NEST_IN_MAIN, "n",
     "[a for a, b2, c2 in zip([@], [1], [2])][0]"},
    {"iter", NEST_IN_MAIN, "n", "len(str(iter([@])))"},
    {"iter, next", NEST_IN_STOP, "n", "next(iter([@]))!"},
    {"iter, .next()", NEST_IN_STOP, "n", "iter([@]).next()!"},
    {"iter, next after shared tests", NEST_AFTER_SHARED, "n",
     "next(iter([@]))!"},
    {"any", NEST_IN_MAIN, "b", "any([@])"},
    {"all", NEST_IN_MAIN, "b", "all([@])"},
    {"str.upper", NEST_IN_MAIN, "s", "@.upper()"},
    {"str.strip", NEST_IN_MAIN, "s", "@.strip()"},
    {"str.lstrip", NEST_IN_MAIN, "s", "@.lstrip(\"a\")"},
    {"str.replace", NEST_IN_MAIN, "s", "@.replace(\"a\", \"b\")"},
    {"str.split", NEST_IN_MAIN, "s", "@.split(\",\")[0]"},
    {"str.split maxsplit", NEST_IN_MAIN, "s", "@.split(\",\", 1)[0]"},
    {"str.rsplit", NEST_IN_MAIN, "s", "@.rsplit(\",\")[0]"},
    {"str.join", NEST_IN_MAIN, "s", "\",\".join([@])"},
    {"str.partition", NEST_IN_MAIN, "s", "@.partition(\",\")[0]"},
    {"str.rpartition", NEST_IN_MAIN, "s", "@.rpartition(\",\")[2]"},
    {"str.startswith", NEST_IN_MAIN, "b", "str(@).startswith(\"a\")"},
    {"str.startswith a tuple", NEST_IN_MAIN, "b",
     "str(@).startswith((\"a\", \"b\"))"},
    {"str.endswith a tuple", NEST_IN_MAIN, "b",
     "str(@).endswith((\"a\", \"b\"))"},
    {"str.find", NEST_IN_MAIN, "n", "str(@).find(\"a\")"},
    {"str.index", NEST_IN_MAIN, "n", "str(@).index(\"a\")"},
    {"str.count", NEST_IN_MAIN, "n", "str(@).count(\"a\")"},
    {"str.splitlines", NEST_IN_MAIN, "s", "@.splitlines()[0]"},
    {"str.encode, decode", NEST_IN_VALUE, "s", "@.encode().decode()!"},
    {"str.ljust", NEST_IN_MAIN, "s", "@.ljust(3)"},
    {"str.center", NEST_IN_MAIN, "s", "@.center(3)"},
    {"str.zfill", NEST_IN_MAIN, "s", "@.zfill(3)"},
    {"str.title", NEST_IN_MAIN, "s", "@.title()"},
    {"str.isdigit", NEST_IN_MAIN, "b", "str(@).isdigit()"},
    {"str in", NEST_IN_MAIN, "b", "\"a\" in str(@)"},
    {"str slice", NEST_IN_MAIN, "s", "@[0:2]"},
    {"str *", NEST_IN_MAIN, "s", "(@ * 2)"},
    {"str +", NEST_IN_MAIN, "s", "(@ + s)"},
    {"str ==", NEST_IN_MAIN, "b", "s == (\"a\" if @ else \"b\")"},
    {"dict.get default", NEST_IN_MAIN, "n", "d.get(str(@), 0)"},
    {"dict.get optional", NEST_IN_MAIN, "s", "str(d.get(@))"},
    {"dict.get == None", NEST_IN_MAIN, "b",
     "d.get(\"a\" if @ else \"b\") == None"},
    {"dict.items", NEST_IN_MAIN, "s", "[k for k, v in {@: 1}.items()][0]"},
    {"dict.keys", NEST_IN_MAIN, "s", "{@: 1}.keys()[0]"},
    {"dict.values", NEST_IN_MAIN, "n", "{\"a\": @}.values()[0]"},
    {"dict.pop", NEST_IN_MAIN, "n", "{\"a\": @}.pop(\"a\")"},
    {"dict.setdefault", NEST_IN_MAIN, "n", "{\"a\": @}.setdefault(\"a\", 0)"},
    {"dict index", NEST_IN_MAIN, "n", "{\"a\": @}[\"a\"]"},
    {"dict ==", NEST_IN_MAIN, "b", "{\"a\": @} == {\"a\": True}"},
    {"set", NEST_IN_MAIN, "n", "len(set([@]))"},
    {"set.union", NEST_IN_MAIN, "n", "len({@}.union(st))"},
    {"set ==", NEST_IN_MAIN, "b", "{@} == {True}"},
    {"tuple ==", NEST_IN_MAIN, "b", "(@, 1) == (True, 1)"},
    {"tuple == a local", NEST_IN_MAIN, "b", "(1 if @ else 0, 1) == t2"},
    {"enum ==", NEST_IN_MAIN, "b", "(Color.RED if @ else c) == c"},
    {"comparison chain", NEST_IN_MAIN, "b", "1 < int(@) < 3"},
    {"struct constructor", NEST_IN_MAIN, "n", "P(@).v"},
    {"struct + (__add__)", NEST_IN_MAIN, "q", "(@ + q)"},
    {"struct + (__add__) right", NEST_IN_MAIN, "q", "(q + @)"},
    {"struct == (__eq__)", NEST_IN_MAIN, "b", "Q(1 if @ else 0) == q"},
    {"struct != (__eq__)", NEST_IN_MAIN, "b", "Q(1 if @ else 0) != q"},
    {"struct == without __eq__", NEST_IN_MAIN, "b", "P(int(@)) == P(1)"},
    {"struct < (__lt__)", NEST_IN_MAIN, "b", "Q(1 if @ else 0) < q"},
    {"struct > (__lt__)", NEST_IN_MAIN, "b", "Q(int(@)) > q"},
    {"struct <= (__le__)", NEST_IN_MAIN, "b", "Q(1 if @ else 0) <= q"},
    {"struct >= (__le__)", NEST_IN_MAIN, "b", "Q(int(@)) >= q"},
    {"struct > right", NEST_IN_MAIN, "b", "q > Q(int(@))"},
    {"struct >= right", NEST_IN_MAIN, "b", "q >= Q(int(@))"},
    {"struct in right", NEST_IN_MAIN, "b", "1 in Q(int(@))"},
    {"struct index (__getitem__)", NEST_IN_MAIN, "q", "Q(@[0])"},
    {"struct index argument", NEST_IN_MAIN, "n", "q[@]"},
    {"struct in argument", NEST_IN_MAIN, "n", "int(@ in q)"},
    {"struct in (__contains__)", NEST_IN_MAIN, "q", "Q(int(1 in @))"},
    {"struct neg (__neg__)", NEST_IN_MAIN, "q", "-(@)"},
    {"struct in a set (__hash__)", NEST_IN_MAIN, "q", "Q(len({@}))"},
    {"struct dict key (__hash__)", NEST_IN_MAIN, "q", "Q({@: 1}[q])"},
    {"conditional", NEST_IN_MAIN, "n", "@ if b else n"},
    {"tuple index", NEST_IN_MAIN, "n", "(@, 1)[0]"},
    {"not", NEST_IN_MAIN, "b", "not @"},
};

/* The program for row @p r nested @p depth deep (heap; the caller frees). */
static char *
nest_source(const nest_row_t *r, int depth)
{
    size_t cap = strlen(r->seed) + 1;
    char *e = malloc(cap);
    TEST_ASSERT_NOT_NULL(e);
    memcpy(e, r->seed, cap);
    for (int d = 0; d < depth; d++) {
        size_t need = strlen(r->wrap) + strlen(e) + 1;
        char *n = malloc(need);
        TEST_ASSERT_NOT_NULL(n);
        size_t at = 0;
        for (const char *w = r->wrap; *w != '\0'; w++) {
            if (*w == '@') {
                size_t el = strlen(e);
                memcpy(n + at, e, el);
                at += el;
            } else {
                n[at++] = *w;
            }
        }
        n[at] = '\0';
        free(e);
        e = n;
    }
    static const char head[] =
        "\"\"\"m\"\"\"\n"
        "enum Color:\n    RED = 2\n    BLUE = 1\n\n\n"
        "struct P:\n    \"\"\"p\"\"\"\n    v: int\n\n\n"
        "struct Q:\n    \"\"\"q\"\"\"\n    v: int\n\n"
        "    def __add__(self, other: Q) -> Q:\n        \"\"\"a\"\"\"\n"
        "        return Q(self.v + other.v)\n\n"
        "    def __eq__(self, other: Q) -> bool:\n        \"\"\"e\"\"\"\n"
        "        return self.v == other.v\n\n"
        "    def __hash__(self) -> int:\n        \"\"\"h\"\"\"\n"
        "        return self.v\n\n"
        "    def __lt__(self, other: Q) -> bool:\n        \"\"\"l\"\"\"\n"
        "        return self.v < other.v\n\n"
        "    def __le__(self, other: Q) -> bool:\n        \"\"\"l\"\"\"\n"
        "        return self.v <= other.v\n\n"
        "    def __str__(self) -> str:\n        \"\"\"s\"\"\"\n"
        "        return \"q\"\n\n"
        "    def __len__(self) -> int:\n        \"\"\"n\"\"\"\n"
        "        return self.v\n\n"
        "    def __getitem__(self, i: int) -> int:\n        \"\"\"g\"\"\"\n"
        "        return i\n\n"
        "    def __contains__(self, x: int) -> bool:\n        \"\"\"c\"\"\"\n"
        "        return x == self.v\n\n"
        "    def __neg__(self) -> Q:\n        \"\"\"n\"\"\"\n"
        "        return Q(0 - self.v)\n\n\n";
    static const char locals[] =
        "task main():\n    \"\"\"m\"\"\"\n"
        "    n: int = 3\n    f: float = 1.5\n    s: str = \"a,b\"\n"
        "    b: bool = True\n    c: Color = Color.RED\n"
        "    xs: List[int] = [1, 2]\n    d: Dict[str, int] = {\"a\": 1}\n"
        "    q: Q = Q(1)\n    st: Set[int] = {1}\n"
        "    t2: Tuple[int, int] = (1, 2)\n";
    const char *main_expr = r->ctx == NEST_IN_MAIN ? e : "n";
    const char *stop_expr = r->ctx == NEST_IN_STOP ? e : "n";
    const char *value_expr = r->ctx == NEST_IN_VALUE ? e : "s";
    const char *shared_expr = r->ctx == NEST_AFTER_SHARED ? e : "n";
    static const char shared_test[] = "    if 1 in xs:\n        n = n + 1\n";
    char tests[40 * sizeof shared_test];
    size_t tat = 0;
    for (int i = 0; i < 40; i++) {
        memcpy(tests + tat, shared_test, sizeof shared_test - 1);
        tat += sizeof shared_test - 1;
    }
    tests[tat] = '\0';
    size_t len =
        sizeof head + sizeof locals + sizeof tests + 2 * strlen(e) + 1024;
    char *src = malloc(len);
    TEST_ASSERT_NOT_NULL(src);
    (void)snprintf(src, len,
                   "%s%s    print(%s)\n\n\n"
                   "task gz(n: int, s: str) -> int ! StopIteration:\n"
                   "    \"\"\"g\"\"\"\n    return %s\n\n\n"
                   "task gv(n: int, s: str) -> str ! ValueError:\n"
                   "    \"\"\"g\"\"\"\n    return %s\n\n\n"
                   "task gs(xs: shared List[int], mut n: int) -> int ! "
                   "StopIteration:\n    \"\"\"g\"\"\"\n%s    return %s\n",
                   head, locals, main_expr, stop_expr, value_expr, tests,
                   shared_expr);
    free(e);
    return src;
}

/* Expression checks to load and check row @p r at @p depth (through the
 * loader, so the prelude is in scope); it must check clean. @p secs, when
 * non-NULL, receives the CPU time. */
static size_t
nest_checks(const nest_row_t *r, int depth, double *secs)
{
    char *src = nest_source(r, depth);
    size_t before = velo_lang_typecheck_expr_checks();
    double dt = time_check_of_source(src);
    if (secs != NULL) {
        *secs = dt;
    }
    free(src);
    return velo_lang_typecheck_expr_checks() - before;
}

#if !defined(_WIN32)
/* The process's peak resident set, in KiB. */
static long
peak_rss_kib(void)
{
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return 0;
    }
#if defined(__APPLE__)
    return ru.ru_maxrss / 1024; /* bytes there, KiB on Linux */
#else
    return ru.ru_maxrss;
#endif
}
#endif

/* Each row nested 1..6 deep, then 12 and 24. The count of expression checks
 * a level adds is that row's constant; a level that adds more than half again
 * the largest of depths 2..3 is an argument walked twice. The row stops at
 * the first such step, so a doubling shape never runs deeper than ~2x a
 * linear one: the count bounds the memory as well as the time. The depth-24
 * check must also finish in 2 s, and the whole table within 512 MiB of the
 * peak before it. */
static void
test_tc_nested_calls_are_linear(void)
{
#if !defined(_WIN32)
    const long rss0 = peak_rss_kib();
#endif
    char fails[4096];
    size_t nf = 0;
    fails[0] = '\0';
    const size_t nrows = sizeof k_nest_rows / sizeof *k_nest_rows;
    for (size_t i = 0; i < nrows; i++) {
        const nest_row_t *r = &k_nest_rows[i];
        size_t w[25] = {0};
        w[1] = nest_checks(r, 1, NULL);
        w[2] = nest_checks(r, 2, NULL);
        w[3] = nest_checks(r, 3, NULL);
        long long d2 = (long long)w[2] - (long long)w[1];
        long long d3 = (long long)w[3] - (long long)w[2];
        long long per = d2 > d3 ? d2 : d3;
        long long allow = per + per / 2 + 4;
        int bad = 0;
        for (int d = 4; d <= 6 && bad == 0; d++) {
            w[d] = nest_checks(r, d, NULL);
            bad = (long long)w[d] - (long long)w[d - 1] > allow ? d : 0;
        }
        double secs = 0;
        if (bad == 0) {
            w[12] = nest_checks(r, 12, NULL);
            bad = (long long)w[12] - (long long)w[6] > 6 * allow ? 12 : 0;
        }
        if (bad == 0) {
            w[24] = nest_checks(r, 24, &secs);
            bad = (long long)w[24] - (long long)w[12] > 12 * allow || secs > 2.0
                      ? 24
                      : 0;
        }
        if (bad != 0 && nf + 160 < sizeof fails) {
            nf += (size_t)snprintf(fails + nf, sizeof fails - nf,
                                   "\n  %s: depth %d, %zu checks (depth 1: "
                                   "%zu, per level: %lld), %.2f s",
                                   r->name, bad, w[bad], w[1], per, secs);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(nf == 0, fails);
#if !defined(_WIN32)
    char msg[96];
    long grew = peak_rss_kib() - rss0;
    snprintf(msg, sizeof msg, "peak RSS grew %ld KiB", grew);
    TEST_ASSERT_TRUE_MESSAGE(grew < 512L * 1024, msg);
#endif
}

/* A generic struct's channels are walked once per distinct instance, not
 * at every use (gitea #1493): 3000 annotations of six instances, each
 * reaching nested generics over a `Chan[T]`, check in under 2 s of CPU and
 * 256 MiB of peak growth (a walk per use took ~180 KB and ~0.5 ms each, past
 * 2 GiB here). Runs first, so the peak it reads is its own. */
static void
test_tc_generic_chan_uses_are_walked_once(void)
{
#if !defined(_WIN32)
    const long rss0 = peak_rss_kib();
#endif
    const int nuses = 3000;
    size_t cap = (size_t)nuses * 48 + 4096;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t at =
        (size_t)snprintf(src, cap,
                         "\"\"\"m\"\"\"\nstruct V[T]:\n    \"\"\"v\"\"\"\n"
                         "    ch: Chan[T]\n\n");
    for (int k = 0; k < 6; k++) {
        at += (size_t)snprintf(src + at, cap - at,
                               "struct W%d[T]:\n    \"\"\"w\"\"\"\n"
                               "    f: List[W%d[Tuple[T, int]]]\n"
                               "    g: List[W%d[List[T]]]\n    v: V[T]\n\n",
                               k, k, k);
    }
    at += (size_t)snprintf(src + at, cap - at,
                           "task main() -> int:\n    \"\"\"m\"\"\"\n");
    for (int i = 0; i < nuses; i++) {
        at += (size_t)snprintf(src + at, cap - at,
                               "    w%d: W%d[int] | None = None\n", i, i % 6);
    }
    (void)snprintf(src + at, cap - at, "    return 0\n");
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    double t0 = cpu_seconds();
    velo_error_code_t rc = velo_lang_typecheck_types(prog, NULL, &types);
    double dt = cpu_seconds() - t0;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    char msg[96];
    snprintf(msg, sizeof msg, "%d uses checked in %.2f s of CPU", nuses, dt);
    TEST_ASSERT_TRUE_MESSAGE(dt < 2.0, msg);
#if !defined(_WIN32)
    long grew = peak_rss_kib() - rss0;
    snprintf(msg, sizeof msg, "peak RSS grew %ld KiB", grew);
    TEST_ASSERT_TRUE_MESSAGE(grew < 256L * 1024, msg);
#endif
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_generic_chan_uses_are_walked_once);
    RUN_TEST(test_tc_check_time_is_linear_in_decl_count);
    RUN_TEST(test_tc_nested_min_is_linear);
    RUN_TEST(test_tc_property_chain_is_linear);
    RUN_TEST(test_tc_nested_calls_are_linear);
    return UNITY_END();
}
