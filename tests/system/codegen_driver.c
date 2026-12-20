/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: 0BSD
 */

/*
 * Driver appended to `velo --emit-c <prog.velo>` output by the codegen-parity
 * system test (tests/system/run_tests.py), and THE program entry
 * `velo --emit-exe` builds into an executable (embedded in the binary at build
 * time). It runs the generated program's
 * `main` and prints its scalar result in EXACTLY the format the interpreter
 * prints (see print_lang_value in src/velo/main_lang.c; both render through
 * velo/lang/render.h's velo_lang_render_result_line, gitea #547 S4) — so the
 * compiled-C output can be compared byte-for-byte
 * against `velo --quiet --print-result <prog.velo>`. It also EXITS with the
 * same status src/velo/main.c derives by default since gitea #271 — main's
 * own result, int/enum/char masked to the OS's 0-255, bool 0/1, float/None
 * 0 — so tools/parity.sh's exit-code comparison (`$nrc = $vrc`) stays a real
 * check rather than "both happened to be 0".
 *
 * The C backend is native-only: `main` is always a native-typed Velo task
 * (VELO_CG_MAIN_KIND selects int/float/bool/char/None — 'I'/'F'/'B'/'C'/'N',
 * the same letters codegen.c's own `kind` computation uses). A runtime fault
 * prints nothing to
 * stdout and exits non-zero (the interpreter likewise produces no scalar line
 * on error).
 *
 * A FALLIBLE main (`-> T ! E`, gitea #125, VELO_CG_MAIN_ERRUNION) is a
 * SEPARATE axis from VELO_CG_MAIN_FALLIBLE above (whether the program has any
 * fallible operation, i.e. a fault-site table at all): `velo__result` is then
 * the per-shape `velo_cgeu_*` union rather than a bare scalar, and its ERROR
 * half — rendered into `velo__err_msg` at velo__terminate, BEFORE the arena
 * that backs it is freed (codegen.c's emit_main_error_render) — is reported
 * the same way `velo --quiet <prog.velo>` reports it (src/velo/main.c's
 * `velo: error: ...` line), so the two backends agree byte for byte.
 */

#include <errno.h>  /* the deadline parse */
#include <stdint.h> /* int32_t (the fault-site index) */
#include <stdio.h>
#include <stdlib.h>
#if !defined(_WIN32)
#include <signal.h> /* SIGPIPE -- see main()'s comment */
#endif

#include "velo/engine.h"            /* velo_engine_set_shutdown_deadline_ms */
#include "velo/hashkey.h"           /* velo_hash_init */
#include "velo/lang/cgkeyed.h"      /* velo_cg_f64_to_slot (a float result) */
#include "velo/lang/fault_print.h"  /* velo_lang_fault_print, the renderer */
#include "velo/lang/print_stream.h" /* velo_lang_print_text */
#include "velo/lang/render.h"       /* the result line (gitea #547 S4) */
#include "velo/launcher.h"
#include "velo/memstats.h" /* VELO_MEMSTATS: the same report as the VM */
#include "velo/os_env.h"   /* velo_os_set_args (the program's own arguments) */
#include "velo/profile.h"  /* velo_profile_set_build: a baked --profile */
#include "velo/schedstats.h" /* velo_schedstats_init */
#include "velo/stop_signal.h"
#include "velo/task.h"
#include "velo/task_stdio.h" /* velo_stdio_binary_streams */
#include "velo/utils/log.h"  /* the log stream a program's warnings use */

/* An async `main` (VELO_CG_MAIN_MESSAGING) is a messaging-tier Domain owner:
 * its header is a velo_messaging_task_header_t and the runnable base sits at
 * header.base. A plain native main embeds the base header directly. */
#ifndef VELO_CG_MAIN_MESSAGING
#define VELO_CG_MAIN_MESSAGING 0
#endif
/* main's OWN return type is `T ! E` (gitea #125) — see this file's header
 * comment for how this differs from VELO_CG_MAIN_FALLIBLE. */
#ifndef VELO_CG_MAIN_ERRUNION
#define VELO_CG_MAIN_ERRUNION 0
#endif

