/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file lang_codegen_harness.c
 * @brief The shared harness of the test_lang_codegen_* differential suite.
 *
 * The third backend, checked against the VM oracle: for each case we
 * generate C, compile it with a tiny driver, run it, and assert the result
 * matches `velo_lang_run_vm`. This exercises the whole pipeline — codegen ->
 * clang-format -> a real C compiler -> execution -> the same runtime helpers.
 *
 * It shells out to a C compiler and runs the built program: cc through sh on
 * POSIX, cl through cmd on an MSVC build (VELO_CG_RUNS). The compiler,
 * include path, and archives to link are injected by CMake as VELO_CC /
 * VELO_CG_INCLUDE / VELO_CG_LIBS. On a MinGW build the body is compiled out.
 *
 * The suite is SEVERAL binaries (tests/unit/test_lang_codegen_<concern>.c),
 * one ctest case each, so ctest runs them in parallel; this file is the
 * harness every one of them links: the compile-and-run drivers, the cgroup
 * cage, the assert_codegen* family, setUp/tearDown and the shard knob. Its
 * interface is lang_codegen_harness.h.
 */

#include "lang_codegen_harness.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>      /* _open */
#include <process.h> /* _getpid */
#endif

#include "velo/config.h"  /* VELO_CONFIG_SCHEDULER_STACK_BYTES (cl's /STACK) */
#include "velo/hashkey.h" /* velo_hash_setup: one key for oracle and child */
#include "velo/lang/codegen.h"
#include "velo/lang/gen_trace.h" /* the trace pins (gitea #568 S0) */
#include "velo/lang/lexer.h"
#include "velo/lang/loader.h" /* assert_codegen loads each case */
#include "velo/lang/parser.h"
#include "velo/lang/print_stream.h" /* capture the VM's print (gitea #439) */
#include "velo/lang/trap.h" /* the numerical guard's process-global restore */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/os_env.h"      /* velo_os_set_args (the entry's argument line) */
#include "velo/scheduler.h"   /* velo_scheduler_reset_ids */
#include "velo/stop_signal.h" /* velo_stop_signal_exit_clear */
#include "velo/tls.h"         /* velo_tls_available (the TLS cases' gate) */
#include "velo/utils/log.h"   /* velo_log_set_destination (stderr-count pin) */

#include "test_cflags.h" /* velo_test_read_cflags: the ONE compile-flag source */
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

/* The ABSOLUTE expectation assert_fault_position_impl checks beside its
 * VM-vs-native comparison when set (assert_fault_position_msg): the exact
 * message both backends must print. NULL = none. */
static const char *g_fault_want_msg;

/* An ABSOLUTE expectation on the oracle's STDOUT (gitea #154 S2), consumed by
 * assert_codegen_prog like g_cg_expect: the differential then extends it to
 * the native side. Needed where the feature under test is output both
 * backends USED to agree on omitting — a cancel-time defer printed nothing on
 * either before #154, so parity alone cannot see it vanish again. */
const char *g_cg_expect_out = NULL;
/* THE COMMAND-LINE ARGUMENTS the next codegen comparison runs BOTH sides with
 * (EMB5's `main(args: str)`); NULL / 0 = none, which is what every other case
 * wants and, because assert_codegen_prog installs this unconditionally, what
 * every other case gets whatever ran before it.
 *
 * A file-scope handoff rather than a parameter, and the reason is arithmetic:
 * assert_codegen_prog has ten callers and one of them cares. Threading an
 * argument through all ten to serve one is the churn that makes a helper hard
 * to read; a value the ONE caller sets through assert_codegen_args (which
 * clears it again) is contained to the three functions that name it; setUp
 * clears it too, since a failed assertion longjmps out before they do.
 *
 * The words must be shell-safe — they are appended to the generated binary's
 * run command as-is — which is why the pin uses ordinary identifiers and the
 * SPACING under test comes from the join, not from a quoted argument. */
char *const *g_cg_argv = NULL;
int g_cg_argc = 0;
/* A SUBSTRING the oracle's stdout must hold (assert_codegen_trace_has). */
static const char *g_cg_expect_out_has = NULL;

/* The in-process VM oracle and the compiled child must hash under one key
 * (a case prints `hash()`): ctest sets VELO_HASH_SEED for both; a hand run
 * without a valid one gets seed 0 here, before the first case hashes anything.
 */
static void
cg_fix_hash_seed(void)
{
    static bool done = false;
    const char *seed = getenv("VELO_HASH_SEED");
    uint64_t parsed = 0;
    if (done || velo_hash_parse_seed(seed, &parsed)) {
        done = true;
        return;
    }
    done = true;
#if defined(_WIN32)
    (void)_putenv_s("VELO_HASH_SEED", "0");
#else
    (void)setenv("VELO_HASH_SEED", "0", 1);
#endif
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
    cg_fix_hash_seed();
    /* A test that set an expectation and then left early (a TEST_IGNORE gate,
     * a failed assertion before assert_codegen_prog consumed it) must not
     * hand it to the next test. */
    g_cg_expect_out = NULL;
    g_cg_expect_out_has = NULL;
    /* The generator trace switches (gitea #568 S0) are process-global, and
     * a trace pin that fails longjmps out with them on. */
    velo_gen_trace_set_enabled(false);
    velo_lang_codegen_trace_gen(false);
    /* Same for assert_fault_position_msg's expectation: a failed assert
     * inside it longjmps out before it is cleared. */
    g_fault_want_msg = NULL;
    /* The argument line assert_codegen_args and its two siblings hand the run
     * points at the caller's stack words; a failed assertion longjmps out
     * before they clear it. */
    g_cg_argv = NULL;
    g_cg_argc = 0;
}

void
tearDown(void)
{
    /* assert_codegen_stderr_count raises the log level (process-global); a
     * failed assertion longjmps out before it restores it. */
    velo_log_set_level_from_string("info");
    /* An in-process VM run that called exit() leaves the process-wide stop and
     * status set; the next program must not inherit them. */
    velo_stop_signal_exit_clear();
    /* test_codegen_httpclient_system_roots sets SSL_CERT_FILE, and a failed
     * assertion there must not leave it set for the rest of the binary.
     * fault_text_extern_no_scheduler needs NO dedicated scheduler in the
     * compiled binary (gitea #575): an inherited VELO_EXTERN_SCHEDULERS would
     * boot one. */
#if defined(_WIN32)
    (void)_putenv_s("SSL_CERT_FILE", "");
    (void)_putenv_s("VELO_EXTERN_SCHEDULERS", "");
#else
    (void)unsetenv("SSL_CERT_FILE");
    (void)unsetenv("VELO_EXTERN_SCHEDULERS");
#endif
    /* The DEFERRED gate is PROCESS-GLOBAL and the VM oracle runs
     * IN-PROCESS: a case that closes it and then aborts (a harness
     * longjmp) would leave every later case seeing phantom-empty
     * schedulers. Restore unconditionally (the priority suite's guard,
     * copied). */
    velo_priority_set_deferred_enabled(true);
    /* The NUMERICAL GUARD is process-global for the same reason and needs the
     * same restore, with one case the deferred gate does not have: a trap case
     * FAULTS by design, so it never reaches a line that could disarm the guard
     * itself. Without this, the first trap case would arm the guard for every
     * later VM oracle run in this binary. */
    velo_lang_set_trap_numeric_enabled(false);
}

#if VELO_CG_RUNS

/* velo_lang defines this PUBLIC-ly only when it HAS a CBLAS delegate, so on a
 * default build the macro does not exist at all. Give it a value rather than
 * relying on the preprocessor's undefined-is-zero, so `-Wundef` stays usable
 * and a reader of the arms below is not left guessing which build defines it.
 */
#if !defined(VELO_LANG_HAVE_CBLAS)
#define VELO_LANG_HAVE_CBLAS 0
#endif

/* THE PER-CHILD MEMORY CAGE.
 *
 * This harness spawns two kinds of child per case — a C COMPILER over a
 * generated translation unit, and the GENERATED PROGRAM itself — and until
 * now neither was bounded by anything but ctest's TIMEOUT, which bounds TIME.
 * The failure that actually takes the box is an ALLOCATION runaway, and it is
 * far too fast for a clock to matter: measured 2026-08-14, an emitter bug
 * reached 3.1 GB in 2.2 SECONDS and 13.3 GB before the kernel OOM-killed the
 * session. The host has been OOM-killed three times this week, once by
 * exactly this shape — ctest's per-case generated-program compiles overlapping
 * a parallel build.
 *
 * A generated program that loops on `append` is not hypothetical either: it
 * is what a MISCOMPILE looks like, which is the class this differential suite
 * exists to find. So the child must be bounded, and the bound belongs here
 * rather than in the ladder, because a hand `ctest` run gets it too.
 *
 * 2 GiB per child, deliberately generous: the cap exists to stop a BUG from
 * killing the machine, not to police a budget, so it must never be the thing
 * a legitimate case trips over first. (The whole examples/ corpus emits under
 * 32 MB and runs under 64 MB — the sibling measurement in tools/parity.sh.)
 * MEASURED: all 812 cases pass under it, and the harness's own peak RSS with
 * a runaway child planted was 2.0 GB — the cap, not the box.
 *
 * TWO SEPARATE `ulimit` CALLS, never the combined `ulimit -v X -c 0`: dash —
 * what system()/popen() hand this to — rejects the combined form with "too
 * many arguments", and a redirect eats the diagnostic. That spelling once ran
 * a whole ladder sweep uncapped while green (tools/memcap.sh carries the
 * lesson for the shell side). If the shell cannot set the limit at all, its
 * complaint reaches stderr and the child still runs: loud and uncapped beats
 * silent and unrunnable, and this is the one place a reader will see it.
 *
 * EXEMPT UNDER A SANITIZER (VELO_CG_SANITIZED), and that is not laziness:
 * ASan reserves ~15 TB of shadow ADDRESS SPACE at startup and dies with
 * "ReserveShadowMemoryRange failed ... Perhaps you're using ulimit -v" before
 * main — RLIMIT_AS and ASan are incompatible, so capping here would turn
 * every instrumented case into a phantom failure. TSan is the same.
 *
 * SO THE INSTRUMENTED PATH IS UNBOUNDED, and saying otherwise would be the
 * comment claiming coverage that does not exist. The ASan-safe cage is a
 * cgroup one (systemd-run --user --scope, per tools/memcap.sh), and it
 * belongs around the tier rather than around each child — but
 * tools/asan_runtime_tier.sh does NOT have it today. What that path does
 * have is the ladder's own sizing (its inner -j2), which bounds concurrency,
 * not memory. Wiring the cage there is named follow-up work, not something
 * this exemption should be read as having done.
 *
 * AND THE CAGE IS A DIFFERENT ONE UNDER -DVELO_TENSOR_ACCEL=ON, decided at
 * COMPILE time by VELO_LANG_HAVE_CBLAS rather than by any knob. The reason is a
 * measurement, not a preference. A threaded OpenBLAS reserves its buffer pool
 * in an ELF CONSTRUCTOR, before `main`: MEASURED 2026-09-03 on the 32-thread
 * box, a velo_lang-linked binary needs MORE THAN 4 GiB of ADDRESS SPACE to
 * start (ok at 6144 MB, fails at 4096) while its peak RSS is unchanged at
 * ~85 MB, and every generated program here links velo_lang. Under
 * `ulimit -v 2097152` every such child died before `main` with "OpenBLAS
 * error: Memory allocation still failed after 10 retries", which is what made
 * the accel configuration un-laddered when T6-2 shipped.
 *
 * RLIMIT_DATA WAS THE CHEAP CANDIDATE AND IT IS MEASURED OUT. Linux >= 4.7
 * counts private anonymous mmap against it, so it looked like an RSS-shaped
 * RLIMIT with none of a cgroup's cost; but OpenBLAS's pool IS private,
 * writable and anonymous, so it is counted — the same binary needs `ulimit -d`
 * above 4 GiB too (fails at 4096 MB, ok at 8192), while the default build runs
 * at 128 MB. It buys nothing.
 *
 * SO THE ACCEL ARM IS THE CGROUP'S RSS CAP, at the SAME 2 GiB, and the default
 * arm is left exactly as it was. The split is not squeamishness about changing
 * the default: it is the ladder's shape, and the price was MEASURED rather
 * than estimated. This binary is the suite's WALL-CLOCK FLOOR — the whole
 * ctest run at nproc/2 is bounded by it, not by -j — and it spawns roughly
 * 1750 children across 862 cases. MEASURED 2026-09-03, standalone on an idle
 * 32-thread box: 52.7 s on the `ulimit` arm, 90.4 s on the scope arm. +37.6 s,
 * or +71%, and every second of it lands on the number the whole ladder is
 * bounded by, on every commit, for a configuration that has no OpenBLAS in it.
 * (The per-scope cost is not the whole story either: systemd SERIALISES these
 * at ~230/s however many ask at once — 50 serial in 0.245 s, 960 across 16
 * concurrent workers in 4.16 s — so an unconditional scope arm would also
 * contend against every other ctest case that grew one.) The accel build pays
 * the 37.6 s and is green; the default build pays nothing and is byte-for-byte
 * unchanged.
 *
 * THE COMMAND TRAVELS IN THE ENVIRONMENT ON THAT ARM, not spliced into the
 * cage string. That is not extra care taken here — it is the only quote-proof
 * way to nest a command inside `systemd-run ... -- /bin/sh -c '...'`, and it
 * happens to REMOVE the splice that the no-knob rule below is about rather
 * than adding one: the string handed to system() is a compile-time literal.
 *
 * IF THERE IS NO SESSION BUS the accel arm has nothing to fall back to —
 * `ulimit -v` is the cage that cannot work here — so it says so once, loudly,
 * and runs the child uncapped. Same posture, and the same sentence, as the
 * shell-cannot-set-the-limit case above: loud and uncapped beats silent and
 * unrunnable. */
