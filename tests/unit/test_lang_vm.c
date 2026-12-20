/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_vm.c
 * @brief Unit tests for the domain.velo bytecode compiler + VM (vm.h).
 *
 * Lex + parse + compile to bytecode, execute on the stackless VM, and check the
 * resulting value. Covers VM-1 (scalar operand-stack core), VM-2 (lists:
 * literals/index/len, and `for … in` via jumps), VM-3 (user-task calls on a
 * call-frame stack, via velo_lang_compile_program + velo_lang_vm_run), VM-4
 * (`sleep`: suspend + resume on the engine, incl. from inside a loop or a
 * called task), and VM-5
 * (`with Domain()` + `spawn`: a nursery join over child VM-tasks).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_VERSION: the velo.version() pin's one source */
#include "velo/core/extern_tier.h" /* the dispatch test's tier count seam */
#include "velo/io.h" /* VELO_IO_READ / VELO_IO_WRITE (@io access modes) */
#include "velo/lang/bytecode.h"
#include "velo/lang/dict.h" /* the keys()/values() producers' source dict */
#include "velo/lang/extern_ffi.h" /* the Out[T] result tuple's kinds (S3b) */
#include "velo/lang/lexer.h"
#include "velo/lang/list.h"        /* the element stamp (gitea #412 S3a) */
#include "velo/lang/native.h"      /* the velo_lang_build_* list producers */
#include "velo/lang/par_verdict.h" /* the sequential collectors */
#include "velo/lang/parser.h"
#include "velo/lang/print_stream.h" /* the EMB4 print-stream pin */
#include "velo/lang/slot.h"         /* velo_lang_slot_admits (the slot rule) */
#include "velo/lang/string.h"       /* the producers' string pool */
#include "velo/lang/struct.h"       /* the layout stamps (gitea #560 S2) */
#include "velo/lang/trap.h"         /* the numerical guard under test */
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "test_helpers.h"   /* velo_capture_stdout_begin/_end: the stream pins;
                             velo_get_monotonic_time: the cancellation pins */
#include "test_velo_case.h" /* velo_case: load a case from tests/lang_cases */
#include "test_velo_load.h" /* velo_case_load_src: a case that imports */
#include "unity.h"

void
setUp(void)
{
    /* Each vm_case spins up (and tears down) a single-core engine via
     * velo_lang_vm_run, and the global scheduler-id counter only ever advances
     * — velo_scheduler_create refuses once it reaches
     * VELO_CONFIG_MAX_SCHEDULERS (returning NULL, surfaced as OUT_OF_MEMORY).
     * Reset the id space between cases (all schedulers are destroyed by then)
     * so a ~100-case suite never walks past the 64-scheduler ceiling. */
    velo_scheduler_reset_ids();
    /* The print stream is a THREAD-LOCAL that outlives the call that installed
     * it, and a Unity assertion failure longjmps past any in-body restore —
     * exactly the reason the numerical guard is disarmed in tearDown below. A
     * stream leaking out of test_vm_print_honours_the_installed_stream would
     * send every later case's `print` into a tmpfile nobody reads.
     *
     * CAPTURE THE RESET'S RETURN to detect that, rather than re-reading
     * afterwards: a read after the reset can only ever see the reset, so it
     * could not fail on the hazard. Capturing both cleans up AND reports, so a
     * leak cannot cascade. The second assertion pins the sentinel — the default
     * is stdout, which is what `velo prog.velo` rests on. */
    FILE *leaked = velo_lang_set_print_stream(NULL);
    TEST_ASSERT_NULL_MESSAGE(leaked,
                             "a prior case left a print stream installed");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(stdout, velo_lang_print_stream(),
                                  "the default print stream must be stdout");
}

void
tearDown(void)
{
    /* A Unity assertion failure longjmps past any in-body disarm, and the
     * numerical guard is process-global — an armed guard leaking out of a
     * failed trap test would poison every later test in this binary (the
     * sibling binary's tearDown already does this). */
    velo_lang_set_trap_numeric_enabled(false);
    /* test_vm_make_list_stamps_elem_kind turns the parallel rewrite off. */
    velo_lang_par_rewrite_set(true);
}

static char *
wrap_terse(const char *src); /* defined below; injects task docstrings */

/* Compile+run the sole task in @p src on the VM; assert success and return the
 * value. */
static velo_error_code_t
vm_run(const char *src, velo_lang_cell_t *out, velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = velo_lang_cell_none();
    }
    /* The recording checker requires each task to carry a docstring; inject one
     * (as wrap_terse does for prog_run) so bare `task main(): …` cases
     * type-check without every fixture having to spell out a docstring. */
    char *wrapped = wrap_terse(src);
    if (wrapped == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t e = velo_lexer_run(wrapped, strlen(wrapped), &toks);
    if (e == VELO_SUCCESS) {
        e = velo_parse(&toks, &prog, NULL);
    }
    if (e != VELO_SUCCESS) {
        free(wrapped);
        velo_token_list_destroy(&toks);
        return e;
    }
    /* Type-check through the recording checker before compiling, exactly as
     * prog_run / the shipping pipeline do: the VM's de-boxed typed-opcode
     * selection reads node->rtype, so an untyped compile would fall back to the
     * generic tag-dispatched opcodes. The type arena outlives the run (a
     * chunk's print_types borrows it) and is freed after. */
    velo_lang_typeinfo_t *types = NULL;
    e = velo_lang_typecheck_types(prog, diag, &types);
    if (e == VELO_SUCCESS) {
        velo_chunk_t chunk;
        e = velo_lang_compile_task(prog->items.items[0], &chunk, diag);
        if (e == VELO_SUCCESS) {
            e = velo_lang_vm_exec(&chunk, out, diag);
            velo_chunk_free(&chunk);
        }
    }
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(wrapped);
    return e;
}

/* Whether @p line (up to its newline/end) is a top-level `task …:` header —
 * the point after which a docstring is inserted by wrap_terse. */
static bool
is_task_header(const char *line)
{
    if (strncmp(line, "task ", 5) != 0) {
        return false;
    }
    const char *end = strchr(line, '\n');
    end = end != NULL ? end : line + strlen(line);
    while (end > line &&
           (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
        end--; /* trailing space / CRLF carriage return before the newline */
    }
    return end > line && end[-1] == ':'; /* a full header, not a wrapped sig */
}

/* The vm.velo corpus + the inline VM sources are TERSE — they predate the
 * mandatory-docstring rule and were only ever compiled+run, never type-checked.
 * To route them through the SAME recording checker the production pipeline uses
 * (so the VM sees rtypes and emits typed, tag-free opcodes), wrap a terse
 * source to satisfy the docstring rule: a module docstring at the top and a
 * docstring as each task's first statement. Mirrors the parity harness's
 * module-docstring prepend (assert_parity), extended to per-task docstrings.
 * Idempotent — a module/task position that already holds a string literal is
 * left alone. Caller frees the returned buffer. */
static char *
wrap_terse(const char *src)
{
    size_t cap = strlen(src) * 3 + 64; /* injections are small vs the bodies */
    char *out = malloc(cap);
    if (out == NULL) {
        return NULL;
    }
    size_t o = 0;
    const char *first = src;
    while (*first == '\n' || *first == ' ' || *first == '\t' ||
           *first == '\r') {
        first++;
    }
    if (*first != '"' && *first != '\'') {
        o += (size_t)sprintf(out + o, "\"\"\"m\"\"\"\n");
    }
    for (const char *p = src; *p != '\0';) {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) + 1 : strlen(p);
        memcpy(out + o, p, len);
        o += len;
        if (is_task_header(p)) {
            const char *q = p + len; /* first char of the next line */
            while (*q == ' ' || *q == '\t' || *q == '\r') {
                q++;
            }
            if (*q != '"' && *q != '\'') {
                o += (size_t)sprintf(out + o, "    \"\"\"d\"\"\"\n");
            }
        }
        p += len;
    }
    out[o] = '\0';
    return out;
}

static velo_error_code_t
prog_run(const char *src, velo_lang_cell_t *out, velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = velo_lang_cell_none();
    }
    char *wrapped = wrap_terse(src);
    if (wrapped == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    velo_error_code_t e = velo_lexer_run(wrapped, strlen(wrapped), &toks);
    if (e == VELO_SUCCESS) {
        e = velo_parse(&toks, &prog, NULL);
    }
    if (e != VELO_SUCCESS) {
        free(wrapped);
        velo_token_list_destroy(&toks);
        return e;
    }
    /* Type-check through the recording checker before compiling, exactly as the
     * shipping pipeline (velo_lang_run_source_vm) does — the VM's de-boxed
     * typed-opcode selection reads node->rtype, and an untyped compile would
     * fall back to the generic tag-dispatched opcodes. The type arena outlives
     * the run (a chunk's print_types borrows it), freed after. */
    velo_lang_typeinfo_t *types = NULL;
    e = velo_lang_typecheck_types(prog, diag, &types);
    if (e == VELO_SUCCESS) {
        velo_lang_program_t program;
        e = velo_lang_compile_program(prog, &program, diag);
        if (e == VELO_SUCCESS) {
            e = velo_lang_vm_run(&program, "main", out, NULL, diag);
            velo_lang_program_free(&program);
        }
    }
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(wrapped);
    return e;
}

/* Load a case from lang_cases/<group>.velo and run its whole program
 * (prog_run).
 */
static velo_error_code_t
vm_case(const char *group, const char *name, velo_lang_cell_t *out,
        velo_lang_eval_diag_t *diag)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t e = prog_run(src, out, diag);
    free(src);
    return e;
}

/* Load a case and run it as a single task/expression (vm_run). */
static velo_error_code_t
task_case(const char *group, const char *name, velo_lang_cell_t *out,
          velo_lang_eval_diag_t *diag)
{
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t e = vm_run(src, out, diag);
    free(src);
    return e;
}

/* ========================================================================== */
/* Scalar arithmetic via the VM                                              */
/* ========================================================================== */

/* THE LAZINESS PIN (lazy-generators slice 2, review S3): the seven codegen
 * parity cases compare native against the VM ORACLE's stream, so a change
 * reverting BOTH backends to eager would still pass them — this test pins
 * the LITERAL interleaved stream on the VM, so a silent revert-to-eager
 * (`p p p c c c`) fails loudly instead. */
void
test_vm_gen_lazy_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\np 2\nc 2\n", out);
}

/* gitea #674: OP_PRINT renders its arguments by the types the compiler
 * appends CONSECUTIVELY to the chunk's type table -- but an argument's own
 * code may append to that table too (a by-reference recv's element type, an
 * append's copy-on-write key). Appending each type right after its argument
 * interleaved those entries, so `print(recv(ch) == None)` rendered the bool
 * by the channel's element type (`<value>`), and every later argument shifted
 * by one (a float printed as its bit pattern). The C backend declines a recv
 * buried in an expression, so only an absolute VM stdout pin sees this. */
/* gitea #72 S4d review Blocker B1: `__eq__(self, other: <protocol>)` through
 * a Set's dedup -- vm_call_dunder binds `other` as the parameter's two-slot
 * cell, not a bare pointer. An absolute stdout pin: native cannot compile
 * this shape (filed separately), so no parity gate sees it; the Debug lane
 * aborts the run on the wrong binding, Release printed `3 False`. */
void
test_vm_eq_protocol_other_matched(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "eq_protocol_other_matched", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("2\nTrue\n", out);
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
}

/* gitea #1160: a CALL scope that parks before its return (the C backend
 * declines the call, so only this absolute VM pin sees it): the rewind after
 * the wake frees the call's garbage, its str result copied across. */
void
test_vm_call_scope_parks(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "call_scope_parks", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("10 43\n", out);
}

/* A mapping pattern on the ok half of a `T ! E` match reads the ok half only
 * (gitea #1458; the C backend declines a `Dict ! E`, so only this VM pin sees
 * it). */
void
test_vm_match_mapping_ok_half(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "match_mapping_ok_half", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("a 3 a 3\nbad -2 bad -2\n", out);
}

void
test_vm_print_arg_appends_type_table(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "print_arg_appends_type_table", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("False\nTrue 2.5\na 3 3.5 True\n#C\n"
                             "0 None 1 4.5\n",
                             out);
}

/* THE VM'S `velo.version()`, AGAINST THE MACRO ITSELF.
 *
 * The shell's `version` command is velo-written, but it runs as a MODULE —
 * generated C calling velo_velolang_version() directly — so
 * test_shell_version_to_buffer pins the C backend's arm and is structurally
 * blind to the VM's. Nothing else in the tree calls version() at all, which a
 * review proved by planting a hard-coded "9.9.9" in nat_velo_version and
 * watching 133/133 tests pass, every ASan gate included.
 *
 * What this pins is the claim velolang.h and docs/modules.md both make: the
 * two backends read ONE object built from ONE spelling of VELO_VERSION, so
 * they cannot report different versions. A parity case could not pin it — both
 * backends would agree on a wrong answer — so an ABSOLUTE expectation against
 * the macro is the only shape that works, on each backend separately.
 *
 * The returned length is checked too: an empty answer would otherwise satisfy
 * a stdout compare that had also gone empty.
 *
 * THROUGH THE LOADER (velo_case_load), not vm_case: the case says
 * `from velo.core import version`, and the import graph belongs to the loader —
 * vm_case lexes and parses the buffer directly and cannot resolve a stdlib
 * import (measured: VELO_ERROR 1303). This is the first case in the `vm` group
 * that imports anything, which is why the loader path had not been needed
 * here before. */
void
test_vm_velo_version(void)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_error_code_t e = velo_case_load("vm", "velo_version", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    char out[256] = {0};
    int cap = velo_capture_stdout_end(saved_fd, otmp, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(0, cap);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_STRING(VELO_VERSION "\n", out);
    TEST_ASSERT_EQUAL_INT64((int64_t)(sizeof VELO_VERSION - 1), v.as.i);
}

/* gitea #571: every escape out of a lazy generator pull frees its instance
 * — a `return`, a `fail`, a `!` (mid-expression, and a fallible pull's own
 * failure inside an outer lazy loop), a `break`, a labelled `break` /
 * `continue` out of the outer loop — so the VM's per-task instance pool
 * never holds more than the lazy nesting (two) at once, however often the
 * escapes run. Before the fix every `!` left both of its levels linked until
 * task end: the peak grew with the 200 iterations. */
void
test_vm_gen_escape_kinds_free(void)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_error_code_t e =
        velo_case_load("vm", "gen_escape_kinds_free", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    velo_lang_vm_gen_pool_peak_reset();
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    uint32_t peak = velo_lang_vm_gen_pool_peak();
    char out[64] = {0};
    int cap = velo_capture_stdout_end(saved_fd, otmp, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(0, cap);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_STRING("2200\n", out);
    TEST_ASSERT_EQUAL_INT64(2200, v.as.i);
    /* Two lazy levels deep at most; the escapes ran 200 times each. */
    TEST_ASSERT_EQUAL_UINT32(2, peak);
}

/* gitea #568 S6: the VM's generator RECORDS are reused off a per-task free
 * list. The g() records: 1000 sequential instances, one allocation. The
 * cd() chain: 31 instances held at once (one record each), all released at
 * its end with VELO_GEN_FREE_MAX (8) kept, so the second chain allocates 23
 * and re-mints 8: 1 + 31 + 23 = 55. A release that forgot the free list
 * allocates 1062 (and leaks under LSan); a bound of 1 instead of 8,
 * 1 + 31 + 30 = 62. */
void
test_vm_gen_record_reuse_allocs(void)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e =
        velo_case_load("vm", "gen_record_reuse_allocs", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    velo_lang_vm_gen_record_allocs_reset();
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    uint32_t allocs = velo_lang_vm_gen_record_allocs();
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(1002, v.as.i);
    TEST_ASSERT_EQUAL_UINT32(55, allocs);
}

/* gitea #568 S6: a generator's frame runs on its consumer's vm_state, whose
 * owner is the task -- but the frame (and a helper it calls) acts for NO
 * task: set_priority faults as it did on the owner-less sub-VM. Without
 * vm_task_owner the band is silently changed and the run returns 1. */
void
test_vm_gen_helper_set_priority_no_task(void)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e =
        velo_case_load("vm", "gen_helper_set_priority_no_task", &loaded, NULL);
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    }
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, e);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "has no task here"),
                                 diag.msg);
}

/* gitea #568 S6 (soundness review S1), then gitea #718: a reply() through a
 * helper a generator calls owes no call -- the generator frame acts for no
 * task. The checker now refuses the program (the transitive generator rule),
 * so the run never starts; CHAN_REPLY's run-time "no call owed" fault stays
 * in vm.c as the BELT, unreachable from a checked program (the case keeps its
 * shape as the record of what the belt answered: the asker's ask failed,
 * where without the floor test the reply answered the consumer task's call
 * and the run returned 12). */
void
test_vm_gen_helper_reply_no_call_owed(void)
{
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e =
        velo_case_load("vm", "gen_helper_reply_no_call_owed", &loaded, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    velo_lang_cell_t v;
    v.as.i = -1;
    velo_lang_eval_diag_t diag = {0};
    e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, e);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "cannot reply()"), diag.msg);
}

/* The METHOD form's literal interleaved stream — a concrete-receiver
 * generator method pulls lazily (self rides as argument 0); an eager
 * revert would print `p 3 p 6 p 9 c 3 c 6 c 9` and fail loudly. */
void
test_vm_gen_lazy_method_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_method_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(18, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 3\nc 3\np 6\nc 6\np 9\nc 9\n", out);
}

/* The KEYWORD-argument form's literal interleaved stream. Two pins in one
 * string: the interleaving (an eager revert prints `p 1 p 2 p 3 c 1 c 2
 * c 3`), and the BY-NAME binding — `hi` is written first, so a positional
 * read would set lo=4/hi=1 and print nothing at all. */
void
test_vm_gen_lazy_kwarg_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_kwarg_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 1\nc 1\np 2\nc 2\np 3\nc 3\n", out);
}

/* An OMITTED DEFAULTED parameter's literal interleaved stream. The default
 * (base = 100) is visible in every printed value, so a pull that skipped it
 * prints `p 0 … c 2` and totals 3 rather than 303 — the native emitter's
 * `{0}`-initialised state struct did exactly that with the fence lifted. */
void
test_vm_gen_lazy_default_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_default_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(303, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 100\nc 100\np 101\nc 101\np 102\nc 102\n", out);
}

/* A FALLIBLE generator's failure reaches its consumer, and is not a silent
 * end-of-stream.
 *
 * THE BUG THIS PINS, measured with the parser fence down before any of this
 * existed: `fail E` inside a generator body is an ORDINARY RETURN of the error
 * value (compiler.c's VELO_AST_FAIL), so the sub-VM completed with status
 * SUCCESS, gen_pull reported DONE, and the consumer saw an EMPTY, SUCCESSFUL
 * stream — the loop ended normally and the enclosing task returned 0.
 *
 * THE OUTPUT PINS THE INTERLEAVING, and it CHANGED IN SLICE 2 exactly as slice
 * 1 predicted it would. Eagerly it was "p 0", "p 1", then the failure with NO
 * "c" line — the generator ran to its failure before the loop body ran at all.
 * Lazily it is p/c/p/c: production interleaves with consumption and the
 * failure arrives mid-stream.
 *
 * THE OBSERVABLE THAT CHANGED WITH IT, and the reason this was written out
 * rather than loosened: an EAGER failed iteration delivered ZERO elements,
 * while a LAZY one necessarily delivers those produced before the failure. A
 * consumer with side effects sees them now. That is inherent to pulling
 * lazily, not a defect, but it is a semantic change and it had to be made
 * deliberately rather than discovered. */
void
test_vm_gen_fallible_propagates(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_fallible_propagates", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(7, v.as.i,
                                    "the consumer's `!` must propagate the "
                                    "generator's failure, not end the stream");
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\ncaught at two\n", out);
}

/* gitea #154 S4, VM-only: a sync call through a LAMBDA frame (the C backend
 * declines a parking lambda). The lambda frame owes nothing — nothing can be
 * armed in an expression body — and the multi-frame cursor passes through
 * it: the callee's chain, then the caller's. */
void
test_vm_defer_on_cancel_lambda_frame(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "defer_on_cancel_lambda_frame", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("inner defer ran\nmid defer ran\n"
                             "main after block\n",
                             out);
}

/* gitea #154 S3: a fallible generator pull's propagate edge leaving a Domain,
 * cancelled while it joins (natively too since #1670: codegen's
 * domain_loop_bang_cancelled). Keyed on
 * the pull site's `!` (as the cancel plan walks it), so the block defer that
 * ran on the way out does not run again (§4.3). */
void
test_vm_defer_on_cancel_gen_pull_escape_join(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "defer_on_cancel_gen_pull_escape_join", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_STRING("block defer ran\nslow defer ran\n"
                             "kid top defer ran\nmain after block\n",
                             out);
}

/* BREAKING out of a fallible loop is not a failure, and the failure flag does
 * not leak into the NEXT one.
 *
 * WHAT THIS ACTUALLY PINS, corrected: only the BREAK half. The first loop
 * breaks at x == 2 and g(9, 7) never reaches its `fail`, so THE FLAG IS NEVER
 * SET ANYWHERE IN THIS CASE — measured, by deleting the clear from
 * GEN_TRY_FAIL and watching the suite stay green. An earlier version of this
 * comment claimed it covered the clear too; it did not. The clear is pinned by
 * test_vm_gen_fallible_flag_cleared_across_calls below, which is the only
 * shape that can: gen_failed is per-vm_state, and an ordinary call is a FRAME,
 * not a new state, so the failure has to propagate out of a CALLED task before
 * a later loop in the caller can inherit a stale flag.
 *
 * The break half is real teeth: a fallible site exits through the SAME edge
 * whether exhausted, broken out of, or failed, so a `break` that left the flag
 * set would propagate a failure that never happened
 *
 * 303 = a(0+1+2, broken at x==2) * 100 + b(0+1+2, exhausted). The first
 * generator WOULD have failed at 7 had the loop kept pulling — so a break that
 * failed to stop production would fail this too. */
void
test_vm_gen_fallible_break_and_reuse(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "gen_fallible_break_and_reuse", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        303, v.as.i,
        "break must stop production without propagating, and the next "
        "fallible loop must not inherit the flag");
}

/* THE FLAG IS CLEARED, and this is the only shape that can prove it.
 *
 * vm->gen_failed is per-vm_state, and an ordinary call is a FRAME rather than
 * a new state — so a stale flag is observable only when a failure propagates
 * OUT of a called task and the caller then runs its own fallible loop. Its
 * sibling above cannot show this: that case never sets the flag at all.
 *
 * 6 = the second loop's 0+1+2+3 after helper() failed and was caught. With the
 * clear removed the second loop takes the propagate edge immediately on its
 * FIRST pull, carrying its predecessor's error value: 1041, not 6.
 */
void
test_vm_gen_fallible_flag_cleared_across_calls(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "gen_fallible_flag_cleared_across_calls", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(
        6, v.as.i,
        "a later fallible loop must not inherit a caught failure's flag");
}

/* The same generator on its OK path still produces every element. A failure
 * outcome that swallowed success too would pass the case above. */
void
test_vm_gen_fallible_ok_path(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_fallible_ok_path", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(6, v.as.i,
                                    "0+1+2+3 — a fallible generator that does "
                                    "not fail yields its whole stream");
}

/* gitea #391's ABSOLUTE trace pins: the exact H/E lines a user __hash__/__eq__
 * prints in a Set/Dict, on the VM, for every codegen-group `dunder_*` case
 * (whose differential half in test_lang_codegen.c then ties the C backend to
 * the same trace) plus the shapes only the VM lowers. The rule: `__hash__`
 * EXACTLY ONCE per add / lookup / remove (`H<x>`; `h` for an x of 100+);
 * `__eq__` only on an EQUAL cached hash, in insertion order, first match, as
 * `stored.__eq__(query)` (`E<stored>.<query>`); no line at all from a resize,
 * a remove's rebuild or a crossing copy. */
static void
vm_dunder_trace(const char *group, const char *name, int64_t want_value,
                const char *want_out)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v = velo_lang_cell_none();
    /* Through the loader: a struct's `==` with `__eq__` is a call of the
     * prelude's `_eq_dispatch`. */
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load(group, name, &loaded, NULL);
    if (rc == VELO_SUCCESS) {
        rc = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    velo_lang_loaded_free(&loaded);
    char out[1024] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(want_value, v.as.i, name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want_out, out, name);
}
/* {K(1), K(5), K(1)}: three hashes; 1 and 5 share a hash (one eq), the
 * duplicate matches the first. */
static void
test_vm_dunder_set_literal_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_literal", 2,
                    "H1\nH5\nE1.5\nH1\nE1.1\n");
}
/* Each add hashes ONCE — a new element too (the old add hashed it twice). */
static void
test_vm_dunder_set_add_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_add", 0,
                    "H1\n--\nH2\n--\nH5\nE1.5\n--\nH1\nE1.1\n--\n");
}
/* `in` hashes once, even against an EMPTY set; a miss on a distinct hash
 * runs no eq. */
static void
test_vm_dunder_set_in_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_in", 1,
                    "H1\n--\nH1\nH2\n--\nH5\nE1.5\n--\nH2\nE2.2\n--\nH3\n--\n");
}
/* remove hashes once; the index rebuild after it runs nothing. */
static void
test_vm_dunder_set_remove_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_remove", 1,
                    "H1\nH5\nE1.5\n--\nH5\nE1.5\nE5.5\n--\nH1\nE1.1\n");
}
/* A comprehension adds each element: the literal's trace. */
static void
test_vm_dunder_set_comprehension_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_comprehension", 2,
                    "H1\nH5\nE1.5\nH1\nE1.1\n");
}
/* 100 adds past every resize = exactly 100 hashes; distinct hashes that
 * share a probe slot never run __eq__ (one `e`, from the final lookup). */
static void
test_vm_dunder_set_growth_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_growth", 101,
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\n"
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\n"
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\n"
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\n"
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\n"
                    "h\nh\nh\nh\nh\nh\nh\nh\nh\nh\nh\ne\n");
}
/* Equal-hash entries compare in INSERTION order, stored first. */
static void
test_vm_dunder_set_collisions_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_collisions", 1,
                    "H1\nH5\nE1.5\nH9\nE1.9\nE5.9\n--\nH9\nE1.9\nE5.9\nE9.9\n");
}
/* Dict literal, store, read and get: one hash each. */
static void
test_vm_dunder_dict_set_get_trace(void)
{
    vm_dunder_trace("codegen", "dunder_dict_set_get", 72,
                    "H1\nH5\nE1.5\n--\nH5\nE1.5\nE5.5\n--\nH1\nE1.1\n--\nH2\n"
                    "--\nH5\nE1.5\nE5.5\n");
}
/* `d[k] += v` is a read then a store: two hashes, two eqs. */
static void
test_vm_dunder_dict_in_update_trace(void)
{
    vm_dunder_trace("codegen", "dunder_dict_in_update", 0,
                    "H1\n--\nH9\nE1.9\n--\nH1\nE1.1\nH1\nE1.1\n--\nH2\n");
}
/* Iteration (both forms) and keys() run nothing. */
static void
test_vm_dunder_dict_comprehension_iter_trace(void)
{
    vm_dunder_trace("codegen", "dunder_dict_comprehension_iter", 14,
                    "H1\nH5\nE1.5\nH1\nE1.1\n--\n--\n");
}
/* A Set[K] spawn argument and await result (#228 S2a's holder): neither
 * copy prints — the reversal of S2a's "the await copy re-runs the dunders" —
 * and a lookup in either copy hashes only its query (the hashes CARRIED). */
static void
test_vm_dunder_set_spawn_await_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_spawn_await", 12,
                    "H1\nH2\n--\n-c\nH1\nE1.1\n-c1\n--\nH2\nE2.2\n");
}
/* send/recv of a Set[K]: only the producer's literal hashes, and the
 * consumer's lookup reuses the carried hashes (one H, one E). */
static void
test_vm_dunder_set_send_recv_trace(void)
{
    vm_dunder_trace("codegen", "dunder_set_send_recv", 12,
                    "H1\nH2\n-p\n-r\nH2\nE2.2\n");
}
/* Insertion order across the 8 -> 16 resize, after a remove's rebuild, and
 * in a dict (all ten entries share one hash). */
