/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_module_park.c
 * @brief `velo --emit-module` tasks that SUSPEND: run on a host engine.
 *
 * Each fixture parks before it prints, so a pass needs a real resume. The
 * synchronous shell bridge has no engine and must refuse them by name.
 */

#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/module_command.h"
#include "velo/lang/cg_engine.h"
#include "velo/lang/fault_print.h"
#include "velo/module.h"
#include "velo/nursery.h"
#include "velo/ref.h"
#include "velo/task.h"
#include "velo/types.h"

#include "test_helpers.h"
#include "unity.h"

extern const velo_module_manifest_t velo_module_vpark;
extern const velo_module_manifest_t velo_module_vparklist;
extern const velo_module_manifest_t velo_module_vparkdom;
extern const velo_module_manifest_t velo_module_vparkdomarg;
extern const velo_module_manifest_t velo_module_vparkcancel;
extern const velo_module_manifest_t velo_module_vparkfault;
extern const velo_module_manifest_t velo_module_vparkerror;
extern const velo_module_manifest_t velo_module_vmulti;
extern const velo_module_manifest_t velo_module_vmultiabi;
extern const velo_module_manifest_t velo_module_vresstatus;
extern const velo_module_manifest_t velo_module_vresfault;
extern const velo_module_manifest_t velo_module_vreserror;

#define OUT_MAX 4096

void
setUp(void)
{
    velo_module_reset();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vpark));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparklist));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparkdom));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparkdomarg));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparkcancel));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparkfault));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vparkerror));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vmulti));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vmultiabi));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vresstatus));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vresfault));
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vreserror));
}

void
tearDown(void)
{
    velo_module_reset();
}

/* Mint from a buffer that dies before the task runs, the shell's own shape. */
static velo_task_header_t *
make_from_dead_buffer(const char *module, const char *line)
{
    char *borrowed = strdup(line);
    TEST_ASSERT_NOT_NULL(borrowed);
    velo_task_header_t *t = velo_module_make(module, "main", borrowed);
    free(borrowed);
    TEST_ASSERT_NOT_NULL(t);
    return t;
}

static void
run_and_capture(velo_task_header_t *t, char *out)
{
    int saved;
    FILE *cap = velo_capture_stdout_begin(&saved);
    if (cap == NULL) {
        velo_task_destroy(t);
        TEST_FAIL_MESSAGE("cannot capture stdout");
        return;
    }
    velo_error_code_t rc = velo_cg_run_task(t);
    velo_capture_stdout_end(saved, cap, out, OUT_MAX);
    velo_task_destroy(t);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
}

static void
test_str_args_survive_the_park(void)
{
    char out[OUT_MAX];
    run_and_capture(make_from_dead_buffer("vpark", "a  b"), out);
    TEST_ASSERT_EQUAL_STRING("[a  b]\n", out);
}

static void
test_list_args_survive_the_park(void)
{
    char out[OUT_MAX];
    run_and_capture(make_from_dead_buffer("vparklist", " a  b c "), out);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
}

static void
test_domain_owner_entry_joins_its_child(void)
{
    velo_task_header_t *t = velo_module_make("vparkdom", "main", NULL);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_NOT_NULL_MESSAGE(velo_task_mailbox_of(t),
                                 "a Domain owner must be messaging-tier");
    char out[OUT_MAX];
    run_and_capture(t, out);
    TEST_ASSERT_EQUAL_STRING("42\n", out);
}

static void
test_domain_owner_entry_reads_its_args(void)
{
    char out[OUT_MAX];
    run_and_capture(make_from_dead_buffer("vparkdomarg", "xyz"), out);
    TEST_ASSERT_EQUAL_STRING("xyz:42\n", out);
}

/* The engine-less bridge cannot resume a task, so it must refuse before the
 * first slice: nothing printed by the body, no state left behind. */
static void
test_sync_bridge_refuses_by_name(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_FALSE(velo_apps_module_command_run("vpark", "main", mem, "x"));
    fclose(mem);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "declares that it suspends"), buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "[x]"), "the body ran");
    free(buf);
}

/* Several live instances at once: all module state must be per instance. A
 * host task owns them under its nursery, which is what velo_module_spawn is. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    int slices;
} two_host_t;

/* Enough slices for the child to have reached its park. */
#define CANCEL_AFTER_SLICES 1000

