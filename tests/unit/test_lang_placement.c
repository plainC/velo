/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_placement.c
 * @brief The spawn-site placement classification (gitea #447 S1/S2/S3,
 *        velo/lang/placement.h): the ONE predicate both backends read, and
 *        the `--why-pinned` trace that prints it.
 *
 * Cases live in tests/lang_cases/placement.velo. Each row asserts the
 * verdict of EVERY spawn site a checked program carries — the parallel-for
 * desugar's synthesized spawn and a parking user spawn (remote-safe), and
 * each pinned shape of S2's rule (with its rule id) — through the trace
 * text, which is the flag's whole product; then that the VM's SPAWN operand
 * and the emitted C carry the same verdicts.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h" /* VELO_SPAWN_IS_REMOTE: the baked verdict */
#include "velo/lang/codegen.h"  /* velo_lang_codegen_c: the native verdict */
#include "velo/lang/loader.h"
#include "velo/lang/placement.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h" /* velo_lang_compile_program */

#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Load + check case @p name, run the trace into @p buf, return the count. */
static size_t
trace_case(const char *name, char *buf, size_t cap)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("placement", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    size_t n = velo_lang_placement_trace(loaded.merged, 0, out);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, cap - 1, out);
    buf[got] = '\0';
    fclose(out);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    return n;
}

