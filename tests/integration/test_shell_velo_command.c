/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_velo_command.c
 * @brief EMB3 end to end: a shell command WRITTEN IN VELO, run through the
 *        module-command bridge.
 *
 * The chain this pins, and every link in it is the shipping one:
 *
 *   modules/vhello/vhello.velo
 *     -> `velo --emit-module` at BUILD time (velo_add_module(), so a codegen
 *        change re-emits and this test compiles the new C)
 *     -> a `VELO_MODULE(vhello, ...)` manifest in the linked unit
 *     -> velo_module_register / velo_module_init_all — the SHIPPED registry,
 *        unchanged by this slice
 *     -> velo_module_make mints the entry task the emitter generated
 *     -> velo_apps_module_command_run drives it as a command, into a stream
 *
 * WHERE THE OUTPUT GOES (EMB4 flipped this). The velo program's `print` now
 * writes to the `FILE *out` the command handler is given: the bridge installs
 * it as the thread's print stream (velo/lang/print_stream.h) around the drive,
 * and BOTH backends resolve `print` there. So a caller whose `out` is not
 * stdout captures a velo-written command's response. These cases assert the
 * positive form and, where it matters, that stdout stayed EMPTY: half a
 * contract ("the text is in out") would still pass if the program wrote to
 * both.
 *
 * The stdout DEFAULT is pinned too, by the case that runs the minted task on a
 * host-owned engine with no bridge in the picture — nothing installs a stream
 * there, so `velo prog.velo` and a plain `--emit-c` binary are unchanged.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "velo/apps/module_command.h"
#include "velo/engine.h"
#include "velo/lang/print_stream.h"
#include "velo/module.h"
#include "velo/scheduler.h"
#include "velo/task.h" /* velo_task_drive: the bleed case's bridge-less run */
#include "velo/task_pipeline.h"
#include "velo/velo.h"

#include "test_helpers.h"
#include "unity.h"

/* The manifest the GENERATED unit defines. Declared, not included: a module
 * has no generated header — its whole ABI is this symbol plus the fixed
 * manifest layout, which is exactly what a static host writes (and what
 * src/CMakeLists.txt's generated registration unit writes for
 * `-DVELO_MODULES=vhello`). */
extern const velo_module_manifest_t velo_module_vhello;
/* The EMB4 fixture: emit_module/vprobe.velo — one command carrying all three
 * output probes (a plain print, a `file=` print, then a fault). Its header
 * comment says why it is one module and not three. */
extern const velo_module_manifest_t velo_module_vprobe;
/* The EMB5 fixture: emit_module/vargs.velo, whose `main` declares the optional
 * `args: str` parameter and echoes the line between markers. */
extern const velo_module_manifest_t velo_module_vargs;
/* The H2 fixture: emit_module/vfault.velo, a SECOND fallible unit. Its whole
 * job is to be linked here beside vprobe — at HEAD `ld` refused the pair with
 * `multiple definition of velo_cg_fault_site`, so THIS BINARY DID NOT LINK.
 * The case below then proves the two units are both live and independent,
 * because a link that succeeded for the wrong reason (one unit silently
 * dropped) would still build. */
extern const velo_module_manifest_t velo_module_vfault;

/* What modules/vhello/vhello.velo prints. Two lines, and the second is a
 * COMPUTED one on purpose: a greeting alone would pass if the factory minted a
 * task that printed and did nothing else, whereas 55 is the emitted loop
 * having run. */
#define VHELLO_GREETING "hello from a velo-written module"
#define VHELLO_SUM "1..10 sums to 55"

/* What tests/integration/emit_module/vprobe.velo prints, and where. VPROBE_
 * UNREACHED is the line after its division by zero — the one that must never
 * appear, without which the fault case would pass on a program that simply
 * printed everything. VPROBE_PATH is RELATIVE (Windows has no /tmp) and every
 * case that runs the module remove()s it. */
#define VPROBE_FIRST "before the fault"
#define VPROBE_SECOND "still before the fault"
#define VPROBE_UNREACHED "after the fault"
#define VPROBE_TO_FILE "this line belongs to the file"
#define VPROBE_PATH "velo_emb4_file.tmp"

static char g_capture[8192];