static void
test_vm_dunder_collide_across_resize_trace(void)
{
    vm_dunder_trace("codegen", "dunder_collide_across_resize", 19,
                    "E1.99\nE2.99\nE3.99\nE4.99\nE5.99\nE6.99\nE7.99\nE8.99\n"
                    "E9.99\nE10.99\n--\nE1.98\nE2.98\nE4.98\nE5.98\nE6.98\n"
                    "E7.98\nE8.98\nE9.98\nE10.98\n--\nE1.97\nE2.97\nE3.97\n"
                    "E4.97\nE5.97\nE6.97\nE7.97\nE8.97\nE9.97\nE10.97\n");
}
/* Comparisons and rendering already agreed before #391; pinned with the
 * rest: `==` `!=` each run __eq__ once (no __ne__ declared), `<` and `>` each
 * run __lt__ once (`>` as other.__lt__(self)); print/str/f-string/a list
 * render each element's __str__ once. A list's elements render BEFORE the
 * line is written (a faulting __str__ writes nothing, gitea #439), so the
 * dunders' own prints precede `[K2, K3]`. */
static void
test_vm_dunder_compare_and_render_trace(void)
{
    vm_dunder_trace("codegen", "dunder_compare_and_render", 6,
                    "E1.2\nE1.2\nL1.2\nL2.1\n--\nS1\nK1\nS1\nS1\n<K1>\n"
                    "S2\nS3\n[K2, K3]\nK1\n");
}
/* The shapes the C backend still DECLINES — set(xs) of structs, `for` over
 * a Set[K], a Dict[K, V] spawn argument / await result: set(xs) adds each
 * element, iteration runs nothing, and neither Dict copy runs a dunder. */
static void
test_vm_dunder_vm_only_shapes_trace(void)
{
    vm_dunder_trace("vm", "dunder_vm_only_shapes", 8,
                    "--\nH1\nH5\nE1.5\nH1\nE1.1\n--\n--\nH1\nH2\n--\n-c\n--\n");
}

/* gitea #398: `mut s: Set[K] = set()` (and a returned `set()`) is a struct
 * set like the `{}` literal, so each add hashes once: 1; 5 (collides, one
 * eq); 1 (duplicate, one eq). The VM used to refuse the first add as
 * "a set element must be hashable". */
static void
test_vm_dunder_empty_set_ctor_trace(void)
{
    vm_dunder_trace("vm", "dunder_empty_set_ctor", 21,
                    "H1\nH5\nE1.5\nH1\nE1.1\n--\nH2\nH2\nE2.2\n");
}

/* THE ABSOLUTE HALF of the native fallible-generator slice (FALLIBLE-GEN
 * 2b). Each names a case in the CODEGEN group, so the exact program the
 * codegen-parity suite compiles and runs is the one whose literal stream is
 * asserted here — a parity case passes when both backends are wrong alike,
 * and only a literal expectation can say which stream is right.
 *
 * The streams are chosen so that LAZY and EAGER differ in them: a collect
 * prints every p before the first c, and delivers ZERO elements on a failed
 * iteration. Neither the value nor a p/c multiset would show that. */
static void
test_vm_gen_fallible_method_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_lazy_method", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 2\nc 2\np 4\nc 4\ncaught three\n",
                             out);
}
static void
test_vm_gen_fallible_delegate_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_lazy_delegate", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    /* `o end` is ABSENT: the outer left its delegation loop through the
     * FAILED edge, not the exhausted one. */
    TEST_ASSERT_EQUAL_STRING(
        "o start\ni 0\nc 0\ni 1\nc 1\ni 2\nc 2\ncaught three\n", out);
}
static void
test_vm_gen_fallible_delegate_defers_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_delegate_defers", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    /* errdefer then defer, and NO `o end`. */
    TEST_ASSERT_EQUAL_STRING(
        "i 0\nc 0\ni 1\nc 1\no errdefer\no defer\ncaught two\n", out);
}
static void
test_vm_gen_fallible_kwarg_default_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_lazy_kwarg_default", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "p 0\na 0\np 1\na 1\np 0\nb 0\np 1\nb 1\ncaught two\n", out);
}
static void
test_vm_gen_fallible_infinite_break_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_infinite_break", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
    /* FOUR pulls, not a hundred: the laziness proof. An eager collect would
     * run the body to its `fail` at 100 and print a hundred p lines. */
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\np 2\nc 2\np 3\nc 3\n", out);
}
static void
test_vm_gen_fallible_eager_bind_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_eager_bind", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
    /* EAGER BY DESIGN, and this is the pin that says so: every p precedes
     * the first c. If a future slice made the List binding lazy, THIS is
     * the case that must be changed deliberately. */
    TEST_ASSERT_EQUAL_STRING("p 0\np 1\np 2\nc 0\nc 1\nc 2\n", out);
}
static void
test_vm_gen_fallible_eager_bind_fails_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_eager_bind_fails", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    /* An EAGER failed iteration delivers NOTHING — no consumer line at
     * all, where the lazy pull of the same generator delivers 0 and 1. */
    TEST_ASSERT_EQUAL_STRING("p 0\np 1\ncaught two\n", out);
}
static void
test_vm_gen_fallible_defer_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_defer_streams", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    /* errdefer BEFORE defer on each side, and the GENERATOR's pair before
     * the CONSUMER's — the failure unwinds the producer first. */
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\ng errdefer\ng defer\n"
                             "c errdefer\nc defer\ncaught two\n",
                             out);
}
static void
test_vm_gen_fallible_nested_pull_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_nested_pull_in_step", &v, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    TEST_ASSERT_EQUAL_STRING("i 0\na 0\ni 1\na 1\ni 2\na 3\nc 3\nc 6\n"
                             "i 0\na 0\ni 1\na 1\ni 2\na 3\ncaught three\n",
                             out);
}
static void
test_vm_gen_fallible_listeu_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("codegen", "gen_fallible_listeu_task", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("sum 12\ncaught neg\n", out);
}

/* LAZY-GEN-RESIDUE (b), the ORDER half. The three widened body shapes each
 * get one literal stream here for the reason the pin above exists: the
 * codegen parity cases compare native against the VM ORACLE, so a change
 * that made BOTH backends collect eagerly would still pass them. Only a
 * literal `p c p c` fails on that.
 *
 * A MATCH whose arms yield. An eager revert prints `p 100 p 1 p 2 c 100 c 1
 * c 2`; a step machine that re-ran the subject eval on resume would print
 * the p lines twice. */
void
test_vm_gen_lazy_match_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_match_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(103, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 100\nc 100\np 1\nc 1\np 2\nc 2\n", out);
}

/* A `for` over an INDEXED collection (a List[int]) in the generator body.
 * An eager revert prints `p 4 p 5 p 6 c 4 c 5 c 6`; an index that failed to
 * persist across the yield would restart at 4 and never terminate. */
void
test_vm_gen_lazy_list_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_list_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(15, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 4\nc 4\np 5\nc 5\np 6\nc 6\n", out);
}

/* break/continue at nested depth. Three pins in one string: the
 * interleaving, that `continue` SKIPS production of the even values (a
 * mis-targeted continue-goto would emit them), and that `break` STOPS
 * production at 5 rather than running the loop to 100. */
void
test_vm_gen_lazy_ctrl_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_ctrl_stream", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 1\nc 1\np 3\nc 3\np 5\nc 5\n", out);
}

/* The MODULE-DOTTED form's literal interleaved stream (`for v in m.g(3)`).
 *
 * Cross-module by construction, so it cannot be a lang case: the callee
 * resolves through module_fn_lookup (the module-aware resolver, alias
 * included) rather than the flat fn_lookup, and only a real second module
 * exercises that. An eager revert prints `p 0 p 1 p 2 c 0 c 1 c 2`. */
void
test_vm_gen_lazy_module_stream(void)
{
    velo_scheduler_reset_ids();
    const char *mod = "\"\"\"m\"\"\"\n\n"
                      "task g(n: int) -> yields int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    for i in range(n):\n"
                      "        print(\"p\", i)\n"
                      "        yield i\n";
    FILE *fm = fopen("velo_vm_genmod.velo", "wb");
    TEST_ASSERT_NOT_NULL(fm);
    fwrite(mod, 1, strlen(mod), fm);
    fclose(fm);
    /* Through an ALIAS: the dotted base is the qualifier the import
     * introduced, so a resolver that scanned names instead of asking
     * dotted_base_module would miss it. */
    const char *app = "\"\"\"m\"\"\"\n\n"
                      "import velo_vm_genmod as gm\n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut total: int = 0\n"
                      "    for v in gm.g(3):\n"
                      "        print(\"c\", v)\n"
                      "        total += v\n"
                      "    return total\n";
    velo_lang_loaded_t loaded = {0};
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_error_code_t e =
        velo_case_load_src(app, "vm_gen_module", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    char out[256] = {0};
    int cap = velo_capture_stdout_end(saved_fd, otmp, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_vm_genmod.velo");
    TEST_ASSERT_EQUAL_INT(0, cap);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\np 2\nc 2\n", out);
}

/* The error model's ABSOLUTE pins (docs/lang/error-model.md): parity only
 * proves agreement, so the VM pins the semantics. eu_defer_stream: the
 * error path runs errdefer THEN defer (LIFO) and the match destructures
 * the propagated error (100 + 7). eu_nested_bang: a NESTED `1 + f()!`
 * (which the native gate declines) propagates mid-expression with a clean
 * operand stack. */
void
test_vm_eu_defer_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "eu_defer_stream", &v, NULL);
    char out[128] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(107, v.as.i);
    TEST_ASSERT_EQUAL_STRING("undo\ncleanup\n", out);
}

/* THE SEMANTIC DIFFERENCE between the two ways to hand a callee's error union
 * on: `return inner(n)` is a NORMAL return that happens to carry a union, so
 * only the plain defer runs even though the union carries an error;
 * `return inner(n) !` takes the ERROR exit, so the errdefer runs too (LIFO,
 * ahead of the defer). The codegen-group twin of this case proves the two
 * backends agree; only this string says WHICH of them is right, and a change
 * that made a bare return propagate would print `bare errdefer` here. */
void
test_vm_eu_bare_return_defers_stream(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "eu_bare_return_defers", &v, NULL);
    char out[128] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(18, v.as.i);
    TEST_ASSERT_EQUAL_STRING("bare defer\nbang errdefer\nbang defer\n", out);
}

/* The heterogeneous tuple ABSOLUTE pin: build/==/match-destructure and a
 * spawn crossing all work on the VM's tagged-list repr (1 + 42 + 42 = 85).
 * Absolute, not parity — the native backend declines heterogeneous tuples
 * until they get their own flat-struct repr, so parity can't hold this. */
void
test_vm_tuple_hetero(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "tuple_hetero_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(85, v.as.i);
}

/* gitea #510: a literal inside a (nested / struct-field) tuple pattern gets
 * its position's static type -- it used to fail at run time with "literal
 * pattern with no static type". nested: 1 + 2*10 + 3*100 + 0; field: 1*1e4 +
 * 2*2e4 + 0. */
void
test_vm_match_tuple_pattern(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "match_tuple_pattern_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(50321, v.as.i);
}

/* gitea #529: an irrefutable tuple arm is total on the VM too: 3 + 23*100. */
void
test_vm_match_tuple_irrefutable(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "match_tuple_irrefutable_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2303, v.as.i);
}

/* Blocker-1 regression pin: two tuple arities and two position orders through
 * ONE generic task + ONE generic struct must not collapse onto a single
 * instantiation (arity-blind inst_type_same/desc_type_same rejected this
 * program, or worse, mis-bound a clone). */
void
test_vm_tuple_generic_arities(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "tuple_generic_arities_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(239, v.as.i);
}

/* Blocker-2 regression pin: a heterogeneous tuple PRINTS its values (each
 * position rendered by its own static type), not the "<value>" placeholder
 * that the NULL uniform elem used to route every position into. */
void
test_vm_tuple_hetero_render(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "tuple_hetero_render_vm", &v, NULL);
    char out[128] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING("[1, \"ab\", True]\n", out);
}

/* The channel-fence lift's VM half: a tuple element send/recv across tasks,
 * every sender finishing before the consumer reads (holder-owned copies). */
void
test_vm_tuple_chan(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "tuple_chan_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(66, v.as.i);
}

/* The multi-target for over a TUPLE-ELEMENT sequence — the checker-rewrite
 * path (a minted loop var + per-position reads); natively a list-of-tuple
 * still declines, so this is a VM absolute, not parity. */
void
test_vm_tuple_for_seq_unpack(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "tuple_for_seq_unpack_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(303, v.as.i);
}

/* The funpack mint counter's teeth: nested multi-target loops (a frozen
 * counter makes the inner loop a WRITE of the outer's minted loop var). */
void
test_vm_tuple_for_nested_unpack(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "tuple_for_nested_unpack_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(120, v.as.i);
}

/* The fallible-chars pin: a runtime receiver's malformed UTF-8 yields the
 * ValueError union value (the expected-error half), a valid one the list. */
void
test_vm_chars_valueerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chars_valueerror_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42005, v.as.i);
}

void
test_vm_eu_nested_bang(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "eu_nested_bang", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3107, v.as.i);
}

/* gitea #426 (found while writing the `cuda` module): a bare `f() !` on
 * a `None ! E` call -- ok twice (40), then the propagated error (x = -5):
 * 40 * 100 + 5. Before the fix the TRYPROP left the TWO-slot union where the
 * statement's POP expected one slot: a Debug kind-walk abort, a Release
 * mis-pop. (`None ! E` has no native lowering yet, so this is the VM's pin.) */
void
test_vm_eu_none_ok_bare_bang(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "eu_none_ok_bare_bang", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(4005, v.as.i);
}

/* Review blocker B4's VM half: an ok-STRUCT pattern arm matches the OK
 * value (native declines the shape — one semantics via boxing). */
void
test_vm_eu_ok_struct_arm(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "eu_ok_struct_arm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

/* Review S7's VM half: `!` propagating out of a `with open(...)` runs the
 * desugared finally (the close) — the handle does not leak. Native
 * declines fail/! under a try, so the VM is the only backend here. */
void
test_vm_eu_withfile_bang(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "eu_withfile_bang", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(-1, v.as.i);
    (void)remove("velo_eu_wf.tmp"); /* the case writes it into the CWD */
}

/* fault_uncatchable is THE FLIP's absolute pin (the parity cases only
 * prove both backends fail alike): a built-in fault bypasses every
 * handler and kills the task. fault_runs_defer pins that the fault runs
 * the armed defer on its way out ("closed" after "work"). */
void
test_vm_fault_uncatchable(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm", "fault_uncatchable", &v, NULL));
}

/* gitea #63 slice 2: the VM now LOWERS a named break/continue. This
 * DELIBERATELY REPLACES slice 1's test_vm_named_loop_decline, which pinned
 * the loud "not yet compiled by the VM" co_fail — that refusal is gone for
 * every shape below, on purpose, so its pin is gone too rather than left to
 * bit-rot against a message that no longer fires.
 *
 * This first case is the DEGENERATE single-level shape: the label sits on
 * the loop the break/continue is already inside (li == n_loops - 1), so
 * compiler.c's named-target search resolves to exactly what the unnamed
 * path already did. Pinned as an EQUALITY against the unnamed twin (not a
 * hand-copied number) so the two programs are asserted to produce the SAME
 * answer, which is the actual claim slice 1's own ladder entry made:
 * "a trivial single-level named break didn't silently change behavior". */
void
test_vm_named_loop_same_level_matches_unnamed(void)
{
    velo_lang_cell_t named;
    velo_lang_cell_t unnamed;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        task_case("vm", "named_loop_break_same_level_ok", &named, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        task_case("vm", "named_loop_break_same_level_unnamed", &unnamed, NULL));
    TEST_ASSERT_EQUAL_INT64(unnamed.as.i, named.as.i);
    TEST_ASSERT_EQUAL_INT64(6, named.as.i);

    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        task_case("vm", "named_loop_continue_same_level_ok", &named, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, task_case("vm", "named_loop_continue_same_level_unnamed",
                                &unnamed, NULL));
    TEST_ASSERT_EQUAL_INT64(unnamed.as.i, named.as.i);
    TEST_ASSERT_EQUAL_INT64(6, named.as.i);
}

/* THE MULTI-LEVEL UNWIND, depth 2 (docs/named-loops.md §5): `outer` labels
 * the OUTER for-loop; the break sits in the INNER one, so it must cross
 * exactly one intervening level (the inner loop's own [iterable, idx] pair)
 * before reaching outer's break_chain. A bug that only broke the inner loop
 * (silently treating the name as the innermost target) would keep printing
 * "i 1 j 2", "i 2 j 0", etc. — this pins the EXACT stream, so any such
 * regression fails on the first extra line rather than only on the final
 * return value. */
void
test_vm_named_loop_break_depth2(void)
{
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = task_case("vm", "named_loop_break_depth2", &v, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING("i 0 j 0\ni 0 j 1\ni 0 j 2\ni 1 j 0\nbreak 1 "
                             "1\ndone\n",
                             out);
}

/* Depth 3: TWO intervening levels (the `j` and `k` for-loops) between the
 * break site and `outer`. Pins the exact print stream for exiting through
 * both levels in one edge — unlike depth2, which has only one intervening
 * level to get right.
 *
 * This does NOT discriminate an under-popped intervening level on its own
 * (disproven by review plant: mutating the intervening-level walk to pop
 * only the innermost level's residue still passes this case byte-for-byte —
 * a BREAK leaves the task via `return` immediately afterwards, and frame
 * teardown discards whatever the operand stack still holds, so the leaked
 * residue is never observed). The residue-ACCUMULATION discriminator is
 * test_vm_named_loop_continue_depth3 below, where the same shape is
 * re-entered many times instead of exited once. */
void
test_vm_named_loop_break_depth3(void)
{
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = task_case("vm", "named_loop_break_depth3", &v, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "i 0 j 0 k 0\ni 0 j 0 k 1\ni 0 j 1 k 0\ni 0 j 1 k 1\ni 1 j 0 "
        "k 0\nbreak 1 0 1\ndone\n",
        out);
}

/* THE CONTINUE ASYMMETRY (DEC-63-3): every level strictly between here and
 * `outer` is fully exited (broken), while `outer` itself is CONTINUED — its
 * own next iteration runs normally. Discriminated by triggering the named
 * continue on only ONE outer iteration (i == 1): iterations 0 and 2 are the
 * control, showing their full "i X j 2" + "after-inner X" tail intact,
 * while iteration 1 loses BOTH its remaining inner iteration (j == 2) and
 * its own "after-inner 1" — a naive retarget that applied continue's own
 * exemption to the INTERVENING level too (instead of only the target) would
 * wrongly keep "after-inner 1" out of the stream in a DIFFERENT way (or
 * corrupt the `j` loop's own resumption), so the exact string is the pin. */
void
test_vm_named_loop_continue_depth2(void)
{
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        task_case("vm", "named_loop_continue_depth2", &v, NULL);
    char out[512] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "i 0 j 0\ni 0 j 1\ni 0 j 2\nafter-inner 0\ni 1 j 0\ncontinue 1 "
        "1\ni 2 j 0\ni 2 j 1\ni 2 j 2\nafter-inner 2\ndone\n",
        out);
}

/* THE TRUE residue-accumulation discriminator (review Should-fix): a
 * CONTINUE crossing the same two intervening levels (`j` and `k`) as
 * test_vm_named_loop_break_depth3, but re-entering `outer` FIVE times
 * instead of exiting once. A plant that pops only the innermost intervening
 * level's own [iterable, idx] pair leaves the `j` loop's pair un-popped on
 * EVERY continue — and because a continue re-enters `outer`'s own FOR_ITER
 * with that leftover residue still live on the operand stack (unlike a
 * break, which exits the task and lets frame teardown discard it), the
 * corruption compounds instead of vanishing. Independently verified: this
 * exact plant, run against this exact case in a caged scratch copy, HANGS
 * (killed by the cage's wall clock) rather than returning — the correct
 * code returns 5 instantly. */
void
test_vm_named_loop_continue_depth3(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, task_case("vm", "named_loop_continue_depth3", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

/* THE FOR-GENERATOR LOOP AS A CONTINUE TARGET (review Should-fix): `outer`
 * labels a lazy generator pull (gen_on_break is true for this frame), and
 * the continue crosses one intervening plain `for` loop. DEC-63-3's
 * exemption must hold even when the TARGET itself is a generator loop — no
 * GEN_FREE may run for it on a continue, or the generator handle is torn
 * down mid-stream and the next GEN_NEXT reads a freed instance. g(4) yields
 * 0,1,2,3, each added to `total` before the inner loop unconditionally
 * continues `outer`; the correct sum (6) is only reachable if every pulled
 * value survives and the generator is never freed early. */
void
test_vm_named_loop_continue_gen_target(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "named_loop_continue_gen_target", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

/* CROSSING A `with Domain()` (DEC-63-2(b)): a named break leaves the
 * for-loop it is lexically inside AND the Domain wrapped around it, in one
 * edge, reaching a loop labeled outside both. The count-based join
 * machinery (already multi-level-capable for Domain nesting since #60)
 * generalizes unchanged — pinned two ways: TIME (the spawned child sleeps
 * 200ms; a cancel-instead-of-join would return in a few milliseconds) and
 * the exact print order (the child's own print must land BEFORE "done"). */
void
test_vm_named_loop_break_crosses_domain(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    double t0 = velo_get_monotonic_time();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "named_loop_break_crosses_domain", &v, NULL);
    double elapsed = velo_get_monotonic_time() - t0;
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING("break-cross-domain 0 0\nchild 200\ndone\n", out);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed > 0.1,
        "the named break did not join the crossed Domain: it returned "
        "without waiting for a child that sleeps 200ms, which means it "
        "cancelled it instead");
}

/* The continue twin: `outer` reuses its own iteration state (DEC-63-3) after
 * joining the Domain the continue also crosses, over TWO outer iterations —
 * so a real join shows up as roughly two SEQUENTIAL 100ms waits (a
 * cancel-instead-of-join would return in a few milliseconds total). */
void
test_vm_named_loop_continue_crosses_domain(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    double t0 = velo_get_monotonic_time();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "named_loop_continue_crosses_domain", &v, NULL);
    double elapsed = velo_get_monotonic_time() - t0;
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "continue-cross-domain 0 0\nchild 100\ni 1 j 0\ni 1 j 1\nchild "
        "100\nafter-domain 1\ndone\n",
        out);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed > 0.15,
        "the named continue did not join the crossed Domain on every "
        "iteration: two 100ms children should cost roughly 200ms total, not "
        "a few milliseconds");
}

/* CROSSING A `defer` (generalizing the existing defer-unwind rule, DEC-63-2):
 * both the inner loop's OWN defer and outer's (the target's) own defer are
 * armed at the break site and must run LIFO — inner first, then outer —
 * exactly as a single-level break already does, generalized only by which
 * level's floor is read. The exact print order is the whole pin: a floor
 * computed against the wrong level would either skip outer-defer entirely or
 * reorder it ahead of inner-defer. */
void
test_vm_named_loop_break_crosses_defer(void)
{
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        task_case("vm", "named_loop_break_crosses_defer", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "break-cross-defer 0 0\ninner-defer 0 0\nouter-defer 0\ndone\n", out);
}

/* The continue twin: `outer`'s OWN defer, armed at the start of the CURRENT
 * outer iteration, still unwinds on a named continue targeting it (a
 * continue ends "this iteration" of its target exactly as it always has —
 * DEC-63-3's exemption is about pop_on_break/gen_on_break only, never about
 * defers). Iteration i == 1 never continues, so its ordinary per-iteration
 * defer order (inner-defer after each `j`, outer-defer once at the end) is
 * the control showing what "not corrupted" looks like next to i == 0's
 * continue-triggered unwind. */
void
test_vm_named_loop_continue_crosses_defer(void)
{
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        task_case("vm", "named_loop_continue_crosses_defer", &v, NULL);
    char out[256] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING(
        "continue-cross-defer 0 0\ninner-defer 0 0\nouter-defer 0\ni 1 "
        "j 0\ninner-defer 1 0\ni 1 j 1\ninner-defer 1 1\nafter-inner "
        "1\nouter-defer 1\ndone\n",
        out);
}

/* DEC-63-5's coop aside: a named break crossing a `coop for` boundary. The
 * census for this slice (compiler.c's `is_coop` field doc) found that
 * charging a tick per crossed level would NOT generalize existing VM
 * behavior — an ordinary unnamed single-level break/continue already skips
 * its own loop's coop tick unconditionally on exit, so a scheduling-fairness
 * pin here would not be pinning a regression from today's behavior. This
 * case therefore pins CORRECT EXECUTION ONLY: the accumulator's value
 * depends on every crossed iteration actually running (and the operand-stack
 * cleanup not corrupting the coop loop's own state) before the break fires.
 * The native backend still declines every named target regardless of coop
 * (slices 3-5), covered by the existing blanket native-decline pins. */
void
test_vm_named_loop_break_crosses_coop(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "named_loop_break_crosses_coop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

/* close(ch)'s three fault paths carry the SPECIFIC code (the native backend
 * latches the same one — velo_cgfault_code — so parity keys on it): send on
 * a closed channel, a double close, and a recv once a closed channel is
 * drained. (These pin the CODES only: the third case cannot prove the
 * drain-before-closed-check ORDER — a wrong order faults on the FIRST recv
 * with the same code. The order's real teeth are the wired example
 * chan_close.velo, which both backends must drain to 3, and the emission
 * grep in test_codegen_chan_close_emission.) */
void
test_vm_chan_cap_fits(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_cap_fits", &v, NULL));
    TEST_ASSERT_EQUAL_INT(1, (int)v.as.i);
}

/* gitea #1792: all-scalar structs in flight cost their own bytes (a flat
 * envelope), still charged to the sender's Domain budget. */
void
test_vm_chan_flat_envelopes_budget(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "chan_flat_envelopes_fit_budget", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(49995000, v.as.i);
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "chan_flat_envelopes_spend_budget", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "memory budget (1 MB)"),
                                 diag.msg);
}

void
test_vm_chan_close_faults(void)
{
    static const char *cases[] = {"chan_close_send_faults",
                                  "chan_close_twice_faults",
                                  "chan_close_drained_recv_faults"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_scheduler_reset_ids();
        velo_lang_cell_t v;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_CHAN_CLOSED,
                                      vm_case("vm", cases[i], &v, NULL),
                                      cases[i]);
    }
}

/* gitea #942: an allocation that fails with a code alone reads "out of
 * memory", as it does natively, not "no detail recorded". */
void
test_vm_str_repeat_overflow_message(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_NOT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "vm_str_repeat_overflow_faults", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "out of memory"), diag.msg);
}

/* gitea #356 S3, DEC-B-12: bytes(List[int]) with a RUN-TIME element outside
 * 0..255 FAULTS with chr()'s posture and its own message. ABSOLUTE (code and
 * message), the half the codegen-parity twin cannot give — both backends
 * agreeing on an E marker says nothing about which fault, or whether the
 * message names the rule. */
void
test_vm_bytes_ctor_oob_faults(void)
{
    static const char *cases[] = {"native_bytes_ctor_list_oob_faults",
                                  "native_bytes_ctor_list_neg_faults"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_scheduler_reset_ids();
        velo_lang_cell_t v;
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_RUNTIME,
                                      vm_case("codegen", cases[i], &v, &diag),
                                      cases[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(
            strstr(diag.msg, "bytes() needs byte values 0..255"), diag.msg);
    }
}

/* gitea #356 S4: the byte-typed I/O twins' bad-argument FAULTS name the
 * function the program CALLED -- the message-only opcode bits
 * (VELO_SOCK_READ_IS_BYTES_BIT / VELO_SOCK_WRITE_ARG / VELO_TLS_STEP_IS_BYTES_
 * BIT) exist for exactly these messages and nothing else, so this is the one
 * pin that can see them (the codegen-parity cases compare outcomes, never a
 * VM fault's text). ABSOLUTE on the text, the str twins' own spelling with
 * the `_bytes` name. The TLS row goes THROUGH THE LOADER (it imports `tls`;
 * see test_vm_velo_version) and needs no session, certificate or TLS backend:
 * the max check runs before the session is ever stepped. */
static void
test_vm_bytes_io_bad_arg_faults(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"bytes_sock_read_bytes_bad_max_faults",
         "sock_read_bytes() max must be positive"},
        {"bytes_sock_write_bytes_bad_timeout_faults",
         "sock_write_bytes() timeout must be a duration of at most"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_scheduler_reset_ids();
        velo_lang_cell_t v;
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_RUNTIME,
                                      vm_case("vm", rows[i].name, &v, &diag),
                                      rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[i].want), diag.msg);
    }
}