#if !defined(_WIN32) && !VELO_CG_SANITIZED && VELO_LANG_HAVE_CBLAS
/* The cage, as a literal. `ulimit -c 0` is set by the OUTER shell and
 * inherited into the scope: the cgroup bounds memory, and a core file per
 * killed child is not memory. The inner `sh` is fed the command through
 * VELO_CG_INNER, so the single-quoted script below is expanded by nothing but
 * that shell. OOMPolicy=continue for the reason tools/memcap.sh measured —
 * systemd's default `stop` tears the whole scope down on the first OOM
 * event — and MemorySwapMax=0 because MemoryMax alone lets the cgroup swap
 * and thrash instead of killing (both measured there). */
#define CG_SCOPE_CAGE(policy)                                                  \
    "ulimit -c 0; exec systemd-run --user --scope --quiet "                    \
    "-p MemoryMax=2097152K -p MemorySwapMax=0 " policy                         \
    " -- /bin/sh -c 'eval \"$VELO_CG_INNER\"'"

static const char *
cg_scope_cage(void)
{
    /* -1 unprobed, 0 unavailable, 1 with the policy, 2 without it. Probed by
     * RUNNING one, because `--user` needs a session bus, which is absent
     * under cron/CI/ssh-without-lingering and which no `command -v` would
     * see; and probed for the policy FIRST because a systemd too old to
     * accept it on a scope fails the whole invocation — which would turn the
     * cage off on exactly the boxes that still have one. */
    static int probe = -1;
    if (probe < 0) {
        probe = 0;
        if (system("systemd-run --user --scope --quiet -p MemoryMax=64M"
                   " -p OOMPolicy=continue -- true >/dev/null 2>&1") == 0) {
            probe = 1;
        } else if (system("systemd-run --user --scope --quiet"
                          " -p MemoryMax=64M -- true >/dev/null 2>&1") == 0) {
            probe = 2;
        } else {
            fprintf(stderr,
                    "test_lang_codegen: NO CGROUP CAGE HERE — this build "
                    "links a CBLAS whose >4 GiB pre-main address-space "
                    "reservation cannot live under 'ulimit -v', and "
                    "'systemd-run --user --scope' is unavailable. Every "
                    "generated program below runs UNCAPPED.\n");
        }
    }
    if (probe == 1) {
        return CG_SCOPE_CAGE("-p OOMPolicy=continue");
    }
    if (probe == 2) {
        return CG_SCOPE_CAGE("");
    }
    return NULL;
}
#endif

static const char *
cg_cage(const char *cmd, char *out, size_t cap)
{
#if defined(_WIN32)
    /* system() and _popen() run `cmd /c <string>`, and cmd strips the first
     * and last quote of a string that starts with one: an extra pair keeps
     * the quoted compiler path and file names whole. The memory cage is the
     * Job object the test runs in (tests/unit/CMakeLists.txt). */
    int n = snprintf(out, cap, "\"%s\"", cmd);
    TEST_ASSERT_TRUE_MESSAGE(n > 0 && (size_t)n < cap,
                             "cg_cage: command truncated");
    return out;
#elif VELO_CG_SANITIZED
    (void)out;
    (void)cap;
    return cmd;
#elif VELO_LANG_HAVE_CBLAS
    const char *cage = cg_scope_cage();
    (void)out;
    (void)cap;
    if (cage == NULL) {
        return cmd;
    }
    /* setenv, not a splice: the child's command is DATA here and never
     * becomes part of the string handed to system(). A failure to set it
     * would silently run the PREVIOUS case's command, which is the one
     * outcome worse than not running at all. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, setenv("VELO_CG_INNER", cmd, 1),
                                  "cg_cage: setenv(VELO_CG_INNER) failed");
    return cage;
#else
    /* NO ENVIRONMENT KNOB, and the reason is not taste: an env-derived number
     * spliced into a shell command line is TAINTED DATA REACHING system(),
     * which is a real clang-analyzer finding (CERT STR02-C) and the ladder's
     * tidy gate is zero-findings. A knob was written here first and rejected
     * by exactly that. It is no loss — 2 GiB is far above any legitimate
     * case, so the reason to move it would be to prove this cage HAS teeth,
     * and that is done by neutering cg_cage in a scratch copy, not by tuning
     * it in the tree. */
    int n = snprintf(out, cap, "ulimit -v 2097152; ulimit -c 0; exec %s", cmd);
    TEST_ASSERT_TRUE_MESSAGE(n > 0 && (size_t)n < cap,
                             "cg_cage: command truncated");
    return out;
#endif
}

/* system()/popen() with the child under cg_cage's limits. Every spawn in this
 * file goes through one of these two — a bare system()/popen() here is the
 * defect, because the cage is only worth anything if it has no holes. */
/* BOTH CAGE BUFFERS ARE 4096, sized against the `cmd[2048]` the compile sites
 * now use plus cg_cage's 36-byte prefix. Getting this wrong is quiet rather
 * than loud in a specific way worth naming: a command in (2012, 2048] would
 * pass CG_CMD_FITS and then trip cg_cage's own assert with "command
 * truncated", pointing at the wrong buffer. */
int
cg_system(const char *cmd)
{
    char caged[4096];
    return system(cg_cage(cmd, caged, sizeof caged));
}

FILE *
cg_popen(const char *cmd)
{
    char caged[4096];
#if defined(_WIN32)
    return _popen(cg_cage(cmd, caged, sizeof caged), "r");
#else
    return popen(cg_cage(cmd, caged, sizeof caged), "r");
#endif
}

/* pclose() for a cg_popen() stream: the child's exit status, nonzero on any
 * failure (a wait status on POSIX, the exit code on Windows). */
int
cg_pclose(FILE *p)
{
#if defined(_WIN32)
    return _pclose(p);
#else
    return pclose(p);
#endif
}

/* A new temporary file `velo_cgtest_XXXXXX<suffix>` in the system's
 * temporary directory, opened for writing; its name lands in @p path. Fails
 * the case when none can be made, so the stream is never NULL. */
FILE *
cg_temp_file(char *path, size_t cap, const char *suffix)
{
#if defined(_WIN32)
    const char *dir = getenv("TEMP");
    if (dir == NULL || *dir == '\0') {
        dir = ".";
    }
    /* The name is this process's id and a counter that advances on every
     * attempt, and "x" opens it only if no such file exists: a name a
     * leftover (a killed run) or another process already holds is skipped,
     * never reused. */
    static unsigned seq = 0;
    for (int attempt = 0; attempt < 64; attempt++) {
        int n = snprintf(path, cap, "%s\\velo_cgtest_%d_%u%s", dir, _getpid(),
                         seq++, suffix);
        TEST_ASSERT_TRUE_MESSAGE(n > 0 && (size_t)n < cap,
                                 "temporary path truncated");
        FILE *f = fopen(path, "wx");
        if (f != NULL) {
            return f;
        }
    }
    TEST_FAIL_MESSAGE("cannot create a temporary file");
    return NULL;
#else
    int n = snprintf(path, cap, "/tmp/velo_cgtest_XXXXXX%s", suffix);
    TEST_ASSERT_TRUE_MESSAGE(n > 0 && (size_t)n < cap,
                             "temporary path truncated");
    int fd = mkstemps(path, (int)strlen(suffix));
    TEST_ASSERT_TRUE_MESSAGE(fd >= 0, "mkstemps");
    FILE *f = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(f);
    return f;
#endif
}

/* The ONE compile line of the harness: @p cpath built into @p exe with
 * cg_cflags() against the runtime archives (VELO_CG_LIBS), the compiler's
 * diagnostics merged into its stdout. snprintf's return value, for
 * CG_CMD_FITS. */
int
cg_compile_cmd(char *cmd, size_t cap, const char *cpath, const char *exe)
{
#if defined(_WIN32)
    /* DEC-MSVC-1: $VELO_CC names the compiler when set (the environment it
     * runs in is then already a compiler's), else the one CMake built with.
     * /STACK gives core 0 the stack every scheduler thread gets, as
     * `velo --link-libs` asks of an MSVC link. */
    const char *cc = getenv("VELO_CC");
    if (cc == NULL || *cc == '\0') {
        cc = VELO_CC;
    }
    return snprintf(cmd, cap,
                    "\"%s\" /nologo %s " VELO_CG_CRT " /I \"%s\" \"%s\" "
                    "/Fe:\"%s\" /Fo:\"%s.obj\" /link /WX /STACK:%u %s 2>&1",
                    cc, cg_cflags(), VELO_CG_INCLUDE, cpath, exe, cpath,
                    (unsigned)VELO_CONFIG_SCHEDULER_STACK_BYTES, VELO_CG_LIBS);
#else
    return snprintf(cmd, cap,
                    "\"%s\" %s -I \"%s\" \"%s\" %s -lm "
                    "-lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                    VELO_CC, cg_cflags(), VELO_CG_INCLUDE, cpath, VELO_CG_LIBS,
                    exe);
#endif
}

/* Delete what one cg_compile_cmd() build left: the source, the program and,
 * under cl, its object file. A missing file is not an error. */
void
cg_remove_build(const char *cpath, const char *exe)
{
    (void)remove(cpath);
    (void)remove(exe);
#if defined(_WIN32)
    char obj[CG_PATH_MAX + 8];
    int n = snprintf(obj, sizeof obj, "%s.obj", cpath);
    if (n > 0 && (size_t)n < sizeof obj) {
        (void)remove(obj);
    }
#endif
}

/* THE COMPILE FLAGS, from tools/codegen_parity.cflags — the ONE copy, shared
 * with tools/parity.sh, tools/parity-asan.sh, tools/perf_smoke_run.sh,
 * tests/system/run_tests.py and `velo --emit-c --check`.
 *
 * Every compile of generated C in this file goes through this, and that is the
 * point of H1. Before it, each site spelled `-std=c11 -pedantic-errors
 * -fwrapv` inline and got no -Wall, no -Wextra and no -Werror — so a pin
 * written HERE for a warning-class Blocker passed while the parity script
 * rejected the same program (EMB5's plant E, measured). A harness structurally
 * blind to the class it pins is not coverage.
 *
 * Read ONCE and cached: the file cannot change under a running binary in any
 * way a per-case re-read would usefully catch, and 850 cases would otherwise
 * open it 850 times. A read failure — missing file, or one that has lost
 * -Werror / -pedantic-errors — fails the case LOUDLY and names the file,
 * because the alternative is compiling laxly while reading as green. */
const char *
cg_cflags(void)
{
    static char flags[VELO_TEST_CFLAGS_MAX];
    static bool loaded = false;
    if (!loaded) {
        char err[512];
        if (!velo_test_read_cflags(VELO_CG_CFLAGS_FILE, flags, sizeof flags,
                                   err, sizeof err)) {
            TEST_FAIL_MESSAGE(err);
        }
        loaded = true;
    }
    return flags;
}

/* A driver appended after the generated C: run `main` and print its result in a
 * one-line machine-readable form the test parses. The C backend is native-only,
 * so `main` is always a native Velo task run on an engine, its scalar result
 * read off the task struct (VELO_CG_MAIN_KIND selects int/float/bool/None). */