static velo_task_status_t
two_host_run(velo_task_header_t *self)
{
    two_host_t *h = VELO_CONTAINER_OF(self, two_host_t, header.base);
    VELO_TASK_INFO(0, 1, 0, "two-host", "Owns module tasks",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING);
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
    velo_nursery_init(&h->nursery, self);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_module_spawn(&h->nursery, "vpark", "main", "1"));
    TEST_ASSERT_EQUAL_INT(0,
                          velo_module_spawn(&h->nursery, "vpark", "main", "2"));
    TEST_ASSERT_EQUAL_INT(
        0, velo_module_spawn(&h->nursery, "vparkdom", "main", NULL));

YIELD:
    velo_nursery_drain(&h->nursery, self, NULL, NULL);
    if (h->nursery.outstanding > 0) {
        VELO_TASK_YIELD(self);
    }
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;

terminate:
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

/* Cancelled while parked on a long timer: the owner's cancel must unwind the
 * task, running its defer and joining its child, so the run ends at all. */
static velo_task_status_t
cancel_host_run(velo_task_header_t *self)
{
    two_host_t *h = VELO_CONTAINER_OF(self, two_host_t, header.base);
    VELO_TASK_INFO(0, 1, 0, "cancel-host", "Cancels a parked module task",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING);
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
    velo_nursery_init(&h->nursery, self);
    TEST_ASSERT_EQUAL_INT(
        0, velo_module_spawn(&h->nursery, "vparkcancel", "main", NULL));

YIELD:
    h->slices++;
    if (h->slices == CANCEL_AFTER_SLICES) {
        velo_nursery_cancel(&h->nursery);
    }
    velo_nursery_drain(&h->nursery, self, NULL, NULL);
    if (h->nursery.outstanding > 0) {
        VELO_TASK_YIELD(self);
    }
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;

terminate:
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

static void
test_parked_task_unwinds_on_cancel(void)
{
    two_host_t *h = calloc(1, sizeof *h);
    TEST_ASSERT_NOT_NULL(h);
    velo_messaging_task_header_init(&h->header, 'h', cancel_host_run);
    h->header.base.sched_state = VELO_TASK_STATUS_READY;
    char out[OUT_MAX];
    run_and_capture(&h->header.base, out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "defer ran\n"), out);
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "woke\n"), out);
}

static void
test_two_instances_are_live_at_once(void)
{
    two_host_t *h = calloc(1, sizeof *h);
    TEST_ASSERT_NOT_NULL(h);
    velo_messaging_task_header_init(&h->header, 'h', two_host_run);
    h->header.base.sched_state = VELO_TASK_STATUS_READY;
    char out[OUT_MAX];
    run_and_capture(&h->header.base, out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "[1]\n"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "[2]\n"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "42\n"), out);
}

/* --- the result channel (gitea #201) --- */

/* Drive @p module on the bridge and return what it left in @p out. */
static int
run_result(const char *module, char *out, velo_module_result_t *r)
{
    FILE *mem = fmemopen(out, OUT_MAX, "w");
    TEST_ASSERT_NOT_NULL(mem);
    memset(r, 0x5a, sizeof *r);
    int rc = velo_apps_module_command_run_result(module, "main", mem, NULL, r);
    fclose(mem);
    return rc;
}

static void
test_result_of_a_nonzero_return(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    TEST_ASSERT_EQUAL_INT(1, run_result("vresstatus", out, &r));
    TEST_ASSERT_EQUAL_INT(7, r.status);
    TEST_ASSERT_EQUAL_INT(0, r.fault);
    TEST_ASSERT_EQUAL_STRING("", r.text);
    TEST_ASSERT_EQUAL_STRING("vresstatus ran\n", out);
}

static void
test_result_of_a_fault_names_where(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    TEST_ASSERT_EQUAL_INT(1, run_result("vresfault", out, &r));
    TEST_ASSERT_EQUAL_INT(1, r.status);
    TEST_ASSERT_NOT_EQUAL_INT(0, r.fault);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r.text, "velo: vresfault.velo:10:"),
                                 r.text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r.text, "runtime error"), r.text);
    TEST_ASSERT_EQUAL_STRING("before\n", out);
}

static void
test_result_of_an_error_half(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    TEST_ASSERT_EQUAL_INT(1, run_result("vreserror", out, &r));
    TEST_ASSERT_EQUAL_INT(1, r.status);
    TEST_ASSERT_EQUAL_INT(0, r.fault);
    TEST_ASSERT_EQUAL_STRING("velo: error: #VresError", r.text);
}