static void
test_vm_bytes_read_tls_bytes_bad_max_faults(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    velo_scheduler_reset_ids();
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_case_load("vm",
                                         "bytes_read_tls_bytes_bad_max_faults",
                                         &loaded, NULL));
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, e);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "read_tls_bytes() max must be positive"), diag.msg);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM cannot reach the tls module");
#endif
}

/* gitea #44 slice 4b-2: A WRITE THAT BREAKS A STRUCT INVARIANT FAULTS.
 *
 * ABSOLUTE, which is the half the codegen-parity cases cannot reach: they
 * prove the two backends agree, and two backends agreeing on the wrong code is
 * exactly the class this epic has been bitten by. Here the CODE is the
 * refinement family's own (VELO_ERROR_REFINE) and the MESSAGE names the type
 * whose invariant broke — the reason the hidden builtin takes the name as an
 * argument at all.
 *
 * The ELEMENT target is VM-only by necessity: `xs[0].hi = …` declines natively
 * whether or not an invariant is involved (measured with the `where` removed —
 * a pre-existing gate limit). Its legal twin runs, so the fault really is the
 * check firing rather than the shape being refused. */
void
test_vm_invariant_break_faults(void)
{
    static const char *cases[] = {"invariant_break_faults",
                                  "invariant_break_element_target_faults"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        velo_scheduler_reset_ids();
        velo_lang_cell_t v;
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_REFINE, vm_case("vm", cases[i], &v, &diag), cases[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "'Range' broke its "
                                                      "invariant"),
                                     diag.msg);
    }
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "invariant_element_target_mutation_runs", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(20, v.as.i);
}

/* The fallible-open ABSOLUTE pins (a parity case only proves both
 * backends agree, even if both are wrong): the error VALUE from a missing
 * file carries the failing PATH and the core CODE (VELO_ERROR_FILE_NOT_FOUND =
 * 1403), and a bad MODE string is still a FAULT — the expected-error /
 * programmer-bug split that motivated fallible open. */
void
test_vm_open_missing_ioerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "open_missing_ioerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_open_bad_mode_faults(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm", "open_bad_mode_faults", &v, NULL));
}

/* The ambient IoError decl is BORN in whatever module first references a
 * fallible builtin — here an imported helper, so its mod_id is not the
 * main module's. Both backends must resolve it through
 * velo_ast_reachable_as's derived arm (the one shared visibility rule);
 * the VM's compiler once missed it (chunk->eu_ioerror stayed -1) and
 * FAULTED where native returned the error value — a backend divergence
 * no single-file case can see. */
void
test_vm_open_ioerror_cross_module(void)
{
    velo_scheduler_reset_ids();
    const char *mod = "\"\"\"m\"\"\"\n\n"
                      "task fetch(p: str) -> int ! IoError:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    f: File = open(p) !\n"
                      "    close(f)\n"
                      "    return 7\n";
    FILE *fm = fopen("velo_vm_io_helper.velo", "wb");
    TEST_ASSERT_NOT_NULL(fm);
    fwrite(mod, 1, strlen(mod), fm);
    fclose(fm);
    const char *app = "\"\"\"m\"\"\"\n\n"
                      "from velo_vm_io_helper import fetch\n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    match fetch(\"no_such_dir_velo/x.txt\"):\n"
                      "        case IoError(path, code):\n"
                      "            return code\n"
                      "        case n:\n"
                      "            return n\n";
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e = velo_case_load_src(app, "vm_io_xmod", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_vm_io_helper.velo");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(1403, v.as.i);
}

/* The async eu-match increment's absolute pin: a park inside the ok arm,
 * the captured ok value read AFTER the park (40 + 2 = 42). */
void
test_vm_eu_match_park_in_ok_arm(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "eu_match_park_in_ok_arm_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    (void)remove("velo_eupark_vm.tmp");
}

/* The fallible-socket ABSOLUTE pins (the open template's second tenant):
 * a dead AF_UNIX connect carries the path tried + 1500; a port-in-use
 * listen carries the RENDERED port (of an ephemeral bind) + 1501 — the int->str
 * rendering both backends must match. Both platforms since gitea #129 S2: the
 * AF_UNIX connect is a refusal on Windows (DEC-129-5) and still the same
 * IoError, and the dup-bind case has a live first listen there too
 * (SO_EXCLUSIVEADDRUSE). */
void
test_vm_connect_missing_ioerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "connect_missing_ioerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_listen_port_in_use_ioerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "listen_port_in_use_ioerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* The oversized-address FAULT (the native shims' 256-byte cstr cap,
 * mirrored by the VM — without the mirror the VM returned an IoError
 * VALUE where native faulted). */
void
test_vm_sock_path_too_long_faults(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm", "sock_path_too_long_faults", &v, NULL));
}

/* The fallible-conversion ABSOLUTE pins: the ValueError VALUE carries the
 * input text + 1600/1601; an int64 overflow rides the expected route
 * (ERANGE -> BAD_STRING on both backends, deliberately). */
void
test_vm_int_parse_valueerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "int_parse_valueerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_float_parse_valueerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "float_parse_valueerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_int_overflow_valueerror(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "int_overflow_valueerror", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1600, v.as.i);
}

/* The ambient ValueError born in an IMPORTED module (the derived-arm
 * visibility rule, the IoError cross-module twin — the VM compiler's
 * module-scoped lookup once missed the ambient decl and FAULTED where
 * native returned the value). */
void
test_vm_valueerror_cross_module(void)
{
    velo_scheduler_reset_ids();
    const char *mod = "\"\"\"m\"\"\"\n\n"
                      "task parse(s: str) -> int ! ValueError:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    n: int = int(s) !\n"
                      "    return n\n";
    FILE *fm = fopen("velo_vm_conv_helper.velo", "wb");
    TEST_ASSERT_NOT_NULL(fm);
    fwrite(mod, 1, strlen(mod), fm);
    fclose(fm);
    const char *app = "\"\"\"m\"\"\"\n\n"
                      "from velo_vm_conv_helper import parse\n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut s: str = \"z\"\n"
                      "    s = s + \"9\"\n"
                      "    match parse(s):\n"
                      "        case ValueError(t, code):\n"
                      "            return code\n"
                      "        case n:\n"
                      "            return n\n";
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e =
        velo_case_load_src(app, "vm_conv_xmod", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_vm_conv_helper.velo");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(1600, v.as.i);
}

/* Misfit #3 slice 1's absolute: the error VALUE arrives across the await
 * boundary with its fields intact (the child's result deep-copy handles
 * the union's either-half shape). */
void
test_vm_fallible_spawn_value(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "fallible_spawn_value_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* review B1: a HANDLE ok half must never cross by value (the omitted arm
 * freed it under the awaiter, an ASan UAF). Since gitea #468 it MOVES: the
 * child's pool hands the File to a holder the future owns and the awaiter
 * adopts it, so the program runs and closes it exactly once. */
void
test_vm_fallible_spawn_file_moves(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "fallible_spawn_file_moves", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
    (void)remove("velo_fsf.txt");
}

/* gitea #72 S1 (velo-reviewer finding 4): pins that a COMPOUND ok half
 * (List[struct]) still crosses the fallible-spawn boundary intact once
 * lang_vm_child_run classifies the result explicitly and copies the ok
 * half through its real static type (crt->elem) instead of the runtime-tag
 * fallback — 2 points, (1,2) and (3,4): len 2 + (1+2)+(3+4) = 12. */
void
test_vm_fallible_spawn_ok_compound(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "fallible_spawn_ok_compound_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(12, v.as.i);
}

/* Slice-2's baseline: a select capture of a fallible future binds the
 * union and the arm matches it — VM-only (native boxes; slice 2 lowers
 * it). */
void
test_vm_select_union_future(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "select_union_future_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* Review B2's absolute: the Domain-body defer runs BEFORE the join/exit
 * (r = 3 + 10 = 13 by the time the post-Domain expression reads it →
 * 1313; the old agree-but-wrong task-exit timing gave 313). */
void
test_vm_domain_defer_before_join(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "domain_defer_before_join_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1313, v.as.i);
}

/* The IEEE float-eq absolute (the VM is the spec the native helpers
 * mirror): exactly 10 — nan-lists unequal, negative-zero lists equal. */
void
test_vm_float_eq_ieee(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "float_eq_ieee_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_vm_fault_runs_defer(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "fault_runs_defer", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, rc);
    TEST_ASSERT_EQUAL_STRING("work\nclosed\n", out);
}

/* Review S6: a `fail` inside a Domain body would skip DOMAIN_JOIN and orphan
 * outstanding children, so it used to be REJECTED at compile time. It is
 * accepted now because it no longer skips the join — the escape emits the
 * block's DOMAIN_JOIN on its way out, so the spawned child is joined before
 * `f` returns its error. main matches E(x) and yields 3. */
void
test_vm_eu_domain_fail_joins(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "eu_domain_fail", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_vm_int_arithmetic(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "int_arithmetic", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

/* A cooperative loop (coop for) iterating past the tick budget: the engine must
 * yield it, re-queue it, and resume at the exact iteration until done. Running
 * on the real single-core engine, a broken resume would corrupt the sum or hang
 * rather than return 4498500. */
void
test_vm_coop_loop(void)
{
    velo_lang_cell_t v;
    /* vm_case runs on the real single-core ENGINE (velo_lang_vm_run), so the
     * coop yield is driven by the scheduler: OP_COOP_TICK returns YIELD ->
     * VELO_TASK_YIELD re-queues the task -> the engine resumes it at the saved
     * back-edge, ~3 times over the 3000-iteration loop. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "coop_loop_sum", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(4498500, v.as.i);
}

/* A coop loop inside a SPAWNED CHILD. The child runs on lang_vm_child_run (a
 * distinct run_fn from the main task); it must map the coop YIELD to a
 * cooperative reschedule too. Without that branch the child's loop is silently
 * truncated — its future resolves with the partial None result and the await
 * returns 0. This case has teeth exactly for that Blocker. */
void
test_vm_coop_loop_in_child(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "coop_loop_in_spawned_child", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(4498500, v.as.i);
}

/* A closure passed as a spawn ARG is COPIED by its capture layout (gitea #567
 * S4, crossing.c's FUNC row -- it was SHARED before: lang_value_deepcopy
 * refused a function value, so the snapshot skipped it). The child's record
 * is its own: a heap capture (the List) is the snapshot taken at the spawn,
 * and the parent's append afterwards stays invisible -- 3, where the share
 * read 4. The VM-side pin; the codegen-parity twin (both backends, absolute)
 * is fv_spawn_func_heap_capture. PLANT: drop VELO_LANG_FUNC from the SPAWN
 * arm's mechanism filter (vm_ops_async.inc) and this reads 4. */
void
test_vm_func_spawn_arg_copied(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "func_spawn_arg_copied", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_vm_match_lit_typed(void)
{
    /* Numeric-cross (float subject, int literal `5` == 5.0) and bool literal
     * patterns lower to typed EQ_FLOAT / EQ_INT, never a generic
     * tag-dispatched op. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "match_lit_numeric_cross", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(100, v.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "match_lit_bool", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(100, v.as.i);
}

void
test_vm_match_none_struct_pattern(void)
{
    /* A struct pattern against a None (nullable-struct) subject must not match
     * -- MATCH_TYPE checks the receiver pointer before the decl (the value-tag
     * read was removed), so a None falls through to the wildcard instead of
     * dereferencing NULL. Returns 7 (the `case _`), not the struct arm. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "match_none_struct_pattern", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_list_of_sum_variants(void)
{
    /* A heterogeneous list literal of a sum's variants type-checks — the
     * annotation `List[Shape]` drives the element type, so the join of Square
     * and Circle (which has no common type) is not consulted — and runs on the
     * VM: Square(3)=9 + Circle(2)=12 = 21. VM-only (codegen declines a list of
     * a sum: a {tag, obj} value does not fit a 64-bit list slot). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "list_of_sum_variants", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
}

/* A `None` IN A SUM SLOT REACHES A COMPLETE DISPATCH'S CATCH-ALL — the premise
 * the definite-return rule's refusal to treat a complete sum dispatch as total
 * rests on (typecheck.c match_terminates).
 *
 * A `type Shape = Square | Circle` subject LOOKS closed, and a first cut of
 * that rule admitted a full two-variant dispatch as total for exactly that
 * reason. But a struct / sum / protocol slot is a nullable pointer — see
 * `assignable` — so `s = None` type-checks and matches NEITHER variant arm.
 * Measured with the sum arm in place: the `-> str` shape of this program
 * segfaulted on both backends (rc=139), the very divergence the rule exists to
 * close. The `case _:` arms that slice added to examples/ are dead code in
 * every example that carries one; this row is where the fact is EXERCISED:
 * area(Square(3)) = 9 plus area(None) = -1 is 8, not 18.
 *
 * PINNED ON BOTH BACKENDS, because the segfault the premise guards against was
 * measured on both: the C twin is test_lang_codegen's
 * assert_codegen("none_reaches_a_sum_match_catch_all"), which compiles and runs
 * the emitted C and diffs it against this. (Unlike its neighbours above, this
 * shape lowers natively — it holds a sum in a local, not in a list or dict.) */
void
test_vm_none_reaches_a_sum_match_catch_all(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "none_reaches_a_sum_match_catch_all", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(8, v.as.i);
}

void
test_vm_list_of_protocol_impls(void)
{
    /* The protocol twin: a list of two implementors of one protocol; the
     * annotation drives the element type to the protocol and dispatch is
     * dynamic. 9 + 12 = 21. VM-only for the same reason. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "list_of_protocol_impls", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
}

void
test_vm_dict_of_sum_values(void)
{
    /* The dict twin: a Dict[str, Shape] whose values are two variants of one
     * sum. The annotation drives the value type from the sum, the same as the
     * list case. area("a")=9 + area("b")=12 = 21. VM-only. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_of_sum_values", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
}

void
test_vm_dict_crossing_keeps_kinds(void)
{
    /* gitea #798: a dict deep-copied into a spawned task (vm.c
     * lang_value_deepcopy's DICT arm) carries its key and value kind stamps.
     * The child's lookups by a fresh str key, float and bool reads and its
     * writes all depend on them; the parent's dict is untouched (+50000).
     * 4321 + 50000. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_crossing_keeps_kinds", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(54321, v.as.i);
}

void
test_vm_dict_value_cells(void)
{
    /* gitea #412 S2b: dict VALUES as 8-byte slots, the VM-only shapes -- a
     * nullable struct value (slot 0 = None), a sum dict with a None value
     * through a replacing store, a spawn crossing and a channel snapshot
     * (each re-mints the cells in the copy's arena), generic build/read of
     * Dict[str, T] and a **kwargs dict of sums. The absolute value is the
     * VM's teeth (native declines a sum dict crossing). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_value_cells_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(19660343, v.as.i);
}

void
test_vm_make_dict_stamps_value_kind(void)
{
    /* gitea #412 S2b: every MAKE_DICT in `main` packs the dict's static KEY
     * and VALUE kinds (VELO_DICT_ARG) -- what a value slot means is a
     * compile-time stamp, never a tag read. A dropped value stamp would not
     * change any output (the VM would mint a cell for every value: correct,
     * slower), so the stamp itself is pinned here. */
    char *src = velo_case("vm", "dict_value_kind_stamps");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    static const velo_lang_type_kind_t want_key[] = {
        VELO_LT_STRING, VELO_LT_STRING, VELO_LT_INT,
        VELO_LT_STRING, VELO_LT_STRING, VELO_LT_STRING};
    static const velo_lang_type_kind_t want_val[] = {
        VELO_LT_INT, VELO_LT_FLOAT, VELO_LT_BOOL,
        VELO_LT_SUM, VELO_LT_LIST,  VELO_LT_FLOAT};
    static const int32_t want_n[] = {1, 1, 0, 0, 1, 1};
    size_t seen = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        if (fn->name_len != 4 || memcmp(fn->name, "main", 4) != 0) {
            continue;
        }
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            if (in->op != VELO_OP_MAKE_DICT) {
                continue;
            }
            TEST_ASSERT_TRUE(seen < sizeof want_val / sizeof want_val[0]);
            TEST_ASSERT_EQUAL_INT(want_key[seen], VELO_DICT_KEY_KIND(in->arg));
            TEST_ASSERT_EQUAL_INT(want_val[seen],
                                  VELO_DICT_VALUE_KIND(in->arg));
            TEST_ASSERT_EQUAL_INT(want_n[seen], VELO_DICT_COUNT(in->arg));
            seen++;
        }
    }
    TEST_ASSERT_EQUAL_size_t(sizeof want_val / sizeof want_val[0], seen);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* ... and the program runs: 1 + 1 + 2 + 0 + 1 + 1. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_value_kind_stamps", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

/* Compile @p src's whole program (the @case @p name of the `vm` corpus) and
 * hand back the main chunk's MAKE_STRUCT stamps: the slayouts entries, in
 * emission order. The caller frees the program/types/AST through the
 * out-params. */
static size_t
make_struct_stamps(const char *name, velo_lang_program_t *compiled,
                   velo_lang_typeinfo_t **types, velo_ast_node_t **prog,
                   velo_token_list_t *toks, char **src,
                   const velo_lang_struct_layout_t **stamps, size_t cap)
{
    *src = velo_case("vm", name);
    TEST_ASSERT_NOT_NULL(*src);
    *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(*src, strlen(*src), toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(toks, prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(*prog, &diag, types), diag.msg);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(*prog, compiled, &diag),
        diag.msg);
    size_t seen = 0;
    for (size_t f = 0; f < compiled->count; f++) {
        const velo_lang_function_t *fn = &compiled->functions[f];
        if (fn->name_len != 4 || memcmp(fn->name, "main", 4) != 0) {
            continue;
        }
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            if (in->op != VELO_OP_MAKE_STRUCT) {
                continue;
            }
            TEST_ASSERT_TRUE(seen < cap);
            TEST_ASSERT_TRUE((size_t)in->arg < fn->chunk.nslayouts);
            stamps[seen++] = fn->chunk.slayouts[in->arg];
        }
    }
    return seen;
}

void
test_vm_make_struct_stamps_layout(void)
{
    /* gitea #560 S2 (DEC-560-2): every MAKE_STRUCT in `main` names the
     * layout the compiler interned for its ctor node -- the decl, the
     * field count, the STATIC kind per field from the FIELD rtypes and the
     * native offsets (8 bytes a bare field). Two ctor sites of one
     * non-generic decl share ONE layout; a decl with no ctor site at all
     * (`Lonely`) is interned eagerly, by decl, for the by-decl mints. The
     * stamp changes no output before S3, so the stamp itself is pinned. */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("struct_layout_stamps", &compiled, &types,
                                  &prog, &toks, &src, stamps, 4);
    TEST_ASSERT_EQUAL_size_t(2, n);
    if (stamps[0] == NULL || stamps[1] == NULL) {
        TEST_FAIL_MESSAGE("a MAKE_STRUCT stamp is NULL");
        return;
    }
    TEST_ASSERT_EQUAL_PTR(stamps[0], stamps[1]);
    const velo_lang_struct_layout_t *L = stamps[0];
    TEST_ASSERT_NOT_NULL(L->decl);
    TEST_ASSERT_EQUAL_UINT32(5, L->decl->text_len);
    TEST_ASSERT_EQUAL_MEMORY("Point", L->decl->text, 5);
    TEST_ASSERT_TRUE(L->typed);
    TEST_ASSERT_EQUAL_UINT8(0, L->ntargs);
    TEST_ASSERT_EQUAL_UINT32(2, L->nfields);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, L->kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, L->kinds[1]);
    TEST_ASSERT_EQUAL_UINT32(0, L->offsets[0]);
    TEST_ASSERT_EQUAL_UINT32(8, L->offsets[1]);
    TEST_ASSERT_EQUAL_UINT32(16, L->size);
    TEST_ASSERT_EQUAL_UINT32(0, velo_lang_struct_layout_nvar(L));
    /* The eager intern: `Lonely` has a layout although nothing constructs
     * it, found the way the native error mints find theirs. */
    const velo_ast_node_t *lonely = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && d->text_len == 6 &&
            memcmp(d->text, "Lonely", 6) == 0) {
            lonely = d;
        }
    }
    TEST_ASSERT_NOT_NULL(lonely);
    const velo_lang_struct_layout_t *LL =
        velo_lang_struct_layouts_find(&compiled.layouts, lonely);
    TEST_ASSERT_NOT_NULL(LL);
    TEST_ASSERT_EQUAL_UINT32(1, LL->nfields);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, LL->kinds[0]);
    TEST_ASSERT_EQUAL_size_t(2, compiled.layouts.count);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* ... and the program runs: 3 + 4 + int(2.5 + 1.5). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "struct_layout_stamps", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
}

void
test_vm_generic_struct_layouts_distinct(void)
{
    /* gitea #560 S2 (design §4.2): a generic decl has one layout PER
     * INSTANTIATION with no clone of the decl -- `Box(7)` stamps a layout
     * whose field is INT, `Box("abc")` one whose field is STRING, both over
     * the same STRUCT_DECL; and `make(35)`'s ctor inside the generic task
     * resolves `Box[T]` through the specialization to the SAME `Box[int]`
     * layout (a VAR field there would be plant A's silent cell). */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("generic_struct_layouts", &compiled, &types,
                                  &prog, &toks, &src, stamps, 4);
    TEST_ASSERT_EQUAL_size_t(2, n);
    if (stamps[0] == NULL || stamps[1] == NULL) {
        TEST_FAIL_MESSAGE("a MAKE_STRUCT stamp is NULL");
        return;
    }
    TEST_ASSERT_TRUE(stamps[0] != stamps[1]);
    TEST_ASSERT_EQUAL_PTR(stamps[0]->decl, stamps[1]->decl);
    TEST_ASSERT_EQUAL_UINT8(1, stamps[0]->ntargs);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, stamps[0]->kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, stamps[1]->kinds[0]);
    TEST_ASSERT_EQUAL_UINT32(8, stamps[0]->size);
    /* Every ctor stamp in the program resolved its parameter: the census. */
    size_t stamps_total = 0;
    size_t box_int_stamps = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_chunk_t *ch = &compiled.functions[f].chunk;
        for (size_t k = 0; k < ch->nslayouts; k++) {
            stamps_total++;
            TEST_ASSERT_EQUAL_UINT32(
                0, velo_lang_struct_layout_nvar(ch->slayouts[k]));
            if (ch->slayouts[k] == stamps[0]) {
                box_int_stamps++;
            }
        }
    }
    TEST_ASSERT_EQUAL_size_t(3, stamps_total);   /* main's two + make's one */
    TEST_ASSERT_EQUAL_size_t(2, box_int_stamps); /* make[int] shares it */
    TEST_ASSERT_EQUAL_size_t(2, compiled.layouts.count);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* ... and the program runs: 7 + 3 + 35. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "generic_struct_layouts", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(45, v.as.i);
}

/* The IEEE bits of @p x (what a float field's slot holds). */
static int64_t
f64_bits(double x)
{
    int64_t b = 0;
    memcpy(&b, &x, sizeof b);
    return b;
}

/* The stamp among @p stamps (n of them) whose field count is @p nfields. */
static const velo_lang_struct_layout_t *
stamp_with_nfields(const velo_lang_struct_layout_t **stamps, size_t n,
                   uint32_t nfields)
{
    for (size_t i = 0; i < n; i++) {
        if (stamps[i]->nfields == nfields) {
            return stamps[i];
        }
    }
    return NULL;
}

void
test_struct_body_is_native_slots(void)
{
    /* gitea #560 S3 (DEC-560-1 (a), -3 (a)): a struct body IS native's
     * member layout -- an int field its value, a float its IEEE bits (-0.0,
     * inf and a NaN payload bit-identical), a bool 0/1, a struct field its
     * pointer with 0 = None, a sum field an INLINE 16-byte {tag, obj} pair
     * at its offset; one allocation of the two header words plus the
     * layout's size. Read RAW off `slots` here, so a converted float
     * (plant C) or a cell stored by pointer (plant D) fails this, not only
     * the parity case. */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("struct_slot_bodies", &compiled, &types,
                                  &prog, &toks, &src, stamps, 4);
    TEST_ASSERT_EQUAL_size_t(3, n);
    const velo_lang_struct_layout_t *L = stamp_with_nfields(stamps, n, 5);
    const velo_lang_struct_layout_t *LC = NULL;
    for (size_t i = 0; i < n; i++) {
        if (stamps[i]->nfields == 1 && stamps[i]->decl->text_len == 6 &&
            memcmp(stamps[i]->decl->text, "Circle", 6) == 0) {
            LC = stamps[i];
        }
    }
    if (L == NULL || LC == NULL) {
        TEST_FAIL_MESSAGE("the Every / Circle stamp is missing");
        return;
    }
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, L->kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, L->kinds[1]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, L->kinds[2]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRUCT, L->kinds[3]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_SUM, L->kinds[4]);
    TEST_ASSERT_EQUAL_UINT32(0, L->offsets[0]);
    TEST_ASSERT_EQUAL_UINT32(8, L->offsets[1]);
    TEST_ASSERT_EQUAL_UINT32(16, L->offsets[2]);
    TEST_ASSERT_EQUAL_UINT32(24, L->offsets[3]);
    TEST_ASSERT_EQUAL_UINT32(32, L->offsets[4]);
    TEST_ASSERT_EQUAL_UINT32(48, L->size);
    TEST_ASSERT_EQUAL_size_t(16, sizeof(struct velo_lang_struct));

    velo_lang_struct_pool_t pool = {0};
    struct velo_lang_struct *inner = velo_lang_struct_new(&pool, LC);
    struct velo_lang_struct *circle = velo_lang_struct_new(&pool, LC);
    struct velo_lang_struct *e = velo_lang_struct_new(&pool, L);
    TEST_ASSERT_NOT_NULL(inner);
    TEST_ASSERT_NOT_NULL(circle);
    TEST_ASSERT_NOT_NULL(e);
    /* A fresh body is all zero: every field reads as None / its zero. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, VELO_LANG_CELL_TAG_READ(
                                             velo_lang_struct_get_cell(e, 0)));
    TEST_ASSERT_EQUAL_INT64(0, velo_lang_struct_get(e, 0).as.i);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(
                                              velo_lang_struct_get_cell(e, 3)));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(
                                              velo_lang_struct_get_cell(e, 4)));

    velo_lang_struct_set(inner, 0, velo_lang_int(2));
    velo_lang_struct_set(circle, 0, velo_lang_int(3));
    velo_lang_struct_set(e, 0, velo_lang_int(INT64_MIN));
    velo_lang_struct_set(e, 1, velo_lang_float(-0.0));
    velo_lang_struct_set(e, 2, velo_lang_bool(true));
    velo_lang_struct_set(e, 3, velo_lang_struct_value(inner));
    velo_lang_struct_set_cell(
        e, 4,
        velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(circle)));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, e->slots[0]);
    TEST_ASSERT_EQUAL_INT64(f64_bits(-0.0), e->slots[1]);
    TEST_ASSERT_EQUAL_INT64(1, e->slots[2]);
    TEST_ASSERT_EQUAL_INT64((int64_t)(uintptr_t)inner, e->slots[3]);
    velo_lang_cell_t cell;
    memcpy(&cell, &e->slots[4], sizeof cell);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(cell));
    TEST_ASSERT_EQUAL_PTR(circle, cell.as.strct);
    /* Float bits, exact: inf and a NaN payload round-trip. */
    double nan_payload = 0.0;
    const int64_t nan_bits = (int64_t)0x7ff8000000000123LL;
    memcpy(&nan_payload, &nan_bits, sizeof nan_payload);
    velo_lang_struct_set(e, 1, velo_lang_float(nan_payload));
    TEST_ASSERT_EQUAL_INT64(nan_bits, e->slots[1]);
    TEST_ASSERT_EQUAL_INT64(nan_bits,
                            f64_bits(velo_lang_struct_get(e, 1).as.f));
    velo_lang_struct_set(e, 1, velo_lang_float(1e300 * 1e300));
    TEST_ASSERT_EQUAL_INT64(f64_bits(1e300 * 1e300), e->slots[1]);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_FLOAT,
        VELO_LANG_CELL_TAG_READ(velo_lang_struct_get_cell(e, 1)));
    /* Every load rebuilds the tag from the kind, no tag stored for a bare
     * field: the bool reads back a BOOL, the struct a STRUCT, None stored
     * into the struct field is slot 0 and loads as None. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, VELO_LANG_CELL_TAG_READ(
                                              velo_lang_struct_get_cell(e, 2)));
    TEST_ASSERT_TRUE(velo_lang_struct_get(e, 2).as.b);
    TEST_ASSERT_EQUAL_PTR(inner, velo_lang_struct_get(e, 3).as.strct);
    velo_lang_struct_set(e, 3, velo_lang_none());
    TEST_ASSERT_EQUAL_INT64(0, e->slots[3]);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(
                                              velo_lang_struct_get_cell(e, 3)));
    velo_lang_struct_pool_free(&pool);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

void
test_struct_cell_replaced_in_place(void)
{
    /* gitea #560 S3 (DEC-560-3 (a)): a cell field's store overwrites the
     * inline pair IN PLACE -- the object never grows, nothing is minted,
     * and a load copies the pair out (a later store does not reach an
     * earlier load's value). None into a cell is the zero pair. */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("struct_slot_bodies", &compiled, &types,
                                  &prog, &toks, &src, stamps, 4);
    const velo_lang_struct_layout_t *L = stamp_with_nfields(stamps, n, 5);
    const velo_lang_struct_layout_t *L1 = stamp_with_nfields(stamps, n, 1);
    if (L == NULL || L1 == NULL) {
        TEST_FAIL_MESSAGE("the Every / one-field stamp is missing");
        return;
    }
    velo_lang_struct_pool_t pool = {0};
    struct velo_lang_struct *a = velo_lang_struct_new(&pool, L1);
    struct velo_lang_struct *b = velo_lang_struct_new(&pool, L1);
    struct velo_lang_struct *e = velo_lang_struct_new(&pool, L);
    TEST_ASSERT_NOT_NULL(e);
    const size_t minted = pool.count; /* the arena position after 3 mints */
    velo_lang_struct_set_cell(
        e, 4, velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(a)));
    velo_lang_cell_t first = velo_lang_struct_get_cell(e, 4);
    const int64_t *at = &e->slots[4];
    velo_lang_struct_set_cell(
        e, 4, velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(b)));
    velo_lang_cell_t cell;
    memcpy(&cell, at, sizeof cell);
    TEST_ASSERT_EQUAL_PTR(b, cell.as.strct);
    TEST_ASSERT_EQUAL_PTR(b, velo_lang_struct_get_cell(e, 4).as.strct);
    TEST_ASSERT_EQUAL_PTR(a, first.as.strct); /* the earlier load's copy */
    velo_lang_struct_set_cell(e, 4, velo_lang_cell_none());
    memcpy(&cell, at, sizeof cell);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(cell));
    TEST_ASSERT_EQUAL_INT64(0, cell.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(
                                              velo_lang_struct_get_cell(e, 4)));
    TEST_ASSERT_EQUAL_size_t(minted, pool.count); /* a store mints nothing */
    velo_lang_struct_pool_free(&pool);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