const char *const DRIVER =
    "\n#include <signal.h>\n" /* SIGPIPE -- see main()'s ignore below */
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include \"velo/launcher.h\"\n"
    "#include \"velo/os_env.h\"\n"
    "#include \"velo/task.h\"\n"
    /* The C backend is native-only, so main is always a native-scalar Velo
       task: run it on an engine, read the result
       off the struct (int64_t / double / bool per VELO_CG_MAIN_KIND), print it.
     */
    /* IT TAKES argc/argv AND RECORDS THEM, dropping argv[0] — the one property
       this simplified driver MUST share with tests/system/codegen_driver.c,
       because `main(args: str)` and `sys.args()` both read that recording and
       the parity comparison is against a VM given the same words. A `void`
       main here would make every argument-taking program answer "no arguments"
       natively while the oracle answered correctly: a divergence manufactured
       by the harness itself. The rest of this driver is deliberately a
       simplification of the real one; this line is not. */
    /* An async `main` (VELO_CG_MAIN_MESSAGING) is a messaging-tier Domain
       owner: its header is a velo_messaging_task_header_t and the runnable base
       sits at header.base. A plain native main embeds the base header directly.
     */
    "#ifndef VELO_CG_MAIN_MESSAGING\n"
    "#define VELO_CG_MAIN_MESSAGING 0\n"
    "#endif\n"
    /* main's OWN return type is `T ! E` (gitea #125) — a SEPARATE axis from
       VELO_CG_MAIN_FALLIBLE below (whether the program has any fallible
       operation at all). velo__result is then the velo_cgeu_* union rather
       than a bare scalar, so VELO_CG_MAIN_KIND's arms must read `.velo__ok`;
       its error half is reported as the same "E" every other failure here
       is, matching assert_codegen_prog's marker (it never inspects error
       TEXT, only the oracle's rc vs this driver's). */
    "#ifndef VELO_CG_MAIN_ERRUNION\n"
    "#define VELO_CG_MAIN_ERRUNION 0\n"
    "#endif\n"
    "velo_error_code_t velo_cg_run_task(velo_task_header_t *task);\n"
    "int main(int argc, char **argv) {\n"
    /* Same twin fix as tests/system/codegen_driver.c (gitea #127 review
       Should-fix): this driver is its own process entry point, so a socket
       case pinning "a write after the peer closed becomes an error VALUE"
       needs this driver to ignore SIGPIPE too, or it dies here regardless of
       src/velo/main.c's fix. Windows has no SIGPIPE. */
    "#if !defined(_WIN32)\n"
    "    signal(SIGPIPE, SIG_IGN);\n"
    "#endif\n"
    "    velo_os_set_args(argc > 0 ? argc - 1 : 0, argc > 0 ? argv + 1 : "
    "NULL);\n"
    "    velo_user_main___I___task_t *t = calloc(1, sizeof *t);\n"
    "    if (t == NULL) { printf(\"E\\n\"); return 0; }\n"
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
    /* A DEADLOCK (gitea #482): the run reported it and drained the tree;
       the entry never finished, so the oracle's rc is the same "E". */
    "#if defined(VELO_CG_MAIN_SUBPROCESS)\n"
    "    velo_launcher_request();\n"
    "#endif\n"
    "    if (velo_cg_run_task(hdr) == VELO_ERROR_LANG_DEADLOCK) {\n"
    "        printf(\"E\\n\");\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    /* CHECKED BEFORE VELO_CG_MAIN_FALLIBLE below (review Blocker, gitea
       #125) — see tests/system/codegen_driver.c's twin fix for the full
       reasoning: a `__str__` faulting while rendering the error half
       degrades to the opaque form and clears velo__status, but this driver
       does not rely on that ordering either. */
    "#if VELO_CG_MAIN_ERRUNION\n"
    "    if (t->velo__err_msg != NULL) {\n"
    "        printf(\"E\\n\");\n"
    /* HEAP-owned (emit_main_error_render), not arena-owned, so freeing it is
       this driver's job, not the task's own teardown's — see
       tests/system/codegen_driver.c's twin fix (ASan LeakSanitizer
       measured), including the "__str__ itself faulted" case, which still
       leaves a fully-built opaque message to free here. */
    "        free(t->velo__err_msg);\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    /* The render ran out of memory (gitea #663): still the error half, as
       tests/system/codegen_driver.c's twin arm reports it. */
    "    if (t->velo__result.velo__is_err\n"
    "#if VELO_CG_MAIN_FALLIBLE\n"
    "        && t->velo__status == VELO_SUCCESS\n"
    "#endif\n"
    "    ) {\n"
    "        printf(\"E\\n\");\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    "#define VELO_CG_MAIN_VAL (t->velo__result.velo__ok)\n"
    "#else\n"
    "#define VELO_CG_MAIN_VAL (t->velo__result)\n"
    "#endif\n"
    "#if VELO_CG_MAIN_FALLIBLE\n"
    /* A native task that faulted (e.g. division by zero) latches its error into
       velo__status; surface it as the same "E" the oracle prints. */
    "    if (t->velo__status != VELO_SUCCESS) {\n"
    "        printf(\"E\\n\");\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    "#endif\n"
    "#if VELO_CG_MAIN_KIND == 'F'\n"
    "    printf(\"F %a\\n\", VELO_CG_MAIN_VAL);\n"
    "#elif VELO_CG_MAIN_KIND == 'B'\n"
    "    printf(\"B %d\\n\", VELO_CG_MAIN_VAL ? 1 : 0);\n"
    "#elif VELO_CG_MAIN_KIND == 'N'\n"
    /* a None/result-less main: no velo__result field to read */
    "    printf(\"N\\n\");\n"
    "#else\n"
    "    printf(\"I %lld\\n\", (long long)VELO_CG_MAIN_VAL);\n"
    "#endif\n"
    "    velo_task_destroy(hdr);\n"
    "    return 0;\n"
    "}\n";

/* A driver that CANCELS the generated owner mid-flight — the only way to
 * observe what the terminate-phase join actually does.
 *
 * An emission test can pin the shape of cleanup; it cannot pin that cleanup
 * cancels and JOINS. That needs a running program and an external
 * VELO_TASK_SIGNAL_TERMINATE, which the ordinary driver cannot deliver:
 * velo_cg_run_task builds its own one-core engine, queues exactly one task and
 * blocks until the engine drains, and the private sync.h a driver would need to
 * rebuild that engine itself is not on the include path.
 *
 * So the KILLER is the seed task instead of `main`. On its first slice it
 * queues `main` onto its own scheduler (velo_scheduler_self), sleeps, then
 * signals it. The owner's registry id is velo__nursery.owner_id — velo_nursery_
 * init registers the owner — and this driver is appended to the SAME
 * translation unit as the generated code, so the struct is in scope.
 *
 * The observable is a print marker placed AFTER the child's park. A cancelled
 * child runs its body up to the park and then resumes at its terminate label,
 * so a marker past that point is ABSENT when the owner cancels and PRESENT when
 * it abandons — but a marker BEFORE the park fires either way. Wall-clock
 * separates them too (~0.05 s vs the full child sleep), but the marker is
 * deterministic and the clock is not. */
const char *const SIGNAL_DRIVER =
    "\n#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include \"velo/scheduler.h\"\n"
    "#include \"velo/task.h\"\n"
    "#include \"velo/task_pipeline.h\"\n"
    "#include \"velo/timer.h\"\n"
    "velo_error_code_t velo_cg_run_task(velo_task_header_t *task);\n"
    /* GENEROUS HEADROOM, deliberately: the signal must land while the children
       are still outstanding, so the fixture's child sleep is ~40x this. The
       test asserts CANCELLATION, not a race — narrowing the gap converts a real
       failure into a flake, so widen the child's sleep, never shrink this. */
    "#define VELO_CG_SIGNAL_MS 50\n"
    "static velo_user_main___I___task_t *g_owner;\n"
    "static velo_task_header_t *g_owner_hdr;\n"
    "typedef struct { velo_task_header_t header; } cgtest_killer_t;\n"
    "static velo_task_status_t cgtest_killer_run(velo_task_header_t *self) {\n"
    "    switch (self->sched_state) {\n"
    "    case VELO_TASK_STATUS_INFO: return VELO_TASK_STATUS_SUCCESS;\n"
    "    case VELO_TASK_STATUS_INIT:\n"
    "    case VELO_TASK_STATUS_READY: break;\n"
    "    case VELO_TASK_STATUS_TERMINATING: goto terminate;\n"
    "    default: return VELO_TASK_STATUS_FAILURE;\n"
    "    }\n"
    "    if (self->user_state == 1) { goto fire; }\n"
    "    velo_scheduler_queue_task(velo_scheduler_self(), g_owner_hdr);\n"
    "    self->user_state = 1;\n"
    "    return velo_task_sleep_ms(self, VELO_CG_SIGNAL_MS);\n"
    "fire:\n"
    /* Report a signal that never landed. Without this, an owner_id still 0
       (nursery_init not yet run) or a rejected signal produces the SAME output
       as a working cancel that was ignored — and the test would then blame the
       owner for abandoning children nobody ever cancelled. */
    /* [0] — the emitted struct carries ONE NURSERY SLOT PER LEXICAL `with
       Domain()` NESTING LEVEL since #60 slice 4c, always an array even at
       depth 1.
       This driver is NOT depth-limited by that [0], which is why the nested
       fixture reuses it unchanged: every slot shares ONE acquired registration
       index (slice 4a plus the #62 refcount), so slot 0's owner_id addresses
       the task whichever scope it is parked in. */
    "    if ((int)g_owner->velo__nursery[0].owner_id <= 0 ||\n"
    "        !velo_task_signal((int)g_owner->velo__nursery[0].owner_id,\n"
    "                          VELO_TASK_SIGNAL_TERMINATE)) {\n"
    "        printf(\"NOSIG\\n\");\n"
    "    }\n"
    "terminate:\n"
    "    return VELO_TASK_STATUS_SUCCESS;\n"
    "}\n"
    "int main(void) {\n"
    "    velo_user_main___I___task_t *t = calloc(1, sizeof *t);\n"
    "    cgtest_killer_t *k = calloc(1, sizeof *k);\n"
    "    if (t == NULL || k == NULL) { printf(\"E\\n\"); return 0; }\n"
    "    velo_messaging_task_header_init(&t->velo__header, 'U', "
    "velo_user_main___I___run);\n"
    "    g_owner = t;\n"
    "    g_owner_hdr = &t->velo__header.base;\n"
    "    g_owner_hdr->sched_state = VELO_TASK_STATUS_READY;\n"
    "    velo_task_header_init(&k->header, 'K', cgtest_killer_run);\n"
    "    k->header.sched_state = VELO_TASK_STATUS_READY;\n"
    "    velo_cg_run_task(&k->header);\n"
    "    printf(\"DONE\\n\");\n"
    "    velo_task_destroy(&k->header);\n"
    "    velo_task_destroy(g_owner_hdr);\n"
    "    return 0;\n"
    "}\n";

/* A driver that reports WHERE the generated program faulted (T2b), not what it
 * returned — the native half of the fault-position pin.
 *
 * It has to be its own driver rather than an addition to DRIVER: every existing
 * case asserts the exact stdout of a faulting program is `E`, so printing a
 * position there would rewrite ~25 expectations into a shape that pins the
 * position nowhere.
 *
 * `P <line> <col> <path>` on success at reporting, `-` for a path the emitter
 * had none for, and `OK` when main did NOT fault — which makes a case that
 * stopped faulting fail loudly instead of silently pinning nothing. */
const char *const POSITION_DRIVER =
    "\n#include <stdint.h>\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include \"velo/task.h\"\n"
    "#ifndef VELO_CG_MAIN_MESSAGING\n"
    "#define VELO_CG_MAIN_MESSAGING 0\n"
    "#endif\n"
    "velo_error_code_t velo_cg_run_task(velo_task_header_t *task);\n"
    "#if VELO_CG_MAIN_FALLIBLE\n"
    "#include \"velo/lang/cgrt.h\"\n"
    "const velo_cg_site_t *velo_cg_fault_site(int32_t index);\n"
    "#endif\n"
    "int main(void) {\n"
    "    velo_user_main___I___task_t *t = calloc(1, sizeof *t);\n"
    "    if (t == NULL) { printf(\"E\\n\"); return 0; }\n"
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
    "    velo_cg_run_task(hdr);\n"
    "#if VELO_CG_MAIN_FALLIBLE\n"
    "    if (t->velo__status != VELO_SUCCESS) {\n"
    "        const velo_cg_site_t *s = "
    "velo_cg_fault_site(t->velo__fault_site);\n"
    "        printf(\"P %u %u %s\\n\", s->line, s->col,\n"
    "               s->path != NULL ? s->path : \"-\");\n"
    "        printf(\"M %s\\n\", t->velo__fault_msg != NULL ? "
    "t->velo__fault_msg : \"-\");\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    "#endif\n"
    "    printf(\"OK\\n\");\n"
    "    velo_task_destroy(hdr);\n"
    "    return 0;\n"
    "}\n";

/* A driver that reports WHICH ERROR CODE the generated program latched — the
 * native half of a code-agreement pin (gitea #50 D1).
 *
 * Its own driver for POSITION_DRIVER's reason: every other harness here
 * FLATTENS the code (the parity driver prints `E`, POSITION_DRIVER prints only
 * the site), so a backend that faulted with the wrong code passes all of them.
 *
 * `S <code>` when main faulted, `OK` when it did not — so a case that stopped
 * faulting fails loudly rather than pinning nothing. */