static void
test_result_of_a_fault_after_a_park(void)
{
    velo_task_header_t *t = velo_module_make("vparkfault", "main", NULL);
    TEST_ASSERT_NOT_NULL(t);
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(0,
                                  velo_module_task_result("vparkfault", t, &r),
                                  "a task that has not run has no result");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_cg_run_task(t));
    TEST_ASSERT_EQUAL_INT(1, velo_module_task_result("vparkfault", t, &r));
    TEST_ASSERT_EQUAL_INT(1, r->status);
    TEST_ASSERT_NOT_EQUAL_INT(0, r->fault);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r->text, "vparkfault.velo:10:"),
                                 r->text);
    velo_task_destroy(t);
}

/* A host keeps its own reference so it can read a task the nursery has reaped.
 * Cancelled on a long park, the task must not read as a success. */
typedef struct {
    velo_messaging_task_header_t header;
    velo_nursery_t nursery;
    velo_task_header_t *child;
    int slices;
} watch_host_t;

static velo_task_status_t
watch_host_run(velo_task_header_t *self)
{
    watch_host_t *h = VELO_CONTAINER_OF(self, watch_host_t, header.base);
    VELO_TASK_INFO(0, 1, 0, "watch-host", "Cancels and reads a module task",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING);
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
    velo_nursery_init(&h->nursery, self);
    h->child = velo_module_make("vparkcancel", "main", NULL);
    TEST_ASSERT_NOT_NULL(h->child);
    velo_ref_inc(&h->child->refc);
    TEST_ASSERT_TRUE(velo__nursery_spawn(&h->nursery, h->child));

YIELD:
    h->slices++;
    if (h->slices == CANCEL_AFTER_SLICES) {
        velo_nursery_cancel(&h->nursery);
    }
    velo_nursery_drain(&h->nursery, self, NULL, NULL);
    if (h->nursery.outstanding > 0) {
        VELO_TASK_YIELD(self);
    }
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;

terminate:
    velo_nursery_fini(&h->nursery);
    return VELO_TASK_STATUS_SUCCESS;
}

static void
test_result_of_a_cancelled_task(void)
{
    watch_host_t *h = calloc(1, sizeof *h);
    TEST_ASSERT_NOT_NULL(h);
    velo_messaging_task_header_init(&h->header, 'h', watch_host_run);
    h->header.base.sched_state = VELO_TASK_STATUS_READY;
    char out[OUT_MAX];
    velo_task_header_t *child = NULL;
    int saved;
    FILE *cap = velo_capture_stdout_begin(&saved);
    if (cap == NULL) {
        TEST_FAIL_MESSAGE("cannot capture stdout");
        return;
    }
    velo_error_code_t rc = velo_cg_run_task(&h->header.base);
    velo_capture_stdout_end(saved, cap, out, OUT_MAX);
    child = h->child;
    velo_task_destroy(&h->header.base);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_NOT_NULL(child);
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_EQUAL_INT(1, velo_module_task_result("vparkcancel", child, &r));
    TEST_ASSERT_EQUAL_INT(1, r->status);
    TEST_ASSERT_EQUAL_STRING("cancelled", r->text);
    velo_task_release(child);
}

/* What a shell row says, built on the same fixtures. */
static void
test_report_prints_the_failure(void)
{
    char out[OUT_MAX];
    FILE *mem = fmemopen(out, OUT_MAX, "w");
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_FALSE(
        velo_apps_module_command_report("vresstatus", "main", mem, NULL));
    TEST_ASSERT_FALSE(
        velo_apps_module_command_report("vresfault", "main", mem, NULL));
    fclose(mem);
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "exit status"), out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "vresfault.velo:10:"), out);
}

static void
test_result_of_an_error_half_after_a_park(void)
{
    velo_task_header_t *t = velo_module_make("vparkerror", "main", NULL);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_cg_run_task(t));
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_EQUAL_INT(1, velo_module_task_result("vparkerror", t, &r));
    TEST_ASSERT_EQUAL_INT(1, r->status);
    TEST_ASSERT_EQUAL_INT(0, r->fault);
    TEST_ASSERT_EQUAL_STRING("velo: error: #VparkError", r->text);
    velo_task_destroy(t);
}