static void
test_pfor_child_is_remote_safe(void)
{
    char buf[1024];
    size_t n = trace_case("place_pfor_child_is_remote_safe", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(1, n);
    /* The synthesized spawn reports at the LOOP's line (the desugar stamps
     * its nodes with it), under the task that holds the loop. */
    TEST_ASSERT_EQUAL_STRING(
        "spawn: main@5: remote-safe (parallel for child)\n", buf);
}

/* A parallel-for child that captures a Chan is not settled by its marker:
 * a receiving body pins `body-chan-recv` (one home for every receiver of a
 * channel), a sending one stays remote-safe, and a channel carrying an
 * `@extern` handle pins `arg-chan-handle`. */
static void
test_pfor_chan_capture_takes_the_walk(void)
{
    char buf[2048];
    size_t n = trace_case("place_pfor_chan_capture", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(3, n);
    char want[2048];
    snprintf(want, sizeof want,
             "spawn: main@13: pinned: body-chan-recv: %s\n"
             "spawn: main@15: remote-safe (parallel for child)\n"
             "spawn: main@19: pinned: arg-chan-handle: %s\n",
             velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
             velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_CHAN_HANDLE));
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

static void
test_user_spawn_is_parking(void)
{
    char buf[2048];
    size_t n = trace_case("place_user_spawn_is_parking", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(3, n);
    /* S2 (DEC-447-4 (b)): a scalar-argument, scalar-result spawn of a
     * channel-free task is a parking child, in a method and in a task. */
    const char *want = "spawn: Runner.go@14: remote-safe (parking child)\n"
                       "spawn: main@22: remote-safe (parking child)\n"
                       "spawn: main@24: remote-safe (parallel for child)\n";
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* One site per S2/S3 pin rule a program can spell (placement.velo
 * place_pinned_rules): the rule id is the stable product, the text comes
 * from the one table. The `@extern`-handle and nested-Socket sites sit in
 * tasks main never calls — a trace needs no run. Since gitea #447 S3 a
 * `Chan` parameter (bare or behind a field) crosses, and only a RECEIVE in
 * the reachable body pins (`recv`, `for x in ch`, through a protocol, two
 * calls down, or inside a dunder the walk enters implicitly — every dunder
 * of a struct-typed value, over-approximate; since gitea #472 a `__str__`
 * may not wait, so the fixture receives in `__len__`); a child that sends,
 * peeks `len` and closes is a parking child. */
static void
test_pinned_rules_each_named(void)
{
    char buf[8192];
    size_t n = trace_case("place_pinned_rules", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(13, n);
    char want[8192];
    snprintf(
        want, sizeof want,
        "spawn: spawns_opaque@69: pinned: arg-extern-handle: %s\n" /* a raw
                                                                      C ptr */
        "spawn: spawns_bag@91: pinned: arg-unknown: %s\n" /* a Socket behind a
                                                             protocol */
        "spawn: main@150: remote-safe (parking child)\n"
        "spawn: main@153: remote-safe (parking child)\n" /* a Chan param: sends
                                                          */
        "spawn: main@155: remote-safe (parking child)\n" /* behind a field */
        "spawn: main@157: pinned: arg-func: %s\n"        /* a function value */
        "spawn: main@159: pinned: body-chan-recv: %s\n"  /* mints + recvs */
        "spawn: main@161: pinned: body-chan-recv: %s\n"  /* via a protocol */
        "spawn: main@163: pinned: body-chan-recv: %s\n"  /* two calls down */
        "spawn: main@165: pinned: body-chan-recv: %s\n"  /* print(p): dunders */
        "spawn: main@167: pinned: body-chan-recv: %s\n" /* print(xs): per-elt */
        "spawn: main@172: pinned: body-chan-recv: %s\n" /* for x in ch */
        "spawn: main@175: remote-safe (parking child)\n", /* send/len/close */
        velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_EXTERN_HANDLE),
        velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_UNKNOWN),
        velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_FUNC),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV),
        velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV));
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #207 request channels under the rule (the merge review's ask): an
 * `ask` is a send, a `recv` on a `Chan[Req, Resp]` a receive, a `reply`
 * alone neither — one spawn site per verb. */
static void
test_request_channel_verbs(void)
{
    char buf[4096];
    size_t n = trace_case("place_request_channels", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(4, n);
    char want[4096];
    snprintf(want, sizeof want,
             "spawn: main@30: pinned: body-chan-recv: %s\n"   /* the resource */
             "spawn: main@31: remote-safe (parking child)\n"  /* an asker */
             "spawn: main@32: remote-safe (parking child)\n"  /* an asker */
             "spawn: main@36: remote-safe (parking child)\n", /* reply only */
             velo_lang_pin_reason_text(VELO_LANG_PIN_BODY_CHAN_RECV));
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #490: a `Chan` parameter whose values carry an `@extern` handle or a
 * Socket/File — the element itself (TlsContext, or a Dict of them; a
 * Chan[TlsConn] is a #489 type error), a struct/sum/List element holding one, a
 * request channel's REPLY, a handle channel behind a struct field — pins
 * `arg-chan-handle`; a plain-element sender (`Chan[int]`, a handle-free struct)
 * stays placed, so the rule does not over-pin. */
static void
test_chan_handle_element_pins(void)
{
    char buf[8192];
    size_t n = trace_case("place_chan_handle_elements", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(10, n);
    const char *t = velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_CHAN_HANDLE);
    char want[8192];
    snprintf(want, sizeof want,
             "spawn: main@93: pinned: arg-chan-handle: %s\n"   /* TlsContext */
             "spawn: main@94: pinned: arg-chan-handle: %s\n"   /* Dict elt */
             "spawn: main@95: pinned: arg-chan-handle: %s\n"   /* struct elt */
             "spawn: main@96: pinned: arg-chan-handle: %s\n"   /* sum elt */
             "spawn: main@97: pinned: arg-chan-handle: %s\n"   /* List elt */
             "spawn: main@98: pinned: arg-chan-handle: %s\n"   /* 2 levels */
             "spawn: main@99: pinned: arg-chan-handle: %s\n"   /* reply type */
             "spawn: main@100: pinned: arg-chan-handle: %s\n"  /* via field */
             "spawn: main@101: remote-safe (parking child)\n"  /* Chan[int] */
             "spawn: main@102: remote-safe (parking child)\n", /* Chan[Plain] */
             t, t, t, t, t, t, t, t);
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL_STRING(
        "arg-chan-handle",
        velo_lang_pin_reason_id(VELO_LANG_PIN_ARG_CHAN_HANDLE));
}

/* gitea #1573: a child BORROWING a Socket field runs where its spawner does
 * (the field stays in the spawner's pool, shared until the Domain's join);
 * a sibling with plain arguments stays placed. */
static void
test_spawn_borrow_pins(void)
{
    char buf[2048];
    size_t n = trace_case("place_spawn_borrow", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(2, n);
    char want[2048];
    snprintf(want, sizeof want,
             "spawn: main@17: pinned: arg-borrow: %s\n"
             "spawn: main@18: remote-safe (parking child)\n",
             velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_BORROW));
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL_STRING("arg-borrow",
                             velo_lang_pin_reason_id(VELO_LANG_PIN_ARG_BORROW));
}

/* gitea #68 S1: a spawn taking a shared Dict / shared Set, bare or as a struct
 * member, stays placeable (shared-collections §5.3). */
static void
test_shared_collection_args_remote_safe(void)
{
    char buf[1024];
    size_t n = trace_case("place_shared_collection_args", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(2, n);
    TEST_ASSERT_EQUAL_STRING("spawn: main@25: remote-safe (parking child)\n"
                             "spawn: main@26: remote-safe (parking child)\n",
                             buf);
}

/* gitea #1850: a `float` field resolves without a record on its annotation;
 * the walk reads the field's own, so neither site pins. */
static void
test_float_field_is_remote_safe(void)
{
    char buf[1024];
    size_t n = trace_case("place_float_field", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(2, n);
    TEST_ASSERT_NULL(strstr(buf, "pinned"));
}

/* gitea #1853: an optional scalar crosses by copy: a parameter, a field and a
 * result of the type pin nothing, and a Chan of a struct holding optional
 * fields carries no handle. */
static void
test_optional_scalar_is_remote_safe(void)
{
    char buf[1024];
    size_t n = trace_case("place_optional_scalar", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(3, n);
    TEST_ASSERT_NULL(strstr(buf, "pinned"));
}

/* Compile case @p name and count its VELO_OP_SPAWN instructions by the
 * REMOTE bit (gitea #447 S1 review, Blocker 1): the verdict must reach the
 * operand the VM's SPAWN arm reads, or placement is silently off while every
 * checksum still passes. @p pinned_pfor counts the pinned operands that carry
 * the pfor bit: the two bits are independent (bytecode.h), and only a
 * Chan-capturing pfor child is ever both. */
static void
count_spawn_operands_pfor(const char *name, int *remote, int *pinned,
                          int *pinned_pfor)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("placement", name, &loaded, &diag), name);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_program_t compiled;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_compile_program(loaded.merged, &compiled, &diag), diag.msg);
    *remote = 0;
    *pinned = 0;
    *pinned_pfor = 0;
    for (size_t f = 0; f < compiled.count; f++) {
        const velo_lang_function_t *fn = &compiled.functions[f];
        for (size_t i = 0; i < fn->chunk.count; i++) {
            const velo_instr_t *in = &fn->chunk.code[i];
            if (in->op != VELO_OP_SPAWN) {
                continue;
            }
            if (VELO_SPAWN_IS_REMOTE(in->arg)) {
                (*remote)++;
            } else {
                (*pinned)++;
                if (VELO_SPAWN_IS_PFOR(in->arg)) {
                    (*pinned_pfor)++;
                }
            }
        }
    }
    velo_lang_program_free(&compiled);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* count_spawn_operands_pfor for a case with no Chan-capturing pfor: none of
 * its pinned operands may carry the pfor bit. */
static void
count_spawn_operands(const char *name, int *remote, int *pinned)
{
    int pinned_pfor = 0;
    count_spawn_operands_pfor(name, remote, pinned, &pinned_pfor);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, pinned_pfor, name);
}

static void
test_compiled_spawn_operand_carries_the_remote_bit(void)
{
    int remote = 0;
    int pinned = 0;
    count_spawn_operands("place_pfor_child_is_remote_safe", &remote, &pinned);
    TEST_ASSERT_EQUAL_INT(1, remote);
    TEST_ASSERT_EQUAL_INT(0, pinned);
    count_spawn_operands("place_user_spawn_is_parking", &remote, &pinned);
    TEST_ASSERT_EQUAL_INT(3, remote);
    TEST_ASSERT_EQUAL_INT(0, pinned);
    count_spawn_operands("place_pinned_rules", &remote, &pinned);
    TEST_ASSERT_EQUAL_INT(4, remote); /* boxed, via_chan, via_field, signals */
    TEST_ASSERT_EQUAL_INT(9, pinned);
    /* gitea #490: the VM's operand agrees with the trace (8 pinned, 2). */
    count_spawn_operands("place_chan_handle_elements", &remote, &pinned);
    TEST_ASSERT_EQUAL_INT(2, remote);
    TEST_ASSERT_EQUAL_INT(8, pinned);
    /* The VM's operand agrees with the pfor Chan-capture trace. */
    int pinned_pfor = 0;
    count_spawn_operands_pfor("place_pfor_chan_capture", &remote, &pinned,
                              &pinned_pfor);
    TEST_ASSERT_EQUAL_INT(1, remote);
    TEST_ASSERT_EQUAL_INT(2, pinned);
    TEST_ASSERT_EQUAL_INT(2, pinned_pfor);
}

/* Count non-overlapping occurrences of @p needle in @p hay. */
static int
count_occurrences(const char *hay, const char *needle)
{
    int n = 0;
    size_t len = strlen(needle);
    for (const char *p = strstr(hay, needle); p != NULL;
         p = strstr(p + len, needle)) {
        n++;
    }
    return n;
}

/* Emit case @p name as native C and count the PLACED spawn calls
 * (velo__nursery_spawn_on naming velo_cg_place) and the plain ones. */
static void
count_emitted_spawns(const char *name, int *placed, int *plain,
                     bool *has_include)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("placement", name, &loaded, &diag), name);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(loaded.merged, out, &diag), name);
    long size = ftell(out);
    TEST_ASSERT_TRUE(size > 0);
    char *buf = malloc((size_t)size + 1);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, (size_t)size, out);
    buf[got] = '\0';
    fclose(out);
    *placed = count_occurrences(buf, "velo__nursery_spawn_on(");
    TEST_ASSERT_EQUAL_INT(*placed, count_occurrences(buf, "velo_cg_place()"));
    *plain = count_occurrences(buf, "velo__nursery_spawn(");
    *has_include = strstr(buf, "#include \"velo/lang/cg_engine.h\"") != NULL;
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* THE NATIVE READER (gitea #447 S1n): the C backend's spawn emitter asks the
 * same predicate, so the emitted unit places exactly the sites the VM's
 * operand marks REMOTE — a pfor child through velo__nursery_spawn_on(...,
 * velo_cg_place()), every user spawn through the plain call — and pulls in
 * the header that declares velo_cg_place only when it places something. */
static void
test_emitted_spawn_places_the_remote_safe_sites(void)
{
    int placed = 0;
    int plain = 0;
    bool inc = false;
    count_emitted_spawns("place_pfor_child_is_remote_safe", &placed, &plain,
                         &inc);
    TEST_ASSERT_EQUAL_INT(1, placed);
    TEST_ASSERT_EQUAL_INT(0, plain);
    TEST_ASSERT_TRUE(inc);
    /* S2: the parking user spawn is placed too — the fence that refused a
     * placed BOUND spawn natively is down (the child holds its own future
     * reference, codegen_async.c). */
    count_emitted_spawns("place_mixed_native", &placed, &plain, &inc);
    TEST_ASSERT_EQUAL_INT(2, placed);
    TEST_ASSERT_EQUAL_INT(0, plain);
    TEST_ASSERT_TRUE(inc);
    count_emitted_spawns("place_user_spawn_only", &placed, &plain, &inc);
    TEST_ASSERT_EQUAL_INT(1, placed);
    TEST_ASSERT_EQUAL_INT(0, plain);
    TEST_ASSERT_TRUE(inc);
    /* gitea #490: the native emitter agrees with the VM's operand — the two
     * plain-element senders placed, the eight handle-channel sites plain. */
    count_emitted_spawns("place_chan_handle_elements", &placed, &plain, &inc);
    TEST_ASSERT_EQUAL_INT(2, placed);
    TEST_ASSERT_EQUAL_INT(8, plain);
    TEST_ASSERT_TRUE(inc);
}

/* gitea #705: a spawn ARGUMENT that faults is the spawn statement's fault
 * and must never reach a placed child. The emitted unit therefore tests the
 * latch BETWEEN the child's argument binding and the enqueue (the unspawned
 * child freed there, its result future given back), not after the enqueue as
 * #702's first edge did. The text between the child's header init and the
 * first spawn call must hold the latch test, the child's free and the
 * future's release. */
static void
check_spawn_arg_fault_edge(const char *casename, const char *mint_marker,
                           bool owner)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_case_load("placement", casename, &loaded, &diag));
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, out, &diag));
    long size = ftell(out);
    TEST_ASSERT_TRUE(size > 0);
    char *buf = malloc((size_t)size + 1);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, (size_t)size, out);
    buf[got] = '\0';
    fclose(out);
    const char *mint = strstr(buf, mint_marker);
    TEST_ASSERT_NOT_NULL(mint);
    const char *enqueue = strstr(mint, "velo__nursery_spawn_on(");
    TEST_ASSERT_NOT_NULL(enqueue);
    char *window = malloc((size_t)(enqueue - mint) + 1);
    TEST_ASSERT_NOT_NULL(window);
    memcpy(window, mint, (size_t)(enqueue - mint));
    window[enqueue - mint] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(window, "if (*velo__err != VELO_SUCCESS) {"));
    TEST_ASSERT_NOT_NULL(strstr(window, "free(velo__ch);"));
    TEST_ASSERT_NOT_NULL(strstr(window, "velo_future_release("));
    TEST_ASSERT_NOT_NULL(strstr(window, "velo_region_destroy("));
    if (owner) {
        /* the messaging header init allocated a ring the plain free() would
         * leak (found by LeakSanitizer in review) */
        TEST_ASSERT_NOT_NULL(
            strstr(window, "velo_task_mailbox_destroy(&velo__ch->"));
    }
    free(window);
    free(buf);
    velo_lang_loaded_free(&loaded);
}