void
test_struct_layout_field_types_resolved(void)
{
    /* gitea #560 S3: a layout carries each field's RESOLVED static type for
     * the deep copy's walk (vm.c lang_value_deepcopy) -- `Gen[int]`'s `v: T`
     * is the argument itself, `xs: List[T]` a layout-owned `List[int]`
     * node, `p: Tuple[T, int]` (a parameter inside the position vector)
     * NULL, i.e. tag-directed. Plant E (ftypes left NULL) restores the
     * run-time tag walk: output unchanged, this fails. */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("struct_layout_field_types", &compiled,
                                  &types, &prog, &toks, &src, stamps, 4);
    TEST_ASSERT_EQUAL_size_t(1, n);
    const velo_lang_struct_layout_t *L = stamps[0];
    if (L == NULL) {
        TEST_FAIL_MESSAGE("the Gen stamp is NULL");
        return;
    }
    TEST_ASSERT_EQUAL_UINT32(3, L->nfields);
    TEST_ASSERT_EQUAL_UINT8(1, L->ntargs);
    TEST_ASSERT_NOT_NULL(L->ftypes[0]);
    TEST_ASSERT_EQUAL_PTR(L->targs[0], L->ftypes[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, L->ftypes[0]->kind);
    TEST_ASSERT_NOT_NULL(L->ftypes[1]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_LIST, L->ftypes[1]->kind);
    TEST_ASSERT_NOT_NULL(L->ftypes[1]->elem);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, L->ftypes[1]->elem->kind);
    TEST_ASSERT_EQUAL_UINT32(1, L->nowned_types);
    TEST_ASSERT_EQUAL_PTR(L->owned_types[0], L->ftypes[1]);
    TEST_ASSERT_NULL(L->ftypes[2]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, L->kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_LIST, L->kinds[1]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_TUPLE, L->kinds[2]);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "struct_layout_field_types", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
}

void
test_struct_align_honoured_in_the_arena(void)
{
    /* gitea #560 S4: `@align[64]` is native's `_Alignas(64)` on member 0 --
     * the record's size rounds up to 64 and every instance's members start
     * on a 64-byte boundary. The VM's layout carries the same size and
     * alignment, and the pool's arena hands every body out on it (the
     * header sits just below), interleaved with plain structs, which stay
     * 8-aligned at their natural 16 bytes. */
    char *src;
    velo_token_list_t toks;
    velo_ast_node_t *prog;
    velo_lang_typeinfo_t *types;
    velo_lang_program_t compiled;
    const velo_lang_struct_layout_t *stamps[4] = {NULL, NULL, NULL, NULL};
    size_t n = make_struct_stamps("struct_align_slots", &compiled, &types,
                                  &prog, &toks, &src, stamps, 4);
    TEST_ASSERT_EQUAL_size_t(2, n);
    const velo_lang_struct_layout_t *row = stamps[0];
    const velo_lang_struct_layout_t *plain = stamps[1];
    if (row == NULL || plain == NULL) {
        TEST_FAIL_MESSAGE("a stamp is NULL");
        return;
    }
    TEST_ASSERT_EQUAL_UINT32(64, row->align);
    TEST_ASSERT_EQUAL_UINT32(64, row->size); /* two ints, padded as C pads */
    TEST_ASSERT_EQUAL_UINT32(8, plain->align);
    TEST_ASSERT_EQUAL_UINT32(16, plain->size);
    velo_lang_struct_pool_t pool = {0};
    for (int k = 0; k < 200; k++) { /* crosses several arena chunks */
        struct velo_lang_struct *r = velo_lang_struct_new(&pool, row);
        struct velo_lang_struct *p = velo_lang_struct_new(&pool, plain);
        TEST_ASSERT_NOT_NULL(r);
        TEST_ASSERT_NOT_NULL(p);
        TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)((uintptr_t)r->slots % 64));
        TEST_ASSERT_EQUAL_UINT64(0, (uint64_t)((uintptr_t)p->slots % 8));
        velo_lang_struct_set(r, 1, velo_lang_int(k));
        TEST_ASSERT_EQUAL_INT64(k, velo_lang_struct_get(r, 1).as.i);
        TEST_ASSERT_EQUAL_INT64(0, velo_lang_struct_get(p, 0).as.i);
    }
    velo_lang_struct_pool_free(&pool);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "struct_align_slots", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_make_list_stamps_elem_kind(void)
{
    /* gitea #412 S3a: every MAKE_LIST in `main` packs the list's static
     * ELEMENT kind with its count (VELO_CONTAINER_ARG) -- a literal, a
     * comprehension collector, a uniform tuple, a `*args` pack -- and a
     * generator chunk records its yield kind for its collectors. Nothing
     * reads the stamp for output until S3c, so a dropped stamp changes no
     * output: the stamp itself is pinned here. A heterogeneous tuple (`t`)
     * is a MAKE_TUPLE since S3b (test_vm_make_tuple_stamps_position_kinds),
     * so no MAKE_LIST in `main` stamps ANY. */
    char *src = velo_case("vm", "list_elem_kind_stamps");
    TEST_ASSERT_NOT_NULL(src);
    /* The sequential collectors are what is pinned: the parallel rewrite
     * would fill some of these comprehensions from a `[0] * n` instead. */
    velo_lang_par_rewrite_set(false);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    velo_lang_par_rewrite_set(true);
    /* a, b, c, d, e, f's two inner lists then f, g (the collector), h, u,
     * count()'s *args pack, then the two empty DEFAULTS -- Bag()'s field
     * and deflen()'s parameter, typed by their declarations
     * (type_empty_list_default). */
    static const velo_lang_type_kind_t want_kind[] = {
        VELO_LT_INT,   VELO_LT_FLOAT, VELO_LT_STRING, VELO_LT_SUM,
        VELO_LT_BOOL,  VELO_LT_INT,   VELO_LT_INT,    VELO_LT_LIST,
        VELO_LT_FLOAT, VELO_LT_INT,   VELO_LT_STRUCT, VELO_LT_STRING,
        VELO_LT_FLOAT, VELO_LT_STRING};
    static const int32_t want_n[] = {3, 1, 1, 1, 0, 1, 2, 2, 0, 2, 2, 2, 0, 0};
    size_t seen = 0;
    bool saw_gen = false;
    size_t ngen_methods = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        if (fn->name_len == 6 && memcmp(fn->name, "halves", 6) == 0) {
            TEST_ASSERT_TRUE(fn->chunk.is_generator);
            TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, fn->chunk.gen_elem_kind);
            saw_gen = true;
        } else if (fn->chunk.is_generator) {
            /* Words.each: a generator METHOD (its decl type is recorded by
             * the checker for exactly this read). */
            TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, fn->chunk.gen_elem_kind);
            ngen_methods++;
        }
        if (fn->name_len != 4 || memcmp(fn->name, "main", 4) != 0) {
            continue;
        }
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            if (in->op != VELO_OP_MAKE_LIST) {
                continue;
            }
            TEST_ASSERT_TRUE(seen < sizeof want_kind / sizeof want_kind[0]);
            TEST_ASSERT_EQUAL_INT(want_kind[seen],
                                  VELO_CONTAINER_KIND(in->arg));
            TEST_ASSERT_EQUAL_INT(want_n[seen], VELO_CONTAINER_COUNT(in->arg));
            seen++;
        }
    }
    TEST_ASSERT_EQUAL_size_t(sizeof want_kind / sizeof want_kind[0], seen);
    TEST_ASSERT_TRUE(saw_gen);
    TEST_ASSERT_EQUAL_size_t(1, ngen_methods);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* ... and the program runs (the Debug admissibility check sees every
     * store): 3 + 1 + 1 + 1 + 0 + 2 + 3 + 2 + 2 + 2 + 2 + 3 + 0 + 0 + 2. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "list_elem_kind_stamps", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(24, v.as.i);
}

/* The descriptor MAKE_TUPLE instruction @p in of @p chunk reads (gitea #412
 * S3b), after checking it lies inside the chunk's tuple_kinds table. */
static const velo_lang_type_kind_t *
tuple_desc_of(const velo_chunk_t *chunk, const velo_instr_t *in)
{
    size_t off = VELO_TUPLE_OFFSET(in->arg);
    size_t n = VELO_TUPLE_ARITY(in->arg);
    TEST_ASSERT_TRUE(n > 0 && off + n <= chunk->ntuple_kinds);
    return &chunk->tuple_kinds[off];
}

void
test_vm_make_tuple_stamps_position_kinds(void)
{
    /* gitea #412 S3b (DEC-412-S3-4 (b)): a HETEROGENEOUS tuple literal is a
     * MAKE_TUPLE whose arg packs its arity with the offset of its interned
     * per-position kind descriptor in the chunk's tuple_kinds table; a
     * UNIFORM tuple stays a MAKE_LIST with its element stamp. Identical
     * descriptors share one run; a generic clone resolves its T position. */
    char *src = velo_case("vm", "tuple_position_kinds");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    /* main's MAKE_TUPLEs in emission order: a, b, c, n's inner tuple, n. */
    static const velo_lang_type_kind_t want[][3] = {
        {VELO_LT_INT, VELO_LT_STRING},
        {VELO_LT_INT, VELO_LT_STRING},
        {VELO_LT_SUM, VELO_LT_FLOAT, VELO_LT_BOOL},
        {VELO_LT_INT, VELO_LT_STRING},
        {VELO_LT_TUPLE, VELO_LT_CHAR},
    };
    static const size_t want_n[] = {2, 2, 3, 2, 2};
    size_t seen = 0;
    size_t nlists = 0;
    size_t off_a = 0;
    bool saw_clone = false;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        bool is_main = fn->name_len == 4 && memcmp(fn->name, "main", 4) == 0;
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            if (in->op == VELO_OP_MAKE_LIST && is_main) {
                /* u = (1, 2): a uniform tuple keeps its element stamp. */
                TEST_ASSERT_EQUAL_INT(VELO_LT_INT,
                                      VELO_CONTAINER_KIND(in->arg));
                TEST_ASSERT_EQUAL_INT(2, VELO_CONTAINER_COUNT(in->arg));
                nlists++;
                continue;
            }
            if (in->op != VELO_OP_MAKE_TUPLE) {
                continue;
            }
            const velo_lang_type_kind_t *k = tuple_desc_of(&fn->chunk, in);
            if (!is_main) {
                /* tag[float]'s clone: (T = float, str). */
                TEST_ASSERT_EQUAL_size_t(2, VELO_TUPLE_ARITY(in->arg));
                TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, k[0]);
                TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, k[1]);
                saw_clone = true;
                continue;
            }
            TEST_ASSERT_TRUE(seen < sizeof want_n / sizeof want_n[0]);
            TEST_ASSERT_EQUAL_size_t(want_n[seen], VELO_TUPLE_ARITY(in->arg));
            for (size_t p = 0; p < want_n[seen]; p++) {
                TEST_ASSERT_EQUAL_INT(want[seen][p], k[p]);
            }
            if (seen == 0) {
                off_a = VELO_TUPLE_OFFSET(in->arg);
            } else if (seen == 1 || seen == 3) {
                /* (int, str) is interned once: b and n's inner share a's. */
                TEST_ASSERT_EQUAL_size_t(off_a, VELO_TUPLE_OFFSET(in->arg));
            }
            seen++;
        }
    }
    TEST_ASSERT_EQUAL_size_t(sizeof want_n / sizeof want_n[0], seen);
    TEST_ASSERT_EQUAL_size_t(1, nlists);
    TEST_ASSERT_TRUE(saw_clone);
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* ... and the program runs (the Debug admissibility check sees every
     * store, per position): 1 + 2 + 3 + 1 + 2 + 1 + 1. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "tuple_position_kinds", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
}

void
test_vm_tuple_kinds_carried(void)
{
    /* gitea #412 S3b: a heterogeneous tuple's per-position kinds are what
     * velo_lang_list_slot_kind answers for each position (a list's uniform
     * stamp otherwise), and a copy (velo_lang_list_new_like: deepcopy/CoW)
     * carries both stamps. An `@extern` Out[T] result tuple's descriptor is
     * built from the binding's boundary ctypes, in the order the call
     * assembles the tuple (the C result unless void, then each out). */
    static const velo_lang_type_kind_t kinds[] = {VELO_LT_FLOAT,
                                                  VELO_LT_STRING};
    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *t = velo_lang_tuple_new(&lp, 2, kinds);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_PTR(kinds, t->kinds);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, velo_lang_list_slot_kind(t, 0));
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, velo_lang_list_slot_kind(t, 1));
    struct velo_lang_list *cp = velo_lang_list_new_like(&lp, 2, t);
    TEST_ASSERT_NOT_NULL(cp);
    TEST_ASSERT_EQUAL_PTR(kinds, cp->kinds);
    TEST_ASSERT_EQUAL_INT(VELO_LT_ANY, cp->elem_kind);
    struct velo_lang_list *l = velo_lang_list_new(&lp, 1, VELO_LT_BOOL);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_NULL(l->kinds);
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, velo_lang_list_slot_kind(l, 0));
    struct velo_lang_list *lc = velo_lang_list_new_like(&lp, 1, l);
    TEST_ASSERT_NOT_NULL(lc);
    TEST_ASSERT_NULL(lc->kinds);
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, lc->elem_kind);
    velo_lang_list_pool_free(&lp);

    velo_lang_extern_desc_t d;
    memset(&d, 0, sizeof d);
    d.nparams = 4;
    d.ret_kind = VELO_EXTERN_I32;
    d.out_mask = (1u << 0) | (1u << 2) | (1u << 3);
    d.out_kinds[0] = VELO_EXTERN_F64;
    d.out_kinds[2] = VELO_EXTERN_HANDLE;
    d.out_kinds[3] = VELO_EXTERN_BOOL;
    d.nouts = 3;
    velo_lang_extern_result_kinds_finish(&d);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, d.ret_tuple_kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, d.ret_tuple_kinds[1]);
    /* a handle out is its bare HANDLE slot, not a cell (gitea #752) */
    TEST_ASSERT_EQUAL_INT(VELO_LT_HANDLE, d.ret_tuple_kinds[2]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_BOOL, d.ret_tuple_kinds[3]);
    /* ...and so is a handle ARGUMENT (gitea #752): the descriptor column the
     * compiler pushes by, the walker pops by and the EXTERN_CALL arm reads
     * by -- one function, so a mis-kind there is invisible to every run (all
     * three readers agree on it) and only this row names the answer. */
    memset(&d, 0, sizeof d);
    d.nparams = 2;
    d.param_kinds[0] = VELO_EXTERN_HANDLE;
    d.param_kinds[1] = VELO_EXTERN_I32;
    d.velo_args[0] = 0;
    d.velo_args[1] = 1;
    velo_lang_type_kind_t ak[VELO_EXTERN_MAX_PARAMS];
    TEST_ASSERT_EQUAL_size_t(2, velo_lang_extern_arg_kinds(&d, ak));
    TEST_ASSERT_EQUAL_INT(VELO_LT_HANDLE, ak[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, ak[1]);
    memset(&d, 0, sizeof d);
    d.nparams = 2;
    d.ret_kind = VELO_EXTERN_VOID; /* contributes no position */
    d.out_mask = (1u << 0) | (1u << 1);
    d.out_kinds[0] = VELO_EXTERN_U8;
    d.out_kinds[1] = VELO_EXTERN_F32;
    d.nouts = 2;
    velo_lang_extern_result_kinds_finish(&d);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, d.ret_tuple_kinds[0]);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, d.ret_tuple_kinds[1]);
}

/* The first node of @p kind in @p n's subtree (a, b, c, items), or NULL. */
static velo_ast_node_t *
find_node_kind(velo_ast_node_t *n, velo_ast_kind_t kind)
{
    if (n == NULL) {
        return NULL;
    }
    if (n->kind == kind) {
        return n;
    }
    velo_ast_node_t *kids[] = {n->a, n->b, n->c};
    for (size_t i = 0; i < 3; i++) {
        velo_ast_node_t *hit = find_node_kind(kids[i], kind);
        if (hit != NULL) {
            return hit;
        }
    }
    for (size_t i = 0; i < n->items.count; i++) {
        velo_ast_node_t *hit = find_node_kind(n->items.items[i], kind);
        if (hit != NULL) {
            return hit;
        }
    }
    return NULL;
}

void
test_vm_literal_count_cap_is_a_compile_error(void)
{
    /* gitea #503 (and #412 S3a): MAKE_SET / MAKE_LIST pack the element
     * count into 24 bits, so a set or list literal over
     * VELO_CONTAINER_MAX_COUNT elements is a loud compile error -- a set
     * literal used to be silently truncated. The node's element array is
     * swapped for an oversized NULL one rather than a 16M-element source
     * parsed. */
    static const struct {
        const char *src;
        velo_ast_kind_t kind;
        const char *want;
    } rows[] = {
        {"\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"m\"\"\"\n"
         "    s = {1}\n    return len(s)\n",
         VELO_AST_SET, "set literal has too many elements"},
        {"\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"m\"\"\"\n"
         "    xs = [1]\n    return len(xs)\n",
         VELO_AST_LIST, "list literal has too many elements"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[r].src, strlen(rows[r].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        velo_lang_eval_diag_t diag = {0};
        velo_lang_typeinfo_t *types = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types),
            diag.msg);
        velo_ast_node_t *lit = find_node_kind(prog, rows[r].kind);
        TEST_ASSERT_NOT_NULL(lit);
        /* An all-NULL element array (calloc: untouched zero pages, so no
         * real memory) -- the compiler's pre-passes walk `items` and skip a
         * NULL child; the count check fires before any element compiles. */
        velo_ast_list_t saved = lit->items;
        size_t big = (size_t)VELO_CONTAINER_MAX_COUNT + 1;
        lit->items.items = (velo_ast_node_t **)calloc(big, sizeof(void *));
        TEST_ASSERT_NOT_NULL(lit->items.items);
        lit->items.count = big;
        lit->items.cap = big;
        velo_lang_program_t compiled;
        velo_error_code_t rc =
            velo_lang_compile_program(prog, &compiled, &diag);
        free((void *)lit->items.items);
        lit->items = saved;
        TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, rc);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[r].want), diag.msg);
        velo_lang_typeinfo_free(types);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

void
test_vm_list_producers_stamp_elem_kind(void)
{
    /* gitea #412 S3a: every RUNTIME list producer stamps what it builds --
     * split/splitlines/lines a List[str], chars a List[char], keys()/values()
     * the dict's own key/value stamps. */
    velo_lang_list_pool_t lp = {0};
    velo_lang_string_pool_t sp = {0};
    velo_lang_dict_pool_t dp = {0};
    bool bad = false;
    struct velo_lang_list *l =
        velo_lang_build_split_n(&lp, &sp, "a,b", 3, ",", 1, -1, false, &bad);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, l->elem_kind);
    l = velo_lang_build_lines(&lp, &sp, "a\nb", 3);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, l->elem_kind);
    l = velo_lang_build_splitlines(&lp, &sp, "a\r\nb", 4);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_STRING, l->elem_kind);
    l = velo_lang_build_chars(&lp, "ab", 2, &bad);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_CHAR, l->elem_kind);
    struct velo_lang_dict *d =
        velo_lang_dict_new(&dp, VELO_LT_INT, VELO_LT_FLOAT);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(
        velo_lang_dict_set(d, velo_lang_int(1), velo_lang_float(0.5), NULL));
    l = velo_lang_build_dict_keys(&lp, d);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT, l->elem_kind);
    l = velo_lang_build_dict_values(&lp, d);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT, l->elem_kind);
    velo_lang_dict_pool_free(&dp);
    velo_lang_string_pool_free(&sp);
    velo_lang_list_pool_free(&lp);
}