/* Terminated before its first slice: it still leaves a record. */
static void
test_result_of_a_task_terminated_before_it_ran(void)
{
    velo_task_header_t *t = velo_module_make("vpark", "main", "x");
    TEST_ASSERT_NOT_NULL(t);
    t->sched_state = VELO_TASK_STATUS_TERMINATING;
    (void)velo_task_drive(t, 0);
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_EQUAL_INT(1, velo_module_task_result("vpark", t, &r));
    TEST_ASSERT_EQUAL_STRING("cancelled", r->text);
    velo_task_destroy(t);
}

/* A record from a module built against a shorter one: only what it knew is
 * read, and a newer field stays zero. */
static void
test_result_copy_reads_only_what_the_module_wrote(void)
{
    velo_module_result_t from;
    memset(&from, 0x5a, sizeof from);
    from.struct_bytes = (uint32_t)offsetof(velo_module_result_t, text);
    from.status = 3;
    velo_module_result_t to;
    velo_module_result_copy(&to, &from);
    TEST_ASSERT_EQUAL_INT(3, to.status);
    TEST_ASSERT_EQUAL_INT(0, to.text[0]);
}

static void
test_result_text_is_cut_to_fit(void)
{
    char big[VELO_MODULE_RESULT_TEXT_MAX * 2];
    memset(big, 'm', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    velo_module_result_t r = {0};
    velo_lang_fault_format(r.text, sizeof r.text, NULL, 0, 0, big);
    TEST_ASSERT_EQUAL_size_t(VELO_MODULE_RESULT_TEXT_MAX - 1, strlen(r.text));
}

/* The promise of the publish: a reader on another thread that sees the flag
 * sees the whole record. TSan is what gives this case teeth. */
typedef struct {
    velo_task_header_t *task;
    int status;
    char text[VELO_MODULE_RESULT_TEXT_MAX];
} reader_t;

static void *
reader_main(void *arg)
{
    reader_t *rd = arg;
    const velo_module_result_t *r = NULL;
    while (velo_module_task_result("vparkfault", rd->task, &r) == 0) {
        sched_yield();
    }
    rd->status = r->status;
    snprintf(rd->text, sizeof rd->text, "%s", r->text);
    return NULL;
}

static void
test_result_is_read_from_another_thread(void)
{
    reader_t rd = {.task = velo_module_make("vparkfault", "main", NULL)};
    TEST_ASSERT_NOT_NULL(rd.task);
    pthread_t th;
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&th, NULL, reader_main, &rd));
    velo_error_code_t rc = velo_cg_run_task(rd.task);
    TEST_ASSERT_EQUAL_INT(0, pthread_join(th, NULL));
    velo_task_destroy(rd.task);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT(1, rd.status);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(rd.text, "vparkfault.velo:10:"),
                                 rd.text);
}

/* --- several tasks per module (gitea #338) --- */

/* Mint @p task from vmulti, run it on an engine, and read how it ended. */
static void
run_entry(const char *module, const char *task, const char *args, char *out,
          velo_module_result_t *r)
{
    char *borrowed = args != NULL ? strdup(args) : NULL;
    velo_task_header_t *t = velo_module_make(module, task, borrowed);
    free(borrowed);
    TEST_ASSERT_NOT_NULL_MESSAGE(t, task);
    int saved;
    FILE *cap = velo_capture_stdout_begin(&saved);
    if (cap == NULL) {
        velo_task_destroy(t);
        TEST_FAIL_MESSAGE("cannot capture stdout");
        return;
    }
    velo_error_code_t rc = velo_cg_run_task(t);
    velo_capture_stdout_end(saved, cap, out, OUT_MAX);
    const velo_module_result_t *got = NULL;
    int have = velo_module_task_result(module, t, &got);
    if (have == 1) {
        velo_module_result_copy(r, got);
    }
    velo_task_destroy(t);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, task);
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, have, task);
}

static void
test_multi_table_names_every_entry(void)
{
    TEST_ASSERT_EQUAL_size_t(10, velo_module_vmulti.task_count);
    TEST_ASSERT_NULL_MESSAGE(velo_module_make("vmulti", "vmulti_shared", NULL),
                             "a helper is not an entry");
    TEST_ASSERT_NULL(velo_module_make("vmulti", "no_such_task", NULL));
}