const char *const STATUS_DRIVER =
    "\n#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "#include \"velo/task.h\"\n"
    "#ifndef VELO_CG_MAIN_MESSAGING\n"
    "#define VELO_CG_MAIN_MESSAGING 0\n"
    "#endif\n"
    "velo_error_code_t velo_cg_run_task(velo_task_header_t *task);\n"
    "int main(void) {\n"
    "    velo_user_main___I___task_t *t = calloc(1, sizeof *t);\n"
    "    if (t == NULL) { printf(\"E\\n\"); return 0; }\n"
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
    "    velo_cg_run_task(hdr);\n"
    "#if VELO_CG_MAIN_FALLIBLE\n"
    "    if (t->velo__status != VELO_SUCCESS) {\n"
    "        printf(\"S %d\\n\", (int)t->velo__status);\n"
    "        velo_task_destroy(hdr);\n"
    "        return 0;\n"
    "    }\n"
    "#endif\n"
    "    printf(\"OK\\n\");\n"
    "    velo_task_destroy(hdr);\n"
    "    return 0;\n"
    "}\n";

/* Generate C for @p prog + the driver, compile it, run it, and copy its WHOLE
 * stdout into @p line — any print() output precedes the driver's result line,
 * and a print program is verified against the full stream. Fails the test on a
 * codegen or compile error. */
/* NOTE on libraries: this links `-lm -lpthread` and nothing else, unlike the
 * four harnesses in tools/ and tests/system/, which ask `velo --link-libs`
 * what each program needs. That is correct TODAY only because no case in
 * tests/lang_cases/ binds a library beyond libm — the first one that does will
 * fail here with a missing symbol, which reads like an emitter regression and
 * is not. Add the same seam then. (bench/bench_lang_eval.c links the same way,
 * for the same reason.) */
/* THE ABSOLUTE EXPECTATION HANDOFF (gitea #127 / C16), the g_cg_argv pattern
 * again and for the same reason: assert_codegen_prog is the ONE place that runs
 * the VM oracle, and a case that wants an absolute answer as well as the
 * differential must not run it a SECOND time to get one. Most cases can
 * (assert_codegen_value does exactly that), but a case that binds a TCP port
 * cannot run twice in one process without depending on SO_REUSEADDR and on
 * nothing else having taken the port in between.
 *
 * Why an absolute answer is needed at all is bits.velo's note: `assert_codegen`
 * compares the two backends to each other, so it is blind by construction to a
 * wrong answer they SHARE -- and the whole `tls` surface is one shared C core
 * read by both. Set through assert_codegen_args_value / _loaded_args_value,
 * cleared by assert_codegen_prog itself. */
bool g_cg_expect_set = false;
int64_t g_cg_expect = 0;

void
codegen_compile_run_driver(const velo_ast_node_t *prog, const char *driver,
                           char *line, size_t cap)
{
    char cpath[CG_PATH_MAX];
    FILE *cf = cg_temp_file(cpath, sizeof cpath, ".c");

    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        (void)remove(cpath);
        TEST_FAIL_MESSAGE(diag.msg); /* every curated case must be supported */
    }
    fputs(driver, cf);
    fclose(cf);

    char exe[CG_PATH_MAX + 8];
    snprintf(exe, sizeof exe, "%s" CG_EXE_SUFFIX, cpath);
    char cmd[2048];
    /* The flags are cg_cflags() — tools/codegen_parity.cflags, the same set
       the parity scripts and `velo --emit-c --check` use, with
       -pedantic-errors (the emitted C must be ISO C11,
       not GNU C11) and the fatal -Wall/-Wextra classes all coming from there.
       Nothing about the compile line is spelled here any more, which is the
       point: a class this harness cannot see is a class its pins cannot
       assert. */
    int cmdn = cg_compile_cmd(cmd, sizeof cmd, cpath, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    if (crc != 0) {
        cg_remove_build(cpath, exe);
        TEST_FAIL_MESSAGE("generated C failed to compile");
    }

    /* stdin comes from /dev/null EXPLICITLY: a stdin-reading case that
     * inherits the harness's stdin blocks forever when that stdin is a
     * never-EOF pipe (an agent shell wedged three runs this way). lines()
     * on EOF is the behavior the stdin case pins. */
    char runcmd[CG_PATH_MAX + 512];
    int rn = snprintf(runcmd, sizeof runcmd, "\"%s\"", exe);
    /* The words the ORACLE was given, handed to the compiled binary the only
     * way a process can receive them — on its command line, which is exactly
     * the difference the two sides must agree across (the VM reads a recording
     * the harness made; the binary reads one its own driver makes from argv).
     * A same-source comparison would prove nothing here. */
    for (int ai = 0; ai < g_cg_argc && rn > 0 && (size_t)rn < sizeof runcmd;
         ai++) {
        rn += snprintf(runcmd + rn, sizeof runcmd - (size_t)rn, " \"%s\"",
                       g_cg_argv[ai]);
    }
    TEST_ASSERT_TRUE_MESSAGE(rn > 0 && (size_t)rn < sizeof runcmd,
                             "run command truncated");
    rn += snprintf(runcmd + rn, sizeof runcmd - (size_t)rn, " < " CG_DEVNULL);
    TEST_ASSERT_TRUE_MESSAGE(rn > 0 && (size_t)rn < sizeof runcmd,
                             "run command truncated");
    FILE *p = cg_popen(runcmd);
    TEST_ASSERT_NOT_NULL(p);
    /* Read the WHOLE stdout: any print() output precedes the driver's result
     * line, and a print program is verified by comparing the full stream. */
    size_t total = 0;
    bool overflow = false;
    char buf[256];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof buf, p)) > 0) {
        size_t room = total < cap ? cap - 1 - total : 0;
        size_t take = nr < room ? nr : room;
        memcpy(line + total, buf, take);
        total += take;
        overflow = overflow || take < nr;
    }
    if (total >= cap) {
        total =
            cap - 1; /* unreachable (room caps the loop); analyzer-visible */
    }
    line[total] = '\0';
    int st = cg_pclose(p);
    /* gitea #592: a stdout longer than the caller's buffer is a LOUD failure
     * naming the cap, never a silently cut string that then reads as a
     * mismatch with the oracle. */
    if (overflow) {
        cg_remove_build(cpath, exe);
        char why[128];
        snprintf(why, sizeof why,
                 "generated program's stdout exceeds the %zu-byte capture "
                 "buffer; grow the caller's cap",
                 cap - 1);
        TEST_FAIL_MESSAGE(why);
    }
    /* A sanitizer abort in the child skips the stdio flush, so the pipe
     * yields NOTHING and the mismatch reads like a codegen bug ("Was ''").
     * Name the real class in the compared string — only for the empty-
     * output shape, so no legitimately-passing case is touched.
     * cg_cage's memory limit produces the IDENTICAL shape (measured: a
     * generated program that loops on malloc dies at the cap with an empty
     * pipe), and it is the likelier of the two on an UNinstrumented build,
     * so it is named first. */
    if (st != 0 && total == 0) {
        snprintf(line, cap,
                 "[child exited non-zero (status %d) with no output — hit "
                 "cg_cage's memory cap, or a sanitizer abort?]",
                 st);
    }
    cg_remove_build(cpath, exe);
}

static void
codegen_compile_run(const velo_ast_node_t *prog, char *line, size_t cap)
{
    codegen_compile_run_driver(prog, DRIVER, line, cap);
}

/* Emit @p prog's C plus @p driver and build it exactly as
 * codegen_compile_run_driver does, EXPECTING the C compiler to REFUSE it: the
 * emission itself must succeed, the build must fail, and the compiler's whole
 * output lands in @p out (NUL-terminated, cut at @p cap). For
 * a refusal the emitted C carries on purpose -- an `@extern` layout
 * `_Static_assert` (gitea #569 S3) -- which parity can only report as rc 4. */
void
codegen_compile_expect_fail(const velo_ast_node_t *prog, const char *driver,
                            char *out, size_t cap)
{
    char cpath[CG_PATH_MAX];
    FILE *cf = cg_temp_file(cpath, sizeof cpath, ".c");
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        (void)remove(cpath);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(driver, cf);
    fclose(cf);
    char exe[CG_PATH_MAX + 8];
    snprintf(exe, sizeof exe, "%s" CG_EXE_SUFFIX, cpath);
    char cmd[2048];
    int cmdn = cg_compile_cmd(cmd, sizeof cmd, cpath, exe);
    CG_CMD_FITS(cmdn, cmd);
    FILE *p = cg_popen(cmd);
    TEST_ASSERT_NOT_NULL(p);
    size_t total = 0;
    char buf[256];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof buf, p)) > 0) {
        size_t room = total < cap ? cap - 1 - total : 0;
        size_t take = nr < room ? nr : room;
        memcpy(out + total, buf, take);
        total += take;
    }
    out[total < cap ? total : cap - 1] = '\0';
    int st = cg_pclose(p);
    cg_remove_build(cpath, exe);
    TEST_ASSERT_TRUE_MESSAGE(st != 0, "the generated C compiled; expected the "
                                      "C compiler to refuse it");
}

/* Count occurrences of `needle` in the NUL-terminated buffer `hay` — used by
 * gitea #134's stderr-count pin, below. */
int
count_occurrences(const char *hay, const char *needle)
{
    int n = 0;
    size_t nlen = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        n++;
        p += nlen;
    }
    return n;
}

/* Compile+run @p prog's generated C exactly like codegen_compile_run, but
 * capture its STDERR into @p err (capacity @p errcap) rather than letting it
 * escape to the harness's own — the codegen_compile_run family ignores a
 * child's stderr entirely (it ONLY threads stdout through the pipe), which is
 * fine for every case that never faults but useless for gitea #134's "the
 * faulted child's CRITICAL line appears exactly once" pin (b). Redirected to
 * a temp FILE rather than merged with stdout (`2>&1`), so this stays usable
 * even on a case whose program also prints — the two streams are never
 * conflated here. */
void
codegen_compile_run_capture_stderr(const velo_ast_node_t *prog, char *err,
                                   size_t errcap)
{
    char cpath[CG_PATH_MAX];
    FILE *cf = cg_temp_file(cpath, sizeof cpath, ".c");

    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        (void)remove(cpath);
        TEST_FAIL_MESSAGE(diag.msg); /* every curated case must be supported */
    }
    /* DRIVER's own main() never configures the log module — g_velo_log_stream
     * (src/velo/utils/log.c) starts NULL and stays NULL until something calls
     * velo_log_set_destination, which only the real `velo` executable's
     * cli.c/main.c ever does; a bare velo_cg_run_task call never reaches that
     * seam. Without it every VELO_CRITICAL is a silent no-op (velo_log_output
     * returns immediately on a NULL stream) — measured: the "Exception caught
     * in task type" line this pin exists to count is simply never printed.
     * Rename DRIVER's `main` via the preprocessor (plain, portable object-like
     * macro substitution — no GNU extension, stays ISO C11 under
     * -pedantic-errors) and supply a real `main` that turns logging on FIRST,
     * so this stays a black-box wrapper around the shared DRIVER text rather
     * than a modified copy of it. */
    fputs("#include \"velo/utils/log.h\"\n"
          "#define main velo_cf134_orig_main\n",
          cf);
    fputs(DRIVER, cf);
    fputs("#undef main\n"
          "int main(int argc, char **argv) {\n"
          "    velo_log_set_destination(\"stderr\");\n"
          "    velo_log_set_level_from_string(\"debug\");\n"
          "    return velo_cf134_orig_main(argc, argv);\n"
          "}\n",
          cf);
    fclose(cf);

    char exe[CG_PATH_MAX + 8];
    snprintf(exe, sizeof exe, "%s" CG_EXE_SUFFIX, cpath);
    char cmd[2048];
    int cmdn = cg_compile_cmd(cmd, sizeof cmd, cpath, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    if (crc != 0) {
        cg_remove_build(cpath, exe);
        TEST_FAIL_MESSAGE("generated C failed to compile");
    }

    char errpath[CG_PATH_MAX];
    fclose(cg_temp_file(errpath, sizeof errpath, ".err"));

    char runcmd[2 * CG_PATH_MAX + 64];
    int rn = snprintf(runcmd, sizeof runcmd, "\"%s\" < " CG_DEVNULL " 2>\"%s\"",
                      exe, errpath);
    TEST_ASSERT_TRUE_MESSAGE(rn > 0 && (size_t)rn < sizeof runcmd,
                             "run command truncated");
    FILE *p = cg_popen(runcmd);
    TEST_ASSERT_NOT_NULL(p);
    /* stdout is not this helper's business — drain and discard it so the
     * child never blocks writing to a full pipe. */
    char buf[256];
    while (fread(buf, 1, sizeof buf, p) > 0) {
    }
    (void)cg_pclose(p);

    FILE *ef = fopen(errpath, "r");
    TEST_ASSERT_NOT_NULL(ef);
    size_t elen = fread(err, 1, errcap - 1, ef);
    err[elen] = '\0';
    fclose(ef);
    (void)remove(errpath);
    cg_remove_build(cpath, exe);
}