void
setUp(void)
{
    /* velo_init resets the process-wide shutdown-request flag, so a prior
     * case's `exit` does not make this case's engine return immediately. */
    velo_init();
    /* Every case here that runs an engine builds its own one-scheduler cluster,
     * so without this the ids accumulate across the file and a later case's
     * cluster lands outside 0..N-1 (the pattern the multi-core integration
     * tests already follow). */
    velo_scheduler_reset_ids();
    /* Registry isolation between cases, the velo_scheduler_reset_ids way: a
     * second register of the same name is a DUPLICATE rejection, so without
     * this every case after the first would run against an unregistered
     * module and pass for the wrong reason. */
    velo_module_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vhello));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vprobe));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vargs));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vfault));
    velo_module_init_all();
    /* The print stream is a THREAD-LOCAL that outlives a call, so a case which
     * left one installed would silently redirect every later case. Reset it —
     * and CAPTURE THE RESET'S RETURN to detect that, rather than re-reading
     * afterwards: a read after the reset can only ever see the reset, so it
     * could not fail on the hazard this guards. Capturing both cleans up AND
     * reports, so a leak cannot cascade into the rest of the file. The second
     * assertion pins the sentinel itself — the default is stdout, which is the
     * property a standalone program's output rests on. */
    FILE *leaked = velo_lang_set_print_stream(NULL);
    TEST_ASSERT_NULL_MESSAGE(leaked,
                             "a prior case left a print stream installed");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(stdout, velo_lang_print_stream(),
                                  "the default print stream must be stdout");
}

void
tearDown(void)
{
    velo_module_fini_all();
    velo_module_reset();
}

/* The project's stdout-capture seam (tests/test_helpers.h), not a local copy:
 * it already redirects the DESCRIPTOR — which is what the emitted C's own
 * stdio writes need — and carries the Windows `_dup`/`_dup2` spellings. These
 * two shims exist only to fold the failure checks into Unity assertions and to
 * hand back the shared buffer. */
static void
capture_stdout_begin(int *saved_out, FILE **capture)
{
    *capture = velo_capture_stdout_begin(saved_out);
    TEST_ASSERT_NOT_NULL_MESSAGE(*capture, "could not capture stdout");
}

static const char *
capture_stdout_end(int saved_out, FILE *capture)
{
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_out, capture, g_capture,
                                                  sizeof g_capture));
    return g_capture;
}

/* The bridge alone: mint the generated task from the manifest, run it, and read
 * its output out of the handler's OWN stream — a memstream, so this fails if
 * anything still goes to the process stdout. */
void
test_module_command_runs_the_velo_task(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);

    int saved;
    FILE *cap;
    capture_stdout_begin(&saved, &cap);
    bool shutdown = velo_apps_module_command_run("vhello", "main", mem, NULL);
    const char *on_stdout = capture_stdout_end(saved, cap);
    fclose(mem);

    TEST_ASSERT_FALSE_MESSAGE(shutdown,
                              "a module command must not request shutdown");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, VHELLO_GREETING),
                                 "the velo module's greeting is missing");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, VHELLO_SUM),
                                 "the velo module's computed line is missing");
    /* BOTH halves. "the text is in out" alone would pass on a program that
     * wrote to out AND stdout, which is not a capture. */
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", on_stdout, "nothing may leak to stdout when a stream is installed");
    free(buf);
}

/* The stream is BORROWED and RESTORED, not left installed — and the check is a
 * BEHAVIOURAL one, not just a pointer comparison.
 *
 * TWO THINGS HAD TO BE FIXED HERE, both found by review, and the second is the
 * subtle one. (a) mem1 is kept OPEN across the rest of the case: a memstream
 * updates its length only on fflush/fclose, so comparing a CLOSED stream's
 * length against a snapshot of itself compares a variable to itself and can
 * never fail. (b) The second run is a DIRECT DRIVE, not another command,
 * because a "never restore" bug is INVISIBLE to a second command — the bridge
 * installs that command's own stream unconditionally before driving, so its
 * output lands correctly either way. The only thing a stale stream can capture
 * is a velo task driven with NO bridge in the picture, which is exactly what a
 * host does elsewhere in this file and what `velo prog.velo` does. So that is
 * what the case runs, and its output going to stdout rather than into mem1 is
 * the property "restored" actually means. */