static void
test_spawn_arg_fault_edge_precedes_the_enqueue(void)
{
    check_spawn_arg_fault_edge("place_spawn_arg_fault_edge",
                               "velo_task_header_init(&velo__ch->", false);
    check_spawn_arg_fault_edge("place_spawn_arg_fault_edge_owner",
                               "velo_messaging_task_header_init(&velo__ch->",
                               true);
}

/* gitea #206 S1b (docs/websocket-design.md §10): the stdlib accept loop's
 * `spawn _handle_conn(c, h, read_timeout, write_timeout, ws)` is still
 * PLACED with a `ws=` handler threaded through it (one velo_cg_place site in
 * http's _serve_loop). Since gitea #447 S3 main's serve_ready spawn is
 * placed too: it only SENDS on the ready Chan, and a sender may run on any
 * core (only a receiver is pinned, body-chan-recv). Since gitea #913 the
 * group path's two spawns are emitted beside them, and since gitea #1957
 * the `max_open` guard `_handle_open` and its own `_handle_conn` spawn -- so
 * six placed sites, no plain one. */
static void
test_ws_handle_conn_stays_placed(void)
{
    int placed = 0;
    int plain = 0;
    bool inc = false;
    count_emitted_spawns("place_ws_handle_conn_placed", &placed, &plain, &inc);
    TEST_ASSERT_EQUAL_INT(6, placed);
    TEST_ASSERT_EQUAL_INT(0, plain);
    TEST_ASSERT_TRUE(inc);
}