/* Gitea #134 pin (b): assert @p name's faulted child logs the scheduler's
 * "Exception caught in task type" line (scheduler.c's terminal switch; a DEBUG
 * line for a language fault since gitea #590, so both runs log at the debug
 * level) EXACTLY @p expect times on BOTH backends — never zero (containment
 * must not swallow the fault's own log line, DEC-CF-4: the runtime's
 * existing terminal line IS the log, no second one) and never more than the
 * number of children that actually faulted (a regression that still
 * CANCELS/re-raises around an isolated scope would print a DIFFERENT count:
 * a cancelled sibling reports DONE, never FAIL, so it never adds a line, but
 * a wrongly-latched-and-re-raised scope fault is observed as a mismatch
 * against the child-fault count this pin fixes). Loads the case the way
 * assert_codegen_value does — velo_case + lex + parse, not through
 * velo_case_load, whose merged program answers for a different `main`. */
static void
stderr_count_impl(const char *name, int expect, const char *needle,
                  bool frame_checks)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    velo_scheduler_reset_ids();
    /* g_velo_log_stream (src/velo/utils/log.c) is NULL until something calls
     * velo_log_set_destination — only cli.c/main.c ever does, and this unit
     * test binary never runs that path, so every VELO_CRITICAL the VM's own
     * run would otherwise print is a silent no-op without this. Idempotent
     * to call more than once, and process-global by design (matches every
     * other test in this binary, none of which cares about log output). */
    velo_log_set_destination("stderr");
    /* A faulted child's terminal line is a DEBUG line since gitea #590 (the
     * language layer reports the fault itself; only a real crash is
     * CRITICAL), so the count needs the debug level on BOTH backends. The
     * level is process-global: restored below. */
    velo_log_set_level_from_string("debug");
    /* VM: capture stderr the same way assert_codegen_prog captures the VM's
     * STDOUT — dup/redirect-to-a-tmpfile/restore around the run. */
    char vm_err[4096] = {0};
    fflush(stderr);
    int saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stderr));
    TEST_ASSERT_TRUE(saved_fd >= 0);
    FILE *etmp = tmpfile();
    TEST_ASSERT_NOT_NULL(etmp);
    TEST_ASSERT_TRUE(
        VELO_TEST_DUP2(VELO_TEST_FILENO(etmp), VELO_TEST_FILENO(stderr)) >= 0);
    velo_lang_cell_t v = velo_lang_cell_none();
    (void)velo_lang_run_vm(prog, "main", &v, NULL, NULL);
    fflush(stderr);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stderr)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(saved_fd) == 0);
    TEST_ASSERT_TRUE(fseek(etmp, 0, SEEK_SET) == 0);
    size_t elen = fread(vm_err, 1, sizeof vm_err - 1, etmp);
    vm_err[elen] = '\0';
    fclose(etmp);

    char native_err[4096] = {0};
    codegen_compile_run_capture_stderr(prog, native_err, sizeof native_err);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);

    velo_log_set_level_from_string("info");
    if (frame_checks && expect > 0) {
        /* The native child raises its code and text into the frame (gitea
         * #590): a DEBUG line with the language-fault code, never CRIT. */
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(native_err, "[DEBUG]"), name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(native_err, "Error 1304"), name);
        TEST_ASSERT_NULL_MESSAGE(strstr(native_err, "[CRIT]"), name);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect, count_occurrences(vm_err, needle),
                                  name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect, count_occurrences(native_err, needle),
                                  name);
}

void
assert_codegen_stderr_count(const char *name, int expect)
{
    stderr_count_impl(name, expect, "Exception caught in task type", true);
}

/* @p needle occurs exactly @p expect times in the stderr of @p name's
 * program on BOTH backends, whatever else either prints there or however it
 * ends (a latched write error's log line, gitea #1506 F5b). */
void
assert_codegen_stderr_needle_count(const char *name, const char *needle,
                                   int expect)
{
    stderr_count_impl(name, expect, needle, false);
}

/* gitea #590: a fault CONTAINED by an isolate=True scope has no other report,
 * so the nursery's credit logs one WARNING ("contained child fault: ...") on
 * BOTH backends -- visible at the default level -- and a handled fault logs
 * none (@p expect 0). */
void
assert_codegen_contained_warning_count(const char *name, int expect)
{
    stderr_count_impl(name, expect, "contained child fault", false);
}

/* Keep only @p in's lines that start with `velo: ` (the fault renderer's
 * lines), dropping log lines and anything else a run printed to stderr.
 * Returns a heap string the caller frees. */
static char *
keep_velo_lines(const char *in)
{
    char *buf = NULL;
    size_t blen = 0;
    FILE *m = velo_open_memstream(&buf, &blen);
    TEST_ASSERT_NOT_NULL(m);
    size_t total = strlen(in);
    for (size_t at = 0; at < total;) {
        size_t len = strcspn(in + at, "\n");
        if (at + len < total) {
            len++; /* keep the newline */
        }
        if (strncmp(in + at, "velo: ", 6) == 0) {
            fwrite(in + at, 1, len, m);
        }
        at += len;
    }
    velo_close_memstream(m, &buf, &blen);
    TEST_ASSERT_NOT_NULL(buf);
    return buf;
}

/* Gitea #544 S5 (DEC-544-5): assert the `velo:` fault lines @p name's run
 * prints to stderr BEFORE main's own fault report -- one per explicit await
 * that observed a faulted child, the child's own line -- are exactly
 * @p want on BOTH backends. An ABSOLUTE expectation, never only VM-vs-native
 * (a shared wrong answer is the class parity cannot see, design §3.4).
 * @p want is `L:C: msg` per line; the path is the case file's, and each line
 * is spelled `velo: <path>:L:C: runtime error: msg` here. Main's own line is
 * not part of it: that is assert_fault_position's pin (the VM prints it from
 * its diagnostic, native through the driver). Loaded through velo_case_load
 * so both backends name the case's file. */
void
assert_child_fault_lines(const char *name, const char *want)
{
    char path[VELO_CASE_TMP_MAX];
    int pn = snprintf(path, sizeof path, "velo_case_codegen_%s.velo", name);
    TEST_ASSERT_TRUE_MESSAGE(pn > 0 && pn < (int)sizeof path, name);
    char expected[2048] = {0};
    size_t en = 0;
    for (const char *ln = want; *ln != '\0';) {
        const char *nl = strchr(ln, '\n');
        size_t len = nl != NULL ? (size_t)(nl - ln) : strlen(ln);
        const char *colon = memchr(ln, ':', len);
        TEST_ASSERT_NOT_NULL_MESSAGE(colon, "want line needs L:C: msg");
        const char *colon2 =
            memchr(colon + 1, ':', len - (size_t)(colon - ln) - 1);
        TEST_ASSERT_NOT_NULL_MESSAGE(colon2, "want line needs L:C: msg");
        int w = snprintf(expected + en, sizeof expected - en,
                         "velo: %s:%.*s: runtime error:%.*s\n", path,
                         (int)(colon2 - ln), ln,
                         (int)(len - (size_t)(colon2 - ln) - 1), colon2 + 1);
        TEST_ASSERT_TRUE_MESSAGE(w > 0 && (size_t)w < sizeof expected - en,
                                 name);
        en += (size_t)w;
        ln += len + (nl != NULL ? 1 : 0);
    }

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);

    velo_scheduler_reset_ids();
    char vm_err[4096] = {0};
    fflush(stderr);
    int saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stderr));
    TEST_ASSERT_TRUE(saved_fd >= 0);
    FILE *etmp = tmpfile();
    TEST_ASSERT_NOT_NULL(etmp);
    TEST_ASSERT_TRUE(
        VELO_TEST_DUP2(VELO_TEST_FILENO(etmp), VELO_TEST_FILENO(stderr)) >= 0);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    fflush(stderr);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stderr)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(saved_fd) == 0);
    TEST_ASSERT_TRUE(fseek(etmp, 0, SEEK_SET) == 0);
    size_t elen = fread(vm_err, 1, sizeof vm_err - 1, etmp);
    vm_err[elen] = '\0';
    fclose(etmp);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc,
                                      "the case no longer faults on the VM");

    char native_err[4096] = {0};
    codegen_compile_run_capture_stderr(loaded.merged, native_err,
                                       sizeof native_err);
    velo_lang_loaded_free(&loaded);

    char *got = keep_velo_lines(vm_err);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, got, "VM child fault lines");
    free(got);
    got = keep_velo_lines(native_err);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, got, "native child fault lines");
    free(got);
}

/* @p in without the runtime's own log lines (`[YYYY-MM-DD ...] [LEVEL] ...`,
 * which the native capture turns on): what the program itself wrote to
 * stderr. Returns a heap string the caller frees. */
static char *
drop_runtime_log_lines(const char *in)
{
    char *buf = NULL;
    size_t blen = 0;
    FILE *m = velo_open_memstream(&buf, &blen);
    TEST_ASSERT_NOT_NULL(m);
    size_t total = strlen(in);
    for (size_t at = 0; at < total;) {
        size_t len = strcspn(in + at, "\n");
        if (at + len < total) {
            len++; /* keep the newline */
        }
        const char *ln = in + at;
        bool runtime = len > 1 && ln[0] == '[' && isdigit((unsigned char)ln[1]);
        if (!runtime) {
            fwrite(ln, 1, len, m);
        }
        at += len;
    }
    velo_close_memstream(m, &buf, &blen);
    TEST_ASSERT_NOT_NULL(buf);
    return buf;
}

/* Pin a fault that ends a native process at its site, with no latch for the
 * driver to read (the recursion guard's fatal form, velo_lang_call_depth_end):
 * the VM faults at @p needle's position (its only occurrence in the case)
 * with message @p msg, and the native run's stderr holds exactly one fault
 * line, that same `velo: <path>:L:C: runtime error: <msg>`. Stdout and status
 * are assert_codegen's to pin. */
void
assert_codegen_exit_fault_line(const char *name, const char *needle,
                               const char *msg)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    const char *at = strstr(src, needle);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, "the source no longer holds the needle");
    TEST_ASSERT_NULL_MESSAGE(strstr(at + strlen(needle), needle),
                             "more than one candidate site in the source");
    unsigned line = 1;
    unsigned col = 1;
    for (const char *q = src; q < at; q++) {
        if (*q == '\n') {
            line++;
            col = 1;
        } else {
            col++;
        }
    }
    free(src);
    /* The VM prints no line of its own for main's fault (the driver does), so
     * its half is the diagnostic, read through the same run below. */
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        "the case no longer faults on the VM");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(line, diag.line, name);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(col, diag.col, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(msg, diag.msg, name);

    char native_err[4096] = {0};
    codegen_compile_run_capture_stderr(loaded.merged, native_err,
                                       sizeof native_err);
    velo_lang_loaded_free(&loaded);
    char path[VELO_CASE_TMP_MAX];
    int pn = snprintf(path, sizeof path, "velo_case_codegen_%s.velo", name);
    TEST_ASSERT_TRUE_MESSAGE(pn > 0 && pn < (int)sizeof path, name);
    char expected[VELO_CASE_TMP_MAX + 600];
    snprintf(expected, sizeof expected, "velo: %s:%u:%u: runtime error: %s\n",
             path, line, col, msg);
    char *got = keep_velo_lines(native_err);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, got, "native fault line");
    free(got);
}

/* Assert the stderr @p name's program writes (the runtime's own log lines
 * left out) is EXACTLY @p want on BOTH backends: an absolute expectation, so a
 * renderer both backends share cannot agree with itself on a wrong line
 * (the `logging` module's records, gitea #1452). The VM run must succeed;
 * the native run's stdout and exit status are the system row's to pin
 * (codegen_parity.py's entry_err_cases). Loaded through velo_case_load, so the
 * case may import a stdlib module. */
void
assert_codegen_stderr_is(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);

    velo_scheduler_reset_ids();
    /* room for a whole 16 KiB `logging` record (docs/dos-census.md row L8) */
    static char vm_err[32768];
    memset(vm_err, 0, sizeof vm_err);
    fflush(stderr);
    int saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stderr));
    TEST_ASSERT_TRUE(saved_fd >= 0);
    FILE *etmp = tmpfile();
    TEST_ASSERT_NOT_NULL(etmp);
    TEST_ASSERT_TRUE(
        VELO_TEST_DUP2(VELO_TEST_FILENO(etmp), VELO_TEST_FILENO(stderr)) >= 0);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    fflush(stderr);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stderr)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(saved_fd) == 0);
    TEST_ASSERT_TRUE(fseek(etmp, 0, SEEK_SET) == 0);
    size_t elen = fread(vm_err, 1, sizeof vm_err - 1, etmp);
    vm_err[elen] = '\0';
    fclose(etmp);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);

    static char native_err[32768];
    memset(native_err, 0, sizeof native_err);
    codegen_compile_run_capture_stderr(loaded.merged, native_err,
                                       sizeof native_err);
    velo_lang_loaded_free(&loaded);

    char *got = drop_runtime_log_lines(vm_err);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, got, "VM stderr");
    free(got);
    got = drop_runtime_log_lines(native_err);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, got, "native stderr");
    free(got);
}