void
test_print_stream_is_restored_between_commands(void)
{
    char *first = NULL;
    size_t first_len = 0;
    FILE *mem1 = open_memstream(&first, &first_len);
    TEST_ASSERT_NOT_NULL(mem1);
    (void)velo_apps_module_command_run("vhello", "main", mem1, NULL);
    TEST_ASSERT_EQUAL_INT(0, fflush(mem1));
    size_t after_first = first_len;
    TEST_ASSERT_TRUE_MESSAGE(after_first > 0,
                             "the first command wrote nothing");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        stdout, velo_lang_print_stream(),
        "the bridge must restore the previous stream, not keep its own");

    /* The same generated task, minted and driven the way a host does it, with
     * no stream installed. Under a bridge that forgot to restore, every byte of
     * this goes into mem1 — which by then a real dispatcher would have closed,
     * making the bleed a use-after-free as well as wrong output. */
    velo_task_header_t *t = velo_module_make("vhello", "main", NULL);
    TEST_ASSERT_NOT_NULL(t);
    int saved;
    FILE *cap;
    capture_stdout_begin(&saved, &cap);
    velo_task_status_t st = velo_task_drive(t, 0);
    const char *on_stdout = capture_stdout_end(saved, cap);
    /* DESTROY unconditionally, unlike the bridge, which releases on its
     * non-SUCCESS arm because a BLOCKED task still holds a scheduler
     * registration (module_command.c). Safe here only because vhello does not
     * park, so this drive cannot come back BLOCKED — and the assertion below
     * says so out loud. */
    velo_task_destroy(t);

    TEST_ASSERT_EQUAL_INT(0, fflush(mem1));
    size_t after_direct = first_len;
    fclose(mem1);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(on_stdout, VHELLO_GREETING),
        "a task driven with no stream installed must print to stdout");
    TEST_ASSERT_EQUAL_size_t_MESSAGE(
        after_first, after_direct,
        "output bled into the stream the previous command had installed");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(stdout, velo_lang_print_stream(),
                                  "the stream is still installed afterwards");
    free(first);
}

/* A command that FAULTS after printing: what it already wrote is in `out`, and
 * what came after the fault is not. This is what a C builtin that returned
 * early would leave behind, and the reason the bridge writes through the
 * caller's stream rather than buffering a result. The final assertion is the
 * one that says the restore is UNCONDITIONAL rather than an arm of the success
 * path — the fault arm returns early, a few lines further down the bridge. */
void
test_fault_mid_command_keeps_what_it_printed(void)
{
    remove(VPROBE_PATH);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);

    int saved;
    FILE *cap;
    capture_stdout_begin(&saved, &cap);
    bool shutdown = velo_apps_module_command_run("vprobe", "main", mem, NULL);
    const char *on_stdout = capture_stdout_end(saved, cap);
    fclose(mem);
    remove(VPROBE_PATH);

    TEST_ASSERT_FALSE(shutdown);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, VPROBE_FIRST),
        "the output written before the fault must survive it");
    TEST_ASSERT_NOT_NULL(strstr(buf, VPROBE_SECOND));
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, VPROBE_UNREACHED),
                             "the fault must stop the command's output");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", on_stdout, "a faulting command must not leak to stdout either");
    TEST_ASSERT_EQUAL_PTR(stdout, velo_lang_print_stream());
    free(buf);
}

/* THE `file=` CARVE-OUT. Installing a stream redirects the program's STANDARD
 * OUTPUT, the way a shell redirects a command's — it must not redirect a file
 * the program opened itself, because `print(…, file=f)` is `fprintf(fp, …)`,
 * not `printf(…)`.
 *
 * Both directions are asserted, and both are needed: that the file line is in
 * the FILE catches a sink that swallowed it, and that it is NOT in the
 * memstream catches one that duplicated it. `docs/modules.md` states this as a
 * property of the contract, and until this case existed it was a paragraph with
 * nothing behind it. */