/* gitea #913: every spawn of the group path is placed, or the loops would
 * share one core and gain nothing; the `max_open` guard's two (gitea #1957)
 * are placed too. */
static void
test_accept_loops_stay_placed(void)
{
    int placed = 0;
    int plain = 0;
    bool inc = false;
    count_emitted_spawns("place_accept_loops_placed", &placed, &plain, &inc);
    TEST_ASSERT_EQUAL_INT(6, placed);
    TEST_ASSERT_EQUAL_INT(0, plain);
    TEST_ASSERT_TRUE(inc);
}

/* gitea #460, DEC-460-1 (b): a borrowed TlsContext crosses; a free inside
 * the joined block, a freeing child and an alias all pin
 * `arg-extern-handle`. */
static void
test_tls_ctx_borrow(void)
{
    char buf[4096];
    size_t n = trace_case("place_tls_ctx_borrow", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(4, n);
    char want[4096];
    const char *eh = velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_EXTERN_HANDLE);
    snprintf(want, sizeof want,
             "spawn: owner_loop@34: remote-safe (parking child)\n"
             "spawn: frees_inside@42: pinned: arg-extern-handle: %s\n"
             "spawn: child_frees@50: pinned: arg-extern-handle: %s\n"
             "spawn: aliased@58: pinned: arg-extern-handle: %s\n",
             eh, eh, eh);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #460 review: the unsound shapes pin (a freeing lambda, a borrowed
 * parameter some spawner frees, a shadowing loop variable, a free inside a
 * loop around the block); a borrowed parameter every spawner keeps until the
 * join crosses. */