void
test_vm_slot_admits_table(void)
{
    /* gitea #412 S3a (DEC-412-S3-5): the admissibility column of the slot
     * rule. A bare stamp admits its own tag only, plus the int-represented,
     * nullable-struct, bytes-is-a-str and tuple-is-a-list identities; a CELL
     * stamp admits every tag. The garbage S3c would store (an int into a
     * float slot, a bool into an int slot) is refused. The ZERO-SLOT variant
     * (gitea #72 S4a, DEC-72-S4-4) admits NONE into every POINTER stamp on
     * top -- a LOCAL slot's rule, never a container element's. */
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_INT, VELO_LANG_INT));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_ENUM, VELO_LANG_INT));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_CHAR, VELO_LANG_INT));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_STRUCT, VELO_LANG_NONE));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_BYTES, VELO_LANG_STRING));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_TUPLE, VELO_LANG_LIST));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_SUM, VELO_LANG_NONE));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_ANY, VELO_LANG_EXTERN));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_VAR, VELO_LANG_FLOAT));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_FLOAT, VELO_LANG_INT));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_INT, VELO_LANG_BOOL));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_BOOL, VELO_LANG_INT));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_STRING, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_FUNC, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_STRUCT, VELO_LANG_EXTERN));
    /* An `@extern` handle's own BARE kind (gitea #752): the foreign pointer,
     * whose NULL is None; never a velo struct's tag. */
    TEST_ASSERT_FALSE(velo_lang_slot_is_cell(VELO_LT_HANDLE));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_HANDLE, VELO_LANG_EXTERN));
    TEST_ASSERT_TRUE(velo_lang_slot_admits(VELO_LT_HANDLE, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(velo_lang_slot_admits(VELO_LT_HANDLE, VELO_LANG_STRUCT));
    TEST_ASSERT_TRUE(
        velo_lang_slot_admits_zero(VELO_LT_STRING, VELO_LANG_NONE));
    TEST_ASSERT_TRUE(velo_lang_slot_admits_zero(VELO_LT_FUNC, VELO_LANG_NONE));
    TEST_ASSERT_TRUE(velo_lang_slot_admits_zero(VELO_LT_INT, VELO_LANG_INT));
    TEST_ASSERT_FALSE(velo_lang_slot_admits_zero(VELO_LT_INT, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(
        velo_lang_slot_admits_zero(VELO_LT_FLOAT, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(velo_lang_slot_admits_zero(VELO_LT_BOOL, VELO_LANG_NONE));
    TEST_ASSERT_FALSE(velo_lang_slot_admits_zero(VELO_LT_INT, VELO_LANG_FLOAT));
}

void
test_vm_dict_of_protocol_values(void)
{
    /* The protocol twin of dict_of_sum_values: a Dict[str, Drawable] whose
     * values are two implementors, exercising drive_val's TY_PROTOCOL arm. 9 +
     * 12 = 21. VM-only. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_of_protocol_values", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i);
}

void
test_vm_match_or_mismatched_alt(void)
{
    /* An OR pattern with a provably type-mismatched alternative (`"a"` on an
     * int subject) skips that alt at compile time (no tag-dispatched EQ) and
     * matches the compatible one (`5`). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "match_or_mismatched_alt", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(100, v.as.i);
}

void
test_vm_precedence(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "precedence", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(14, v.as.i);
}

void
test_vm_let_and_compound_assign(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "let_and_compound_assign", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_vm_locals(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, task_case("vm", "locals", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(24, v.as.i);
}

void
test_vm_true_division_is_float(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "true_division_is_float", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(3.5f, (float)v.as.f);
}

void
test_vm_modulo_and_unary(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "modulo_and_unary", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(-1, v.as.i);
}

void
test_vm_comparison(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "comparison", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, v.tag);
    TEST_ASSERT_TRUE(v.as.b);
}

void
test_vm_fall_off_end_is_none(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "fall_off_end_is_none", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, v.tag);
}

/* ========================================================================== */
/* Errors                                                                     */
/* ========================================================================== */

void
test_vm_plain_assign_defines_local(void)
{
    /* `x = 5` with no prior `let` defines a new slot (compile_stmt ASSIGN). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, task_case("vm", "plain_assign_defines_local", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_error_division_by_zero(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        task_case("vm", "error_division_by_zero", NULL, &diag));
}

void
test_vm_error_unbound_name(void)
{
    /* Caught at compile time (slot lookup). */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          task_case("vm", "error_unbound_name", NULL, &diag));
}

void
test_vm_error_type_mismatches(void)
{
    /* Static type errors — the harness now type-checks before compiling, so the
     * checker rejects these ahead of the VM. None is non-numeric; bool now IS
     * numeric, so `true + 1` etc. are valid. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "error_type_mismatches_1", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "error_type_mismatches_2", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "error_type_mismatches_3", NULL, NULL));
}

void
test_vm_error_augmented_assign_unbound(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        task_case("vm", "error_augmented_assign_unbound", NULL, NULL));
}

void
test_vm_returning_a_list_rejected(void)
{
    /* Lists are built/indexed/measured (VM-2) but a list *result* would dangle
     * past the per-exec pool, so it is rejected. A list is NON-nullable (can
     * never be None), so the entry `main` returning one is now a COMPILE-TIME
     * error (the checker), not a runtime one — see main_return_cannot_escape.
     */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "returning_a_list_rejected", NULL, &diag));
}

/* ========================================================================== */
/* VM-2: lists, indexing, len, for-in                                         */
/* ========================================================================== */

void
test_vm_list_index(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "list_index", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(20, v.as.i);
}

void
test_vm_len(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, task_case("vm", "len", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(4, v.as.i);
}

void
test_vm_empty_list_len(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "empty_list_len", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
}

void
test_vm_for_in_sum(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "for_in_sum", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_vm_for_in_empty_list(void)
{
    /* The body must run zero times. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "for_in_empty_list", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_return_from_inside_loop(void)
{
    /* A `return` inside a `for` body unwinds with the FOR_ITER iterator still
     * on the operand stack; frame_return must rewind sp to the frame floor so
     * the caller's stack isn't corrupted. Two calls in one expression catch a
     * missing rewind (the second would read the first's leftovers). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "return_from_inside_loop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(17, v.as.i); /* 10 + 7 */
}

void
test_vm_nested_for_in(void)
{
    velo_lang_cell_t v;
    /* (1+2) * (10+20+30) = 3 * 60 = 180 */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          task_case("vm", "nested_for_in", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(180, v.as.i);
}

void
test_vm_for_in_with_index_and_len(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, task_case("vm", "for_in_with_index_and_len", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(21, v.as.i); /* 18 + 3 */
}

void
test_vm_error_index_out_of_range(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        task_case("vm", "error_index_out_of_range", NULL, &diag));
}

void
test_vm_error_index_not_a_list(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "error_index_not_a_list", NULL, NULL));
}

void
test_vm_method_on_none_receiver_rejected(void)
{
    /* Calling a method on a None (nullable-struct) receiver is a clean runtime
     * error, not a NULL deref — CALL_METHOD checks the receiver pointer before
     * reading its decl (the value-tag guard was removed in the de-box). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "method_on_none_receiver_rejected", NULL, NULL));
}

void
test_vm_error_len_requires_list(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        task_case("vm", "error_len_requires_list", NULL, NULL));
}

void
test_vm_error_len_arity(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          task_case("vm", "error_len_arity", NULL, NULL));
}

void
test_vm_table_less_call_is_name_error(void)
{
    /* The single-chunk path (velo_lang_compile_task) has no function table, so
     * a user-task call cannot resolve — a clean unknown-name error. */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        task_case("vm", "table_less_call_is_name_error", NULL, &diag));
}

/* ========================================================================== */
/* VM-3: user-task calls                                                      */
/* ========================================================================== */

void
test_vm_call_with_args(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "call_with_args", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_call_forward_reference(void)
{
    /* main calls a task declared after it. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "call_forward_reference", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_vm_nested_calls(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "nested_calls", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(32, v.as.i); /* 11 + 21 */
}

void
test_vm_call_in_loop(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "call_in_loop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(14, v.as.i); /* 1 + 4 + 9 */
}

void
test_vm_call_locals_are_isolated(void)
{
    /* The callee's `x` must not clobber the caller's `x`. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "call_locals_are_isolated", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(110, v.as.i); /* 1 + 109 */
}

void
test_vm_call_zero_args(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "call_zero_args", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_error_unknown_callee(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          vm_case("vm", "error_unknown_callee", NULL, &diag));
}

void
test_vm_error_call_arity_mismatch(void)
{
    velo_lang_eval_diag_t diag;
    /* The name resolves; the arg count is the fault. The recording checker
     * catches it up front (a TYPE error), same as the shipping pipeline — the
     * old RUNTIME expectation was an artifact of the harness skipping the
     * type-check. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        vm_case("vm", "error_call_arity_mismatch", NULL, &diag));
}

void
test_vm_error_runaway_recursion_bounded(void)
{
    /* An unconditional non-tail self-call (no base case) must hit the depth
     * limit and error, not run forever. The VM uses a heap call-frame stack,
     * so this is a clean "call depth exceeded", never a C-stack overflow. */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "error_runaway_recursion_bounded", NULL, &diag));
}

void
test_vm_run_unknown_entry(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task main():\n    \"\"\"d\"\"\"\n    return 1\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* The VM compiles only a type-checked program (gitea #753). */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &program, NULL));
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME,
                          velo_lang_vm_run(&program, "ghost", &v, NULL, NULL));
    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_vm_task_info(void)
{
    /* The compiler builds a read-only velo_task_info_t per task, filled from
     * the source: the name, and the docstring as the description. */
    const char *src = "\"\"\"Task-info demo.\"\"\"\n"
                      "task helper(x: int) -> int:\n    \"\"\"Adds one.\"\"\"\n"
                      "    return x + 1\n\n"
                      "task main() -> int:\n    \"\"\"Program entry.\"\"\"\n"
                      "    return helper(41)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* Type-check first: a binary operator (`x + 1`) compiles to a typed opcode
     * off node->rtype, and an un-typechecked compile is now a compile error. */
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &program, NULL));

    const velo_task_info_t *h = velo_lang_program_task_info(&program, 0);
    TEST_ASSERT_NOT_NULL(h);
    TEST_ASSERT_EQUAL_STRING("helper", h->name);
    TEST_ASSERT_EQUAL_STRING("Adds one.", h->description);
    const velo_task_info_t *m = velo_lang_program_task_info(&program, 1);
    TEST_ASSERT_EQUAL_STRING("main", m->name);
    TEST_ASSERT_EQUAL_STRING("Program entry.", m->description);
    /* struct_bytes records sizeof for forward-compat, like VELO_TASK_INFO. */
    TEST_ASSERT_EQUAL_UINT16(sizeof(velo_task_info_t), m->struct_bytes);
    /* Out of range -> NULL. */
    TEST_ASSERT_NULL(velo_lang_program_task_info(&program, 2));

    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_vm_task_info_doxygen(void)
{
    /* The docstring parses Doxygen-style: first line -> description, then
     * @author/@license/@tag/@io lines -> the optional fields; parser-derived
     * flags come from `with Domain()`/`spawn`. Written as the triple-quoted
     * string every docstring must be, which is what lets the directives sit on
     * real lines instead of behind \n escapes. */
    const char *src =
        "\"\"\"m\"\"\"\n"
        "task worker(n: int) -> int:\n"
        "    \"\"\"Doubles n.\n"
        "    @author Alice\n"
        "    @license MIT\n"
        "    @tag demo\n"
        "    @tag concurrency\n"
        "    @io socket readwrite\n"
        "    @io log write\n"
        "    \"\"\"\n"
        "    with Domain() as d:\n        spawn worker(n) inside d\n"
        "    return n\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &program, NULL));

    const velo_task_info_t *w = velo_lang_program_task_info(&program, 0);
    TEST_ASSERT_EQUAL_STRING("Doubles n.", w->description);
    TEST_ASSERT_EQUAL_STRING("Alice", w->author);
    TEST_ASSERT_EQUAL_STRING("MIT", w->license);
    /* flags derived by the parser from with-Domain / spawn. */
    TEST_ASSERT_EQUAL_UINT32(
        VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING, w->flags);
    /* @tag repeats accumulate. */
    TEST_ASSERT_EQUAL_UINT16(2, w->tag_count);
    TEST_ASSERT_EQUAL_STRING("demo", w->tags[0]);
    TEST_ASSERT_EQUAL_STRING("concurrency", w->tags[1]);
    /* @io entries with parsed access modes. */
    TEST_ASSERT_EQUAL_UINT16(2, w->io_count);
    TEST_ASSERT_EQUAL_STRING("socket", w->io[0].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_IO_READ | VELO_IO_WRITE, w->io[0].access);
    TEST_ASSERT_EQUAL_STRING("log", w->io[1].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_IO_WRITE, w->io[1].access);

    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_vm_module_info_and_inheritance(void)
{
    /* The module docstring becomes the program's info; a task inherits the
     * module's provenance tags (@author/@license) when it omits them, but keeps
     * its own when present. */
    const char *src = "\"\"\"A demo module.\n"
                      "@author Alice\n"
                      "@license MIT\"\"\"\n"
                      "task inheritor(x: int) -> int:\n"
                      "    \"\"\"No author of its own.\"\"\"\n"
                      "    return x\n\n"
                      "task owner(x: int) -> int:\n"
                      "    \"\"\"Has its own.\n"
                      "    @author Bob\"\"\"\n"
                      "    return x\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_program_t program;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_compile_program(prog, &program, NULL));

    /* Module info from the module docstring. */
    TEST_ASSERT_EQUAL_STRING("A demo module.", program.info.description);
    TEST_ASSERT_EQUAL_STRING("Alice", program.info.author);
    TEST_ASSERT_EQUAL_STRING("MIT", program.info.license);
    /* inheritor: author/license inherited from the module. */
    const velo_task_info_t *inh = velo_lang_program_task_info(&program, 0);
    TEST_ASSERT_EQUAL_STRING("Alice", inh->author);
    TEST_ASSERT_EQUAL_STRING("MIT", inh->license);
    /* owner: keeps its own author, inherits the module's license. */
    const velo_task_info_t *own = velo_lang_program_task_info(&program, 1);
    TEST_ASSERT_EQUAL_STRING("Bob", own->author);
    TEST_ASSERT_EQUAL_STRING("MIT", own->license);

    velo_lang_program_free(&program);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_vm_exception_across_domain(void)
{
    /* Crash propagation (the flip, re-expressed raise-free after the
     * removal): a spawned child FAULTS (//0), its future fails, and the
     * parent dies at the await — recovery is structural (supervision). */
    const char *src =
        "\"\"\"m\"\"\"\n"
        "task child(n: int) -> int:\n    \"\"\"d\"\"\"\n"
        "    return n // 0\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    r: int = 0\n"
        "    with Domain() as d:\n        f = spawn child(1) inside d\n"
        "        r = await f\n    return r\n";
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL));
}

/* ========================================================================== */
/* Control flow: if / elif / else, while, and/or/not                          */
/* ========================================================================== */

void
test_vm_if_elif_else(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "if_elif_else", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
}

void
test_vm_if_no_else(void)
{
    /* falls through when the condition is false */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "if_no_else", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_while_loop(void)
{
    /* iterative factorial 5! = 120 */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "while_loop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(120, v.as.i);
}

void
test_vm_boolean_operators(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "boolean_operators_1", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "boolean_operators_2", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "boolean_operators_3", &v, NULL));
    TEST_ASSERT_TRUE(v.as.b);
}

void
test_vm_unary_on_bool(void)
{
    /* Unary '-'/'~' on a bool operand: the compiler emits B2I then the typed
     * NEG_INT/BITNOT_INT (no generic tag-dispatched NEG/BITNOT opcode), so the
     * result must still be the int value: -true=-1, ~false=-1, ~true=-2 -> -4.
     */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "unary_on_bool", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(-4, v.as.i);
}

void
test_vm_boolean_short_circuit(void)
{
    /* `false and (1/0 == 0)` must not execute the div-by-zero RHS bytecode. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "boolean_short_circuit", &v, NULL));
    TEST_ASSERT_FALSE(v.as.b);
}

void
test_vm_truthy_condition(void)
{
    /* Value-truthiness in the VM: a nonzero int is truthy, 0 is falsy, and
     * `a or b` short-circuits to the operand value. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "truthy_condition_1", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "truthy_condition_2", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "truthy_condition_3", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_ackermann(void)
{
    /* ack(3,3)=61 — depth ~60, within the (pre-growable) 128-frame cap. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "ackermann", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(61, v.as.i);
}

void
test_vm_ackermann_deep(void)
{
    /* ack(3,5)=253 recurses ~253 deep — past the old fixed 128-frame cap — and
     * grows the operand stack + frame array + locals arena. Proves the stacks
     * are now growable. (~42k calls; sub-second.) */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "ackermann_deep", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(253, v.as.i);
}

void
test_vm_null_args_rejected(void)
{
    velo_chunk_t chunk;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_compile_task(NULL, &chunk, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_vm_exec(NULL, NULL, NULL));
}

/* Release-only pin (gitea #798, #753): compile_one refuses a decl the
 * recording checker never stamped (rtype == NULL) with
 * VELO_ERROR_INVALID_ARGUMENT and a diagnostic that names the missing check.
 * A Debug build ABORTS on the same input (the contract assert), so the row
 * cannot run there and is ignored; it bites under -DCMAKE_BUILD_TYPE=Release.
 */
void
test_vm_compile_refuses_an_unrecorded_decl(void)
{
#ifndef NDEBUG
    TEST_IGNORE_MESSAGE("Debug aborts on an unrecorded decl; the Release "
                        "refusal is pinned under NDEBUG");
#else
    const char *src = "task main():\n    return 1\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* Parsed, NEVER type-checked: the decl carries no rtype. */
    TEST_ASSERT_NULL(prog->items.items[0]->rtype);
    velo_chunk_t chunk;
    velo_lang_eval_diag_t diag;
    memset(&diag, 0, sizeof(diag));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_INVALID_ARGUMENT,
        velo_lang_compile_task(prog->items.items[0], &chunk, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, diag.error);
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "no recorded types"));
    /* ...and the whole-program entry refuses the same program, with the same
     * message (a fresh diag, so the first call's text cannot satisfy it). */
    velo_lang_program_t out;
    memset(&diag, 0, sizeof(diag));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_compile_program(prog, &out, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, diag.error);
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "no recorded types"));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
#endif
}

/* gitea #813: a body-less `@native` shell chunk carries its declared return
 * type (ret_type / ret_kind), like a bodied task's -- the checker stamps the
 * decl's rtype and the compiler copies it. The shell is never executed (calls
 * lower to CALL_NATIVE), so this reads the compiled table directly: `bits`'s
 * `popcount` returns int, and its chunk's ret_kind is the slot kind of that
 * type. Through the loader: only a standard module may declare `@native`. */
void
test_vm_bodyless_native_shell_carries_ret_kind(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "from bits import popcount\n"
                      "\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return popcount(7)\n";
    velo_lang_loaded_t loaded = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_case_load_src(src, "vm_native_shell_ret", &loaded, NULL));
    velo_lang_eval_diag_t diag;
    memset(&diag, 0, sizeof(diag));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types));
    velo_lang_program_t out;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(loaded.merged, &out, &diag),
        diag.msg);
    bool found = false;
    for (size_t i = 0; i < out.count; i++) {
        const velo_lang_function_t *f = &out.functions[i];
        if (f->name_len >= 8 &&
            memcmp(f->name + f->name_len - 8, "popcount", 8) == 0) {
            found = true;
            TEST_ASSERT_NOT_NULL(f->chunk.ret_type);
            TEST_ASSERT_EQUAL_INT(VELO_LT_INT, f->chunk.ret_type->kind);
            TEST_ASSERT_EQUAL_INT(
                velo_lang_slot_kind_of_type(f->chunk.ret_type),
                f->chunk.ret_kind);
        }
    }
    TEST_ASSERT_TRUE(found);
    velo_lang_program_free(&out);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* ========================================================================== */
/* VM-4: sleep (suspend + resume on the engine)                               */
/* ========================================================================== */

void
test_vm_sleep_then_return(void)
{
    /* Parks on a real timer and resumes at the next statement on the engine. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "sleep_then_return", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_sleep_preserves_locals_across_resume(void)
{
    /* A local set before the sleep must survive the park/resume boundary. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "sleep_preserves_locals_across_resume", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_sleep_zero(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "sleep_zero", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_vm_sleep_in_loop(void)
{
    /* The stackless VM can sleep mid-loop: the operand/loop state survives each
     * park. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "sleep_in_loop", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

void
test_vm_sleep_in_called_task(void)
{
    /* A sleep deep in a call suspends the whole VM and resumes correctly — the
     * call frame is heap-resident. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "sleep_in_called_task", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_closure_parks_across_call(void)
{
    /* A closure whose body calls a task that sleeps: the VM parks with the
     * CALL_VALUE frame (and its captured leading locals) live, then resumes.
     * The captured `base` must survive the park. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "closure_parks_across_call", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i); /* slow(1)=2 + base 40 */
}

void
test_vm_sleep_duration_seconds_unit(void)
{
    /* `0s` lexes as a duration; it must compile to 0 ms (not error). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "sleep_duration_seconds_unit", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_sleep_in_exec_path_is_error(void)
{
    /* The synchronous leaf path has no engine, so a sleep cannot park. */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        task_case("vm", "sleep_in_exec_path_is_error", NULL, &diag));
}

/* ========================================================================== */
/* VM-5: with Domain() / spawn (structured concurrency)                       */
/* ========================================================================== */

void
test_vm_domain_spawns_and_joins(void)
{
    /* Reaching the post-`with` return proves the parent parked, every child ran
     * and reported, and the join woke it (else it would block forever). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "domain_spawns_and_joins", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_locals_survive_domain_join(void)
{
    /* A local set before the `with` must survive the join park/resume. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "locals_survive_domain_join", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_domain_child_can_sleep(void)
{
    /* A spawned child is a real resumable task: it may park on a timer and the
     * parent's join still completes once it reports. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "domain_child_can_sleep", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
}

void
test_vm_await_future(void)
{
    /* Bind spawns to futures, await both: 20 + 40 = 60. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "await_future", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(60, v.as.i);
}

/* Control flow (a for-loop) inside a Domain block — spawn + await each
 * iteration. Pins the VM's relaxed Domain-block rule (the flat spawn/await/
 * select restriction is lifted; the VM suspends at any PC). sum(0..4) = 10. */
void
test_vm_await_in_for_domain(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "await_in_for_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_vm_generic_method_multi(void)
{
    /* A generic struct that defines methods, used at two instantiations
     * (Box[int] + Box[str]): the front end clones the struct per
     * instantiation (Box__int, Box__str), so each method body checks and
     * compiles concretely — this used to pin the single-instantiation
     * restriction, which front-end monomorphization removed. Run through
     * velo_lang_run_source_vm (the production path) so the recording checker
     * drives the monomorphization and both clones execute (11 = both holds()
     * calls dispatched to their own specialization). */
    char *src = velo_case("vm", "generic_method_multi");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
}

void
test_vm_generic_spawn_multi(void)
{
    /* A generic task spawned at two distinct concrete types is compiled into a
     * tag-free specialization per type; each spawn routes to the specialization
     * matching its argument types (int -> EQ_INT equal -> 100; str -> EQ_STR
     * not-equal -> 1... but str "x"=="x" -> 100 while
     * a base-slot pick runs EQ_INT on the distinct string pointers -> 1; total
     * 200 correct vs 101 mis-routed). VM-only. Regresses the SPAWN routing (a
     * base-slot pick would run EQ_INT on the strings). Run through
     * velo_lang_run_source_vm (the production path) so the recording checker
     * stamps each spawn arg's rtype — the bare prog_run harness skips the
     * typecheck, leaving classify a single generic chunk and never exercising
     * specialization/routing. */
    char *src = velo_case("vm", "generic_spawn_multi");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(200, v.as.i);
}

/* Run vm case @p name through velo_lang_run_source_vm (the production path,
 * so the recording checker drives monomorphization) and expect main to return
 * @p want. */
static void
run_vm_expect(const char *name, int64_t want)
{
    char *src = velo_case("vm", name);
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    TEST_ASSERT_EQUAL_INT64(want, v.as.i);
}

void
test_vm_list_cells(void)
{
    /* gitea #412 S3c-2 (case vm/list_cells_vm): a cell-kinded list body (a
     * sum with None, a nullable struct, a generic struct's List[T]) --
     * replacing stores overwrite the slot's own cell in place, a slice owns
     * FRESH cells (a later store into the source does not reach it), a pop
     * leaves a dead cell the next append reuses, a heterogeneous tuple reads
     * by its descriptor, and a spawn crossing deep-copies the body. */
    run_vm_expect("list_cells_vm", 4056060);
}

void
test_vm_struct_cells(void)
{
    /* gitea #560 S3 (case vm/struct_cells_vm): cell fields -- a sum, a
     * protocol holding a GENERIC struct, a nullable struct, a dict of sums
     * -- replaced in place and set to None through every path, and a spawn
     * crossing that deep-copies each by the OBJECT's layout (the generic
     * behind the protocol included: the old protocol-erasure residue) so the
     * child's stores never reach the parent; a cell's POINTEE is copied too,
     * not shared (the child's append into a variant's list leaves the
     * parent's length alone; a child-minted variant returned inside a cell
     * outlives its Domain and 1000 churn mints -- plant D, deepcopy copying
     * the pair without recursing, is a use-after-free the ASan run of this
     * binary catches). Native declines the sum-dict crossing, so this is
     * the VM's teeth. */
    run_vm_expect("struct_cells_vm", 203643062);
}

void
test_vm_generic_struct_cross(void)
{
    /* The monomorphization fixpoint crosses generic tasks and generic structs
     * freely: wrapit[T] constructs Box[T], whose method calls ident[T]. Two
     * instantiation chains (int + str), each 1. */
    run_vm_expect("generic_struct_cross", 2);
}

void
test_vm_generic_struct_nested_methods(void)
{
    /* A generic struct's method returning ANOTHER generic struct at the same
     * T (Pair[T].boxed() -> Box[T]) at two instantiations: four clones, each
     * method dispatched to its own specialization. */
    run_vm_expect("generic_struct_nested_methods", 11);
}

void
test_vm_generic_struct_all_kinds(void)
{
    /* One methodful generic struct instantiated at EVERY instantiable kind —
     * scalars, str, list, dict, set, a struct, an ENUM, and nested
     * monomorphized instances (Box[Box[int]], Box[List[Box[str]]]). 1 + 2 + 4
     * + 2 + 3 + 40 + 2 + 11 + 100 + 700 + 4 = 869. */
    run_vm_expect("generic_struct_all_kinds", 869);
}

void
test_vm_polyrec_guarded_growth(void)
{
    /* One deliberate, @if-bounded growth step (wrap(int) -> wrap(list[int]),
     * whose bigger clone takes the non-recursive arm): the sharp
     * polymorphic-recursion cap must NOT reject it, and both clones run.
     * wrap([5]) = 1, + 10 = 11. */
    run_vm_expect("polyrec_guarded_growth", 11);
}

void
test_vm_generic_struct_fn_kinds(void)
{
    /* Extreme FUNCTION types as instantiation arguments — zero-arg,
     * multi-param mixed, higher-order, unary — one clone per SHAPE (a
     * function type mangles by its signature, not a name). 40 + 2 + 6 + 1 =
     * 49. */
    run_vm_expect("generic_struct_fn_kinds", 49);
}

void
test_vm_struct_set_value_dedup(void)
{
    /* set[Struct] dedups BY VALUE via the element's derived __eq__/__hash__,
     * run in a sub-VM by the set-ops hook — the codegen backend declines a
     * struct set, so this is a VM-only feature (slice 2). Literal + in + add +
     * remove + comprehension: 200 + 10 + 3 + 2000 + 30000. */
    run_vm_expect("struct_set_value_dedup", 32213);
}

void
test_vm_struct_set_spawn(void)
{
    /* A struct set crosses the await boundary — deep-copied into the awaiter
     * and re-deduped through the hook. {P(1),P(1),P(2)} -> len 2. */
    run_vm_expect("struct_set_spawn", 2);
}

void
test_vm_await_child_sleeps(void)
{
    /* The awaited child parks on a timer, so the owner genuinely parks on the
     * future until the child fulfills it. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "await_child_sleeps", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_await_more_than_mailbox_capacity(void)
{
    /* Regression: awaiting each child before the join must not accumulate its
     * completion envelope in the owner's mailbox. Spawn+await far more children
     * than VELO_CONFIG_MBOX_CAPACITY (1024) in one Domain — without draining on
     * each dispatch the mailbox overflows, a completion send is dropped, and
     * the owner hangs awaiting a child that already finished. Reusing `a`/`r`
     * keeps only one child outstanding at a time, so it is the *undrained*
     * envelopes, not live children, that would overflow. */
    const size_t children = 1200; /* > 1024 */
    /* "task one():\n    return 1\n\ntask main():\n    with Domain() as d:\n"
     * then `children` × ("        a = spawn one() inside d\n"
     *                     "        r = await a\n") then "    return r\n". */
    const char *head = "task one():\n    return 1\n\n"
                       "task main():\n    with Domain() as d:\n";
    const char *pair = "        a = spawn one() inside d\n"
                       "        r = await a\n";
    const char *tail = "    return r\n";
    size_t len = strlen(head) + children * strlen(pair) + strlen(tail) + 1;
    char *src = malloc(len);
    TEST_ASSERT_NOT_NULL(src);
    char *p = src;
    p += sprintf(p, "%s", head);
    for (size_t i = 0; i < children; i++) {
        p += sprintf(p, "%s", pair);
    }
    sprintf(p, "%s", tail);

    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, prog_run(src, &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
    free(src);
}

void
test_vm_error_await_failed_child(void)
{
    /* A child whose body errors fails its future; the awaiter surfaces it. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm", "error_await_failed_child", &v, NULL));
}

void
test_vm_error_domain_fault_joins_live_child(void)
{
    /* The owner faults out of its `with Domain()` with a child STILL LIVE (the
     * 300ms sleeper), so its cleanup must cancel that child and PARK until it
     * reports, before releasing the pools the child borrows.
     *
     * The teeth are the resume routing, not the fault: a park overwrites
     * sched_state, so the wake re-enters lang_vm_run_fn as READY and only the
     * unwinding flag keeps it inside the cleanup. Drop the
     * `|| velo_task_is_unwinding(self)` from that entry arm and this SEGFAULTS
     * — the wake resumes the user's program after termination.
     *
     * Fast and deterministic despite the 300ms sleep: the cancel wakes the
     * sleeper immediately, so the join completes in a few ms. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "error_domain_fault_joins_live_child", &v, NULL));
}

void
test_vm_select_fast_case_wins(void)
{
    /* Two racing workers; the one that sleeps less resolves first, so its case
     * wins (VM-only: the children sleep). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "select_fast_case_wins", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2, v.as.i); /* the fast worker */
}

void
test_vm_select_timeout_fires(void)
{
    /* Both workers sleep well past the timeout, so the `timeout` arm runs. The
     * Domain still joins the (slow) children on exit. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "select_timeout_fires", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(-1, v.as.i); /* timeout arm */
}

void
test_vm_error_spawn_unknown_task(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        vm_case("vm", "error_spawn_unknown_task", NULL, &diag));
}

void
test_vm_error_spawn_arity(void)
{
    velo_lang_eval_diag_t diag;
    /* A spawn arg-count mismatch is caught by the recording checker (a TYPE
     * error), same as the shipping pipeline. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          vm_case("vm", "error_spawn_arity", NULL, &diag));
}

/* A bare `return` out of a Domain body: rejected before the escape-join, and
 * the reason the case used to be named error_domain_body_must_be_spawn. It
 * lowers now — DOMAIN_JOIN is emitted ahead of the RETURN, so the block is
 * closed even though nothing was spawned into it. */
void
test_vm_domain_return_exits_block(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "domain_return_exits_block", &v, NULL));
}

/* The Domain ESCAPE edges (item 10). Each case leaves a `with Domain()` by a
 * different edge, then opens a SECOND Domain — and that second block is the
 * teeth. An escape that skips the block's DOMAIN_JOIN leaves the nursery open,
 * so DOMAIN_OPEN reports "nested Domain is not supported" and the case fails
 * with VELO_ERROR_LANG_RUNTIME instead of its value. Asserting the VALUE (not
 * merely success) also pins that the escape still carries what it was
 * carrying: a park mid-escape must not lose the pending result riding the
 * operand stack.
 *
 * `return`/`fail`/`!` were REJECTED at compile time before this; break and
 * continue were accepted and silently skipped the join, which is the bug the
 * second Domain reproduces. */
void
test_vm_domain_return_then_second_domain(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_return_then_second_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
}

void
test_vm_domain_break_then_second_domain(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_break_then_second_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

void
test_vm_domain_continue_then_second_domain(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_continue_then_second_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(8, v.as.i);
}

void
test_vm_domain_fail_then_second_domain(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_fail_then_second_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_domain_bang_then_second_domain(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_bang_then_second_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

/* The NEGATIVE half of the break rule, which the cases above cannot see: a
 * loop opened INSIDE the block does not leave it, so its break must emit no
 * join.
 *
 * The fixture spawns AFTER the inner loop for a measured reason. A spurious
 * join closes the nursery, and if the spawn precedes the loop its child is
 * already joined — a dead nursery drains as 0 and fini is idempotent, so the
 * wrong emission is absorbed in silence and the case passes with the rule
 * neutered (it did). Spawning after the loop makes it observable: the block
 * yields 0 instead of 3, a silent wrong answer rather than a fault. */
void
test_vm_domain_inner_loop_break_stays_in_block(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_inner_loop_break_stays_in_block", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

/* The defer/JOIN SEAM, which no value-returning case can see. An escape emits
 * the Domain body's own defers, then the block's DOMAIN_JOIN, then the outer
 * scopes' — the order the fall-through edge uses, and the reason
 * emit_exit_defers splits at domain_entry_n_defers instead of emitting the
 * join first.
 *
 * Only stdout discriminates: joining BEFORE the inner defer (the natural wrong
 * version) passes all 97 ctest targets including test_vm_domain_defer_before_
 * join, which pins the FALL-THROUGH twin of this edge.
 *
 * What localises the join between the two defers is that the child prints
 * BETWEEN them, and that ordering is CAUSAL rather than timed: vm_case runs a
 * single-core engine and the VM yields only on a coop back-edge, which the
 * fixture does not have, so the child cannot run until the owner parks at the
 * join. Its 1ms sleep is margin against a future yield point, not the
 * mechanism. */
void
test_vm_domain_escape_defer_order(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "domain_escape_defer_order", &v, NULL);
    char out[128] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
    TEST_ASSERT_EQUAL_STRING("escape\ninner-defer\nchild\nouter-defer\n", out);
}

/* `with Domain(50ms)` — a SCOPE DEADLINE, and the thing `d.cancel()` alone
 * could not give: `select`+`timeout` bounds a WAIT, never a block. On expiry
 * the block cancels its outstanding children and then joins them, so it is the
 * hand-written select-then-cancel pattern automated and it bounds the WORK, not
 * the scope — `r` is 7 either way because the block joins regardless.
 *
 * The PAIR is the assertion, for the same reason the cancel pair is: identical
 * programs but for the deadline, so the control's "slow-finished" makes the
 * bounded case's silence mean something. A third case pins that the deadline
 * is not just a timer that always fires. */
void
test_vm_domain_deadline_cancels(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "domain_deadline_cancels", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("", out);
}

void
test_vm_domain_deadline_control(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "domain_deadline_control", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("slow-finished\n", out);
}

/* The deadline bounds an AWAIT inside the block, not only the join — which is
 * the shape people actually write, and the one that made the first version of
 * this feature bound nothing: `with Domain(50ms)` around `await slow()` ran the
 * child's full 300ms and returned its value.
 *
 * On expiry the await cancels and re-runs; the cancelled child FAILS its
 * future with VELO_ERROR_DEADLINE on the way out, so the second pass takes
 * the failure arm instead of parking again. That composition is the assertion —
 * a deadline that cancelled but left the await parked would hang here. */
void
test_vm_domain_deadline_bounds_await(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "domain_deadline_bounds_await", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_DEADLINE, rc);
    TEST_ASSERT_EQUAL_STRING("", out);
}

/* The other two waits on children: a timeout-less `select`, and a `recv`.
 * Together with the join and a bare await these are ALL FOUR places a bounded
 * block waits on its children — the first version of this feature bounded only
 * the join, the second only the join and await, and each time the prose claimed
 * the rule was complete. These pin the remaining two.
 *
 * They settle DIFFERENTLY, and that asymmetry is the point. A select re-polls
 * after the cancel and raises through the child's failed future (code
 * VELO_ERROR_DEADLINE). A recv cannot:
 * cancelling does not make a channel produce a value, so expiry FAILS the recv
 * outright — otherwise it re-parks and the bounded block hangs regardless
 * (measured 5.00s against a 50ms bound). */
void
test_vm_domain_deadline_bounds_select(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "domain_deadline_bounds_select", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_DEADLINE, rc);
    TEST_ASSERT_EQUAL_STRING("", out);
}

void
test_vm_domain_deadline_bounds_recv(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "domain_deadline_bounds_recv", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "deadline expired while"),
                                 diag.msg);
}

