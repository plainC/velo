/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_command_oom.c
 * @brief H3: a dispatched command's OOM ends the COMMAND, never the session.
 *
 * THE FAILURE THIS PINS, measured before the fix rather than argued. An
 * emitted task binds the thread's error latch at entry — its own `velo__status`
 * when the program contains a fallible operation, and NULL when it does not
 * (emit_err_bind). With NULL bound, an arena allocation that fails has nowhere
 * to report, so `velo_cgalloc` takes its unbound arm: `velo_cgalloc_die` writes
 * `velo: runtime error` to stderr and `_Exit(1)`s the PROCESS. That is the
 * right answer for a standalone program — the alternative is a NULL the next
 * statement dereferences — and the wrong one for a command dispatched inside
 * the forked `--shell` server, where it ends every session on that server
 * instead of the one command that ran out of memory. And it was reachable for
 * exactly the shape a shell command usually is: emit_module/voom.velo contains
 * no fallible operation and allocates on every iteration.
 *
 * The fix is in the emitter, not here: an arena-using `--emit-module` unit is
 * emitted FALLIBLE whether or not its source faults, so the failed allocation
 * latches, the statement guards short-circuit the rest of the body, and the
 * task reaches `terminate:`. Reverting that one condition turns this file back
 * into a process that dies mid-case, which is its teeth-check.
 *
 * WHY `setrlimit(RLIMIT_AS)` AND NOT A CGROUP CAGE, since CLAUDE.md's default
 * for anything running generated code is `tools/memcap.sh`. The two caps fail
 * DIFFERENTLY and only one of them exercises this path: `MemoryMax` lets the
 * allocation succeed and has the kernel OOM-kill the process when the pages are
 * touched, which would kill this test whether or not the fix is present, while
 * RLIMIT_AS makes `malloc` RETURN NULL — the exact event `velo_cgalloc` tests.
 * The limit is also the cage: the process cannot exceed it, so this case
 * cannot be the runaway the cgroup rule exists to bound.
 *
 * The limit is set in `main` before anything else runs, because it is
 * process-wide and permanent — which is why this is its own binary rather than
 * a case in test_shell_velo_command.c.
 *
 * AND IT IS SKIPPED, VISIBLY, UNDER A SANITIZER. RLIMIT_AS is illegal for an
 * instrumented binary: ASan reserves terabytes of shadow address space, so a
 * 256 MiB address-space ceiling either refuses the reservation or fails the
 * next mmap. CLAUDE.md states the rule ("cage an ASan run with the cgroup, or
 * not at all") and the cgroup cannot substitute here, because MemoryMax kills
 * on touch instead of failing malloc — which is the event this case is about.
 * So the asan_runtime_tier gets an IGNORE with the reason attached rather than
 * a red row or, worse, a silent pass: the OOM path's leak coverage is a
 * KNOWN GAP, not something this file quietly claims.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

#include "velo/apps/module_command.h"
#include "velo/engine.h"
#include "velo/module.h"
#include "velo/task.h"
#include "velo/velo.h"

#include "unity.h"

/* Same detection as tests/unit/lang_codegen_harness.h's VELO_CG_SANITIZED; a
 * build can only be one of the two, so the arms cannot both fire. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VELO_OOM_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define VELO_OOM_SANITIZED 1
#else
#define VELO_OOM_SANITIZED 0
#endif
#else
#define VELO_OOM_SANITIZED 0
#endif

/* The two generated units this binary links. voom allocates without bound;
 * vhello is the ordinary command that must still work afterwards. Declared
 * rather than included: a module's whole ABI is this symbol plus the fixed
 * manifest layout. */
extern const velo_module_manifest_t velo_module_voom;
extern const velo_module_manifest_t velo_module_vhello;
extern const velo_module_manifest_t velo_module_vpark;

#define VHELLO_GREETING "hello from a velo-written module"

/* Address-space ceiling for the whole process. Small enough that voom's
 * doubling string exhausts it in well under a second, large enough for the
 * test binary, the velo libraries and one engine thread's stack. */
#define OOM_TEST_AS_LIMIT_BYTES (256UL * 1024UL * 1024UL)

/* One command's text, run on this thread into a fresh stream; NULL when the
 * stream could not be made. */
static char *
command_text(const char *module)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    if (mem == NULL) {
        return NULL;
    }
    (void)velo_apps_module_command_run(module, "main", mem, NULL);
    fclose(mem);
    return buf;
}

void
setUp(void)
{
    velo_init();
}

void
tearDown(void)
{
}