void
test_file_keyword_is_not_redirected(void)
{
    /* Reads a file the fixture wrote BEFORE its fault — vprobe.velo opens,
     * prints and closes in that order, on purpose, so this case sees a
     * complete file rather than whatever survived the fault. */
    remove(VPROBE_PATH); /* a crashed prior run must not pre-seed the check */

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    (void)velo_apps_module_command_run("vprobe", "main", mem, NULL);
    fclose(mem);

    char written[512] = {0};
    FILE *f = fopen(VPROBE_PATH, "rb");
    if (f != NULL) {
        size_t n = fread(written, 1, sizeof written - 1, f);
        written[n] = '\0';
        fclose(f);
    }
    remove(VPROBE_PATH);

    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, VPROBE_FIRST),
        "the plain print must reach the handler's out");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(buf, VPROBE_TO_FILE),
        "a `file=` print must not reach the handler's out");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(written, VPROBE_TO_FILE),
        "a `file=` print must still reach the File the program opened");
    TEST_ASSERT_NULL_MESSAGE(strstr(written, VPROBE_FIRST),
                             "the plain print must not reach the File");
    free(buf);
}

/* ---------------------------------------------------------------------------
 * EMB5 — the caller's ARGUMENT LINE reaches the velo `main`.
 * ------------------------------------------------------------------------ */

/* THE VERBATIM PIN: the whole chain from an argument line to the program's
 * parameter.
 *
 * The line is chosen so that every way of getting this wrong changes the
 * answer: INTERNAL runs of spaces (which nothing may touch) and a TRAILING
 * space. A factory that tokenized and re-joined would collapse the runs; one
 * that trimmed both ends would lose the tail; one that aliased the caller's
 * buffer would print whatever the stack held. Only passing the bytes through
 * unchanged prints this. */
void
test_argument_line_reaches_the_velo_command(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);

    bool shutdown =
        velo_apps_module_command_run("vargs", "main", mem, "one   two ");
    fclose(mem);

    TEST_ASSERT_FALSE(shutdown);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "[one   two ]\n", buf,
        "the argument line must reach the velo `main` verbatim");
    free(buf);
}

/* NO ARGUMENTS IS THE EMPTY LINE, never a null and never a crash — and BOTH
 * spellings of "none" are exercised, because they arrive as different C values
 * and only one of them is a pointer. The shell passes NULL when nothing follows
 * the command word; a host calling the bridge directly may pass "" itself.
 *
 * WHAT THIS CASE DOES NOT PIN, said plainly so nobody reads more into it: it
 * passes under a factory that drops the line ENTIRELY. calloc zeroes the
 * member and velo_cg_extern_str normalizes NULL to "", so `[]` prints either
 * way. That is not a weakness to fix here — the arrival of a line is the
 * verbatim case above, and this one owns the narrower property that "no
 * arguments" reaches velo as an empty string rather than a null deref. */
void
test_empty_argument_line_is_the_empty_string(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    (void)velo_apps_module_command_run("vargs", "main", mem, "");
    fclose(mem);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "[]\n", buf, "a bare command's argument line must be the empty string");
    free(buf);

    char *direct = NULL;
    size_t direct_len = 0;
    FILE *mem2 = open_memstream(&direct, &direct_len);
    TEST_ASSERT_NOT_NULL(mem2);
    (void)velo_apps_module_command_run("vargs", "main", mem2, NULL);
    fclose(mem2);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "[]\n", direct, "an explicit NULL argument line must read as empty");
    free(direct);
}

/* THE COMPATIBILITY PIN: a `main()` module still works, and still IGNORES a
 * line the shell hands it. Both halves matter — the first is the promise that
 * EMB5 broke nothing, and the second is what makes the two forms genuinely
 * different rather than one being a special case of the other. vhello's own
 * output is fixed text, so a factory that had started passing arguments to a
 * parameterless `main` would show up as a compile failure in the generated
 * unit rather than here; what this case can see is that dispatching WITH a line
 * behaves exactly as dispatching without one. */