void
test_vm_domain_deadline_bounds_send(void)
{
    /* The FIFTH wait: a `send` on a FULL channel. Nothing drains it, so without
     * the bound the owner parks forever — the run time is the assertion, since
     * a bound that never fires simply hangs rather than returning late. */
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_NOT_EQUAL(
        VELO_SUCCESS, vm_case("vm", "domain_deadline_bounds_send", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_TRUE_MESSAGE(elapsed < 2.0,
                             "the send on a full channel was not bounded by "
                             "the Domain's deadline");
}

/* A deadline the children BEAT. Without it a deadline that ALWAYS fired would
 * pass the pair above — and the fixture must keep a child OUTSTANDING at the
 * join to catch that: an earlier version awaited its only child, so
 * outstanding was 0, the deadline branch was never entered, and the case
 * passed with the deadline forced permanently expired (measured).
 *
 * It doubles as the only cover for the EARLY-WAKE path: the bounded park is
 * resolved by a child completion rather than the timer, so the next pass has to
 * re-measure the remaining budget rather than restart it. */
void
test_vm_domain_deadline_not_reached(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "domain_deadline_not_reached", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("slow-finished\n", out);
}

/* `d.cancel()` — the cancellation verb. The PAIR is the assertion: the two
 * fixtures are identical but for the `cancel`, so the control's "slow-finished"
 * is what makes the cancelled case's silence mean something. An absence-only
 * assertion would pass if nothing ran at all.
 *
 * It bounds the WORK, not the scope: `r` is still 7 because the block joins its
 * children either way — cancel only stops slow() from finishing. */
void
test_vm_domain_cancel_stops_children(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "domain_cancel_stops_children", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("", out);
}

void
test_vm_domain_cancel_control(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "domain_cancel_control", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("slow-finished\n", out);
}

/* ========================================================================== */
/* ITER-CHAN (gitea #79, DEC-ITER-5): `for msg in ch` — VM-only pins.        */
/* ========================================================================== */

/* A deterministic sum, and the loop's NORMAL termination (VELO_SUCCESS, not a
 * fault) at closed-and-drained. */
void
test_vm_chan_for_sum_then_close(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "chan_for_sum_then_close", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(15, v.as.i);
}

/* gitea #716 sweep (regression coverage, not the fix's pin): a `for` over a
 * sum and a protocol channel -- two-slot cell elements, walked by the Debug
 * kind walker at every push. */
void
test_vm_chan_for_cell_elems(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "chan_for_cell_elems", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(550, v.as.i);
}

/* Closed before any recv is ever attempted: zero iterations. */
void
test_vm_chan_for_closed_before_any_recv(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "chan_for_closed_before_any_recv", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
}

/* The recv-in-owner PARK path genuinely exercised: the consumer starts on an
 * empty channel and parks before the producer ever sends. */
void
test_vm_chan_for_park_until_closed(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "chan_for_park_until_closed", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(60, v.as.i);
}

/* STACK-DISCIPLINE pin (review-found gap): the channel for-loop nests inside
 * an outer `for i in range(...)`, whose own iterator pair persists
 * underneath it across four turns — three draining naturally
 * (closed-and-drained) and one exiting via `break`. Either a wrong `sp--` on
 * CHAN_FOR_NEXT's closed arm or a wrong `pop_on_break` for this loop kind
 * corrupts the outer loop's own iterator pair on the very next turn; no
 * OTHER case here nests a channel for-loop inside anything, so this is the
 * one place that would catch it. */
void
test_vm_chan_for_nested_in_range_loop(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "chan_for_nested_in_range_loop", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(121, v.as.i);
}

/* Cancellation mid-iteration on a `for msg in ch` consumer — the PAIR is the
 * assertion (see the case comment): the cancelled case's silence only means
 * something because the control prints. This pins that `terminate` stops
 * the iteration, not the specific internal mechanism (the case comment
 * records why: a review-found neuter of the future-await cancel ALONE still
 * leaves this green, since TERMINATE also unconditionally re-queues). */
void
test_vm_chan_for_cancel_stops_iteration(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "chan_for_cancel_stops_iteration", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("", out);
}

void
test_vm_chan_for_cancel_control(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "chan_for_cancel_control", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_EQUAL_STRING("drained\n", out);
}

/* ========================================================================== */
/* Fault propagation (FP-S2, docs/fault-propagation-design.md §5.2): teeth    */
/* codegen-parity cannot pin — see the case comments in vm.velo.             */
/* ========================================================================== */

/* The headline sibling-cancellation pin: a fault propagates by CANCELLING a
 * live sibling, not merely by outliving it. The pair with
 * test_vm_fault_cancels_live_sibling_control is the assertion, exactly like
 * domain_cancel_stops_children/domain_cancel_control above: identical
 * programs but for whether boom() faults, so the absence of "slow-finished"
 * here is not merely "nothing ran". */
void
test_vm_fault_cancels_live_sibling(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "fault_cancels_live_sibling", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_RUNTIME, rc,
        "boom's fault must propagate to the Domain block — the join must "
        "close (no hang) and the block must fault, not complete");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", out,
        "slow() reached its print — the fault-credit path did not cancel a "
        "live sibling, it only outlived it");
}

/* The CONTROL: without a fault, both children complete normally and the
 * sibling's print DOES appear — proving the assertion's silence is meaningful.
 */
void
test_vm_fault_cancels_live_sibling_control(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_error_code_t rc =
        vm_case("vm", "fault_cancels_live_sibling_control", &v, NULL);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_EQUAL_STRING("100\nslow-finished\nsurvived\n", out);
}

/* DEC-FP-5, first-observed wins: two children fault under one Domain. Pins
 * that the SECOND fault credit (after `failed` already latched) does not
 * double-raise, crash, or otherwise disturb the single fault the join
 * reports — the join must still CLOSE cleanly. */
void
test_vm_fault_multi_child_first_wins(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        vm_case("vm", "fault_multi_child_first_wins", &v, &diag);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_RUNTIME, rc,
        "two faulted children must still raise exactly one fault at the "
        "join, not hang or crash");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "a spawned task failed"),
        "the fault must come from the Domain join raise specifically, not "
        "some unrelated runtime error");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", out,
        "both boom() calls fault before their print ever runs — any output "
        "means a fault was not where the test expects it");
}

/* Design §2.7's placement argument, pinned end to end: the OWNER's own
 * statement faults FIRST (entering the CLEANUP/unwind drain, a path distinct
 * from the normal Domain-join drain FP-S1 taught to raise). boom is given a
 * scheduler slice via main's `time.sleep(10ms)` and faults well before main's
 * own `100 // 0`, so its FAIL sits UNREAD in main's mailbox when main's own
 * fault triggers unwind — the cleanup drain then CREDITS it while closing the
 * scope. The diagnostic must be the OWNER's own ("division by zero"), never
 * the generic drain-join message ("a spawned task failed") a wrongly
 * duplicated raise-check would produce. */
void
test_vm_fault_credited_during_cleanup_drain_does_not_reraise(void)
{
    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        vm_case("vm", "fault_credited_during_cleanup_drain_does_not_reraise",
                NULL, &diag);
    char out[64] = {0};
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, out, sizeof out));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "boom-started\n", out,
        "boom never ran before main's own fault — this run cannot tell "
        "'credited during cleanup' apart from 'cancelled unrun', which is "
        "exactly the case this test exists to pin");
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "division by zero"),
                                 diag.msg);
    TEST_ASSERT_NULL_MESSAGE(
        strstr(diag.msg, "a spawned task failed"),
        "the cleanup drain re-raised over the owner's own fault");
}

/* gitea #66 (constant-index positional projection): `p[i]` is rewritten in
 * the checker into the ATTR `p.field` already lowers — NOT a copy — so a
 * mutation through the named spelling must be visible through the positional
 * one on the SAME storage. 99 + 4 = 103. */
void
test_vm_struct_index_projection(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "struct_index_projection_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(103, v.as.i);
}

/* The child-side contract the verb made reachable. A cancelled child never
 * reaches its DONE path, so nothing settled its result future — and awaiting it
 * read the zeroed slot and yielded 0 SILENTLY (the child's real result is 1).
 * A wrong answer, not even a stall. The child now BREAKS its future on the way
 * out, so this takes the AWAIT arm's existing velo_future_failed path. */
void
test_vm_domain_cancel_then_await_raises(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    /* VELO_ERROR_FUTURE_BROKEN, not a generic runtime error: the code names
     * WHY — the producer was abandoned — which is the distinction that makes
     * this a diagnosable cancellation rather than an anonymous failure. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_FUTURE_BROKEN,
        vm_case("vm", "domain_cancel_then_await_raises", &v, NULL));
}

void
test_vm_error_cancel_outside_domain(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        vm_case("vm", "error_cancel_outside_domain", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "unbound name 'd'"),
                                 diag.msg);
}

/* `cancel` naming a domain other than the open one. Since #58 the CHECKER's
 * arm fires first — vm_case type-checks before compiling — so this pins the
 * checker's message and code; the VM compiler's own arm is defence-in-depth
 * for the checker-less compile path (measured: with both VM arms neutered
 * this suite stays green — the recorded #56 posture, stated so nobody reads
 * this test as pinning the compiler arm). */
void
test_vm_error_cancel_unknown_domain(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_NAME,
        vm_case("vm", "error_cancel_unknown_domain", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "unknown domain"), diag.msg);
}

/* A NESTED `with Domain()` — capability (B) of #60, and the assertion this file
 * used to make in reverse (it pinned the rejection). FLIPPED in slice 4b: the
 * task carries a stack of scopes, so both blocks open, and the core's
 * stack-aware drain credits each completion to whichever scope owns that
 * sender.
 *
 * A parity case CANNOT cover this — the C backend still declines a nested
 * Domain (its emitted task struct embeds exactly one nursery), so a VM
 * assertion is the whole net, exactly as it was for capability (A).
 *
 * The value is the discriminator: 26 = the inner block's own child (3*2) plus
 * the outer's (10*2). A drain that credited the wrong scope would leave the
 * outer's `outstanding` above zero and HANG instead of returning. */
void
test_vm_domain_nested_scopes(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "domain_nested_scopes", &v, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(26, v.as.i);
}

/* An ESCAPE out of a nested Domain must join EVERY scope it leaves. A review
 * Blocker: the compiler's escape machinery was single-level (`in_domain` was a
 * bool, and emit_exit_defers emitted at most one DOMAIN_JOIN), so lifting the
 * nesting gate made a `return` out of an inner block under-join by one — and
 * the un-joined outer scope fell through to lang_vm_unwind, which CANCELS it.
 * An escape is supposed to WAIT.
 *
 * TIME IS THE ASSERTION: the value is 9 either way. The outer child sleeps 1s,
 * so only a real join waits for it; under-joining returned in 14ms. (1s, not
 * 5s: the gap to beat is milliseconds, so a longer sleep buys no teeth and
 * costs the suite four seconds.) */
void
test_vm_domain_nested_escape_joins_every_scope(void)
{
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_nested_escape_joins_every_scope", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed > 0.5,
        "the escape did not join the OUTER scope: it returned without waiting "
        "for a child that sleeps 1s, which means it cancelled it instead");
}

/* THE PER-LEVEL DEFER RANGE, asserted as an EQUALITY between an escape and its
 * fall-through twin rather than against a hand-written expected string. The
 * rule an escape has to satisfy is exactly "produce what falling off the end
 * produces", so comparing the two runs states the invariant directly — and a
 * hand-copied string could be wrong in the same direction as the code.
 *
 * This is the case a review found MISSING: planting "always the innermost defer
 * mark" (so a level's defers run after its join instead of before) passed all
 * 196 other cases. Defers at three levels — function, outer block, inner block
 * — with children of different durations, so a misordered join is visible as a
 * reordered line rather than only as a timing difference. */
void
test_vm_domain_nested_escape_defer_order(void)
{
    char escaped[256] = {0};
    char fell_through[256] = {0};
    velo_lang_cell_t v;

    velo_scheduler_reset_ids();
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    velo_error_code_t rc =
        vm_case("vm", "domain_nested_escape_defer_order", &v, NULL);
    TEST_ASSERT_EQUAL_INT(
        0, velo_capture_stdout_end(saved_fd, otmp, escaped, sizeof escaped));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);

    velo_scheduler_reset_ids();
    otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    rc = vm_case("vm", "domain_nested_falls_through_defer_order", &v, NULL);
    TEST_ASSERT_EQUAL_INT(0,
                          velo_capture_stdout_end(saved_fd, otmp, fell_through,
                                                  sizeof fell_through));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);

    /* Spelled out as well as compared: an equality alone would be satisfied if
     * BOTH edges regressed the same way, and both go through
     * emit_defer_bodies_range. Each level's defer precedes that level's join,
     * innermost first. */
    TEST_ASSERT_EQUAL_STRING("escape\ninner-defer\nchild 2\nouter-defer\nchild "
                             "1\nfn-defer\n",
                             fell_through);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        fell_through, escaped,
        "an escape out of nested Domains must produce exactly what falling "
        "through produces");
}

/* A `continue` leaving TWO Domains — the break/continue count arithmetic above
 * one, which no other case reaches. Also found missing by review: planting
 * `(deeper ? 1 : 0)` for that count passed all 196 others, because
 * domain_nested_escape_in_loop's edge leaves exactly one scope and the `return`
 * cases always pass the full depth. Here the loop sits outside both blocks, so
 * the edge leaves two, and under-joining leaks one scope per iteration until
 * the depth ceiling fires. */
void
test_vm_domain_nested_continue_leaves_two(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_nested_continue_leaves_two", &v, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(100, v.as.i);
}

/* The same under-join, ACCUMULATING. A `continue` leaves the inner block every
 * iteration; one leaked scope per iteration reaches VELO_VM_MAX_DOMAIN_DEPTH
 * and the run dies with "more than 64 are already open" at iteration 65. Unlike
 * the case above this one fails as an ERROR, not as a slow path — which is why
 * both shapes are pinned rather than just the first.
 *
 * They also catch DIFFERENT plants, measured: this edge leaves exactly one
 * scope, so a join capped at one level still passes it. What it catches is the
 * ORIGINAL bool, `in_domain && !loops[li].in_domain`, which is false whenever
 * the target loop is itself inside a Domain and so emitted NO join at all. */
void
test_vm_domain_nested_escape_in_loop(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "domain_nested_escape_in_loop", &v, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(100, v.as.i);
}

/* A BOUNDED block bounds what is NESTED inside it: every park reads the
 * tightest deadline over all open scopes, not the innermost. Under the
 * innermost reading an unbounded inner block escaped the enclosing bound
 * entirely — measured at 3.010s for a block advertised as 200ms — so `with
 * Domain(200ms)` could hang for as long as its contents liked. Time is the
 * assertion; the child sleeps 3s. */
void
test_vm_domain_nested_outer_bound_applies(void)
{
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_nested_outer_bound_applies", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed < 2.0,
        "the outer block's 200ms bound did not reach the nested unbounded "
        "block: the run waited out a 3s child");
}

/* A cancelled child holding TWO open Domains must have BOTH cancelled and
 * joined — lang_vm_cleanup_join walks every open scope, innermost first, and
 * releases nothing until all of them have settled. That walk is the
 * non-mechanical half of slice 4b, and this is the only case that reaches it.
 *
 * THE TIME BOUND IS THE ASSERTION, not the value. Measured with a cleanup that
 * cancels only the innermost scope planted back: it still returns 7, and still
 * prints, because the outer scope's grandchild is merely left parked on its 5s
 * sleep while the engine stays alive for the pending timer — so the run just
 * takes five seconds. A value-only assertion has no teeth here at all. Bounded
 * generously (2s) so the pin is about the cancel, not about jitter. */
void
test_vm_domain_nested_cancel_reaches_every_scope(void)
{
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "domain_nested_cancel_reaches_every_scope", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(
        elapsed < 2.0,
        "the cleanup did not cancel every open scope: the run waited out an "
        "outer grandchild's 5s sleep");
}

/* Scope depth is DYNAMIC. A synchronous CALL shares the caller's vm_state, so a
 * helper that opens a Domain and recurses inside it stacks one scope per level
 * with no lexical nesting at all — which is why the stack grows rather than
 * being a fixed pair, and why it needs a ceiling
 * (VELO_VM_MAX_DOMAIN_DEPTH). Recursion is the only way to reach that ceiling:
 * the lexer refuses 64 levels of indentation long before a written-out nesting
 * could. 30 scopes open and close in order; past the ceiling the VM raises a
 * clean "more than 64 are already open" rather than growing without bound. */
void
test_vm_domain_nested_via_recursion(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "domain_nested_via_recursion", &v, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(30, v.as.i);
}

/* Past VELO_VM_MAX_DOMAIN_DEPTH the VM must refuse cleanly. Recursion is the
 * only way to reach it, and the ceiling exists precisely because that route has
 * no lexical bound. Asserts the MESSAGE, not just the code: several unrelated
 * Domain failures share VELO_ERROR_LANG_RUNTIME, so the code alone would pass
 * against a ceiling that never fires. */
void
test_vm_domain_nested_depth_ceiling(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "domain_nested_depth_ceiling", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "are already open"),
                                 diag.msg);
}

/* A DEADLINE DOES NOT OUTLIVE ITS SCOPE — which is why a scope is a struct
 * carrying its own deadline, freed with it, rather than the stack being a bare
 * array of nurseries beside one per-task field.
 *
 * The arrangement is exact and took two rewrites; see the case's own comment
 * for the two versions that passed against planted bugs. The load-bearing part
 * is that the inner block closes with its deadline UNEXPIRED (its child
 * finishes in ~1ms against a 200ms bound), because an expired deadline clears
 * itself and so cannot demonstrate a leak. Teeth-checked by planting a pop that
 * carries the closed scope's deadline outward.
 *
 * It does NOT pin how deadlines COMPOSE across scopes — only one scope here
 * carries one, so the innermost and tightest-enclosing readings agree. That
 * rule is pinned by domain_nested_outer_bound_applies. */
void
test_vm_domain_nested_inner_deadline(void)
{
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "domain_nested_inner_deadline", &v, &diag));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_error_spawn_outside_domain(void)
{
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "error_spawn_outside_domain", NULL, &diag));
}

/* ------------------------------------------------------------------------- */
/* GRANDCHILDREN (#60 capability A): a SPAWNED child that is also a Domain */
/* OWNER. These pin the VM half; the C backend still DECLINES a Domain-bearing
 */
/* child (native_spawn_ok's task_has_domain fence, slice 3), so there can be no
 */
/* codegen-parity case for them yet — a VM assertion is the whole net. */
/* ------------------------------------------------------------------------- */

void
test_vm_child_opens_its_own_domain(void)
{
    /* THE capability: main -> worker (child AND owner) -> inner (grandchild),
     * with a `sleep` in the grandchild so the owner-child's await really PARKS.
     * That park is where this used to fail twice over — the task was freed at
     * the park (no JOIN PIN) and, once pinned, the missing JOIN/AWAIT arm
     * turned the park into a completion that returned the zero-initialised
     * result. 7 (the grandchild) + 1 proves the grandchild's value made the
     * whole trip.
     *
     * Replaces child_nested_domain_is_swallowed, which pinned the old limit
     * (main returned 5 while the child's Domain failed silently). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "child_opens_its_own_domain", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(8, v.as.i);
}

void
test_vm_grandchild_domain_three_deep(void)
{
    /* Ownership is not a special case of being main: main -> top -> 2x mid ->
     * 2x leaf each, so the middle generation is child-and-owner twice over and
     * two owner-children park concurrently. 4 leaves x 1. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "grandchild_domain_three_deep", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(4, v.as.i);
}

void
test_vm_child_domain_join_only(void)
{
    /* The other owner-side park: the block's DOMAIN_JOIN rather than an AWAIT.
     * Three grandchildren, no await, so the child's result (42) is its own and
     * only the completions are waited for. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "child_domain_join_only", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_child_domain_through_call(void)
{
    /* Pins WHERE the owner's tier is decided. A child is born LIGHT and
     * promoted at DOMAIN_OPEN, not from a property of the spawned chunk —
     * because a synchronous CALL shares the caller's vm_state, so a called
     * helper's Domain opens on the CHILD's task even though the child's own
     * chunk has no DOMAIN_OPEN. Deciding from the chunk would leave this child
     * light, and a light owner's drain returns `outstanding` without draining:
     * a HANG, not a decline. 3 (the grandchild) + 10. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "child_domain_through_call", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(13, v.as.i);
}

void
test_vm_child_domain_cancelled_with_grandchild(void)
{
    /* Cancellation through TWO generations: main cancels its Domain and the
     * owner-child's cleanup must cancel and join its own grandchild before
     * reporting. 4 comes from a SIBLING owner-child's grandchild, awaited
     * before the cancel — a value that cannot exist unless generation three
     * really ran, which is what keeps the case from passing on the old
     * behaviour (where the child's Domain simply failed to open and main
     * returned the same number anyway).
     *
     * The elapsed-time bound is the second half of the assertion: the cancelled
     * child's grandchild is parked on a 5s sleep, and the engine stays alive
     * while a timer pends, so a cleanup that failed to CANCEL it would still
     * return 9 — just five seconds later. Bounded generously (2s) so the pin is
     * about the cancel, not about scheduling jitter. */
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "child_domain_cancelled_with_grandchild", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(elapsed < 2.0,
                             "the cancel did not reach the grandchild: the run "
                             "waited out its 5s sleep");
}

void
test_vm_child_cancels_its_own_domain(void)
{
    /* `d.cancel()` INSIDE an owner-child (the DOMAIN_CANCEL opcode off main),
     * then its block's join waits for the cancelled grandchild. Same
     * elapsed-time reasoning as above: 11 alone would also arrive after a 5s
     * wait. */
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "child_cancels_its_own_domain", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(elapsed < 2.0,
                             "the child's `d.cancel()` did not reach its "
                             "grandchild: the run waited out its 5s sleep");
}

void
test_vm_cancel_reaches_child_past_its_own_domain(void)
{
    /* The child has CLOSED its own `with Domain()` and is still running when
     * main cancels. Its fini released the child's own hold on its registration,
     * and unless the parent's spawn holds the other one that release
     * unregisters a live task — velo_nursery_cancel's identity test then finds
     * a NULL slot and SKIPS it, so the cancel cancels nothing.
     *
     * The elapsed-time bound is the ENTIRE assertion here; the value cannot
     * carry it. main returns a literal 0 whether the cancel worked or not, so
     * the only difference between the two behaviours is whether the run waits
     * out the child's 5s sleep. Measured at 5.003s before the fix and 0.053s
     * after, so 2s is a generous margin around a 20x gap.
     *
     * Codegen-parity cannot pin this: the C backend shared the defect exactly,
     * so both backends returned 0 in 5s and AGREED. A VM case with a clock is
     * the only net. */
    velo_lang_cell_t v;
    double t0 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cancel_reaches_child_past_its_own_domain", &v, NULL));
    double elapsed = velo_get_monotonic_time() - t0;
    TEST_ASSERT_EQUAL_INT64(0, v.as.i);
    TEST_ASSERT_TRUE_MESSAGE(elapsed < 2.0,
                             "`d.cancel()` did not reach a child that had "
                             "closed its own Domain: the "
                             "run waited out its 5s sleep");
}

void
test_vm_child_bounded_domain_deadline(void)
{
    /* `with Domain(30ms)` owned by a SPAWNED child: the child needs the
     * RECV_TIMEOUT park (a bounded join), which it did not have — without it
     * the bounded wait fell through to DONE. The grandchild sleeps 5s, so a
     * passing run is one where the deadline really cancelled it. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "child_bounded_domain_deadline", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_grandchild_failure_reaches_its_owner(void)
{
    /* A grandchild's `fail Boom(3)` crosses the spawn boundary as an ERROR
     * UNION and is matched by its owner-child, which returns 50 + 3. Pins that
     * an owner-child is a full participant in the error model, not a barrier —
     * and asserting a VALUE rather than "it failed" is deliberate: the old
     * behaviour failed the child too, with the identical diagnostic, so a
     * failure assertion had no teeth at all. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "grandchild_failure_reaches_its_owner", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(53, v.as.i);
}

void
test_vm_child_faults_inside_its_domain(void)
{
    /* The owner-child's FAULT-BAIL edge: a runtime error (100 // 0) inside its
     * Domain body, with a grandchild mid-sleep. The child's cleanup must cancel
     * and join generation three — which PARKS — and then settle its result
     * future with its REAL status.
     *
     * The asserted code is the pin. `cancelled` is latched by the TERMINATE
     * edge alone, never by "we are unwinding", because this cleanup resumes
     * with the unwinding flag set: latching on the flag relabels a faulted
     * child as cancelled, which BREAKS the future instead of failing it, and
     * main's await then reports VELO_ERROR_FUTURE_BROKEN in place of the
     * child's real error. Asserting only that main failed would not tell those
     * apart. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "child_faults_inside_its_domain", NULL, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "awaited task failed"),
                                 diag.msg);
}

/* EMB4 (gitea #6): the VM's `print` writes to the INSTALLED PRINT STREAM, not
 * to stdout — the same slot the C backend's emitted fwrite reads.
 *
 * The consumer that made the stream necessary drives generated C only
 * (velo_apps_module_command_run, a velo-written shell command), so the VM arm
 * has no user yet. It ships and is pinned anyway because the alternative is a
 * BACKEND DIVERGENCE about where a captured program's output went: native
 * captured, VM on the console, no test failing — this project's costliest
 * defect class, and one that gets much harder to find once something starts
 * capturing VM output.
 *
 * tmpfile(), not open_memstream(): this file builds for Windows, where the
 * latter does not exist. It reads the stream back through the same portable
 * fseek/fread the capture helper uses. */
void
test_vm_print_honours_the_installed_stream(void)
{
    velo_scheduler_reset_ids();
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);

    /* stdout is captured at the same time: "the text is in the sink" alone
     * would pass on a VM that wrote to both, which is not a redirection. */
    int saved_fd;
    FILE *otmp = velo_capture_stdout_begin(&saved_fd);
    TEST_ASSERT_NOT_NULL(otmp);
    FILE *prev = velo_lang_set_print_stream(sink);
    velo_lang_cell_t v;
    velo_error_code_t rc = vm_case("vm", "gen_lazy_stream", &v, NULL);
    (void)velo_lang_set_print_stream(prev);
    char on_stdout[256] = {0};
    TEST_ASSERT_EQUAL_INT(0, velo_capture_stdout_end(saved_fd, otmp, on_stdout,
                                                     sizeof on_stdout));

    char captured[256] = {0};
    TEST_ASSERT_EQUAL_INT(0, fflush(sink));
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
    size_t n = fread(captured, 1, sizeof captured - 1, sink);
    captured[n] = '\0';
    fclose(sink);

    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
    /* The SAME bytes test_vm_gen_lazy_stream reads off stdout, in the installed
     * stream instead — so the redirection moves the output whole, not a
     * fragment of it. */
    TEST_ASSERT_EQUAL_STRING("p 0\nc 0\np 1\nc 1\np 2\nc 2\n", captured);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "", on_stdout, "the VM must not ALSO print to the process stdout");
    /* Restored, and the default is stdout — the property `velo prog.velo`
     * depends on. */
    TEST_ASSERT_EQUAL_PTR(stdout, velo_lang_print_stream());
}