static void
test_tls_ctx_borrow_holes(void)
{
    char buf[4096];
    size_t n = trace_case("place_tls_ctx_borrow_holes", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(7, n);
    char want[4096];
    const char *eh = velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_EXTERN_HANDLE);
    snprintf(want, sizeof want,
             "spawn: via_lambda@25: pinned: arg-extern-handle: %s\n"
             "spawn: borrowed_loop@33: pinned: arg-extern-handle: %s\n"
             "spawn: frees_while_running@40: pinned: arg-extern-handle: %s\n"
             "spawn: shadowed@49: pinned: arg-extern-handle: %s\n"
             "spawn: free_in_loop@60: pinned: arg-extern-handle: %s\n"
             "spawn: borrowed_loop2@69: remote-safe (parking child)\n"
             "spawn: keeps_until_join@76: remote-safe (parking child)\n",
             eh, eh, eh, eh, eh);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #460 review round 2: a synchronous call (plain or method) lends its
 * argument, so a spawner that frees inside the block joining the caller pins
 * the inner site too; a synchronous caller that frees after the call keeps
 * it placed. */
static void
test_tls_ctx_lend_holes(void)
{
    char buf[4096];
    size_t n = trace_case("place_tls_ctx_lend_holes", buf, sizeof buf);
    TEST_ASSERT_EQUAL_size_t(4, n);
    char want[4096];
    const char *eh = velo_lang_pin_reason_text(VELO_LANG_PIN_ARG_EXTERN_HANDLE);
    snprintf(want, sizeof want,
             "spawn: loop@23: pinned: arg-extern-handle: %s\n"
             "spawn: frees_hop@46: pinned: arg-extern-handle: %s\n"
             "spawn: frees_method@54: pinned: arg-extern-handle: %s\n"
             "spawn: loop2@62: remote-safe (parking child)\n",
             eh, eh, eh);
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* gitea #460: `serve_ready_tls`'s per-connection `spawn _handle_conn_tls`
 * is emitted PLACED (it borrows the context its loop owns), as are the
 * `max_open` guard `_handle_open_tls` and its own spawn (gitea #1957);
 * main's own spawn of the server, which the context is MOVED into, stays
 * plain. */
static void
test_serve_tls_handlers_placed(void)
{
    int placed = 0;
    int plain = 0;
    bool inc = false;
    count_emitted_spawns("place_serve_tls_handlers_placed", &placed, &plain,
                         &inc);
    TEST_ASSERT_EQUAL_INT(3, placed);
    TEST_ASSERT_EQUAL_INT(1, plain);
    TEST_ASSERT_TRUE(inc);
}

static void
test_predicate_direct(void)
{
    velo_lang_pin_reason_t why = VELO_LANG_PIN_USER_SPAWN;
    /* A NULL / non-spawn node is the conservative PINNED answer. */
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PLACE_PINNED,
                          velo_lang_spawn_placement(NULL, &why));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PIN_NOT_A_SPAWN, why);
    TEST_ASSERT_EQUAL_STRING("not-a-spawn", velo_lang_pin_reason_id(why));
    TEST_ASSERT_EQUAL_STRING("user-spawn",
                             velo_lang_pin_reason_id(VELO_LANG_PIN_USER_SPAWN));
    TEST_ASSERT_EQUAL_STRING("none",
                             velo_lang_pin_reason_id(VELO_LANG_PIN_NONE));
    TEST_ASSERT_NOT_NULL(velo_lang_pin_reason_text(VELO_LANG_PIN_USER_SPAWN));
    /* A spawn node the recording check's pass never stamped is PINNED
     * (`unchecked`): the conservative answer for a check without types. */
    velo_ast_node_t bare;
    memset(&bare, 0, sizeof bare);
    bare.kind = VELO_AST_SPAWN;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PLACE_PINNED,
                          velo_lang_spawn_placement(&bare, &why));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PIN_UNCHECKED, why);
    TEST_ASSERT_EQUAL_STRING("unchecked", velo_lang_pin_reason_id(why));
    /* ...and a stamped one answers its stamp, remote-safe on NONE. */
    bare.placement_checked = true;
    bare.pin_reason = (uint8_t)VELO_LANG_PIN_NONE;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PLACE_REMOTE_SAFE,
                          velo_lang_spawn_placement(&bare, &why));
    bare.pin_reason = (uint8_t)VELO_LANG_PIN_BODY_CHAN_RECV;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PLACE_PINNED,
                          velo_lang_spawn_placement(&bare, &why));
    TEST_ASSERT_EQUAL_STRING("body-chan-recv", velo_lang_pin_reason_id(why));
    /* A retired row still pins by its stamp (nothing stamps it any more;
     * the table keeps it so no id renumbers). */
    bare.pin_reason = (uint8_t)VELO_LANG_PIN_BODY_CHAN;
    TEST_ASSERT_EQUAL_INT(VELO_LANG_PLACE_PINNED,
                          velo_lang_spawn_placement(&bare, &why));
    TEST_ASSERT_EQUAL_STRING("body-chan", velo_lang_pin_reason_id(why));
    /* Every row of the table has an id and a text. */
    for (int r = 0; r < (int)VELO_LANG_PIN_REASON_COUNT; r++) {
        TEST_ASSERT_TRUE(strcmp("unknown", velo_lang_pin_reason_id((
                                               velo_lang_pin_reason_t)r)) != 0);
    }
    /* The trace is NULL-safe. */
    TEST_ASSERT_EQUAL_size_t(0, velo_lang_placement_trace(NULL, 0, stdout));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pfor_child_is_remote_safe);
    RUN_TEST(test_pfor_chan_capture_takes_the_walk);
    RUN_TEST(test_user_spawn_is_parking);
    RUN_TEST(test_pinned_rules_each_named);
    RUN_TEST(test_request_channel_verbs);
    RUN_TEST(test_chan_handle_element_pins);
    RUN_TEST(test_shared_collection_args_remote_safe);
    RUN_TEST(test_float_field_is_remote_safe);
    RUN_TEST(test_optional_scalar_is_remote_safe);
    RUN_TEST(test_predicate_direct);
    RUN_TEST(test_compiled_spawn_operand_carries_the_remote_bit);
    RUN_TEST(test_emitted_spawn_places_the_remote_safe_sites);
    RUN_TEST(test_ws_handle_conn_stays_placed);
    RUN_TEST(test_accept_loops_stay_placed);
    RUN_TEST(test_spawn_arg_fault_edge_precedes_the_enqueue);
    RUN_TEST(test_tls_ctx_borrow);
    RUN_TEST(test_tls_ctx_borrow_holes);
    RUN_TEST(test_tls_ctx_lend_holes);
    RUN_TEST(test_serve_tls_handlers_placed);
    RUN_TEST(test_spawn_borrow_pins);
    return UNITY_END();
}