void
test_main_without_parameters_ignores_the_argument_line(void)
{
    char *with_args = NULL;
    size_t with_len = 0;
    FILE *mem1 = open_memstream(&with_args, &with_len);
    TEST_ASSERT_NOT_NULL(mem1);
    (void)velo_apps_module_command_run("vhello", "main", mem1,
                                       "ignored arguments here");
    fclose(mem1);

    char *without = NULL;
    size_t without_len = 0;
    FILE *mem2 = open_memstream(&without, &without_len);
    TEST_ASSERT_NOT_NULL(mem2);
    (void)velo_apps_module_command_run("vhello", "main", mem2, NULL);
    fclose(mem2);

    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(with_args, VHELLO_GREETING),
                                 "a `main()` module must still run");
    TEST_ASSERT_NOT_NULL(strstr(with_args, VHELLO_SUM));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        without, with_args,
        "a `main()` module's output must not depend on the argument line");
    free(with_args);
    free(without);
}

/* THE COPY IS REAL, and this is the case that can prove it: the caller's buffer
 * is FREED between minting the task and running it.
 *
 * `velo_module_make`'s @p args is borrowed for the call — a caller may hand it
 * a pointer into a stack buffer that is gone before the task is driven. A stack
 * buffer's death is invisible to a sanitizer, so this case uses a HEAP one
 * instead and frees it explicitly: the lifetime is then exactly the same shape
 * and ASan sees the aliasing arm as a heap-use-after-free. Under a plain build
 * the assertion still catches it whenever the freed bytes happen to change;
 * under `asan_runtime_tier` it is caught every time.
 *
 * The buffer is also POISONED before the free — overwritten with a different
 * string — so an allocator that leaves the bytes intact cannot let an aliasing
 * factory print the right answer by luck. That makes the uninstrumented run a
 * real check too, not just a lottery. */
void
test_argument_line_is_copied_not_aliased(void)
{
    static const char *const text = "borrowed and then freed";
    char *borrowed = malloc(strlen(text) + 1);
    TEST_ASSERT_NOT_NULL(borrowed);
    memcpy(borrowed, text, strlen(text) + 1);

    velo_task_header_t *t = velo_module_make("vargs", "main", borrowed);
    TEST_ASSERT_NOT_NULL(t);
    /* Overwrite, THEN free: the two together mean neither a surviving
     * allocation nor surviving bytes can hide a missing copy. */
    memset(borrowed, 'X', strlen(text));
    free(borrowed);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    FILE *prev = velo_lang_set_print_stream(mem);
    velo_task_status_t st = velo_task_drive(t, 0);
    (void)velo_lang_set_print_stream(prev);
    velo_task_destroy(t);
    fclose(mem);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "[borrowed and then freed]\n", buf,
        "the factory must COPY the caller's argument line, not alias it");
    free(buf);
}

/* A module that is not in this build is a MESSAGE, never a crash — the case a
 * host hits when it ships a command whose module was not selected. */
void
test_absent_module_is_reported(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    bool shutdown = velo_apps_module_command_run("vnope", "main", mem, NULL);
    fclose(mem);
    TEST_ASSERT_FALSE(shutdown);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "module not loaded"),
                                 "an absent module must say so");
    free(buf);
}

/* The registry's own view: the generated manifest describes itself, and its
 * factory mints a task that a HOST-OWNED ENGINE runs to completion. This is
 * the module contract (`velo_module_make` returns a task ready to queue, the
 * caller owns it) exercised without the shell at all — and it is the case the
 * ASan tier drives, so the minted task's whole lifetime is leak-checked.
 *
 * IT IS ALSO EMB4's DEFAULT PIN. Nothing installs a print stream here — no
 * bridge, no dispatcher — so the task's output must appear on STDOUT, exactly
 * as it did before the sink existed. That is the property `velo prog.velo` and
 * every plain `--emit-c` binary rely on, asserted where a host-owned engine
 * runs generated code with no host stream in sight. */