/* The AF_UNIX echo stays POSIX-only (DEC-129-5: a Windows AF_UNIX path is a
 * refusal); the TCP echo below runs on both platforms. */
#if !defined(_WIN32)
void
test_vm_socket_echo(void)
{
    /* AF_UNIX echo: a spawned server listens + accepts + echoes; a spawned
     * client connects + sends + receives. accept/sock_recv park cooperatively,
     * so both run on the one engine. main sums the lengths: reply "echo: hi"
     * (8)
     * + msg "hi" (2) = 10. A short /tmp path stays under the sun_path cap. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "socket_echo", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}
#endif /* !_WIN32 */

void
test_vm_socket_tcp_echo(void)
{
    /* TCP variant of the echo: listen(port) / connect("127.0.0.1", port). Same
     * cooperative accept/recv park. reply "echo: hi" (8) + msg "hi" (2) = 10. A
     * high port + SO_REUSEADDR minimises collisions. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "socket_tcp_echo", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
}

void
test_vm_chan_buffered_send_recv(void)
{
    /* Unbounded buffer: two sends, then two recvs pop them in order (no park):
     * 10 + 20 = 30. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_buffered_send_recv", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(30, v.as.i);
}

void
test_vm_chan_len(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, vm_case("vm", "chan_len", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

/* BY-REFERENCE channel elements on the VM. The sender deep-copies the value
 * into a standalone pool holder carried by a heap envelope; the receiver copies
 * it into its own pools and frees the envelope. These four shapes have no
 * codegen-parity twin — a bare (non-loop) recv is a shape the C backend
 * declines outright, and set/protocol elements only occur here as a result — so
 * they are pinned directly against the VM. */
void
test_vm_chan_byref_bare_recv(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_byref_bare_recv", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_chan_byref_set(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_byref_set", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(17, v.as.i);
}

void
test_vm_async_method_coop(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "async_method_coop_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2005, v.as.i);
}

void
test_vm_dict_struct_key(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "dict_struct_key_vm", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(114, v.as.i);
}

void
test_vm_chan_byref_protocol(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_byref_protocol", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* A channel nested inside a struct element is SHARED by a counted
 * reference (gitea #1451): the received struct reads the channel that was
 * sent. */
void
test_vm_chan_byref_nested_chan_shared(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "chan_byref_nested_chan_shared", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

/* Growth of the nursery's child-id array, end to end through the language: 65
 * children outstanding, one past the initial capacity. Asserts the RESULT,
 * which the codegen-parity case of the same name cannot — parity checks that
 * the backends agree, and they agree when both fail, so neutering the growth
 * leaves it green. This one goes red. */
void
test_vm_spawn_past_initial_child_cap(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "spawn_past_initial_child_cap", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(64, v.as.i);
}

/* A None on a SUM channel, sent and received in ONE task. VM-only for the same
 * reason every bare-recv case is — a by-reference recv lowers only in the
 * recv-LOOP shape, so codegen declines this one and the parity suite cannot see
 * it. (The None itself is no longer why: the codegen-parity case
 * chan_byref_none_sum carries a None across a sum channel on both backends.) */
void
test_vm_chan_byref_none_sum(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_byref_none_sum", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

/* The send is a SNAPSHOT: a later mutation of the sent value cannot reach the
 * receiver. Pins the lifetime property the whole design turns on. */
void
test_vm_chan_byref_sender_mutation_isolated(void)
{
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "chan_byref_sender_mutation_isolated", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

void
test_vm_chan_float_int_widened(void)
{
    /* A Chan[float] round-trips a float by its 64-bit pattern (send/recv encode
     * by the channel's STATIC element kind, no runtime tag). An int literal
     * sent on it is widened to a float first (mark_widen), so recv yields a
     * float: 3 -> 3.0, + 2.5 = 5.5. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_float_int_widened", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(5.5f, (float)v.as.f);
}

void
test_vm_chan_float_recv_is_float(void)
{
    /* `return recv(ch)` on a Chan[float]: the recv value is the result with no
     * masking op, so its TAG is observable — a regression that threaded the
     * wrong element kind (e.g. INT) would return an int-tagged value here. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_float_recv_is_float", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, v.tag);
    TEST_ASSERT_EQUAL_FLOAT(1.5f, (float)v.as.f);
}

void
test_vm_cond_expr_int_arm_widens(void)
{
    /* gitea #471: an int arm of a float-joined conditional is widened at the
     * arm; 11 shapes (local, list/dict element, call arg, return, nested,
     * both arm orders) each read back exactly. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "cond_expr_int_arm_widens", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(11, v.as.i);
}

void
test_vm_cond_expr_widen_provisional_type(void)
{
    /* gitea #471 review: a stale widen_float on a provisional int must not
     * convert a final-float value again; r == 2.5 reads back. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cond_expr_widen_provisional_type", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_vm_chan_bool_send_recv(void)
{
    /* A Chan[bool] packs each element as 0/1 and recv rebuilds a bool by the
     * static element kind: send(true), send(false) -> true and not false. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_bool_send_recv", &v, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, v.tag);
    TEST_ASSERT_TRUE(v.as.b);
}

void
test_vm_chan_parked_recv_woken_by_send(void)
{
    /* The consumer child recv()s an empty channel and PARKS; sibling producers
     * send() and wake it (via the channel's future, so a light-tier child works
     * too). It sums 1+2+3 = 6, which the parent awaits. Reaching the value
     * proves the park/wake path, not just the buffered fast path. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "chan_parked_recv_woken_by_send", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
}

void
test_vm_chan_two_parked_receivers(void)
{
    /* Two consumer children both recv the same channel; when both are parked on
     * an empty channel they share one wake future (the is_ready guard keeps a
     * pending waiter), and each send wakes them — one pops, the other re-parks.
     * Each consumes one value: 5 + 9 = 14. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "chan_two_parked_receivers", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(14, v.as.i);
}

void
test_vm_cow_list_arg_is_private(void)
{
    /* A list argument crosses the spawn boundary and is copy-on-written: the
     * child's append mutates its private copy, so the parent's list is
     * unchanged. child len 4 + parent len 3 = 7 (a shared list would give 8).
     */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "cow_list_arg_is_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_cow_struct_compound_field_private(void)
{
    /* A struct with a List field is COW deep-copied when a child mutates the
     * field: the copy recurses the field by its recorded static type
     * (List[int]), so the child's list is private and the parent's list is
     * unchanged -> parent xs[0] stays 1 (a shallow struct copy sharing the list
     * would give 99). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cow_struct_compound_field_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_vm_cow_generic_struct_field_private(void)
{
    /* A GENERIC struct GBox[T] with a List[T] field, instantiated GBox[int]: on
     * COW the field type List[T] is resolved to List[int] by substituting the
     * instance's type arg (from the struct's rtype), so the field list is
     * deep-copied private -> parent xs[0] stays 1. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cow_generic_struct_field_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_vm_cow_none_element_survives_copy(void)
{
    /* A List[Struct] can hold a None element (`xs[i] = None`). When the list is
     * COW deep-copied, that None element must be copied by value, not run
     * through the struct-copy path — the type-directed copy dispatches the
     * element on the static struct type, so it must detect the None (NULL
     * object pointer) and not deref it. The child checks the copied element is
     * still None -> 1. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cow_none_element_survives_copy", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(1, v.as.i);
}

void
test_vm_cow_index_assign_is_private(void)
{
    /* xs[0] = v in the child copies-on-write; the parent's element is unchanged
     * (parent's ys[0] stays 42). */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "cow_index_assign_is_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
}

void
test_vm_cow_read_only_shares(void)
{
    /* A child that only READS a crossed list does not copy it (CoW): it sums
     * 1+2+3 = 6, the parent's list is untouched (len 3) -> 6 + 3 = 9. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "cow_read_only_shares", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(9, v.as.i);
}

void
test_vm_cow_reinserted_value_is_private(void)
{
    /* Storing a FOREIGN value into an owned container must privatise it, else a
     * later mutation through the owned container would reach the parent. Here
     * the child does `xs[0] = xs[1]` then `xs[0][0] = 999`; the parent's inner
     * list ys[1] must stay [2] (ys[1][0] == 2), not 999. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cow_reinserted_value_is_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
}

void
test_vm_cow_spawn_append_typed(void)
{
    /* The de-boxed COW path (static-kind pool routing) on a foreign compound.
     * Run through velo_lang_run_source_vm so the recording checker stamps each
     * value's rtype, which the compiler bakes into VELO_OP_COW_LOCAL — the
     * bare prog_run harness skips the typecheck and leaves COW on the runtime-
     * tag fallback. A child appends to the parent's shared List[int]; COW
     * privatises it, so child len 4 + parent len 3 = 7 (a shared list -> 8). */
    char *src = velo_case("vm", "cow_spawn_append_typed");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

void
test_vm_cow_spawn_pop_typed(void)
{
    /* `pop()` is a mutator: COW_LOCAL precedes LIST_POP. The child pops from
     * the parent's shared List[int]; COW privatises it first, so child len 2 +
     * parent len 3 = 5 (a shared list
     * -> 4). */
    char *src = velo_case("vm", "cow_spawn_pop_typed");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_cow_spawn_pop_at_typed(void)
{
    /* `pop(i)` is a mutator: COW_LOCAL precedes LIST_POP_AT. The child pops
     * from the parent's shared List[int]; COW privatises it first, so child len
     * 2 + parent len 3 = 5 (a shared list
     * -> 4). */
    char *src = velo_case("vm", "cow_spawn_pop_at_typed");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

/* gitea #228 S2: compile vm case @p name through the CHECKED pipeline and
 * write task @p fn's instruction stream, filtered to the ops a scope pin
 * reads, as a string: M<d> = SCOPE_MARK d, R<d> = SCOPE_REWIND d, P = PRINT
 * (the defer body), J = an unconditional JUMP; S4 adds G = GEN_MAKE,
 * F = GEN_FREE and, only when @p pops, X = POP. */
static void
scope_ops_of_fn(const char *name, const char *fn_name, bool pops, char *out,
                size_t cap)
{
    char *src = velo_case("vm", name);
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    size_t n = 0;
    out[0] = '\0';
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        if (fn->name_len != strlen(fn_name) ||
            memcmp(fn->name, fn_name, fn->name_len) != 0) {
            continue;
        }
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            char buf[16] = "";
            if (in->op == VELO_OP_SCOPE_MARK) {
                snprintf(buf, sizeof buf, "M%d", (int)in->arg);
            } else if (in->op == VELO_OP_SCOPE_REWIND) {
                snprintf(buf, sizeof buf, "R%d", (int)in->arg);
            } else if (in->op == VELO_OP_PRINT) {
                snprintf(buf, sizeof buf, "P");
            } else if (in->op == VELO_OP_JUMP) {
                snprintf(buf, sizeof buf, "J");
            } else if (in->op == VELO_OP_GEN_MAKE) {
                snprintf(buf, sizeof buf, "G");
            } else if (in->op == VELO_OP_GEN_FREE) {
                snprintf(buf, sizeof buf, "F");
            } else if (in->op == VELO_OP_GEN_JUMP_IF_FAILED) {
                snprintf(buf, sizeof buf, "Q");
            } else if (pops && in->op == VELO_OP_POP) {
                snprintf(buf, sizeof buf, "X");
            }
            size_t l = strlen(buf);
            if (l > 0 && n + l + 1 < cap) {
                memcpy(out + n, buf, l + 1);
                n += l;
            }
        }
    }
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

static void
scope_ops_of(const char *name, char *out, size_t cap)
{
    scope_ops_of_fn(name, "main", false, out, cap);
}

void
test_vm_scope_rewind_bytecode(void)
{
    /* Outer mark M0 before its top; the inner loop's mark M1 inside the
     * pass. `continue outer` from the inner loop: the defer's PRINT, then
     * R1 (the inner level left for good) then R0 (the target's pass ends —
     * its top holds no rewind), then the jump. `break` (inner): R1 then J.
     * The inner tail: R1 J; the outer tail: the defer's P, R0, J.
     * After HALT, the defer's fault landing: P then its chain-end J.
     * Deliberately EXACT (it pins the order), so it also counts every plain
     * JUMP: an unrelated control-flow change in the fixture (an `if` that
     * gains an `else`) changes the string without being a rewind bug.
     * main is a CALL scope too (gitea #1160): its mark is slot 0, first,
     * the loops' slots follow (M1 outer, M2 inner), and its `return`
     * rewinds R0 after the loops' last back-edge. */
    char ops[256];
    scope_ops_of("scope_rewind_bytecode", ops, sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0M1M2PR2R1JR2JR2JPR1JR0PJ", ops);
    /* a loop that mints nothing, user calls included: no scope opcode
     * (helper keeps its own CALL scope) */
    scope_ops_of("scope_rewind_bytecode_mints_nothing", ops, sizeof ops);
    TEST_ASSERT_EQUAL_STRING("J", ops);
    scope_ops_of_fn("scope_rewind_bytecode_mints_nothing", "helper", false, ops,
                    sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0R0", ops);
    /* a loop that only stores words into outer containers: no loop scope */
    scope_ops_of_fn("scope_rewind_bytecode_word_stores", "fill", false, ops,
                    sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0JR0", ops);
    /* the counting idiom over int and str keys: no loop scope */
    scope_ops_of_fn("scope_rewind_bytecode_dict_counting", "count", false, ops,
                    sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0JJR0", ops);
    /* a task whose one mint is its returned str: no CALL scope */
    scope_ops_of_fn("scope_rewind_bytecode_result_mint", "at", false, ops,
                    sizeof ops);
    TEST_ASSERT_EQUAL_STRING("", ops);
    /* the declined LOOP marks nothing; main's own CALL scope is eligible
     * (the list it fills dies with the call) */
    scope_ops_of("scope_rewind_bytecode_declined", ops, sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0JR0", ops);
}

/* gitea #228 S4: every `break` of main's lazy loop — a GEN_FREE followed by
 * its JUMP — must land ON the instance's end SCOPE_REWIND (the op-letter
 * string above cannot see a jump TARGET: a break chain patched past the
 * rewind reads the same). Returns how many such breaks were checked. */
static int
instance_breaks_land_on_rewind(const char *name)
{
    char *src = velo_case("vm", name);
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(prog, &diag, &types), diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog, &compiled, &diag),
        diag.msg);
    int checked = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        if (fn->name_len != 4 || memcmp(fn->name, "main", 4) != 0) {
            continue;
        }
        for (size_t i = 0; i + 1 < fn->chunk.count; i++) {
            if (fn->chunk.code[i].op != VELO_OP_GEN_FREE ||
                fn->chunk.code[i + 1].op != VELO_OP_JUMP) {
                continue;
            }
            size_t to = (size_t)fn->chunk.code[i + 1].arg;
            TEST_ASSERT_TRUE_MESSAGE(to < fn->chunk.count, "jump target");
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_OP_SCOPE_REWIND,
                                          fn->chunk.code[to].op,
                                          "a break lands on the end rewind");
            checked++;
        }
    }
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    return checked;
}

void
test_vm_scope_rewind_instance_bytecode(void)
{
    /* gitea #228 S4, the generator-INSTANCE scope (the fixtures' own
     * docstrings carry the reading). main: the declined outer `while` marks
     * nothing; the lazy `for` (level 1) marks M1 BEFORE its GEN_MAKE.
     * `break`: defer P, GEN_FREE, jump to the loop end. `continue outer`
     * (leaves the instance): P, F, R1, jump. `continue` of the lazy loop: P,
     * jump (stays in the instance). The tail: P, back-edge. The loop end —
     * where exhaustion and the break land — holds the one R1; then the outer
     * back-edge. first_len: a `return` three loops deep frees the inner
     * instance (F), pops the indexed loop's pair (X X), frees the outer
     * instance (F), and rewinds nothing; the R2 / R1 / R0 that follow are the
     * loops' own end/tail rewinds. After HALT, the defer's fault landing:
     * P J. EXACT on purpose, as the S2 pin above. main is a CALL scope
     * (gitea #1160): M0 at entry, every loop slot one up, R0 at its
     * `return`. */
    char ops[256];
    scope_ops_of("scope_rewind_instance_bytecode", ops, sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0M2GPFJPFR2JPJPJR2JR0PJ", ops);
    scope_ops_of_fn("scope_rewind_instance_return_bytecode", "first_len", true,
                    ops, sizeof ops);
    /* first_len is a CALL scope: M0, the loops one up, and its deep
     * `return` rewinds R0 once the instances are freed */
    TEST_ASSERT_EQUAL_STRING("M0M1GM2M3GFXXFR0JR3R2JJR1R0", ops);
    /* A fallible pull: the guard (Q) comes first and the rewind on its
     * fall-through, so a failed exit skips R0 with its error value intact. */
    scope_ops_of_fn("scope_rewind_instance_fallible_bytecode", "consume", false,
                    ops, sizeof ops);
    TEST_ASSERT_EQUAL_STRING("M0GJQR0J", ops);
    TEST_ASSERT_EQUAL_INT(
        1, instance_breaks_land_on_rewind("scope_rewind_instance_bytecode"));
}

void
test_vm_result_holder_double_await(void)
{
    /* gitea #228 S2: the await-time copy out of the future-owned holder is
     * cached in the cell, so two awaits alias one value (33, not 32). */
    run_vm_expect("result_holder_double_await", 33);
}

void
test_vm_result_holder_unconsumed(void)
{
    /* gitea #228 S2: never-awaited and select-loser holders are released with
     * their cells (LSan under asan_runtime_tier). 8 = four passes whose winner
     * is arm `a` ("r<n>", length 2): on the VM's one scheduler `a` is tried
     * first and its child finishes first. Arm `b` ("r1<n>", length 3) winning
     * would change the sum — a multi-core VM would need this rewritten. */
    run_vm_expect("result_holder_unconsumed", 8);
}

void
test_vm_cow_spawn_nested_typed(void)
{
    /* De-boxed COW on a nested List[List[int]] through the typed pipeline: the
     * child reinserts + mutates an inner list, so the parent's ys[1][0] stays 2
     * (COW copied the whole graph, keyed on the baked LIST kind). */
    char *src = velo_case("vm", "cow_spawn_nested_typed");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_cell_t v;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
}

void
test_vm_cow_child_returns_compound(void)
{
    /* A spawned child may RETURN a compound: it is deep-copied out of the
     * child's (about-to-be-freed) pool into the awaiting parent's pool
     * (roadmap #3 stage 2). The parent awaits the list and measures it -> 3. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, vm_case("vm", "cow_child_returns_compound", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_vm_cow_child_returns_string(void)
{
    /* A string result is re-minted into the parent's string pool on return. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "cow_child_returns_string", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(5, v.as.i);
}

void
test_vm_cow_returned_nested_conduit_rejected(void)
{
    /* A returned compound that nests a CHILD-created channel would dangle when
     * the child's pool is freed. Since gitea #487 the CHECKER refuses the
     * spawn (a type error, shared by both backends) before the VM runs it; the
     * VM's own run-time 1304 ("returning a channel is not supported") stays in
     * vm.c as a backstop for a program the checker cannot see, and no source
     * reaches it any more -- so this pin asserts the compile-time refusal. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        vm_case("vm", "cow_returned_nested_conduit_rejected", NULL, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "a spawned task cannot return List[Chan[int]]"),
        diag.msg);
}

/* gitea #714 (#546 F1, DEC-546-3 (a)): a range / None await result SHARES
 * -- the cell now says what the VM does (it was a REFUSE only native
 * enforced). Absolute values: 0+1+2+3 and the constant after the None
 * bind. */
void
test_vm_await_range_none_result_shares(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "await_range_result_shares", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(6, v.as.i);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          vm_case("vm", "await_none_result_shares", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
}

/* gitea #713: a refused member reached BEHIND A PROTOCOL value is not a
 * checker rule (the crossing walk does not enumerate an open implementor
 * set), so it must stay the VM's clean run-time fault -- never the Debug
 * belt that a checker-walked path asserts on (cow_map_t's `dyn`). Teeth:
 * dropping `seen->dyn == 0` aborts both rows in Debug. */
void
test_vm_protocol_member_refusal_stays_runtime(void)
{
    velo_scheduler_reset_ids();
    velo_lang_cell_t v;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g4_protocol_chan_member_send_faults", &v, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "cannot cross the channel element: protocol "),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag2 = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g4_protocol_file_member_await_faults", &v, &diag2));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag2.msg, "cannot cross the await result: protocol Has holds "
                          "a File at Holder.f (open set)"),
        diag2.msg);
    (void)remove("velo_g4pf.txt");
    /* gitea #741: the same refusal on the spawn-argument and select-capture
     * edges, naming the protocol, the member path and the edge. */
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag3 = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm",
                                  "g741_protocol_file_member_spawn_arg_faults",
                                  &v, &diag3));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag3.msg, "cannot cross the spawn argument: protocol Has "
                          "holds a File at Holder.f"),
        diag3.msg);
    (void)remove("velo_g741sa.txt");
    /* the copy a later argument moves to the argument (gitea #1369) */
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag3e = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g741_protocol_file_member_spawn_arg_early_faults", &v,
                &diag3e));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag3e.msg, "cannot cross the spawn argument: protocol Has "
                           "holds a File at Holder.f"),
        diag3e.msg);
    (void)remove("velo_g741se.txt");
    /* gitea #809: the same refusal on `.deepcopy()` (no task boundary; its
     * member cells are E1's, so a File behind a protocol is the run-time
     * half). */
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag_dc = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm",
                                  "g809_protocol_file_member_deepcopy_faults",
                                  &v, &diag_dc));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag_dc.msg, "cannot deep-copy: protocol Has holds a File at "
                            "Holder.f (open set)"),
        diag_dc.msg);
    (void)remove("velo_g809dc.txt");
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag4 = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g741_protocol_file_member_select_faults", &v, &diag4));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag4.msg, "cannot cross the select capture: protocol Has "
                          "holds a File at Holder.i.f"),
        diag4.msg);
    (void)remove("velo_g741sc.txt");
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag5 = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g741_protocol_file_member_reply_faults", &v, &diag5));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag5.msg, "cannot cross the channel reply: protocol Has "
                          "holds a File at Holder.f"),
        diag5.msg);
    velo_scheduler_reset_ids();
    velo_lang_eval_diag_t diag6 = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_RUNTIME,
        vm_case("vm", "g741_protocol_file_member_ask_request_faults", &v,
                &diag6));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag6.msg, "cannot cross the channel element: protocol Has "
                          "holds a File at Holder.f"),
        diag6.msg);
}

/* gitea #767: the protocol refusal's member path marks a container frame
 * (`xs[]`) and a truncation (`<..>`) instead of dropping segments silently.
 * Teeth: reverting cow_path_prepend / cow_note_container to the old
 * drop-when-full prepend fails all three rows. */
void
test_vm_protocol_member_refusal_path_marks_frames_and_cuts(void)
{
    static const struct {
        const char *name;
        const char *want;
        const char *file;
    } rows[] = {
        {"g767_protocol_file_member_list_frame_faults",
         "protocol Has holds a File at Holder.xs[]", "velo_g767a.txt"},
        {"g767_protocol_file_member_long_name_marks_cut",
         "protocol Has holds a File at Holder.<..>", "velo_g767b.txt"},
        {"g767_protocol_file_member_outer_cut_keeps_inner",
         "protocol Has holds a File at Outer.<..>.items[]", "velo_g767c.txt"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_scheduler_reset_ids();
        velo_lang_cell_t v;
        velo_lang_eval_diag_t diag = {0};
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_RUNTIME,
                                      vm_case("vm", rows[i].name, &v, &diag),
                                      rows[i].name);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, rows[i].want), diag.msg);
        (void)remove(rows[i].file);
    }
}

void
test_vm_cow_returned_dict_of_lists_private(void)
{
    /* A child returns a Dict[int, List[int]]; the parent deep-copies it into
     * its own pools (child-result path). The dict's value type (List[int])
     * threads through the copy so each list value is deep-copied by its static
     * type -- no per-entry runtime tag. len(d[0]) == 3 proves the nested list
     * survived the copy intact. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        vm_case("vm", "cow_returned_dict_of_lists_private", &v, NULL));
    TEST_ASSERT_EQUAL_INT64(3, v.as.i);
}

void
test_vm_cow_top_level_compound_result_rejected(void)
{
    /* But the ENTRY task's result escapes to the C host, where there is no pool
     * — a compound top-level result is still rejected. A NON-nullable compound
     * (list) can never be None, so this is now a COMPILE-TIME error (the
     * checker) rather than the VM's value-based runtime rejection. */
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        vm_case("vm", "cow_top_level_compound_result_rejected", NULL, &diag));
}

void
test_vm_sum_top_level_result_rejected(void)
{
    /* A sum value is a variant struct at runtime (borrows a per-run pool), so a
     * sum top-level result is rejected like a struct — result_borrows_pool
     * reads that from the static VELO_LT_SUM kind, not the runtime tag. A
     * sum-returning `main` is now a COMPILE-TIME error
     * (main_return_cannot_escape), so this exercises the still-live RUNTIME
     * check via a NON-main entry (`run`), which the checker's main-rule does
     * not constrain. Run through velo_lang_run_source_vm (the production path)
     * so the recording checker stamps the entry's rtype = SUM; the bare
     * prog_run harness skips the typecheck, leaving rtype NULL (entry_ret_kind
     * = ANY) and exercising only the tag fallback, not this case. */
    char *src = velo_case("vm", "sum_top_level_result_rejected");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_eval_diag_t diag;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "run", NULL, &diag);
    free(src);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, e);
}

void
test_vm_chan_returned_channel_rejected(void)
{
    /* A channel borrows a pooled cell freed at task teardown, so it cannot be
     * the program's top-level result (like a list/future). A Chan is
     * NON-nullable, so the entry returning one is now a COMPILE-TIME error. */
    velo_lang_cell_t v;
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        vm_case("vm", "chan_returned_channel_rejected", &v, NULL));
}

/* The VM COMPILES an `@extern` program (building its libffi binding table)
 * whether or not this build has libffi: DECLARING a foreign function costs
 * nothing to run, and the compile pass must not deref the body-less extern fn's
 * NULL body. Compilation dlopens nothing either way (the call is lazy), so this
 * needs no fixture — the actual libffi CALL is exercised by test_vm_extern_runs
 * (which builds a real .so).
 *
 * Without libffi the refusal lands at the CALL instead, which is what makes the
 * standard library usable on such a build: a module bound through @extern
 * merges WHOLE, so refusing over declarations would refuse any program that so
 * much as imported it — including one that never calls C. */
