/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/fault_print.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/exit_restore.h"
#include "velo/lang/cgmodule.h"
#include "velo/lang/cgrt.h"
#include "velo/module.h"
#include "velo/task_stdio.h" /* velo_stdio_text_eol */
#include "velo/types.h"
#include "velo/utils/log.h"

/* The text between the path and the label: `:<line>:<col>: `, `: ` or
 * `<line>:<col>: `, so both sinks spell the four shapes once. */
#define REPORT_AT_MAX 32

static void
report_at(char *at, const char *path, uint32_t line, uint32_t col)
{
    if (line > 0) {
        snprintf(at, REPORT_AT_MAX, "%s%u:%u: ", path != NULL ? ":" : "", line,
                 col);
    } else {
        snprintf(at, REPORT_AT_MAX, "%s", path != NULL ? ": " : "");
    }
}

/* THE ONE renderer. The compile-time severities, the runtime fault label (on
 * BOTH backends: the native driver, velo_cgalloc_die and the native deadlock
 * report call velo_lang_fault_print too) and main's error half
 * go through it, so `velo: <path>:<line>:<col>: <label>: <msg>` has a single
 * spelling and tooling that parses one parses all. A NULL @p msg drops the
 * colon half (`velo: <pos>: <label>`): a native fault no call site classified
 * carries no message, and printing nothing beats a fabricated one. */
void
velo_lang_report_line(FILE *out, const char *path, const char *label,
                      uint32_t line, uint32_t col, const char *msg)
{
    /* ONE formatted call per shape: on unbuffered stderr each fprintf is one
     * write(2), so a line cannot be split by another scheduler thread's
     * output (velo_cgalloc_die, a --cores N fault). */
    char at[REPORT_AT_MAX];
    report_at(at, path, line, col);
    fprintf(out, "velo: %s%s%s%s%s%s", path != NULL ? path : "", at, label,
            msg != NULL ? ": " : "", msg != NULL ? msg : "",
            velo_stdio_text_eol());
}

static void
report_format(char *buf, size_t cap, const char *path, const char *label,
              uint32_t line, uint32_t col, const char *msg)
{
    char at[REPORT_AT_MAX];
    report_at(at, path, line, col);
    snprintf(buf, cap, "velo: %s%s%s%s%s", path != NULL ? path : "", at, label,
             msg != NULL ? ": " : "", msg != NULL ? msg : "");
}

void
velo_lang_fault_format(char *buf, size_t cap, const char *path, uint32_t line,
                       uint32_t col, const char *msg)
{
    report_format(buf, cap, path, "runtime error", line, col, msg);
}

void
velo_lang_main_error_format(char *buf, size_t cap, const char *msg)
{
    report_format(buf, cap, NULL, "error", 0, 0, msg);
}

void
velo_lang_fault_print(FILE *out, const char *path, uint32_t line, uint32_t col,
                      const char *msg)
{
    /* Not a severity, so diag.h's severity table does not name it. */
    velo_lang_report_line(out, path, "runtime error", line, col, msg);
}

void
velo_lang_call_depth_end(const char *path, uint32_t line, uint32_t col)
{
    velo_lang_fault_print(stderr, path, line, col,
                          velo_lang_fault_text(VELO_LANG_FAULT_CALL_DEPTH));
    fflush(NULL);
    velo_exit_restore_run();
    _Exit(1);
}

void
velo_lang_main_error_print(FILE *out, const char *msg)
{
    /* `error` reads like an uncaught exception's report, position-less, and
     * matches the compile-time error severity's name on purpose. */
    velo_lang_report_line(out, NULL, "error", 0, 0, msg);
}

void
velo_lang_write_error_log(void)
{
    velo_lang_report_line(stderr, NULL, "warning", 0, 0,
                          "write error: a failed write to a File was never "
                          "reported (fs.sync, fs.close_checked)");
}

void
velo_lang_fault_dropped(velo_error_code_t code, const char *msg)
{
    if (code == VELO_ERROR_FILE_WRITE) {
        velo_lang_write_error_log(); /* DEC-FILE-47: the first fault wins */
    }
    VELO_DEBUG("a fault in a defer during fault cleanup is dropped "
               "(code %d%s%s)",
               (int)code, msg != NULL ? ": " : "", msg != NULL ? msg : "");
}

void
velo_cgmodule_finish(velo_module_result_cell_t *velo__c, int64_t velo__ret,
                     velo_error_code_t velo__fault, char *velo__err,
                     const velo_cg_site_t *velo__site, const char *velo__msg,
                     bool velo__cancelled)
{
    velo_module_result_t *velo__r = &velo__c->result;
    velo__r->struct_bytes = (uint32_t)sizeof *velo__r;
    velo__r->fault = (int32_t)velo__fault;
    if (velo__fault != VELO_SUCCESS) {
        velo__r->status = 1;
        bool velo__placed = velo__site != NULL && velo__site->line > 0;
        velo_lang_fault_format(velo__r->text, sizeof velo__r->text,
                               velo__placed ? velo__site->path : NULL,
                               velo__placed ? velo__site->line : 0,
                               velo__placed ? velo__site->col : 0, velo__msg);
    } else if (velo__err != NULL) {
        velo__r->status = 1;
        velo_lang_main_error_format(velo__r->text, sizeof velo__r->text,
                                    velo__err);
    } else if (velo__cancelled) {
        velo__r->status = 1;
        snprintf(velo__r->text, sizeof velo__r->text, "cancelled");
    } else {
        /* A value that truncates to zero is still a failure. */
        int32_t velo__s = (int32_t)velo__ret;
        velo__r->status = velo__s == 0 && velo__ret != 0 ? 1 : velo__s;
    }
    free(velo__err);
    velo_module_result_publish(velo__c);
}