void
test_generated_manifest_mints_a_runnable_task(void)
{
    const velo_module_manifest_t *m = velo_module_find("vhello");
    TEST_ASSERT_NOT_NULL(m);
    TEST_ASSERT_EQUAL_STRING("vhello", m->name);
    TEST_ASSERT_EQUAL_size_t(1, m->task_count);
    TEST_ASSERT_EQUAL_STRING("main", m->tasks[0].name);

    velo_task_header_t *t = velo_module_make("vhello", "main", NULL);
    TEST_ASSERT_NOT_NULL_MESSAGE(t, "the generated factory minted nothing");

    velo_scheduler_t *scheduler = velo_scheduler_create();
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);

    int saved;
    FILE *cap;
    capture_stdout_begin(&saved, &cap);
    velo_scheduler_queue_task(scheduler, t);
    velo_engine_run(engine); /* must return, not hang */
    const char *out = capture_stdout_end(saved, cap);

    bool queue_empty = !velo_scheduler_has_tasks(scheduler);
    /* The queue took its own reference and dropped it when the task
     * completed; this drops the factory's, which the CALLER owns. Omitting it
     * leaks the whole task struct — measured under LSan. */
    velo_task_destroy(t);
    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);

    TEST_ASSERT_TRUE_MESSAGE(queue_empty, "the minted task did not terminate");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, VHELLO_GREETING),
                                 "the minted task did not run");
}

/*
 * H2: TWO FALLIBLE GENERATED UNITS IN ONE BINARY — the shape that was
 * impossible, and the reason vprobe is one module carrying three probes.
 *
 * Every fallible unit emitted an EXTERNAL `velo_cg_fault_site()` (the seam the
 * `--emit-c` driver reads a fault's POSITION through), so a second one was a
 * duplicate definition and the link failed:
 *
 *   ld: m2.o: multiple definition of `velo_cg_fault_site';
 *       m1.o: first defined here
 *
 * `--emit-module` now emits no fault-site table at all — nothing in a module
 * unit or its host reads one — so vprobe and vfault, both fallible, are linked
 * here together. THE LINK IS ALREADY THE PIN: without the fix this binary does
 * not build. What this case adds is that the pair is live rather than
 * accidentally collapsed — each unit's own entry task runs, and the one that
 * faults still faults while the one that does not still returns its value. A
 * shared or dropped definition would show up as one of them producing the
 * other's output, or none.
 */
void
test_two_fallible_module_units_share_this_binary(void)
{
    char *a = NULL;
    size_t alen = 0;
    FILE *mem_a = open_memstream(&a, &alen);
    TEST_ASSERT_NOT_NULL(mem_a);
    (void)velo_apps_module_command_run("vfault", "main", mem_a, NULL);
    fflush(mem_a);
    fclose(mem_a);

    char *b = NULL;
    size_t blen = 0;
    FILE *mem_b = open_memstream(&b, &blen);
    TEST_ASSERT_NOT_NULL(mem_b);
    (void)velo_apps_module_command_run("vprobe", "main", mem_b, NULL);
    fflush(mem_b);
    fclose(mem_b);

    /* vfault runs to completion: its marker AND its computed quotient. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(a, "vfault ran and did not fault"),
                                 "the second fallible unit did not run");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(a, "12"),
                                 "the second fallible unit's result is wrong");
    /* vprobe still faults where it always did: what it printed before the
     * fault survives, what comes after does not. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(b, VPROBE_FIRST),
                                 "the first fallible unit did not run");
    TEST_ASSERT_NULL_MESSAGE(strstr(b, VPROBE_UNREACHED),
                             "the first fallible unit stopped faulting");
    /* Neither unit produced the other's output — the check a collapsed or
     * dropped definition would fail. */
    TEST_ASSERT_NULL_MESSAGE(strstr(a, VPROBE_FIRST),
                             "vfault emitted vprobe's output");
    TEST_ASSERT_NULL_MESSAGE(strstr(b, "vfault ran and did not fault"),
                             "vprobe emitted vfault's output");
    remove(VPROBE_PATH); /* vprobe's `file=` probe writes it */
    free(a);
    free(b);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_module_command_runs_the_velo_task);
    RUN_TEST(test_print_stream_is_restored_between_commands);
    RUN_TEST(test_fault_mid_command_keeps_what_it_printed);
    RUN_TEST(test_file_keyword_is_not_redirected);
    RUN_TEST(test_argument_line_reaches_the_velo_command);
    RUN_TEST(test_empty_argument_line_is_the_empty_string);
    RUN_TEST(test_main_without_parameters_ignores_the_argument_line);
    RUN_TEST(test_argument_line_is_copied_not_aliased);
    RUN_TEST(test_absent_module_is_reported);
    RUN_TEST(test_generated_manifest_mints_a_runnable_task);
    RUN_TEST(test_two_fallible_module_units_share_this_binary);
    return UNITY_END();
}