void
test_vm_extern_compiles(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"h.h\", name=\"C_H\"]\n"
                      "struct Handle\n"
                      "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                      "task mk(w: int) -> Handle\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    h: Handle = mk(3)\n"
                      "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));

    velo_lang_program_t program;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_compile_program(prog, &program, &diag);
    /* Free the typeinfo AFTER compiling: compile_program reads each task's
     * rtype, which points INTO `types` — freeing it first is a use-after-free
     * (the production path frees it after compile too, vm.c/codegen.c). */
    velo_lang_typeinfo_free(types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, diag.msg);
    velo_lang_program_free(&program);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

#ifndef VELO_LANG_HAVE_FFI
/* The other half of the contract above: with no libffi, CALLING the foreign
 * function is what fails — cleanly, and only when actually reached. */
void
test_vm_extern_call_without_ffi_is_unsupported(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                      "task mk(w: int) -> int\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return mk(3)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_typeinfo_free(types);

    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNSUPPORTED,
                          velo_lang_run_vm(prog, "main", &v, NULL, NULL));
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* ...and a program that only DECLARES an extern (never calling it) runs fine —
 * the case importing an @extern-bound module creates on this build. */
void
test_vm_unused_extern_without_ffi_runs(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"h.h\", name=\"mk\", lib=\"x.so\"]\n"
                      "task mk(w: int) -> int\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return 7\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_typeinfo_free(types);

    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_run_vm(prog, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT64(7, v.as.i);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
#endif /* !VELO_LANG_HAVE_FFI */

#ifdef VELO_LANG_HAVE_FFI
/* THE S6b DISPATCH under the LEAK-CHECKED tier (review: the system rows
 * run the uninstrumented binary, so a per-dispatch leak — the exact
 * Blocker-1 class, a future cell leaked on EVERY complex call — was
 * invisible to every gate; this unit test is what asan_runtime_tier
 * picks up). velo_lang_run_vm boots the dedicated tier itself from the
 * count seam, dispatches sin(0.0) to it, parks, and resumes with the
 * value; the count is restored so no later case boots a tier. */
void
test_vm_complex_extern_dispatch_round_trip(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<math.h>\", name=\"sin\", lib=\"m\", "
                      "runtime=\"complex\"]\n"
                      "task slow_sin(x: f64) -> f64\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    v: float = float(slow_sin(0.0))\n"
                      "    if v == 0.0:\n"
                      "        return 42\n"
                      "    return 1\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_typeinfo_free(types);

    velo_extern_tier_set_count(1);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc = velo_lang_run_vm(prog, "main", &v, NULL, NULL);
    velo_extern_tier_set_count(0);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* free= (T-CAP a): the transfer-full releaser fires per call on the VM
 * side. The PERMANENT pin (review SF4): this binary runs under
 * asan_runtime_tier, so a dropped cc->free_fn call fails that gate as
 * a leak forever — the only harness that can see a missing free (all
 * uninstrumented rows print the right answer and pass; the recorded
 * uninstrumented-rows-cannot-see-leaks lesson). strdup because the VM
 * dlopens libc at runtime — no header, so the ISO-c11 invisibility
 * that bars it from the parity fixtures does not apply here. */
void
test_vm_extern_free_releases_per_call(void)
{
#if defined(_WIN32)
    /* The UCRT exports the POSIX name only as `_strdup`; lib="c" maps to
     * ucrtbase.dll there (dynlib.c). */
#define VELO_TEST_STRDUP "_strdup"
#else
#define VELO_TEST_STRDUP "strdup"
#endif
    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"<string.h>\", name=\"" VELO_TEST_STRDUP "\", "
        "lib=\"c\", free=\"free\"]\n"
        "task dup(s: str) -> str\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut i: int = 0\n"
        "    while i < 64:\n"
        "        v: str = dup(\"hello\")\n"
        "        i = i + 1\n"
        "    if dup(\"ok\") == \"ok\":\n"
        "        return 42\n"
        "    return 1\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck_types(prog, NULL, &types));
    velo_lang_typeinfo_free(types);
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc = velo_lang_run_vm(prog, "main", &v, NULL, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, rc);
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
#endif /* VELO_LANG_HAVE_FFI */

void
test_vm_extern_view_none_read(void)
{
    /* An `@extern` view read through a None handle is a runtime fault (there
     * is no pointee), not a zero — and it needs NO FFI: the None never
     * reaches a C call, so this runs on every build, pinning the VM's own
     * NULL fence. The native twin (the emitted accessor's velo_cgfault) is
     * exercised by the extern_view.velo parity example's fault-free path plus
     * the shared first-wins latch machinery. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME,
                          vm_case("vm", "extern_view_none_read", NULL, NULL));
}

void
test_vm_derive_enum_name_cross_module(void)
{
    /* str() on a FOREIGN @derive[name] enum: the rewrite goes DOTTED
     * through the caller's import (the minted task is deliberately not
     * flat-importable). Two-module fixture, VM run. */
    const char *mod = "\"\"\"m\"\"\"\n\n@derive[name]\nenum Color:\n"
                      "    RED\n    BLUE\n";
    FILE *fm = fopen("velo_vm_colors.velo", "wb");
    TEST_ASSERT_NOT_NULL(fm);
    fwrite(mod, 1, strlen(mod), fm);
    fclose(fm);
    const char *app =
        "\"\"\"m\"\"\"\n\nimport velo_vm_colors\n\ntask main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    c: velo_vm_colors.Color = velo_vm_colors.Color.BLUE\n"
        "    return len(str(c))\n";
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t e =
        velo_case_load_src(app, "vm_derive_name_xmod", &loaded, NULL);
    velo_lang_cell_t v;
    v.as.i = -1;
    if (e == VELO_SUCCESS) {
        e = velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL);
    }
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_vm_colors.velo");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(4, v.as.i); /* "BLUE" */
}

void
test_vm_derive_name_local_str_shadow(void)
{
    /* A LOCAL named `str` shadows the builtin — the @derive[name] rewrite
     * must not fire through it (review catch: the arm once consulted only
     * task sigs and silently discarded the local binding). */
    const char *src =
        "\"\"\"m\"\"\"\n\n@derive[name]\nenum Dir:\n    NORTH\n\n"
        "task nm(d: Dir) -> str:\n    \"\"\"d\"\"\"\n    return \"X\"\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    str: (Dir) -> str = nm\n    d: Dir = Dir.NORTH\n"
        "    return len(str(d))\n";
    velo_lang_cell_t v;
    v.as.i = -1;
    velo_error_code_t e =
        velo_lang_run_source_vm(src, strlen(src), "main", &v, NULL);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, e);
    TEST_ASSERT_EQUAL_INT64(1, v.as.i); /* "X", not "NORTH" */
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_vm_int_arithmetic);
    RUN_TEST(test_vm_velo_version);
    RUN_TEST(test_vm_gen_escape_kinds_free);
    RUN_TEST(test_vm_gen_record_reuse_allocs);
    RUN_TEST(test_vm_gen_helper_set_priority_no_task);
    RUN_TEST(test_vm_gen_helper_reply_no_call_owed);
    RUN_TEST(test_vm_gen_lazy_stream);
    RUN_TEST(test_vm_print_arg_appends_type_table);
    RUN_TEST(test_vm_eq_protocol_other_matched);
    RUN_TEST(test_vm_call_scope_parks);
    RUN_TEST(test_vm_match_mapping_ok_half);
    RUN_TEST(test_vm_print_honours_the_installed_stream);
    RUN_TEST(test_vm_gen_lazy_method_stream);
    RUN_TEST(test_vm_gen_lazy_kwarg_stream);
    RUN_TEST(test_vm_gen_fallible_propagates);
    RUN_TEST(test_vm_defer_on_cancel_gen_pull_escape_join);
    RUN_TEST(test_vm_defer_on_cancel_lambda_frame);
    RUN_TEST(test_vm_gen_fallible_ok_path);
    RUN_TEST(test_vm_gen_fallible_break_and_reuse);
    RUN_TEST(test_vm_gen_fallible_flag_cleared_across_calls);
    RUN_TEST(test_vm_dunder_set_literal_trace);
    RUN_TEST(test_vm_dunder_set_add_trace);
    RUN_TEST(test_vm_dunder_set_in_trace);
    RUN_TEST(test_vm_dunder_set_remove_trace);
    RUN_TEST(test_vm_dunder_set_comprehension_trace);
    RUN_TEST(test_vm_dunder_set_growth_trace);
    RUN_TEST(test_vm_dunder_set_collisions_trace);
    RUN_TEST(test_vm_dunder_dict_set_get_trace);
    RUN_TEST(test_vm_dunder_dict_in_update_trace);
    RUN_TEST(test_vm_dunder_dict_comprehension_iter_trace);
    RUN_TEST(test_vm_dunder_set_spawn_await_trace);
    RUN_TEST(test_vm_dunder_set_send_recv_trace);
    RUN_TEST(test_vm_dunder_collide_across_resize_trace);
    RUN_TEST(test_vm_dunder_compare_and_render_trace);
    RUN_TEST(test_vm_dunder_vm_only_shapes_trace);
    RUN_TEST(test_vm_dunder_empty_set_ctor_trace);
    RUN_TEST(test_vm_gen_fallible_method_stream);
    RUN_TEST(test_vm_gen_fallible_delegate_stream);
    RUN_TEST(test_vm_gen_fallible_delegate_defers_stream);
    RUN_TEST(test_vm_gen_fallible_kwarg_default_stream);
    RUN_TEST(test_vm_gen_fallible_infinite_break_stream);
    RUN_TEST(test_vm_gen_fallible_eager_bind_stream);
    RUN_TEST(test_vm_gen_fallible_eager_bind_fails_stream);
    RUN_TEST(test_vm_gen_fallible_defer_stream);
    RUN_TEST(test_vm_gen_fallible_nested_pull_stream);
    RUN_TEST(test_vm_gen_fallible_listeu_stream);
    RUN_TEST(test_vm_gen_lazy_default_stream);
    RUN_TEST(test_vm_gen_lazy_match_stream);
    RUN_TEST(test_vm_gen_lazy_list_stream);
    RUN_TEST(test_vm_gen_lazy_ctrl_stream);
    RUN_TEST(test_vm_gen_lazy_module_stream);
    RUN_TEST(test_vm_eu_defer_stream);
    RUN_TEST(test_vm_eu_bare_return_defers_stream);
    RUN_TEST(test_vm_tuple_hetero);
    RUN_TEST(test_vm_match_tuple_pattern);
    RUN_TEST(test_vm_match_tuple_irrefutable);
    RUN_TEST(test_vm_tuple_generic_arities);
    RUN_TEST(test_vm_tuple_hetero_render);
    RUN_TEST(test_vm_tuple_chan);
    RUN_TEST(test_vm_tuple_for_seq_unpack);
    RUN_TEST(test_vm_tuple_for_nested_unpack);
    RUN_TEST(test_vm_chars_valueerror);
    RUN_TEST(test_vm_eu_nested_bang);
    RUN_TEST(test_vm_eu_none_ok_bare_bang);
    RUN_TEST(test_vm_eu_ok_struct_arm);
    RUN_TEST(test_vm_eu_withfile_bang);
    RUN_TEST(test_vm_eu_domain_fail_joins);
    RUN_TEST(test_vm_fault_uncatchable);
    RUN_TEST(test_vm_named_loop_same_level_matches_unnamed);
    RUN_TEST(test_vm_named_loop_break_depth2);
    RUN_TEST(test_vm_named_loop_break_depth3);
    RUN_TEST(test_vm_named_loop_continue_depth2);
    RUN_TEST(test_vm_named_loop_continue_depth3);
    RUN_TEST(test_vm_named_loop_continue_gen_target);
    RUN_TEST(test_vm_named_loop_break_crosses_domain);
    RUN_TEST(test_vm_named_loop_continue_crosses_domain);
    RUN_TEST(test_vm_named_loop_break_crosses_defer);
    RUN_TEST(test_vm_named_loop_continue_crosses_defer);
    RUN_TEST(test_vm_named_loop_break_crosses_coop);
    RUN_TEST(test_vm_chan_cap_fits);
    RUN_TEST(test_vm_chan_flat_envelopes_budget);
    RUN_TEST(test_vm_chan_close_faults);
    RUN_TEST(test_vm_str_repeat_overflow_message);
    RUN_TEST(test_vm_bytes_ctor_oob_faults);
    RUN_TEST(test_vm_invariant_break_faults);
    RUN_TEST(test_vm_fault_runs_defer);
    RUN_TEST(test_vm_open_missing_ioerror);
    RUN_TEST(test_vm_open_bad_mode_faults);
    RUN_TEST(test_vm_open_ioerror_cross_module);
    RUN_TEST(test_vm_eu_match_park_in_ok_arm);
    RUN_TEST(test_vm_connect_missing_ioerror);
    RUN_TEST(test_vm_bytes_io_bad_arg_faults);
    RUN_TEST(test_vm_bytes_read_tls_bytes_bad_max_faults);
    RUN_TEST(test_vm_listen_port_in_use_ioerror);
    RUN_TEST(test_vm_sock_path_too_long_faults);
    RUN_TEST(test_vm_int_parse_valueerror);
    RUN_TEST(test_vm_float_parse_valueerror);
    RUN_TEST(test_vm_int_overflow_valueerror);
    RUN_TEST(test_vm_valueerror_cross_module);
    RUN_TEST(test_vm_fallible_spawn_value);
    RUN_TEST(test_vm_fallible_spawn_file_moves);
    RUN_TEST(test_vm_fallible_spawn_ok_compound);
    RUN_TEST(test_vm_select_union_future);
    RUN_TEST(test_vm_domain_defer_before_join);
    RUN_TEST(test_vm_float_eq_ieee);
    RUN_TEST(test_vm_coop_loop);
    RUN_TEST(test_vm_coop_loop_in_child);
    RUN_TEST(test_vm_func_spawn_arg_copied);
    RUN_TEST(test_vm_match_or_mismatched_alt);
    RUN_TEST(test_vm_match_lit_typed);
    RUN_TEST(test_vm_match_none_struct_pattern);
    RUN_TEST(test_vm_list_of_sum_variants);
    RUN_TEST(test_vm_none_reaches_a_sum_match_catch_all);
    RUN_TEST(test_vm_list_of_protocol_impls);
    RUN_TEST(test_vm_dict_of_sum_values);
    RUN_TEST(test_vm_dict_value_cells);
    RUN_TEST(test_vm_dict_crossing_keeps_kinds);
    RUN_TEST(test_vm_make_dict_stamps_value_kind);
    RUN_TEST(test_vm_make_struct_stamps_layout);
    RUN_TEST(test_struct_align_honoured_in_the_arena);
    RUN_TEST(test_vm_generic_struct_layouts_distinct);
    RUN_TEST(test_struct_body_is_native_slots);
    RUN_TEST(test_struct_cell_replaced_in_place);
    RUN_TEST(test_struct_layout_field_types_resolved);
    RUN_TEST(test_vm_make_list_stamps_elem_kind);
    RUN_TEST(test_vm_list_producers_stamp_elem_kind);
    RUN_TEST(test_vm_literal_count_cap_is_a_compile_error);
    RUN_TEST(test_vm_slot_admits_table);
    RUN_TEST(test_vm_make_tuple_stamps_position_kinds);
    RUN_TEST(test_vm_tuple_kinds_carried);
    RUN_TEST(test_vm_list_cells);
    RUN_TEST(test_vm_struct_cells);
    RUN_TEST(test_vm_dict_of_protocol_values);
    RUN_TEST(test_vm_precedence);
    RUN_TEST(test_vm_let_and_compound_assign);
    RUN_TEST(test_vm_locals);
    RUN_TEST(test_vm_true_division_is_float);
    RUN_TEST(test_vm_modulo_and_unary);
    RUN_TEST(test_vm_comparison);
    RUN_TEST(test_vm_fall_off_end_is_none);
    RUN_TEST(test_vm_plain_assign_defines_local);

    RUN_TEST(test_vm_error_division_by_zero);
    RUN_TEST(test_vm_error_unbound_name);
    RUN_TEST(test_vm_error_type_mismatches);
    RUN_TEST(test_vm_error_augmented_assign_unbound);
    RUN_TEST(test_vm_returning_a_list_rejected);
    RUN_TEST(test_vm_null_args_rejected);
    RUN_TEST(test_vm_compile_refuses_an_unrecorded_decl);
    RUN_TEST(test_vm_bodyless_native_shell_carries_ret_kind);

    RUN_TEST(test_vm_list_index);
    RUN_TEST(test_vm_len);
    RUN_TEST(test_vm_empty_list_len);
    RUN_TEST(test_vm_for_in_sum);
    RUN_TEST(test_vm_for_in_empty_list);
    RUN_TEST(test_vm_return_from_inside_loop);
    RUN_TEST(test_vm_nested_for_in);
    RUN_TEST(test_vm_for_in_with_index_and_len);
    RUN_TEST(test_vm_error_index_out_of_range);
    RUN_TEST(test_vm_error_index_not_a_list);
    RUN_TEST(test_vm_method_on_none_receiver_rejected);
    RUN_TEST(test_vm_error_len_requires_list);
    RUN_TEST(test_vm_error_len_arity);
    RUN_TEST(test_vm_table_less_call_is_name_error);

    RUN_TEST(test_vm_call_with_args);
    RUN_TEST(test_vm_call_forward_reference);
    RUN_TEST(test_vm_nested_calls);
    RUN_TEST(test_vm_call_in_loop);
    RUN_TEST(test_vm_call_locals_are_isolated);
    RUN_TEST(test_vm_call_zero_args);
    RUN_TEST(test_vm_error_unknown_callee);
    RUN_TEST(test_vm_error_call_arity_mismatch);
    RUN_TEST(test_vm_error_runaway_recursion_bounded);
    RUN_TEST(test_vm_run_unknown_entry);
    RUN_TEST(test_vm_task_info);
    RUN_TEST(test_vm_task_info_doxygen);
    RUN_TEST(test_vm_module_info_and_inheritance);
    RUN_TEST(test_vm_exception_across_domain);

    RUN_TEST(test_vm_sleep_then_return);
    RUN_TEST(test_vm_sleep_preserves_locals_across_resume);
    RUN_TEST(test_vm_sleep_zero);
    RUN_TEST(test_vm_sleep_in_loop);
    RUN_TEST(test_vm_sleep_in_called_task);
    RUN_TEST(test_vm_closure_parks_across_call);
    RUN_TEST(test_vm_sleep_duration_seconds_unit);
    RUN_TEST(test_vm_sleep_in_exec_path_is_error);

    RUN_TEST(test_vm_domain_spawns_and_joins);
    RUN_TEST(test_vm_locals_survive_domain_join);
    RUN_TEST(test_vm_domain_child_can_sleep);
    RUN_TEST(test_vm_await_future);
    RUN_TEST(test_vm_await_in_for_domain);
    RUN_TEST(test_vm_generic_method_multi);
    RUN_TEST(test_vm_generic_spawn_multi);
    RUN_TEST(test_vm_generic_struct_cross);
    RUN_TEST(test_vm_generic_struct_nested_methods);
    RUN_TEST(test_vm_generic_struct_all_kinds);
    RUN_TEST(test_vm_generic_struct_fn_kinds);
    RUN_TEST(test_vm_struct_set_value_dedup);
    RUN_TEST(test_vm_struct_set_spawn);
    RUN_TEST(test_vm_polyrec_guarded_growth);
    RUN_TEST(test_vm_await_child_sleeps);
    RUN_TEST(test_vm_await_more_than_mailbox_capacity);
    RUN_TEST(test_vm_error_await_failed_child);
    RUN_TEST(test_vm_error_domain_fault_joins_live_child);
    RUN_TEST(test_vm_select_fast_case_wins);
    RUN_TEST(test_vm_select_timeout_fires);
#if !defined(_WIN32)
    RUN_TEST(test_vm_socket_echo);
#endif
    RUN_TEST(test_vm_socket_tcp_echo);
    RUN_TEST(test_vm_chan_buffered_send_recv);
    RUN_TEST(test_vm_chan_float_int_widened);
    RUN_TEST(test_vm_chan_float_recv_is_float);
    RUN_TEST(test_vm_cond_expr_int_arm_widens);
    RUN_TEST(test_vm_cond_expr_widen_provisional_type);
    RUN_TEST(test_vm_chan_bool_send_recv);
    RUN_TEST(test_vm_chan_len);
    RUN_TEST(test_vm_chan_byref_bare_recv);
    RUN_TEST(test_vm_chan_byref_set);
    RUN_TEST(test_vm_chan_byref_protocol);
    RUN_TEST(test_vm_chan_byref_sender_mutation_isolated);
    RUN_TEST(test_vm_chan_byref_nested_chan_shared);
    RUN_TEST(test_vm_chan_byref_none_sum);
    RUN_TEST(test_vm_spawn_past_initial_child_cap);
    RUN_TEST(test_vm_chan_parked_recv_woken_by_send);
    RUN_TEST(test_vm_chan_two_parked_receivers);
    RUN_TEST(test_vm_chan_returned_channel_rejected);
    RUN_TEST(test_vm_cow_list_arg_is_private);
    RUN_TEST(test_vm_cow_struct_compound_field_private);
    RUN_TEST(test_vm_cow_generic_struct_field_private);
    RUN_TEST(test_vm_cow_none_element_survives_copy);
    RUN_TEST(test_vm_cow_index_assign_is_private);
    RUN_TEST(test_vm_cow_read_only_shares);
    RUN_TEST(test_vm_cow_reinserted_value_is_private);
    RUN_TEST(test_vm_cow_spawn_append_typed);
    RUN_TEST(test_vm_cow_spawn_pop_typed);
    RUN_TEST(test_vm_cow_spawn_pop_at_typed);
    RUN_TEST(test_vm_cow_spawn_nested_typed);
    RUN_TEST(test_vm_result_holder_double_await);
    RUN_TEST(test_vm_result_holder_unconsumed);
    RUN_TEST(test_vm_scope_rewind_bytecode);
    RUN_TEST(test_vm_scope_rewind_instance_bytecode);
    RUN_TEST(test_vm_cow_child_returns_compound);
    RUN_TEST(test_vm_cow_child_returns_string);
    RUN_TEST(test_vm_cow_returned_nested_conduit_rejected);
    RUN_TEST(test_vm_await_range_none_result_shares);
    RUN_TEST(test_vm_protocol_member_refusal_stays_runtime);
    RUN_TEST(test_vm_protocol_member_refusal_path_marks_frames_and_cuts);
    RUN_TEST(test_vm_cow_returned_dict_of_lists_private);
    RUN_TEST(test_vm_cow_top_level_compound_result_rejected);
    RUN_TEST(test_vm_sum_top_level_result_rejected);
    RUN_TEST(test_vm_error_spawn_unknown_task);
    RUN_TEST(test_vm_error_spawn_arity);
    RUN_TEST(test_vm_domain_return_exits_block);
    RUN_TEST(test_vm_domain_return_then_second_domain);
    RUN_TEST(test_vm_domain_break_then_second_domain);
    RUN_TEST(test_vm_domain_continue_then_second_domain);
    RUN_TEST(test_vm_domain_fail_then_second_domain);
    RUN_TEST(test_vm_domain_bang_then_second_domain);
    RUN_TEST(test_vm_domain_inner_loop_break_stays_in_block);
    RUN_TEST(test_vm_domain_escape_defer_order);
    RUN_TEST(test_vm_domain_deadline_cancels);
    RUN_TEST(test_vm_domain_deadline_control);
    RUN_TEST(test_vm_domain_deadline_not_reached);
    RUN_TEST(test_vm_domain_deadline_bounds_await);
    RUN_TEST(test_vm_domain_deadline_bounds_select);
    RUN_TEST(test_vm_domain_deadline_bounds_recv);
    RUN_TEST(test_vm_domain_deadline_bounds_send);
    RUN_TEST(test_vm_domain_cancel_stops_children);
    RUN_TEST(test_vm_domain_cancel_control);
    RUN_TEST(test_vm_fault_cancels_live_sibling);
    RUN_TEST(test_vm_fault_cancels_live_sibling_control);
    RUN_TEST(test_vm_fault_multi_child_first_wins);
    RUN_TEST(test_vm_fault_credited_during_cleanup_drain_does_not_reraise);
    RUN_TEST(test_vm_struct_index_projection);
    RUN_TEST(test_vm_chan_for_sum_then_close);
    RUN_TEST(test_vm_chan_for_cell_elems);
    RUN_TEST(test_vm_chan_for_closed_before_any_recv);
    RUN_TEST(test_vm_chan_for_park_until_closed);
    RUN_TEST(test_vm_chan_for_nested_in_range_loop);
    RUN_TEST(test_vm_chan_for_cancel_stops_iteration);
    RUN_TEST(test_vm_chan_for_cancel_control);
    RUN_TEST(test_vm_domain_cancel_then_await_raises);
    RUN_TEST(test_vm_error_cancel_outside_domain);
    RUN_TEST(test_vm_error_cancel_unknown_domain);
    RUN_TEST(test_vm_domain_nested_scopes);
    RUN_TEST(test_vm_domain_nested_escape_joins_every_scope);
    RUN_TEST(test_vm_domain_nested_escape_defer_order);
    RUN_TEST(test_vm_domain_nested_continue_leaves_two);
    RUN_TEST(test_vm_domain_nested_escape_in_loop);
    RUN_TEST(test_vm_domain_nested_outer_bound_applies);
    RUN_TEST(test_vm_domain_nested_cancel_reaches_every_scope);
    RUN_TEST(test_vm_domain_nested_via_recursion);
    RUN_TEST(test_vm_domain_nested_depth_ceiling);
    RUN_TEST(test_vm_domain_nested_inner_deadline);
    RUN_TEST(test_vm_error_spawn_outside_domain);
    RUN_TEST(test_vm_child_opens_its_own_domain);
    RUN_TEST(test_vm_grandchild_domain_three_deep);
    RUN_TEST(test_vm_child_domain_join_only);
    RUN_TEST(test_vm_child_domain_through_call);
    RUN_TEST(test_vm_child_domain_cancelled_with_grandchild);
    RUN_TEST(test_vm_child_cancels_its_own_domain);
    RUN_TEST(test_vm_cancel_reaches_child_past_its_own_domain);
    RUN_TEST(test_vm_child_bounded_domain_deadline);
    RUN_TEST(test_vm_grandchild_failure_reaches_its_owner);
    RUN_TEST(test_vm_child_faults_inside_its_domain);

    RUN_TEST(test_vm_if_elif_else);
    RUN_TEST(test_vm_if_no_else);
    RUN_TEST(test_vm_while_loop);
    RUN_TEST(test_vm_boolean_operators);
    RUN_TEST(test_vm_unary_on_bool);
    RUN_TEST(test_vm_boolean_short_circuit);
    RUN_TEST(test_vm_truthy_condition);
    RUN_TEST(test_vm_ackermann);
    RUN_TEST(test_vm_ackermann_deep);
    RUN_TEST(test_vm_extern_compiles);
#ifndef VELO_LANG_HAVE_FFI
    RUN_TEST(test_vm_extern_call_without_ffi_is_unsupported);
    RUN_TEST(test_vm_unused_extern_without_ffi_runs);
#endif
    /* OUTSIDE the no-FFI guard (review, the W-XBUILD guard-drift class
     * inside a RUN list): these four are FFI-independent but were
     * appended into the block above one commit at a time, so on every
     * libffi build — the default — they had NEVER RUN. Verified
     * passing. */
    RUN_TEST(test_vm_derive_enum_name_cross_module);
    RUN_TEST(test_vm_derive_name_local_str_shadow);
    RUN_TEST(test_vm_dict_struct_key);
    RUN_TEST(test_vm_async_method_coop);
#ifdef VELO_LANG_HAVE_FFI
    RUN_TEST(test_vm_complex_extern_dispatch_round_trip);
    /* AFTER the tier case ON PURPOSE — this ordering IS a pin
     * (Q-TIER-RESIDUE): the tier's teardown used to leave the
     * process-global shutdown request set, and the next engine in the
     * process idle-exited with a zeroed result read as success — the
     * tier case sat LAST in this suite, so nothing had ever run after
     * it to notice. This case both pins the free= release under
     * asan_runtime_tier AND, by running an engine after a tier
     * teardown, pins the cross-generation flag clear. */
    RUN_TEST(test_vm_extern_free_releases_per_call);
#endif
    /* No FFI needed: the None never reaches a C call. */
    RUN_TEST(test_vm_extern_view_none_read);

    return UNITY_END();
}