/*
 * THE PROPERTY: the OOMing command comes back, and the process runs the NEXT
 * command. A process exit is only visibly different from a command failure
 * when there is a process left to ask a second question of, so this asks twice.
 */
void
test_oom_ends_the_command_not_the_session(void)
{
    /* 1. The command that runs out of memory. Its return AT ALL is the
     *    assertion: at the defect this process was gone by now. */
    char *oom = command_text("voom");
    TEST_ASSERT_NOT_NULL(oom);
    /* AND THE CAP ACTUALLY BIT. voom's only `print` is AFTER its loop, so an
     * empty text means the body was cut short at the failed allocation.
     * Without this the case would pass on a run where the limit was generous
     * enough for 40 doublings to complete — proving nothing at all. */
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", oom,
        "voom ran to completion: the address-space limit did not bite, so "
        "this case exercised no allocation failure");
    free(oom);

    /* 2. AND THE NEXT COMMAND STILL WORKS. */
    char *hello = command_text("vhello");
    TEST_ASSERT_NOT_NULL(hello);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(hello, VHELLO_GREETING),
        "the process did not run the command after the OOM");
    free(hello);
}

#if VELO_OOM_SANITIZED
/* The sanitizer arm's whole body: report WHY, so the tier shows an explained
 * ignore rather than a green row that ran nothing. Compiled ONLY on that arm —
 * an unconditional definition would be an unused function on every ordinary
 * build. */
static void
ignore_under_sanitizer(void)
{
    TEST_IGNORE_MESSAGE("RLIMIT_AS is illegal under a sanitizer (it reserves "
                        "terabytes of shadow space), and a cgroup cap kills "
                        "on touch instead of failing malloc — so the OOM path "
                        "has no instrumented arm");
}
#endif

/* The first slice of a parking entry copies its line into the arena. Its
 * failure must latch in this task like any other, never end the host: with the
 * address space used up, the small task survives and the line's copy cannot. */
#define PARK_OOM_LINE_BYTES (16UL * 1024UL * 1024UL)

typedef struct hog {
    struct hog *next;
} hog_t;

static void
test_parking_entry_oom_on_its_args_ends_the_task(void)
{
    char *line = malloc(PARK_OOM_LINE_BYTES + 1);
    TEST_ASSERT_NOT_NULL(line);
    memset(line, 'x', PARK_OOM_LINE_BYTES);
    line[PARK_OOM_LINE_BYTES] = '\0';
    velo_task_header_t *t = velo_module_make("vpark", "main", line);
    TEST_ASSERT_NOT_NULL(t);
    hog_t *hogs = NULL;
    for (;;) {
        hog_t *h = malloc(PARK_OOM_LINE_BYTES / 2);
        if (h == NULL) {
            break;
        }
        h->next = hogs;
        hogs = h;
    }
    velo_task_status_t st = velo_task_drive(t, 0);
    while (hogs != NULL) {
        hog_t *h = hogs;
        hogs = h->next;
        free(h);
    }
    velo_task_destroy(t);
    free(line);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
}

int
main(void)
{
#if VELO_OOM_SANITIZED
    UNITY_BEGIN();
    velo_test_run(ignore_under_sanitizer, "ignore_under_sanitizer", __LINE__);
    return UNITY_END();
#else
    /* FIRST, before any engine, thread or arena exists: the limit is
     * process-wide and every later allocation is measured against it. */
    struct rlimit rl;
    rl.rlim_cur = OOM_TEST_AS_LIMIT_BYTES;
    rl.rlim_max = OOM_TEST_AS_LIMIT_BYTES;
    if (setrlimit(RLIMIT_AS, &rl) != 0) {
#if defined(__APPLE__)
        /* macOS refuses any RLIMIT_AS (EINVAL): nothing to measure there.
         * 77 is the registration's skip code. */
        if (errno == EINVAL) {
            fputs("test_shell_command_oom: this OS refuses RLIMIT_AS\n",
                  stderr);
            return 77;
        }
#endif
        fputs("test_shell_command_oom: cannot set RLIMIT_AS\n", stderr);
        return 1;
    }
    velo_module_register(&velo_module_voom);
    velo_module_register(&velo_module_vhello);
    velo_module_register(&velo_module_vpark);
    velo_module_init_all();

    UNITY_BEGIN();
    RUN_TEST(test_oom_ends_the_command_not_the_session);
    RUN_TEST(test_parking_entry_oom_on_its_args_ends_the_task);
    return UNITY_END();
#endif
}