/* Run @p prog on the VM oracle, then codegen/compile/run it, and assert the two
 * agree (result code, any print() output, and the value on success). */
void
assert_codegen_prog(const velo_ast_node_t *prog, const char *name)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t ov = velo_lang_cell_none();

    /* The oracle's view of the command line (EMB5). UNCONDITIONAL, including
     * the NULL/0 default: a case that ran with arguments must not leave them
     * recorded for the next one, and resetting here — where the recording is
     * also made — means there is no second place that has to remember to. */
    velo_os_set_args(g_cg_argc, (char **)g_cg_argv);

    /* Capture the VM oracle's stdout (any print() output) so a print program
     * is verified end to end, not only by its result value. */
    fflush(stdout);
    int saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stdout));
    TEST_ASSERT_TRUE(saved_fd >= 0);
    /* The ORACLE runs under /dev/null stdin for the same reason the generated
     * program does (above): a stdin() case must read EOF, not park on an
     * inherited pipe. */
    int saved_in = VELO_TEST_DUP(VELO_TEST_FILENO(stdin));
    TEST_ASSERT_TRUE(saved_in >= 0);
#if defined(_WIN32)
    int devnull = _open(CG_DEVNULL, _O_RDONLY);
#else
    int devnull = open(CG_DEVNULL, O_RDONLY);
#endif
    TEST_ASSERT_TRUE(devnull >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(devnull, VELO_TEST_FILENO(stdin)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(devnull) == 0);
    FILE *otmp = tmpfile();
    TEST_ASSERT_NOT_NULL(otmp);
    TEST_ASSERT_TRUE(
        VELO_TEST_DUP2(VELO_TEST_FILENO(otmp), VELO_TEST_FILENO(stdout)) >= 0);
    velo_error_code_t orc = velo_lang_run_vm(prog, "main", &ov, NULL, NULL);
    fflush(stdout);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stdout)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(saved_fd) == 0);
    TEST_ASSERT_TRUE(VELO_TEST_DUP2(saved_in, VELO_TEST_FILENO(stdin)) >= 0);
    TEST_ASSERT_TRUE(VELO_TEST_CLOSE(saved_in) == 0);
    /* fseek, not rewind: rewind's only error channel is errno, which the next
     * call overwrites — the analyzer rightly objects. */
    /* The oracle's buffer GROWS to the whole stream (gitea #592: a fixed
     * 512 bytes silently cut a longer output into a misleading mismatch). */
    TEST_ASSERT_TRUE(fseek(otmp, 0, SEEK_END) == 0);
    long osz = ftell(otmp);
    TEST_ASSERT_TRUE(osz >= 0);
    TEST_ASSERT_TRUE(fseek(otmp, 0, SEEK_SET) == 0);
    char *oracle_out = malloc((size_t)osz + 1);
    TEST_ASSERT_NOT_NULL(oracle_out);
    size_t olen = fread(oracle_out, 1, (size_t)osz, otmp);
    TEST_ASSERT_EQUAL_size_t((size_t)osz, olen);
    oracle_out[olen] = '\0';
    fclose(otmp);

    if (g_cg_expect_out != NULL) {
        const char *want_out = g_cg_expect_out;
        g_cg_expect_out = NULL;
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want_out, oracle_out, name);
    }
    if (g_cg_expect_out_has != NULL) {
        const char *needle = g_cg_expect_out_has;
        g_cg_expect_out_has = NULL;
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(oracle_out, needle), name);
    }
    if (g_cg_expect_set) {
        /* The ABSOLUTE half, checked before the differential so a shared wrong
         * answer is reported as the wrong VALUE rather than as agreement. */
        int64_t want = g_cg_expect;
        g_cg_expect_set = false;
        g_cg_expect = 0;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, orc, name);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, ov.tag, name);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(want, ov.as.i, name);
    }

    /* The native capture is sized off the oracle's: its output, the marker,
     * and room for a native run that prints MORE than the oracle (that
     * mismatch must still read as a mismatch; past the room it fails loudly
     * naming the cap, codegen_compile_run_driver). */
    size_t line_cap = olen + 64 + 4096;
    char *line = malloc(line_cap);
    TEST_ASSERT_NOT_NULL(line);
    codegen_compile_run(prog, line, line_cap);

    /* The generated binary prints its print() output then the driver's result
     * marker (the native DRIVER's `I`/`F`/`B`/`N`/`E` format); expect the
     * oracle's output + that marker. %a round-trips a float exactly, so a plain
     * string compare holds. */
    char marker[64] = "E\n";
    if (orc == VELO_SUCCESS) {
        switch (ov.tag) {
        case VELO_LANG_INT:
            snprintf(marker, sizeof marker, "I %lld\n", (long long)ov.as.i);
            break;
        case VELO_LANG_BOOL:
            snprintf(marker, sizeof marker, "B %d\n", ov.as.b ? 1 : 0);
            break;
        case VELO_LANG_NONE:
            snprintf(marker, sizeof marker, "N\n");
            break;
        case VELO_LANG_FLOAT:
            snprintf(marker, sizeof marker, "F %a\n", ov.as.f);
            break;
        default:
            TEST_FAIL_MESSAGE("unexpected oracle result kind");
            break;
        }
    }
    size_t exp_cap = olen + sizeof marker;
    char *expected = malloc(exp_cap);
    TEST_ASSERT_NOT_NULL(expected);
    snprintf(expected, exp_cap, "%s%s", oracle_out, marker);
    free(oracle_out);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, line, name);
    free(expected);
    free(line);
}

/* Emit @p prog's C into @p buf (NUL-terminated, truncated at @p cap-1).
 *
 * For a test that must inspect the generated TEXT rather than the program's
 * answer. An emitted `#include` cannot be checked by compiling: a header the
 * detector should have named may arrive anyway through another include, so the
 * program builds and answers correctly either way. */
void
emit_c_text(const velo_ast_node_t *prog, char *buf, size_t cap)
{
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, sink, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(sink);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
    size_t n = fread(buf, 1, cap - 1, sink);
    buf[n] = '\0';
    fclose(sink);
    /* A silent truncation makes a later strstr assertion blame the wrong
     * thing (measured risk: the depth pin's fragment sits at ~33 KB of a
     * ~418 KB emission — a too-small cap would report the depth ceiling as
     * regressed). Fail on the truncation itself instead. */
    TEST_ASSERT_TRUE_MESSAGE(n < cap - 1,
                             "emit_c_text: buffer too small — emitted C was "
                             "truncated; grow the caller's cap");
}

/* gitea #663: a fallible main whose error-line render RAN OUT OF MEMORY
 * still reports its error half, as the VM's `#<TypeName>` fallback
 * (vm.c's lang_vm_render_main_error) -- never the OK half's print. No
 * program can make the render's allocation fail on demand, so this row
 * FORCES it: the emitted helper's sink is marked out-of-memory before the
 * walker writes (the state a failed grow leaves), and the program is linked
 * with the REAL driver, tests/system/codegen_driver.c, whose stderr line is
 * the pin. @p want is the whole expected stderr line. */
void
assert_main_error_render_oom(const char *name, const char *want)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char text[1 << 20];
    emit_c_text(prog, text, sizeof text);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);

    /* The one walker call inside the emitted velo__render_main_error. */
    static const char call[] = "    velo_lang_render_main_error(&velo__sink, ";
    char *at = strstr(text, call);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, "no main-error render call to force");
    TEST_ASSERT_NULL_MESSAGE(strstr(at + 1, call),
                             "two main-error render calls");

    char cpath[CG_PATH_MAX];
    FILE *cf = cg_temp_file(cpath, sizeof cpath, ".c");
    fwrite(text, 1, (size_t)(at - text), cf);
    fputs("    velo__sink.velo__oom = true; /* forced (gitea #663) */\n", cf);
    fputs(at, cf);
    FILE *drv = fopen(VELO_CG_INCLUDE "/../tests/system/codegen_driver.c", "r");
    TEST_ASSERT_NOT_NULL_MESSAGE(drv, "tests/system/codegen_driver.c");
    char buf[4096];
    /* Stop on the first short read: never read a stream already at EOF
     * (clang-analyzer's unix.Stream). */
    for (;;) {
        size_t nr = fread(buf, 1, sizeof buf, drv);
        fwrite(buf, 1, nr, cf);
        if (nr < sizeof buf) {
            break;
        }
    }
    fclose(drv);
    fclose(cf);

    char exe[CG_PATH_MAX + 8];
    snprintf(exe, sizeof exe, "%s" CG_EXE_SUFFIX, cpath);
    char cmd[2048];
    int cmdn = cg_compile_cmd(cmd, sizeof cmd, cpath, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    if (crc != 0) {
        cg_remove_build(cpath, exe);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc, "forced-OOM program did not compile");

    char errpath[CG_PATH_MAX];
    fclose(cg_temp_file(errpath, sizeof errpath, ".err"));
    char runcmd[2 * CG_PATH_MAX + 64];
    int rn = snprintf(runcmd, sizeof runcmd, "\"%s\" < " CG_DEVNULL " 2>\"%s\"",
                      exe, errpath);
    TEST_ASSERT_TRUE_MESSAGE(rn > 0 && (size_t)rn < sizeof runcmd,
                             "run command truncated");
    FILE *p = cg_popen(runcmd);
    TEST_ASSERT_NOT_NULL(p);
    char out[512] = {0};
    size_t ol = fread(out, 1, sizeof out - 1, p);
    out[ol] = '\0';
    int st = cg_pclose(p);
    char err[2048];
    FILE *ef = fopen(errpath, "r");
    TEST_ASSERT_NOT_NULL(ef);
    size_t el = fread(err, 1, sizeof err - 1, ef);
    err[el] = '\0';
    fclose(ef);
    (void)remove(errpath);
    cg_remove_build(cpath, exe);
    /* stdout holds no OK-half result line, and the run fails like any
     * error half (the driver exits 1). */
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", out, name);
    TEST_ASSERT_TRUE_MESSAGE(st != 0, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, want), err);
}

/* @ref assert_codegen_prog for a case parsed directly, taking the case GROUP
 * as well as the name. Almost every codegen pin lives in the `codegen` group
 * and goes through assert_codegen() below; this exists for a case whose home
 * is another group and which should NOT be copied here to get a native pin.
 * A second copy of the program would be free to drift from the first, and the
 * two pins would then quietly be testing different sources — the one thing a
 * differential test must not do. */