static void
test_multi_each_entry_runs(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    run_entry("vmulti", "line", "a  b", out, &r);
    TEST_ASSERT_EQUAL_STRING("line [a  b] 2\n", out);
    TEST_ASSERT_EQUAL_INT(5, r.status);
    run_entry("vmulti", "words", " a b  c ", out, &r);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    run_entry("vmulti", "waits", "x", out, &r);
    TEST_ASSERT_EQUAL_STRING("waits [x] 10\nwaits defer\n", out);
    TEST_ASSERT_EQUAL_INT(6, r.status);
    run_entry("vmulti", "counts", "a b c", out, &r);
    TEST_ASSERT_EQUAL_STRING("3\n", out);
    run_entry("vmulti", "owns", "y", out, &r);
    TEST_ASSERT_EQUAL_STRING("y:42\n", out);
    run_entry("vmulti", "nothing", NULL, out, &r);
    TEST_ASSERT_EQUAL_STRING("nothing\n", out);
    TEST_ASSERT_EQUAL_INT(0, r.status);
    run_entry("vmulti", "main", NULL, out, &r);
    TEST_ASSERT_EQUAL_STRING("42\n", out);
}

static void
test_multi_each_entry_reports_its_failure(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    run_entry("vmulti", "fails", NULL, out, &r);
    TEST_ASSERT_EQUAL_STRING("velo: error: #VmultiError", r.text);
    run_entry("vmulti", "waitfails", NULL, out, &r);
    TEST_ASSERT_EQUAL_STRING("velo: error: #VmultiError", r.text);
    run_entry("vmulti", "faults", NULL, out, &r);
    TEST_ASSERT_NOT_EQUAL_INT(0, r.fault);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r.text, "vmulti.velo:"), r.text);
}

static void
test_multi_sync_bridge_tells_entries_apart(void)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_module_result_t r = {0};
    TEST_ASSERT_EQUAL_INT(
        1, velo_apps_module_command_run_result("vmulti", "line", mem, "z", &r));
    TEST_ASSERT_EQUAL_INT(5, r.status);
    TEST_ASSERT_LESS_THAN_INT(0, velo_apps_module_command_run_result(
                                     "vmulti", "waits", mem, "z", NULL));
    fclose(mem);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "line [z] 2\n"), buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "declares that it suspends"), buf);
    free(buf);
}

/* An instance of a task from another module is not this module's entry. */
static void
test_multi_reader_does_not_read_a_stranger(void)
{
    velo_task_header_t *t = velo_module_make("vpark", "main", "x");
    TEST_ASSERT_NOT_NULL(t);
    const velo_module_result_t *r = NULL;
    TEST_ASSERT_EQUAL_INT(0, velo_module_task_result("vmulti", t, &r));
    velo_task_destroy(t);
}

static void
test_multi_entry_runs_under_a_prefix(void)
{
    char out[OUT_MAX];
    velo_module_result_t r = {0};
    run_entry("vmultiabi", "waits", "k", out, &r);
    TEST_ASSERT_EQUAL_STRING("abi [k]\n", out);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_str_args_survive_the_park);
    RUN_TEST(test_list_args_survive_the_park);
    RUN_TEST(test_domain_owner_entry_joins_its_child);
    RUN_TEST(test_domain_owner_entry_reads_its_args);
    RUN_TEST(test_sync_bridge_refuses_by_name);
    RUN_TEST(test_parked_task_unwinds_on_cancel);
    RUN_TEST(test_two_instances_are_live_at_once);
    RUN_TEST(test_result_of_a_nonzero_return);
    RUN_TEST(test_result_of_a_fault_names_where);
    RUN_TEST(test_result_of_an_error_half);
    RUN_TEST(test_result_of_a_fault_after_a_park);
    RUN_TEST(test_result_of_a_cancelled_task);
    RUN_TEST(test_report_prints_the_failure);
    RUN_TEST(test_result_of_an_error_half_after_a_park);
    RUN_TEST(test_result_of_a_task_terminated_before_it_ran);
    RUN_TEST(test_result_copy_reads_only_what_the_module_wrote);
    RUN_TEST(test_result_text_is_cut_to_fit);
    RUN_TEST(test_result_is_read_from_another_thread);
    RUN_TEST(test_multi_table_names_every_entry);
    RUN_TEST(test_multi_each_entry_runs);
    RUN_TEST(test_multi_each_entry_reports_its_failure);
    RUN_TEST(test_multi_sync_bridge_tells_entries_apart);
    RUN_TEST(test_multi_reader_does_not_read_a_stranger);
    RUN_TEST(test_multi_entry_runs_under_a_prefix);
    return UNITY_END();
}