velo_error_code_t velo_cg_run_task(velo_task_header_t *task);

#if VELO_CG_MAIN_FALLIBLE
/* Emitted at the tail of every fallible generated unit (T2b). The include is
 * INSIDE the guard on purpose: a fallible unit has already pulled cgrt.h in
 * (the guard rides the same latch), and a non-fallible one must not be made to
 * pull it in just for a declaration it never uses. */
#include "velo/lang/cgrt.h" /* velo_cg_site_t */
const velo_cg_site_t *velo_cg_fault_site(int32_t index);
#endif

/* Whether the program prints main's result as its last stdout line, as
 * `velo --print-result` does. The parity harnesses compare against that, so
 * it is on by default; `velo --emit-exe` builds an application with it off
 * (matching a plain `velo` run) unless given --print-result. */
#ifndef VELO_CG_MAIN_PRINT_RESULT
#define VELO_CG_MAIN_PRINT_RESULT 1
#endif

/* `--print-result`'s line for main's scalar result: THE walker's rendering
 * (velo_lang_render_result_line, gitea #547 S4), the same call
 * src/velo/main_lang.c's print_lang_value makes, so the two lines are one copy.
 */
static void
driver_print_result(velo_lang_type_kind_t kind, int64_t slot)
{
#if !VELO_CG_MAIN_PRINT_RESULT
    (void)kind;
    (void)slot;
#else
    char stk[64];
    velo_lang_render_sink_t sink;
    velo_lang_render_sink_init_stack(&sink, stk, sizeof stk);
    if (velo_lang_render_result_line(&sink, kind, slot) && !sink.velo__oom) {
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
#endif
}

int
main(int argc, char **argv)
{
    /* The opt-in memory high-water report (gitea #388) -- the native half of
     * the call src/velo/main.c makes, so both backends print through the one
     * velo_memstats_report. */
    velo_memstats_init();
    /* The hash level and key, before anything hashes (velo/hashkey.h). */
    velo_hash_init();
#if defined(VELO_CG_MAIN_PROFILE)
    /* `velo --emit-exe --profile=`'s profile, unless VELO_PROFILE names one;
     * before the baked hash level, which wins over the profile's. */
    velo_profile_set_build((velo_profile_t)VELO_CG_MAIN_PROFILE);
#endif
#if defined(VELO_CG_MAIN_HASH_LEVEL)
    /* `velo --emit-exe --hash=`'s level, unless VELO_HASH names one. */
    velo_hash_set_build_level((velo_hash_level_t)VELO_CG_MAIN_HASH_LEVEL);
#endif
    velo_stdio_binary_streams();
#if !defined(_WIN32)
    /* Same reason as src/velo/main.c's ignore_broken_pipe (gitea #127 review
     * Should-fix): a generated program that writes to a socket/TLS connection
     * whose peer has already closed must see the write fail with an ordinary
     * error return, not be killed outright by SIGPIPE's default disposition.
     * This driver is a SEPARATE process entry point from the real `velo`
     * binary (parity.sh / assert_codegen link this in place of main.c), so it
     * needs its own copy of the same one-line fix -- without it, a socket
     * case pinning "the write becomes an error VALUE" would still crash here
     * even with main.c fixed, since nothing here ever calls into main.c. */
    signal(SIGPIPE, SIG_IGN);
#endif
    /* RECORD THE PROGRAM'S OWN ARGUMENTS, dropping argv[0] — the native half of
     * the rule velo/os_env.h states: `velo prog.velo a b` and the compiled
     * `./prog a b` must both see ["a", "b"], so each driver strips what is not
     * the program's (the interpreter + script on the VM path, the executable's
     * own name here).
     *
     * IT WAS NEVER DONE, and nothing could see it: this driver took `void`, so
     * every natively compiled program read `sys.args()` as EMPTY while the VM
     * read the real arguments — a silent backend divergence, documented as
     * working in os_env.h's own header comment. It surfaced only once EMB5 made
     * `main(args: str)` read the same recording, because that is the first
     * thing a parity case compares. `argc <= 0` (a legal, if hostile, exec)
     * yields no arguments rather than a negative count.
     *
     * FIRST, before the task is even allocated: velo_os_set_args' contract is
     * "call once, before the program runs", and the entry's `args` parameter is
     * built in the run_fn's prologue from what is recorded here. */
    velo_os_set_args(argc > 0 ? argc - 1 : 0, argc > 0 ? argv + 1 : NULL);
    /* Opt-in scheduler latency report (VELO_SCHEDSTATS=1); a no-op unset. */
    velo_schedstats_init();
    /* The log stream `velo prog.velo` gives a program, so a runtime
     * warning (a contained child fault) reaches stderr on both backends:
     * stderr at the warning level unless VELO_LOG_LEVEL says otherwise.
     * Anything that configured logging before this main runs keeps it. */
    if (g_velo_log_stream == NULL) {
        const char *level = getenv("VELO_LOG_LEVEL");
        velo_log_set_level_from_string(level != NULL ? level : "warning");
        velo_log_set_destination("stderr");
    }
    /* VELO_SHUTDOWN_DEADLINE_MS=<ms>: this driver's spelling of `velo
     * --shutdown-deadline-ms`, so a sanitized run can drive an owner's
     * cleanup-wait give-up edge. Unset or unparsable = 0, no budget. */
    const char *deadline = getenv("VELO_SHUTDOWN_DEADLINE_MS");
    if (deadline != NULL && *deadline >= '0' && *deadline <= '9') {
        char *end = NULL;
        errno = 0;
        unsigned long long ms = strtoull(deadline, &end, 10);
        if (errno == 0 && *end == '\0' && ms <= UINT32_MAX) {
            velo_engine_set_shutdown_deadline_ms((uint32_t)ms);
        }
    }
    velo_user_main___I___task_t *t = calloc(1, sizeof *t);
    if (t == NULL) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
#if VELO_CG_MAIN_MESSAGING
    velo_task_header_t *hdr = &t->velo__header.base;
    velo_messaging_task_header_init(&t->velo__header, 'U',
                                    velo_user_main___I___run);
#else
    velo_task_header_t *hdr = &t->velo__header;
    velo_task_header_init(&t->velo__header, 'U', velo_user_main___I___run);
#endif
    hdr->sched_state = VELO_TASK_STATUS_READY;
#if defined(VELO_CG_MAIN_SUBPROCESS)
    velo_launcher_request();
#endif
    /* A signal is a graceful stop (velo/stop_signal.h), as under `velo`. An
     * --emit-lib library has no driver, so it installs nothing: its host owns
     * its signals. */
    (void)velo_stop_signal_install();
    velo_error_code_t run_rc = velo_cg_run_task(hdr);
    int stop_status = velo_stop_signal_finish();
    int exit_code = 0;
    if (velo_stop_signal_exit_status(&exit_code)) {
        /* exit(code): every task has run its cleanup; no answer, no fault. */
        velo_task_destroy(hdr);
        return exit_code;
    }
    if (stop_status != 0) {
        /* A stopped run has no answer and no fault to report. */
        velo_task_destroy(hdr);
        return stop_status;
    }
    if (velo_stdio_entry_broken()) {
        /* main ended at a broken pipe: quiet, as a `yes | head` is. */
        velo_task_destroy(hdr);
        return VELO_EXIT_BROKEN_PIPE;
    }
    if (run_rc == VELO_ERROR_LANG_DEADLOCK) {
        /* The program deadlocked (gitea #482): velo_cg_run_task already
         * printed the VM's exact fault line and drained what it could; the
         * entry never finished, so its result is no answer to print. */
        velo_task_destroy(hdr);
        return 1;
    }
    if (run_rc != VELO_SUCCESS) {
        /* A refused boot (a requested-but-failed extern tier included)
         * must NOT fall through to the result print: the calloc'd zero
         * result would print as the program's answer with exit 0 — a
         * silent wrong answer (review-measured under
         * VELO_EXTERN_SCHEDULERS=100 + a tight ulimit -v). The task was
         * never queued, so its creation reference is ours to drop. */
        fprintf(stderr, "runtime boot error\n");
        velo_task_destroy(hdr);
        return 1;
    }
#if VELO_CG_MAIN_ERRUNION
    /* CHECKED BEFORE VELO_CG_MAIN_FALLIBLE, and that order is load-bearing
     * (review Blocker, gitea #125): the emitted velo__render_main_error
     * (codegen_render_desc.c's rd_emit_main_error_def, called from
     * codegen_task.c's emit_main_error_render, gitea #547 S4) degrades to
     * the opaque form and CLEARS velo__status when a `__str__` called while
     * rendering the error half itself faults, but nothing
     * stops a FUTURE emitter change from leaving that latch set on some
     * other path — checking (and freeing) the render's own outcome first
     * means this driver never depends on that clearing to reach the right
     * branch, only on `velo__err_msg` being the one thing the render sets
     * unconditionally (NULL on the OK half, non-NULL otherwise). */
    if (t->velo__err_msg != NULL) {
        /* main returned its ERROR HALF (gitea #125): rendered already
         * (emit_main_error_render), while its arena was still alive.
         * DISTINCT stderr text from the VELO_CG_MAIN_FALLIBLE fault report
         * below — "error:" here, "runtime error" there — matching
         * src/velo/main.c's own two-branch report so the backends agree,
         * even though both currently exit 1. */
        velo_lang_main_error_print(stderr, t->velo__err_msg);
        /* HEAP-owned (emit_main_error_render), not arena-owned, precisely so
         * it survives past velo_arena_fini for this read — which makes it
         * this driver's to free, not the task's own teardown's (ASan
         * LeakSanitizer measured: unfreed, one malloc per faulting run —
         * including when a `__str__` called while rendering the error
         * itself faulted, which still leaves a fully-built opaque message
         * to free here). */
        free(t->velo__err_msg);
        velo_task_destroy(hdr);
        return 1;
    }
    /* main returned its error half but the render ran out of memory
     * (velo__err_msg is NULL only then, gitea #663): the VM's fallback is
     * the opaque `#<TypeName>` line, so print that rather than fall through
     * to the OK half's print. A fault latched AFTER the error half was
     * chosen (a defer that faulted) skipped the render on purpose and is
     * reported by the fault arm below, as on the VM. */
    if (t->velo__result.velo__is_err
#if VELO_CG_MAIN_FALLIBLE
        && t->velo__status == VELO_SUCCESS
#endif
    ) {
        velo_lang_main_error_print(stderr, VELO_CG_MAIN_ERROR_OPAQUE);
        velo_task_destroy(hdr);
        return 1;
    }
/* The OK half's VALUE — a bare scalar normally, `.velo__ok` inside the
 * per-shape `velo_cgeu_*` union for a fallible main (its `.velo__is_err`
 * having just tested false above). ONE spelling for both print blocks below
 * to read, so VELO_CG_MAIN_KIND's four arms need no fallible-vs-not copy.
 * Gated on VELO_CG_MAIN_ERRUNION specifically — NOT on VELO_CG_MAIN_FALLIBLE
 * below, which is a whole-PROGRAM flag (any fallible op anywhere, sockets,
 * a runtime-extern call, print(file=...)) and can be 1 while main's OWN
 * return stays a bare scalar; `velo__result` is only ever the velo_cgeu_*
 * union when main itself is `-> T ! E`. */
#define VELO_CG_MAIN_VAL (t->velo__result.velo__ok)
#else
#define VELO_CG_MAIN_VAL (t->velo__result)
#endif
#if VELO_CG_MAIN_FALLIBLE
    if (t->velo__status != VELO_SUCCESS) {
        /* WHERE it faulted (T2b). The emitted unit carries a fault-site table
         * and this accessor; a fault the emitter could not position (row 0)
         * falls back to the position-less form rather than printing a made-up
         * line.
         *
         * WHAT it was (gitea #361): the task's own `velo__fault_msg` field,
         * copied out of the thread-local message slot at terminate exactly as
         * `velo__fault_site` is (a FORMATTED message's bytes into the task's
         * own `velo__fault_msgbuf`, gitea #384, so a later fault on this
         * thread cannot rewrite it). NULL for a fault no call site has
         * classified yet (cgrt.h's plain `velo_cgfault`/`velo_cgrt_fault`), in
         * which case the renderer prints the position-only line — never a
         * fabricated colon-message.
         *
         * RENDERED BY THE VM'S OWN FUNCTION (gitea #544 S4): the same
         * `velo_lang_fault_print` src/velo/main.c calls, so parity compares
         * two calls of one renderer. A row-0 site (no line) claims no file,
         * exactly as main.c passes no path for a position-less fault. */
        if (velo_lang_fault_is_broken_pipe(t->velo__fault_msg)) {
            velo_task_destroy(hdr);
            return VELO_EXIT_BROKEN_PIPE;
        }
        const velo_cg_site_t *site = velo_cg_fault_site(t->velo__fault_site);
        velo_lang_fault_print(stderr, site->line > 0 ? site->path : NULL,
                              site->line, site->col, t->velo__fault_msg);
        velo_task_destroy(hdr);
        return 1;
    }
#endif
#if VELO_CG_MAIN_KIND == 'F'
    {
        /* The result line through THE walker (gitea #547 S4): the same
         * velo_lang_render_result_line src/velo/main_lang.c's print_lang_value
         * calls -- the float's shortest round-trip repr (gitea #562) --
         * rendered BEFORE the destroy (VELO_CG_MAIN_VAL reads `t`). */
        driver_print_result(VELO_LT_FLOAT,
                            velo_cg_f64_to_slot((double)VELO_CG_MAIN_VAL));
        velo_task_destroy(hdr);
        return 0;
    }
#elif VELO_CG_MAIN_KIND == 'B'
    {
        /* Cached BEFORE the destroy, like the 'C' and default arms below:
         * VELO_CG_MAIN_VAL reads through `t`, which velo_task_destroy frees
         * — re-reading the macro in the `return` after the destroy is a
         * heap-use-after-free (ASan-caught: codegen_parity_asan, gitea
         * #271 review). */
        int ok = VELO_CG_MAIN_VAL ? 1 : 0;
        driver_print_result(VELO_LT_BOOL, ok);
        velo_task_destroy(hdr);
        return ok;
    }
#elif VELO_CG_MAIN_KIND == 'C'
    {
        /* A char renders as its UTF-8 encoding — the walker's CHAR arm, the
         * same call the interpreter's print_lang_value makes. */
        int64_t cp = (int64_t)VELO_CG_MAIN_VAL;
        driver_print_result(VELO_LT_CHAR, cp);
        velo_task_destroy(hdr);
        /* Exit status is the masked CODE POINT, not the UTF-8 text — the
         * same asymmetry src/velo/main.c documents for --print-result vs
         * the exit status. */
        return (int)(cp & 0xff);
    }
#elif VELO_CG_MAIN_KIND == 'N'
    /* A None/result-less main (CT_VOID, gitea #237/#180): codegen.c emits NO
     * `velo__result` member at all for this kind (see its own comment on the
     * struct definition), so — unlike every other arm above — this one must
     * not reference VELO_CG_MAIN_VAL; that macro would expand to a member
     * that does not exist and the generated driver would fail to compile
     * (exactly the bug these issues report). */
    driver_print_result(VELO_LT_NONE, 0);
    velo_task_destroy(hdr);
    return 0;
#else
    {
        /* Cached BEFORE the destroy — see the 'B' arm's comment above; the
         * same use-after-free applies here since VELO_CG_MAIN_VAL reads
         * through `t`, which velo_task_destroy frees. An int or an enum: the
         * walker's INT arm (an enum result is its integer, README
         * `--print-result`). */
        long long v = (long long)VELO_CG_MAIN_VAL;
        driver_print_result(VELO_LT_INT, (int64_t)v);
        velo_task_destroy(hdr);
        /* int/enum: masked to the OS's 0-255, exactly like src/velo/main.c's
         * exit-status derivation (gitea #271) — this driver's whole point
         * is to be comparable to `velo --quiet --print-result <prog.velo>`
         * byte for byte AND exit-code for exit-code, so tools/parity.sh's
         * `$nrc = $vrc` check stays meaningful now that a successful run's
         * exit status is not always 0. */
        return (int)(v & 0xff);
    }
#endif
}