void
assert_codegen_in_group(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    /* Through the loader as an anonymous buffer, as the driver loads a file:
     * the program sees the prelude, and has no module path. */
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_load_source_diags(NULL, src, strlen(src),
                                                       &loaded, NULL, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    assert_codegen_prog(loaded.merged, name);
    velo_lang_loaded_free(&loaded);
}

/* The ordinary spelling: a pin whose case lives in the `codegen` group. */
void
assert_codegen(const char *name)
{
    assert_codegen_in_group("codegen", name);
}

/* assert_codegen for a case whose `main` takes the argument line (EMB5), run
 * with @p words on BOTH sides.
 *
 * The differential is the whole point and it is not free by construction here,
 * the way it is for an ordinary case: the two backends reach the same argument
 * line by genuinely different routes — the VM binds its entry frame's slot from
 * the harness's own velo_os_set_args recording, while the compiled binary's
 * driver builds its recording from the argv the shell hands it. A join rule
 * that differed between them (a separator, a dropped argv[0], an off-by-one)
 * shows up as a diff rather than as two copies of one mistake.
 *
 * Clears the handoff afterwards even though assert_codegen_prog re-installs it
 * every time: the cheap belt costs nothing and keeps the invariant readable at
 * the site that breaks it. */
void
assert_codegen_args(const char *name, char *const *words, int nwords)
{
    g_cg_argv = words;
    g_cg_argc = nwords;
    assert_codegen_in_group("codegen", name);
    g_cg_argv = NULL;
    g_cg_argc = 0;
}

/* @ref assert_codegen for an IMPORTING case run with @p words on both sides and
 * an ABSOLUTE expectation on the answer (gitea #127 / C16). The three
 * properties the `tls` cases need at once: the loader (so `from tls import ...`
 * resolves and both backends see one merged program), the argument line (the
 * certificate and key are arguments, DEC-CLS-4(b)) and an absolute value (a
 * shared C core means parity cannot catch a shared wrong answer -- bits.velo's
 * note).
 *
 * GATED TWICE, and each gate is a real configuration rather than caution.
 * Without libffi the VM oracle cannot reach the `tls` module's `@extern` rows
 * at all, so there is nothing to compare against (assert_codegen_loaded's own
 * gate). Without a TLS backend every operation answers ERROR and the case's own
 * `available()` guard returns early -- true on both sides, so it would PASS
 * while shaking no hands, which is the vacuity `run_tests.py`'s round-trip row
 * guards against by hand; skipping visibly is the honest answer. */
void
assert_codegen_tls_args_value(const char *name, char *const *words, int nwords,
                              int64_t expect)
{
#if defined(VELO_LANG_HAVE_FFI)
    if (!velo_tls_available()) {
        TEST_IGNORE_MESSAGE("no TLS backend: nothing to shake hands with");
        return;
    }
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    g_cg_argv = words;
    g_cg_argc = nwords;
    g_cg_expect_set = true;
    g_cg_expect = expect;
    assert_codegen_prog(loaded.merged, name);
    g_cg_argv = NULL;
    g_cg_argc = 0;
    velo_lang_loaded_free(&loaded);
#else
    (void)name;
    (void)words;
    (void)nwords;
    (void)expect;
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot reach the tls module");
#endif
}

/* @ref assert_codegen_tls_args_value for a `tls` case that needs NO peer and no
 * certificate -- only the parking natives themselves, which answer the same way
 * with or without a TLS backend (the shim's not-supported arm returns ERROR,
 * and so does its NULL guard). Still FFI-gated: the case reaches the module,
 * and the module's other rows are `@extern`. */
void
assert_codegen_tls_value(const char *name, int64_t expect)
{
#if defined(VELO_LANG_HAVE_FFI)
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    g_cg_expect_set = true;
    g_cg_expect = expect;
    assert_codegen_prog(loaded.merged, name);
    velo_lang_loaded_free(&loaded);
#else
    (void)name;
    (void)expect;
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot reach the tls module");
#endif
}

/* Run a loaded case's `main` on the VM and assert its int result is @p expect.
 *
 * An INDEPENDENT expectation, which assert_codegen cannot give: that one only
 * proves the two backends agree, and they agree by construction whenever the
 * fault is in the shared source both read — a binding naming the wrong libm
 * symbol, or a literal both backends misread the same way.
 *
 * NOT gated on libffi: loading and running a case that imports nothing needs no
 * FFI. A case that imports an @extern-bound module is gated at its call site by
 * the assert_codegen_loaded above it, whose TEST_IGNORE ends the whole test —
 * helper frames included — before it reaches here. That escape is a longjmp,
 * so it depends on Unity keeping setjmp: under UNITY_EXCLUDE_SETJMP_H (defined
 * nowhere today) TEST_ABORT is a bare `return`, which would leave the gate
 * behind and run this unguarded on a build with no libffi. */
void
assert_case_vm_int(const char *name, int64_t expect)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL),
        name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, v.tag, name);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(expect, v.as.i, name);
    velo_lang_loaded_free(&loaded);
}

/* Run a loaded case's `main` on the VM and assert it FAULTS (a non-SUCCESS
 * run, not a wrong answer) — the absolute half assert_codegen cannot give for
 * a fault pin: assert_codegen only diffs the two backends' stdout + result
 * marker, and a fault that is silently SWALLOWED identically on both sides
 * (e.g. an ignored read error) moves both from "E" to some ordinary value —
 * still a match, so the differential alone cannot tell "both fault" apart
 * from "both wrongly succeed". Sibling of assert_case_vm_int, same shape,
 * opposite assertion; not gated on libffi for the same reason that one
 * isn't. */
void
assert_case_vm_fails(const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL),
        name);
    velo_lang_loaded_free(&loaded);
}

/* Asserts @p name's `main` DECLINES native codegen while the VM still runs
 * it and answers @p expect — the "safe DECLINE, never a silent miscompile"
 * shape. Born for gitea #133's protocol-method-parks stopgap (such a call
 * used to pass the gate with NO `--why-not-native` line at all and reach
 * `emit_native_dispatch_helpers`' unconditional plain-symbol call, which does
 * not exist for a parking method — uncompilable C, parity.sh's exit-4 class);
 * that shape LOWERS now, and its remaining caller pins the by-ref-argument
 * fence `serve`/`Handler` still hits.
 * Sibling of assert_case_vm_int/assert_case_vm_fails, same load-once shape;
 * unlike assert_codegen(_loaded(_pure)), this one EXPECTS `velo_lang_
 * codegen_c` to fail, so it cannot share their "every curated case must be
 * supported" assumption. */
static void
codegen_declines(const char *name, int64_t expect, bool require_gate_decline)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL),
        name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, v.tag, name);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(expect, v.as.i, name);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(loaded.merged, sink, &cdiag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc, name);
    if (require_gate_decline) {
        TEST_ASSERT_NOT_NULL_MESSAGE(
            strstr(cdiag.msg, "cannot natively compile"), cdiag.msg);
    }
    velo_lang_loaded_free(&loaded);
}

void
assert_codegen_declines(const char *name, int64_t expect)
{
    codegen_declines(name, expect, false);
}

/* @ref assert_codegen_declines, by a gate: a type error raised on the way to
 * the C backend's verdict does not count. */
void
assert_codegen_gate_declines(const char *name, int64_t expect)
{
    codegen_declines(name, expect, true);
}

/* @ref assert_codegen PLUS an ABSOLUTE expectation on the VM's result value.
 *
 * WHY BOTH, and it is not belt-and-braces: `assert_codegen` compares the two
 * backends to each other, so it is blind by construction to a wrong answer
 * they SHARE — and a rule read from ONE predicate by both backends is exactly
 * the shape that produces one. MEASURED on this file's own
 * `native_str_of_strided_u8_view`: neutering `velo_tensor_ref_is_byte_block`
 * made `str()` of a strided view read the wrong bytes on BOTH sides, the case
 * returned the same nonzero on both, and `assert_codegen` PASSED. The absolute
 * value is what fails there. Same reasoning the bits module's `@native` note
 * records: a shared C core means parity cannot catch a shared wrong answer.
 *
 * Loads the case the way @ref assert_codegen_in_group does — velo_case + lex +
 * parse — NOT through velo_case_load, whose merged program answers for a
 * different `main` than the one this case defines. */
void
assert_codegen_value(const char *name, int64_t expect)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(prog, "main", &v, NULL, NULL), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, v.tag, name);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(expect, v.as.i, name);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    assert_codegen(name); /* …and the two backends agree on it */
}

/* @ref assert_codegen for a case that IMPORTS: load it through the real loader,
 * so an import resolves and BOTH backends see one merged program.
 *
 * Gated on libffi even though the C backend never needs it — the ORACLE is the
 * VM, which reaches an imported @extern binding through libffi. Without it
 * there is nothing to compare the generated C against. */
void
assert_codegen_loaded(const char *name)
{
#if defined(VELO_LANG_HAVE_FFI)
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    assert_codegen_prog(loaded.merged, name);
    velo_lang_loaded_free(&loaded);
#else
    (void)name;
    TEST_IGNORE_MESSAGE(
        "no libffi: the VM oracle cannot call an @extern module");
#endif
}

/* @ref assert_codegen_loaded plus @ref assert_codegen_out's ABSOLUTE stdout
 * check: an importing case whose output both backends could share wrongly. */
void
assert_codegen_loaded_out(const char *name, const char *out)
{
#if defined(VELO_LANG_HAVE_FFI)
    g_cg_expect_out = out;
#else
    (void)out;
#endif
    assert_codegen_loaded(name);
}

/* @ref assert_codegen_loaded_pure for a case run with @p words on BOTH sides
 * (@ref assert_codegen_args's loader-using twin — needed whenever a case
 * both IMPORTS and reads the argument line, such as one comparing
 * `main(argv: List[str])` against `sys.args()` in the same program, gitea
 * #182). Never FFI-gated: `sys` is `@native` registry rows, so the VM oracle
 * needs no libffi. */
void
assert_codegen_loaded_args(const char *name, char *const *words, int nwords)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    g_cg_argv = words;
    g_cg_argc = nwords;
    assert_codegen_prog(loaded.merged, name);
    g_cg_argv = NULL;
    g_cg_argc = 0;
    velo_lang_loaded_free(&loaded);
}

/* @ref assert_codegen_loaded_args plus @ref assert_codegen_out's ABSOLUTE
 * stdout check, so a binding both backends misread the same way still fails. */
void
assert_codegen_loaded_args_out(const char *name, char *const *words, int nwords,
                               const char *out)
{
    g_cg_expect_out = out;
    assert_codegen_loaded_args(name, words, nwords);
}

/* @ref assert_codegen_loaded for a case that imports only modules with no
 * @extern (`limits`, or `math`'s registry rows): the VM oracle needs no libffi
 * to run it, so it is never FFI-gated and the cross-module codegen parity
 * holds on every config. */
void
assert_codegen_loaded_pure(const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    assert_codegen_prog(loaded.merged, name);
    velo_lang_loaded_free(&loaded);
}

/* @ref assert_codegen_loaded_pure plus @ref assert_codegen_out's ABSOLUTE
 * stdout check (never FFI-gated, as the pure-velo import needs no libffi). */
void
assert_codegen_loaded_pure_out(const char *name, const char *out)
{
    g_cg_expect_out = out;
    assert_codegen_loaded_pure(name);
}

/* @ref assert_codegen_loaded_pure with an INDEPENDENT absolute expectation
 * (assert_codegen_tls_value's shape, minus the FFI/TLS gate — `debug` is
 * pure, no @extern, so the VM oracle needs no libffi to reach it). Exists
 * for gitea #252's uptime pin: that case's harness calls `velo_init` on
 * NEITHER backend (see the case's own docstring), so a print-only
 * differential would agree on the pre-fix wrong answer just as readily as
 * the fixed one — the absolute check is what gives it teeth. */
void
assert_codegen_loaded_pure_value(const char *name, int64_t expect)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    g_cg_expect_set = true;
    g_cg_expect = expect;
    assert_codegen_prog(loaded.merged, name);
    velo_lang_loaded_free(&loaded);
}

/* Lex+parse+check @p src, emit it, and return the malloc'd program text —
 * the shared body of every emitted-source grep pin. */
char *
emit_program_text(const char *src)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, sink, NULL));
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_END));
    long sz = ftell(sink);
    TEST_ASSERT_TRUE(sz > 0);
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
    char *text = malloc((size_t)sz + 1);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_EQUAL_size_t((size_t)sz, fread(text, 1, (size_t)sz, sink));
    text[sz] = '\0';
    fclose(sink);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return text;
}

/* Emit the codegen case @p name and return its text with every space, tab and
 * newline squashed out: an emission pin on it checks ORDER without pinning
 * indentation. */
char *
scope_case_text(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char *text = emit_program_text(src);
    free(src);
    /* Squash in place: drop every space, tab and newline. */
    char *w = text;
    for (const char *r = text; *r != '\0'; r++) {
        if (*r != ' ' && *r != '\t' && *r != '\n') {
            *w++ = *r;
        }
    }
    *w = '\0';
    return text;
}

/* The refinement cases' VM result: see the "gitea #44 slice 2" section
 * header above test_codegen_refine_pattern
 * (test_lang_codegen_macros_refine.c). */
int64_t
refine_case_vm_result_in(const char *group, const char *name)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lexer_run(src, strlen(src), &toks), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, velo_parse(&toks, &prog, NULL),
                                  name);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(prog, "main", &v, NULL, NULL), name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_LANG_INT, v.tag, name);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return v.as.i;
}

/* The ordinary spelling: a case in the `codegen` group. */
int64_t
refine_case_vm_result(const char *name)
{
    return refine_case_vm_result_in("codegen", name);
}

/* WHERE a runtime fault happened, asserted on BOTH backends: see the
 * section header above test_codegen_fault_positions_agree
 * (test_lang_codegen_macros_refine.c). */
void
assert_fault_position(const char *name, const char *needle)
{
    assert_fault_position_after(name, needle, "");
}

/* @ref assert_fault_position plus an ABSOLUTE message: the VM's diagnostic
 * must be exactly @p msg (and native, compared to the VM, then too). A
 * shared wrong answer is the class a VM-vs-native comparison cannot see
 * (gitea #575: native latched these faults with no text at all). */
void
assert_fault_position_msg(const char *name, const char *needle, const char *msg)
{
    g_fault_want_msg = msg;
    assert_fault_position_after(name, needle, "");
    g_fault_want_msg = NULL;
}

/* @ref assert_fault_position_msg for a case that PRINTS @p out_before first. */
void
assert_fault_position_msg_after(const char *name, const char *needle,
                                const char *out_before, const char *msg)
{
    g_fault_want_msg = msg;
    assert_fault_position_after(name, needle, out_before);
    g_fault_want_msg = NULL;
}

/* @ref assert_fault_position for a case whose native run PRINTS @p
 * out_before (its whole stdout) before the fault — the driver writes the
 * position lines after it, so they are matched as that exact suffix. */
void
assert_fault_position_after(const char *name, const char *needle,
                            const char *out_before)
{
    assert_fault_position_impl(name, needle, out_before, true);
}

/* The body of @ref assert_fault_position_after. Both backends' STDOUT is
 * pinned to @p out_before (the VM's through a captured print stream, gitea
 * #439: a faulting render must write nothing on EITHER), and the message is
 * the VM's. @p vm_position false skips only the VM's line/col/path check, for
 * a row whose point is stdout (print_faulting_str_*) and whose fault is inside
 * an implicitly-run dunder — the VM's blame for that is #416's to pin. */
void
assert_fault_position_impl(const char *name, const char *needle,
                           const char *out_before, bool vm_position)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    /* The path velo_case_load writes the case to — the emitted C bakes this
     * string, and the VM's chunk table borrows the loader's copy of it. */
    char want_path[VELO_CASE_TMP_MAX];
    int pn = snprintf(want_path, sizeof want_path, "velo_case_codegen_%s.velo",
                      name);
    TEST_ASSERT_TRUE_MESSAGE(pn > 0 && pn < (int)sizeof want_path, name);
    assert_fault_position_in(name, src, want_path, needle, out_before,
                             vm_position, g_fault_want_msg);
    free(src);
}

/* Whether @p program type-checks clean; false leaves the checker's message in
 * @p msg. A fault-position row asserts this FIRST: the VM run it pins returns
 * non-success for a compile error too, and the checker's line/col would then
 * read as a position mismatch. */
bool
codegen_program_checks_clean(const velo_ast_node_t *program, char *msg,
                             size_t msg_cap)
{
    velo_lang_eval_diag_t cd = {0};
    if (velo_lang_typecheck(program, &cd) == VELO_SUCCESS) {
        return true;
    }
    snprintf(msg, msg_cap, "compile error at %u:%u: %s", cd.line, cd.col,
             cd.msg);
    return false;
}

/* The one line/col walk + P/M driver protocol behind every fault-position pin
 * (gitea #615: the stdlib twin used to restate it and dropped the VM-stdout
 * pin). The fault's expected position is @p needle's in @p src_text (it must
 * occur exactly once) under the expected path @p want_path: the case file for
 * assert_fault_position_impl, the embedded module's synthetic path (`<math>`)
 * with the stdlib's own source for a fault the position rule blames on the
 * stdlib. @p want_msg, when non-NULL, is the VM's exact message. Case @p name
 * is what runs. Everything else as
 * @ref assert_fault_position_impl. */
void
assert_fault_position_in(const char *name, const char *src_text,
                         const char *want_path, const char *needle,
                         const char *out_before, bool vm_position,
                         const char *want_msg)
{
    const char *at = strstr(src_text, needle);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, "the source no longer holds the needle");
    TEST_ASSERT_NULL_MESSAGE(strstr(at + strlen(needle), needle),
                             "more than one candidate site in the source");
    uint32_t want_line = 1;
    uint32_t want_col = 1;
    for (const char *q = src_text; q < at; q++) {
        if (*q == '\n') {
            want_line++;
            want_col = 1;
        } else {
            want_col++;
        }
    }

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag), name);

    char cmsg[VELO_LANG_EVAL_ERROR_MAX + 64];
    bool clean = codegen_program_checks_clean(loaded.merged, cmsg, sizeof cmsg);
    if (!clean) {
        velo_lang_loaded_free(&loaded);
    }
    TEST_ASSERT_TRUE_MESSAGE(clean, cmsg);

    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    char *vm_out = NULL;
    size_t vm_out_len = 0;
    FILE *vm_cap = velo_open_memstream(&vm_out, &vm_out_len);
    TEST_ASSERT_NOT_NULL_MESSAGE(vm_cap, name);
    FILE *vm_prev = velo_lang_set_print_stream(vm_cap);
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    (void)velo_lang_set_print_stream(vm_prev);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc,
                                      "the case no longer faults on the VM");
    velo_close_memstream(vm_cap, &vm_out, &vm_out_len);
    TEST_ASSERT_NOT_NULL_MESSAGE(vm_out, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(out_before, vm_out, name);
    free(vm_out);
    if (want_msg != NULL) {
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want_msg, diag.msg, name);
    }
    if (vm_position) {
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(want_line, diag.line, name);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(want_col, diag.col, name);
        TEST_ASSERT_NOT_NULL_MESSAGE(diag.path, "the VM named no file");
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want_path, diag.path, name);
    }

    char out[896];
    codegen_compile_run_driver(loaded.merged, POSITION_DRIVER, out, sizeof out);
    /* THE MESSAGE HALF (gitea #361): native's stderr fault line used to carry
     * no text at all, so a VM/native divergence in WHAT a fault says was
     * invisible to this pin (and to tools/parity.sh, which compared stdout
     * only). diag.msg is the VM's own message for this exact fault — the
     * ground truth both backends must now agree on, same as the position
     * just asserted above. */
    char expected[VELO_CASE_TMP_MAX + 512];
    snprintf(expected, sizeof expected, "%sP %u %u %s\nM %s\n", out_before,
             want_line, want_col, want_path, diag.msg);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, out, name);

    velo_lang_loaded_free(&loaded);
}

/* Write @p mod_src to `<tag>_mod.velo` and @p main_src to `<tag>_main.velo`
 * (the SAME two-file, write-then-load-then-remove pattern
 * test_codegen_fault_position_names_the_imported_file and
 * test_codegen_macro_fault_position_names_the_call_site each spell by hand
 * in test_lang_codegen_macros_refine.c — pulled out once since gitea #279's
 * four dotted-spawn pins, in test_lang_codegen_macros_refine.c and
 * test_lang_codegen_bytes_async_tls.c, all need it), load @p main_src (and,
 * through its `import`, @p mod_src) via the REAL multi-file loader, and hand
 * back the merged program in @p out. @p tag becomes BOTH files' basename prefix
 * and must therefore be the exact module name @p main_src imports (`import
 * <tag>_mod` or `from <tag>_mod import ...`) — the loader resolves an import to
 * "<dir>/<name>.velo" beside the importing file, so the two must agree
 * byte-for-byte — AND, per velo_case_load_src's own doc, be unique across
 * every OTHER concurrently-running ctest binary sharing this cwd; the
 * `cg279` prefix is the suite's one use of it. Both temp files are removed
 * before returning (the loaded token lists own their own copy of the
 * source); free @p out with velo_lang_loaded_free. */
void
codegen_load_two_files(const char *tag, const char *mod_src,
                       const char *main_src, velo_lang_loaded_t *out)
{
    char modpath[64];
    char mainpath[64];
    int mn = snprintf(modpath, sizeof modpath, "%s_mod.velo", tag);
    int an = snprintf(mainpath, sizeof mainpath, "%s_main.velo", tag);
    TEST_ASSERT_TRUE_MESSAGE(mn > 0 && mn < (int)sizeof modpath && an > 0 &&
                                 an < (int)sizeof mainpath,
                             "codegen_load_two_files: tag too long");
    FILE *mf = fopen(modpath, "w");
    TEST_ASSERT_NOT_NULL(mf);
    fwrite(mod_src, 1, strlen(mod_src), mf);
    fclose(mf);
    FILE *pf = fopen(mainpath, "w");
    TEST_ASSERT_NOT_NULL(pf);
    fwrite(main_src, 1, strlen(main_src), pf);
    fclose(pf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t lrc = velo_lang_load_file(mainpath, out, &diag);
    remove(modpath);
    remove(mainpath);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, lrc, diag.msg);
}

/* DEFER ON CANCEL — the non-owner chain (gitea #154 S2; the cases' own
 * header in tests/lang_cases/codegen/). Each pins BOTH backends against
 * each other AND the oracle's stdout against the absolute text below — before
 * #154 neither printed a cancel-time defer, so agreement alone proves
 * nothing. */
void
assert_codegen_out(const char *name, const char *out)
{
    g_cg_expect_out = out;
    assert_codegen(name);
}

/* THE GENERATOR TRACE PINS (gitea #568 S0, docs/generators-design.md §3.4):
 * @ref assert_codegen_out with `--trace-gen` on BOTH backends -- the VM
 * writes the `@g<inst>.<seq>:<ev>` lines, the C is emitted with the hooks --
 * so @p out is the MERGED stream, the program's lines and the generator
 * events interleaved. The absolute half is the teeth: a regression both
 * backends share (eager on both) agrees with itself and fails here. setUp
 * turns both switches off again, so a failed pin cannot leak them. */
void
assert_codegen_trace(const char *name, const char *out)
{
    velo_gen_trace_set_enabled(true);
    velo_lang_codegen_trace_gen(true);
    assert_codegen_out(name, out);
    velo_gen_trace_set_enabled(false);
    velo_lang_codegen_trace_gen(false);
}

/* @ref assert_codegen_trace for a stream too long for a literal: both
 * backends agree in trace mode, and the VM's stream holds @p needle. */
void
assert_codegen_trace_has(const char *name, const char *needle)
{
    velo_gen_trace_set_enabled(true);
    velo_lang_codegen_trace_gen(true);
    g_cg_expect_out_has = needle;
    assert_codegen(name);
    velo_gen_trace_set_enabled(false);
    velo_lang_codegen_trace_gen(false);
}

/* The VM-ONLY trace pin, for a shape the C backend declines (or the checker
 * rejects on both): the VM's merged `--trace-gen` stream is @p out and its
 * run returns @p want_rc, and the C backend still refuses the program (when
 * it lowers one day, the row moves to assert_codegen_trace). */
void
assert_codegen_trace_vm(const char *name, const char *out,
                        velo_error_code_t want_rc)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_gen_trace_set_enabled(true);
    velo_lang_codegen_trace_gen(true);
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc = velo_lang_run_vm(prog, "main", &v, NULL, NULL);
    char got[4096] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, got, sizeof got));
    TEST_ASSERT_EQUAL_INT_MESSAGE(want_rc, rc, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(out, got, name);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, &cdiag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc, name);
    velo_gen_trace_set_enabled(false);
    velo_lang_codegen_trace_gen(false);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* THE PARKING TLS SURFACE (gitea #127 / C16), on both backends.
 *
 * The fixture pair is CHECKED IN (tests/fixtures/tls/) and reached through
 * VELO_TLS_FIXTURE_DIR, which CMake injects -- a relative path would depend on
 * ctest's working directory, which is not the source tree. Nothing here
 * generates a certificate: a test that shelled out to `openssl req` would be
 * testing the box's openssl binary, and a 2048-bit keygen is not a thing to pay
 * for on every ladder. */
#if defined(VELO_TLS_FIXTURE_DIR)
char *const g_tls_fixture_words[] = {
    (char *)VELO_TLS_FIXTURE_DIR "/localhost.cert.pem",
    (char *)VELO_TLS_FIXTURE_DIR "/localhost.key.pem",
};
#endif

#endif /* VELO_CG_RUNS */

#if defined(_WIN32)
/* A binary whose cases are compiled out on Windows (all of them on a MinGW
 * build; a POSIX-only binary's on MSVC too) runs this stub instead — without
 * it the binary runs ZERO tests and prints OK, the suite-that-cannot-fail
 * shape the bench-rung and cases_registered lessons name (in the very file
 * this guard repair fixed). test_dynlib's report-the-gap idiom. */
void
test_codegen_posix_only(void)
{
    TEST_IGNORE_MESSAGE("these codegen cases do not run on this Windows "
                        "build: they need POSIX, or an MSVC build whose cl "
                        "compiles the generated C");
}
#endif

/* The shard selection the RUN_TEST override in lang_codegen_harness.h
 * reads (see the SHARDING note there). */
unsigned g_cg_shard_k = 0;
unsigned g_cg_shard_n = 1;
unsigned g_cg_case_ix = 0;

/* Parses VELO_CG_SHARD; false (after a message) when it is set but is not a
 * well-formed K/N with 1 <= K <= N. */
bool
cg_shard_from_env(void)
{
    const char *v = getenv("VELO_CG_SHARD");
    if (v == NULL || *v == '\0') {
        return true;
    }
    /* DIGITS '/' DIGITS and nothing else. Each side must START with a digit,
     * because strtoul (like sscanf's %u) would otherwise accept leading
     * space, '+' and '-' -- and a '-' wraps: "1/-4" used to parse as a huge
     * N and run 1 case of ~1585 as a clean pass (review, 2026-10-02). */
    char *end = NULL;
    unsigned long k = 0;
    unsigned long n = 0;
    bool ok = v[0] >= '0' && v[0] <= '9';
    if (ok) {
        k = strtoul(v, &end, 10);
        ok = *end == '/' && end[1] >= '0' && end[1] <= '9';
    }
    if (ok) {
        const char *ns = end + 1;
        n = strtoul(ns, &end, 10);
        ok = *end == '\0' && n != 0 && k != 0 && k <= n && n <= 1024;
    }
    if (!ok) {
        fprintf(stderr,
                "test_lang_codegen: VELO_CG_SHARD=%s is not K/N with "
                "1 <= K <= N\n",
                v);
        return false;
    }
    g_cg_shard_k = (unsigned)(k - 1);
    g_cg_shard_n = (unsigned)n;
    return true;
}
