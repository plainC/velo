/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sync_calls_http.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Native sync calls (struct and container arguments), `match` subjects,
 * Domain deadlines, the native HTTP server (parse, serve, chunked,
 * keep-alive), protocol dispatch and fallible tuples.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

#if VELO_CG_RUNS

/* The spawn-arg SNAPSHOT COPY's teeth live in the emitted C, not the parity
 * value: a tuple is by value and the parent's arena outlives the child, so
 * no admitted program today OBSERVES an alias — deleting the copy still
 * prints the right answer. The copy is still the contract (a child holding
 * a pointer into the parent's arena breaks the arena's single-owner rule,
 * and it is what lets the escape gate widen later), so pin its PRESENCE:
 * the region-arena copy call must appear, the bare alias must not. */
static void
test_codegen_tuple_spawn_copy_emitted(void)
{
    static const char *src = "\"\"\"m\"\"\"\n"
                             "task child(t: Tuple[int, str]) -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    return t[0] + len(t[1])\n"
                             "task main() -> int:\n    \"\"\"d\"\"\"\n"
                             "    u: Tuple[int, str] = (4, \"ab\")\n"
                             "    mut r: int = 0\n"
                             "    with Domain() as d:\n"
                             "        f = spawn child(u) inside d\n"
                             "        r = await f\n"
                             "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, sink, NULL));
    long sz = 0;
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_END));
    sz = ftell(sink);
    TEST_ASSERT_TRUE(sz > 0);
    TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
    char *text = malloc((size_t)sz + 1);
    TEST_ASSERT_NOT_NULL(text);
    TEST_ASSERT_EQUAL_size_t((size_t)sz, fread(text, 1, (size_t)sz, sink));
    text[sz] = '\0';
    fclose(sink);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cgtup2_i64_str___I___copy(velo_region_arena("),
        "the spawn arg must snapshot through the per-shape copy");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo__ch->t = u;"),
                             "the bare alias must not survive");
    free(text);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

static void
test_codegen_tuple_select_loop_native(void)
{
    assert_codegen("native_tuple_select_loop");
}

static void
test_codegen_tuple_await_reassign_native(void)
{
    assert_codegen("native_tuple_await_reassign");
}

static void
test_codegen_chan_byref_tuple(void)
{
    assert_codegen("chan_byref_tuple");
}

static void
test_codegen_chan_byref_tuple_undelivered(void)
{
    assert_codegen("chan_byref_tuple_undelivered");
}

/* gitea #91: a user task named `send`, shaped exactly like the channel
 * builtin's (Chan[int], int) call, must run ITS OWN body natively rather
 * than being silently substituted with the builtin channel send. Absolute
 * value, not just parity: a shared-C-core wrong answer both backends agree
 * on would pass a parity-only check. */
static void
test_codegen_chan_shadow_send(void)
{
    assert_codegen_value("chan_shadow_send", 5007);
}

/* gitea #91: a user task named `Chan`, shaped exactly like the bounded-mint
 * builtin's (`Chan(N)`) call, bound via a LET (exercising
 * codegen_gate_spawn.c's stmt_chan_mint_name too, not only the
 * expression-lowering arm). */
static void
test_codegen_chan_shadow_chan_ctor(void)
{
    assert_codegen_value("chan_shadow_chan_ctor", 45);
}

/* gitea #91: a user task named `recv` coexists with the REAL, unshadowed
 * `Chan()`/`send()` builtins in the same program -- the per-call-site
 * disambiguation proof (the checker's call-node `aux`, not a whole-program
 * flag, is what the fix reads). */
static void
test_codegen_chan_shadow_recv_coexists(void)
{
    assert_codegen_value("chan_shadow_recv_coexists", 4242);
}

static void
test_codegen_tuple_unpack_native(void)
{
    assert_codegen("native_tuple_unpack");
}

static void
test_codegen_for_kv_dict_native(void)
{
    assert_codegen("native_for_kv_dict");
}

static void
test_codegen_for_seq_unpack_native(void)
{
    assert_codegen("native_for_seq_unpack");
}

static void
test_codegen_str_case_ascii_tables(void)
{
    assert_codegen("native_str_case_ascii_tables");
}

static void
test_codegen_char_match_native(void)
{
    assert_codegen("native_char_match");
}

static void
test_codegen_str_join_native(void)
{
    assert_codegen("native_str_join");
}

/* gitea #55 S2/DEC-HTTP-8: s.split(sep) / s.splitlines() natively, in every
 * block context the checklist calls for (a plain task body, a struct method
 * body, a `with Domain()` body) and the empty-separator FAULT decided like
 * sock_read's bad `max` (a runtime error for a non-literal empty sep, a
 * compile error for a literal one — the compile-error half is pinned in
 * test_lang_typecheck.c's error_split_empty_literal_sep). */
static void
test_codegen_split_basic_native(void)
{
    assert_codegen("native_split_basic");
}

static void
test_codegen_split_dynamic_empty_sep_faults_native(void)
{
    assert_codegen("native_split_dynamic_empty_sep_faults");
}

static void
test_codegen_splitlines_basic_native(void)
{
    assert_codegen("native_splitlines_basic");
}

static void
test_codegen_split_in_struct_method_native(void)
{
    assert_codegen("native_split_in_struct_method");
}

static void
test_codegen_split_in_domain_native(void)
{
    assert_codegen("native_split_in_domain");
}

/* gitea #55 S3: http.parse_request over hand-written raw request strings,
 * both backends. Every case is a plain synchronous call (no spawn/await),
 * so none of it hits the boundary-crossing gap http.velo's module
 * docstring records for read_request.
 *
 * LOADED, not assert_codegen: every case `import http` (dotted access,
 * matching json's own cases' style) — module_lookup resolves a DOTTED
 * import off the merged program's own IMPORT nodes (`imp->import_from`),
 * which only the real loader stamps; the plain velo_lexer_run+velo_parse
 * path assert_codegen_in_group uses resolves NO module at all (see its own
 * "the direct parse harness resolves no module" comment above). http has
 * no `@extern`, so assert_codegen_loaded_pure (not the FFI-gated
 * assert_codegen_loaded) is the right sibling — the same one every
 * `import json` case in this file uses.
 *
 * EACH ALSO GETS assert_case_vm_int, NOT JUST assert_codegen_loaded_pure:
 * http.velo is PURE velo, parsed once and compiled independently by both
 * backends from the SAME shared AST, so a bug in the PARSER'S OWN LOGIC
 * (the wrong-lowercasing / off-by-one-body-slice class this slice's own
 * teeth-check plants) makes both backends compute the IDENTICAL wrong
 * answer — parity alone would report that as a PASS. The absolute-value
 * pin is what actually has teeth against that class, the same reasoning
 * `refine_case_vm_result`'s section header ("gitea #44 slice 2", above
 * test_codegen_refine_pattern in test_lang_codegen_macros_refine.c) and every
 * `import json` case's paired assert_case_vm_int already establish here. */
static void
test_codegen_http_parse_get_two_headers_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_get_two_headers");
    assert_case_vm_int("native_http_parse_get_two_headers", 348200);
}

static void
test_codegen_http_parse_post_content_length_body_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_post_content_length_body");
    assert_case_vm_int("native_http_parse_post_content_length_body", 111114);
}

static void
test_codegen_http_parse_missing_version_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_missing_version");
    assert_case_vm_int("native_http_parse_missing_version", 400);
}

static void
test_codegen_http_parse_bad_http_version_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_bad_http_version");
    /* gitea #308: a well-formed-but-unsupported version is 505, not 400. */
    assert_case_vm_int("native_http_parse_bad_http_version", 505);
}

static void
test_codegen_http_parse_malformed_http_version_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_malformed_http_version");
    assert_case_vm_int("native_http_parse_malformed_http_version", 400400400);
}

static void
test_codegen_http_parse_header_no_colon_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_header_no_colon");
    assert_case_vm_int("native_http_parse_header_no_colon", 400);
}

static void
test_codegen_http_parse_bad_content_length_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_bad_content_length");
    assert_case_vm_int("native_http_parse_bad_content_length", 400400);
}

static void
test_codegen_http_parse_incomplete_body_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_incomplete_body");
    assert_case_vm_int("native_http_parse_incomplete_body", 1007007);
}

/* HttpError.pos: the offset of what failed (gitea #1133). */
static void
test_codegen_http_parse_error_pos_native(void)
{
    assert_codegen_loaded_pure_out(
        "native_http_parse_error_pos",
        "400 25 header line missing ':'\n"
        "505 6 HTTP version not supported: HTTP/2.0\n"
        "400 14 missing Host header\n"
        "400 25 duplicate Host header\n"
        "400 56 invalid chunk size\n"
        "414 4 request-target too long\n"
        "400 26 invalid Content-Length\n"
        "400 61 malformed chunk terminator\n"
        "417 25 unsupported expectation\n"
        "incomplete no blank line after the headers yet\n");
}

static void
test_codegen_http_parse_oversize_header_block_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_oversize_header_block");
    /* gitea #308: a 431 (Request Header Fields Too Large), not a 413 --
     * 413 is for an oversize BODY, which this never was. */
    assert_case_vm_int("native_http_parse_oversize_header_block", 431);
}

static void
test_codegen_http_parse_request_target_at_limit_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_request_target_at_limit");
    assert_case_vm_int("native_http_parse_request_target_at_limit", 2048);
}

static void
test_codegen_http_parse_request_target_too_long_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_request_target_too_long");
    assert_case_vm_int("native_http_parse_request_target_too_long", 414);
}

/* read_request's Request ! HttpError RESULT crosses a spawn/await boundary
 * fine as of gitea #107 (see the native_fallible_struct_* cases below), and
 * its `s: Socket` PARAMETER now crosses a spawn too (gitea #110: a Socket is
 * MOVED into the spawned child, so the checker's move rule + the emitter's
 * pool-slot transfer replace the old blanket exclusion) -- so this PROMOTES
 * from the old VM-only test_codegen_http_read_request_loopback_vm to an
 * ordinary native pin: assert_codegen_loaded_pure proves native == VM over
 * the real loopback socket (split across two writes, G2/G6), and
 * assert_case_vm_int is the absolute half parity alone cannot give (an
 * identically-wrong answer on both backends would still "agree"). */
static void
test_codegen_http_read_request_loopback_native(void)
{
    assert_codegen_loaded_pure("native_http_read_request_loopback");
    assert_case_vm_int("native_http_read_request_loopback", 1);
}

/* gitea #193: sock_read(s, n, timeout=<duration>) -- a deadline park on an fd,
 * in both backends (docs/http-server-design.md's S1b-AS-LANDED section). Pins
 * (a)-(e) of the issue's own checklist; none of these five import a module,
 * so assert_codegen_value (no loader) is the right shape. */
static void
test_codegen_sock_read_timeout_completes_before_deadline(void)
{
    assert_codegen_value("native_sock_read_timeout_completes_before_deadline",
                         1);
}

static void
test_codegen_sock_read_timeout_fires_bounded(void)
{
    assert_codegen_value("native_sock_read_timeout_fires_bounded", 1);
}

static void
test_codegen_sock_read_timeout_isolate_siblings_unaffected(void)
{
    assert_codegen_value("native_sock_read_timeout_isolate_siblings_unaffected",
                         1);
}

static void
test_codegen_sock_read_timeout_cancel_not_timeout(void)
{
    assert_codegen_value("native_sock_read_timeout_cancel_not_timeout", 1);
}

/* gitea #193 pin (e): `http.serve` closes G6/G9 end to end. IMPORTS `http`,
 * so this is the loader shape (assert_codegen_loaded_pure +
 * assert_case_vm_int), matching test_codegen_http_read_request_loopback_native
 * just above. */
static void
test_codegen_http_serve_slow_client_408_then_healthy(void)
{
    assert_codegen_loaded_pure(
        "native_http_serve_slow_client_408_then_healthy");
    assert_case_vm_int("native_http_serve_slow_client_408_then_healthy", 1);
}

/* gitea #306: sock_write(s, data, timeout=<duration>) -- the write twin of
 * #193's sock_read timeout above. Pins (a)-(e) mirror #193's own five one for
 * one; none of these five import a module, so assert_codegen_value (no
 * loader) is the right shape, same as the read side. */
static void
test_codegen_sock_write_timeout_completes_before_deadline(void)
{
    assert_codegen_value("native_sock_write_timeout_completes_before_deadline",
                         1);
}

static void
test_codegen_sock_write_timeout_fires_bounded(void)
{
    assert_codegen_value("native_sock_write_timeout_fires_bounded", 1);
}

static void
test_codegen_sock_write_timeout_isolate_siblings_unaffected(void)
{
    assert_codegen_value(
        "native_sock_write_timeout_isolate_siblings_unaffected", 1);
}

static void
test_codegen_sock_write_timeout_cancel_not_timeout(void)
{
    assert_codegen_value("native_sock_write_timeout_cancel_not_timeout", 1);
}

/* gitea #306 pin (e): `http.serve` closes G6/G9's WRITE half end to end.
 * IMPORTS `http`, so this is the loader shape, matching
 * test_codegen_http_serve_slow_client_408_then_healthy just above. */
static void
test_codegen_http_serve_slow_write_client_closed_then_healthy(void)
{
    assert_codegen_loaded_pure(
        "native_http_serve_slow_write_client_closed_then_healthy");
    assert_case_vm_int(
        "native_http_serve_slow_write_client_closed_then_healthy", 1);
}

/* http.velo's response writer (gitea #55 S4). Every one of these asserts the
 * EXACT serialized wire bytes by comparing a hand-computed `want` string
 * against `serialize_response`'s output INSIDE the .velo case itself (`got ==
 * want`, returning 1/0) — the strongest form of an exact-bytes pin available
 * here, and it needs no C-side string-comparison helper the way
 * assert_case_vm_int's int checksums do. assert_codegen_loaded_pure still
 * gives native==VM parity; assert_case_vm_int(name, 1) is the absolute pin
 * parity alone cannot give (the identical reasoning the S3 comment above
 * already gives for http's shared-AST class of bug). */
static void
test_codegen_http_response_200_with_header_native(void)
{
    assert_codegen_loaded_pure("native_http_response_200_with_header");
    assert_case_vm_int("native_http_response_200_with_header", 1);
}

static void
test_codegen_http_response_204_empty_body_native(void)
{
    assert_codegen_loaded_pure("native_http_response_204_empty_body");
    assert_case_vm_int("native_http_response_204_empty_body", 1);
}

static void
test_codegen_http_response_error_404_native(void)
{
    assert_codegen_loaded_pure("native_http_response_error_404");
    assert_case_vm_int("native_http_response_error_404", 1);
}

static void
test_codegen_http_response_content_length_replaced_native(void)
{
    assert_codegen_loaded_pure("native_http_response_content_length_replaced");
    assert_case_vm_int("native_http_response_content_length_replaced", 1);
}

static void
test_codegen_http_response_set_header_replace_vs_append_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_response_set_header_replace_vs_append");
    assert_case_vm_int("native_http_response_set_header_replace_vs_append", 1);
}

static void
test_codegen_http_response_unknown_status_reason_native(void)
{
    assert_codegen_loaded_pure("native_http_response_unknown_status_reason");
    assert_case_vm_int("native_http_response_unknown_status_reason", 1);
}

/* No assert_case_vm_int here: a fault ends the run before any int could be
 * returned — assert_codegen_loaded_pure's own "E\n"-vs-"E\n" comparison
 * (both backends run to the SAME fault, json_wrong_kind_faults' own pattern)
 * is the whole pin. */
static void
test_codegen_http_response_status_out_of_range_faults_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_response_status_out_of_range_faults");
}

/* write_response's OK half is a plain `int`, so — unlike read_request's own
 * loopback (VM-only, above) — this crosses the spawn/await boundary with NO
 * restriction and gets the ordinary native pin. */
static void
test_codegen_http_response_write_loopback_native(void)
{
    assert_codegen_loaded_pure("native_http_response_write_loopback");
    assert_case_vm_int("native_http_response_write_loopback", 1);
}

/* Review finding: serialize_response's own content-length/connection DROP
 * check compared h.name against lowercase literals WITHOUT lowercasing
 * h.name, so a hand-built Response with a mixed-case header of either name
 * emitted a DUPLICATE alongside the one this function adds itself — exactly
 * the "replaced, never duplicated" contract (DEC-HTTP-5) the module
 * docstring already claimed for a hand-built Response. */
static void
test_codegen_http_response_mixed_case_headers_replaced_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_response_mixed_case_headers_replaced");
    assert_case_vm_int("native_http_response_mixed_case_headers_replaced", 1);
}

/* Review finding: no CRLF/header-injection guard meant
 * response_set_header(r, "X-Evil", "abc\r\nX-Injected: yes") rendered as TWO
 * header lines (classic response splitting). assert_codegen_loaded_pure
 * ALONE is not enough here, unlike most *_faults pins in this file: main's
 * own body has nothing AFTER the guarded call, so if the guard were ever
 * silently dropped from the SHARED .velo source both backends read, both
 * would agree on the same non-faulting `return 0` and parity would still
 * report a clean match — measured directly (a `pass`-body neutering of
 * _check_header_safe left this case GREEN under assert_codegen_loaded_pure
 * alone). assert_case_vm_fails is the same fix
 * test_codegen_iter_file_read_error_faults_native already uses for the
 * identical class ("a fault swallowed identically on both backends still
 * diffs clean") — it is the absolute half that actually has teeth here. */
static void
test_codegen_http_response_header_value_crlf_faults_native(void)
{
    assert_codegen_loaded_pure("native_http_response_header_value_crlf_faults");
    assert_case_vm_fails("native_http_response_header_value_crlf_faults");
}

/* Same finding, the NAME-injection shape. */
static void
test_codegen_http_response_header_name_crlf_faults_native(void)
{
    assert_codegen_loaded_pure("native_http_response_header_name_crlf_faults");
    assert_case_vm_fails("native_http_response_header_name_crlf_faults");
}

/* gitea #107: a fallible task's struct OK half crossing a spawn/await, a
 * sync-call-to-async, and a `select` -- see the cases' own docstrings in
 * codegen.velo for the full argument, including the two pre-existing
 * TRYPROP/async-return gaps the fence-lift found and fixed alongside the
 * struct-ok-half widening itself. */
static void
test_codegen_fallible_struct_spawn_await_ok(void)
{
    assert_codegen_loaded_pure("native_fallible_struct_spawn_await_ok");
}
static void
test_codegen_fallible_struct_spawn_await_err(void)
{
    assert_codegen_loaded_pure("native_fallible_struct_spawn_await_err");
}
static void
test_codegen_fallible_struct_sync_call_to_async_ok(void)
{
    assert_codegen_loaded_pure("native_fallible_struct_sync_call_to_async_ok");
}
static void
test_codegen_fallible_struct_sync_call_to_async_err(void)
{
    assert_codegen_loaded_pure("native_fallible_struct_sync_call_to_async_err");
}
static void
test_codegen_fallible_struct_boundary_copy(void)
{
    assert_codegen("native_fallible_struct_boundary_copy");
}
static void
test_codegen_fallible_struct_nonparking_spawn(void)
{
    assert_codegen("native_fallible_struct_nonparking_spawn");
}
static void
test_codegen_fallible_struct_select(void)
{
    assert_codegen("native_fallible_struct_select");
}

/* gitea #254: a fallible task returning a heterogeneous TUPLE -- the
 * companion widening to #107's struct-ok-half crossing above. See the
 * cases' own leading comment in codegen.velo for the full root-cause
 * argument (ctype_of_type's missing CT_TUPLE arm, ct_token_buf/emit_ct_token's
 * split buffered/streamed namers, eu_cname_buf's whitelist, the tuple
 * per-shape `_copy` helper's new STRUCT-position deep copy, and
 * eu_emits_same_typedef's new CT_TUPLE arm) and the two genuinely
 * pre-existing gaps the fence-lift found along the way (a struct-in-tuple
 * boundary UAF #107 had quietly opened, and a typedef-name collision
 * between two differently-shaped tuple ok halves). assert_codegen_value,
 * not the plain differential: a shared-wrong-answer class is exactly what
 * this fix's own two findings were. */
static void
test_codegen_fallible_tuple_sync_ok(void)
{
    assert_codegen_value("native_fallible_tuple_sync_ok", 303);
}
static void
test_codegen_fallible_tuple_sync_err(void)
{
    assert_codegen_value("native_fallible_tuple_sync_err", 9);
}
static void
test_codegen_fallible_tuple_spawn_await_ok(void)
{
    assert_codegen_value("native_fallible_tuple_spawn_await_ok", 303);
}
static void
test_codegen_fallible_tuple_spawn_await_err(void)
{
    assert_codegen_value("native_fallible_tuple_spawn_await_err", 9);
}
static void
test_codegen_fallible_tuple_sync_call_to_async_ok(void)
{
    assert_codegen_value("native_fallible_tuple_sync_call_to_async_ok", 303);
}
static void
test_codegen_fallible_tuple_sync_call_to_async_err(void)
{
    assert_codegen_value("native_fallible_tuple_sync_call_to_async_err", 9);
}
static void
test_codegen_fallible_tuple_struct_ok_half(void)
{
    assert_codegen_value("native_fallible_tuple_struct_ok_half", 308);
}
static void
test_codegen_fallible_tuple_struct_ok_half_err(void)
{
    assert_codegen_value("native_fallible_tuple_struct_ok_half_err", 9);
}
/* The genuinely pre-existing latent gap (no error union involved at all):
 * gitea #107 taught ct_token_buf a struct token so a fallible struct-ok-half
 * could name its own eu typedef, and tup_cname_buf shares that exact table
 * for a TUPLE POSITION -- so a plain, non-fallible `-> Tuple[Struct, int]`
 * task's spawn/await crossing was already nameable from that commit onward,
 * with no matching deep copy in the tuple's own `_copy` helper: a live
 * heap-use-after-free, ASan-measured (a plain differential does not see
 * it -- the freed child arena's bytes happened to still read right). */
static void
test_codegen_tuple_struct_boundary_copy(void)
{
    assert_codegen_value("native_tuple_struct_boundary_copy", 86);
}
static void
test_codegen_fallible_tuple_method(void)
{
    assert_codegen_value("native_fallible_tuple_method", 303);
}
/* A tuple ok half holding a CONTAINER position: it used to decline (the
 * tuple-position whitelist had no container); since gitea #686 a
 * leaf-element container position is native, so the sync `T ! E` lowers and
 * both backends print the shared list. */
static void
test_codegen_fallible_tuple_container_ok_half_lowers(void)
{
    assert_codegen_out("native_fallible_tuple_container_ok_half_lowers",
                       "[[3, 4], 3]\n");
}

/* gitea #254 review, Blocker 1: the tuple `_copy` helper's new struct-
 * position deep copy used to be emitted unconditionally, calling a
 * velo_cguser_<S>___I___copy nothing defines for a struct that is a legal
 * IN-TASK tuple position but not boundary-copyable -- a hard compile
 * error even though no crossing ever reaches it. Fixed with
 * tuple_pos_struct_copy_emitted. */
static void
test_codegen_tuple_struct_pos_not_boundary_copyable_lowers(void)
{
    assert_codegen_value("native_tuple_struct_pos_not_boundary_copyable_lowers",
                         21);
}
/* gitea #254 review, Blocker 2: a tuple crossing with two or more
 * aliasable (struct/sum/protocol) positions reaching a SHARED object used
 * to give each position its own independent deep copy, silently
 * diverging from the VM's shared object. Fixed by declining the crossing
 * outright (tuple_crosses_boundary_ok) -- pinned for both the fallible
 * and bare forms, since the bare one is the pre-existing (gitea #107)
 * shape this same fix's own struct-copy change turned from a
 * use-after-free into this divergence. */
static void
test_codegen_fallible_tuple_aliasing_declines(void)
{
    assert_codegen_declines("native_fallible_tuple_aliasing_declines", 77);
}
static void
test_codegen_tuple_aliasing_declines(void)
{
    assert_codegen_declines("native_tuple_aliasing_declines", 77);
}
static void
test_codegen_spawn_arg_tuple_aliasing_declines(void)
{
    assert_codegen_declines("native_spawn_arg_tuple_aliasing_declines", 77);
}

/* gitea #110: the REAL HTTP-S5 shape -- one long-lived Domain, a `while`
 * accept loop, a bare `spawn handle(c) inside d` per connection (joined
 * implicitly at Domain close). Also exercises the review Should-fix:
 * domain_branch_ok's missing socket-park LET/ASSIGN arm (mirroring
 * async_branch_ok's), without which `accept` directly inside a `with
 * Domain()` body declined. */
static void
test_codegen_socket_move_accept_loop(void)
{
    assert_codegen("native_socket_move_accept_loop");
}

/* gitea #110: the transfer happens EAGERLY at the spawn statement, so a
 * child's socket stays live and independently owned for as long as the
 * child needs it, however long the PARENT takes to get around to awaiting
 * it (or whatever else the parent does meanwhile). */
static void
test_codegen_socket_move_child_outlives_parent_statement(void)
{
    assert_codegen("native_socket_move_child_outlives_parent_statement");
}

/* gitea #110: the symmetric File rule -- a spawned writer adopts an open
 * write handle and its own teardown closes (and flushes) it. */
static void
test_codegen_file_move_spawn_writer(void)
{
    assert_codegen("native_file_move_spawn_writer");
    /* Temp file written into the CWD by the .velo program itself (gitea
     * #149; the language has no file-delete builtin). */
    (void)remove("native_file_move_spawn_writer_report.txt");
}

/* gitea #55 S5: the accept-loop server driver (`http.serve`/
 * `http.Handler`) -- see the cases' own docstrings in codegen.velo for the
 * full argument. All five are real TCP loopback round trips, so
 * assert_codegen_loaded_pure (native == VM, the real loader) is paired with
 * assert_case_vm_int (the absolute pin parity alone cannot give, S3/S4's
 * own reasoning about http's shared-AST class of bug). */
static void
test_codegen_http_serve_dispatch_200_404_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_dispatch_200_404");
    assert_case_vm_int("native_http_serve_dispatch_200_404", 33);
}
static void
test_codegen_http_serve_malformed_400_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_malformed_400");
    assert_case_vm_int("native_http_serve_malformed_400", 11);
}
static void
test_codegen_http_serve_oversize_431_native(void)
{
    /* gitea #308: renamed from native_http_serve_oversize_413 -- an
     * oversize header block is now answered 431, not 413. */
    assert_codegen_loaded_pure("native_http_serve_oversize_431");
    assert_case_vm_int("native_http_serve_oversize_431", 11);
}
/* gitea #255: an error-then-close response (431, gitea #308; was 413) must
 * survive as a clean FIN, never a TCP RST that can discard it before the
 * client ever reads it -- sock_shutdown_write + a bounded drain ahead of
 * close(). */
static void
test_codegen_http_error_close_no_rst_native(void)
{
    assert_codegen_loaded_pure("native_http_error_close_no_rst");
    assert_case_vm_int("native_http_error_close_no_rst", 11);
}
static void
test_codegen_http_serve_incomplete_no_hang_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_incomplete_no_hang");
    assert_case_vm_int("native_http_serve_incomplete_no_hang", 11);
}
static void
test_codegen_http_serve_max_conns_closes_listener_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_max_conns_closes_listener");
    assert_case_vm_int("native_http_serve_max_conns_closes_listener", 111);
}
static void
test_codegen_http_serve_ready_signal_native(void)
{
    /* gitea #241: the READINESS signal itself -- serve_ready sends the
     * bound port on the caller's channel exactly once, right after
     * listen() and before the first accept(); this also pins that no
     * second value is ever left queued (the case's own "close(ready)
     * then len(ready)" drained check). */
    assert_codegen_loaded_pure("native_http_serve_ready_signal");
    assert_case_vm_int("native_http_serve_ready_signal", 111);
}

/* gitea #913: several accept loops. The rows hold on a platform without port
 * sharing too (one loop); that each listener exists and runs is
 * http_accept_loops in tests/system/systest/net.py. */
static void
test_codegen_http_accept_loops(void)
{
    assert_codegen_loaded_pure("native_http_serve_accept_loops_stop");
    assert_case_vm_int("native_http_serve_accept_loops_stop", 241);
    assert_codegen_loaded_pure("native_http_serve_accept_loops_plain_serve");
    assert_case_vm_int("native_http_serve_accept_loops_plain_serve", 44);
    assert_codegen_loaded_pure(
        "native_http_serve_accept_loops_max_conns_exact");
    assert_case_vm_int("native_http_serve_accept_loops_max_conns_exact", 33);
    assert_codegen_loaded_pure("native_http_serve_accept_loops_port_in_use");
    assert_case_vm_int("native_http_serve_accept_loops_port_in_use", 15011);
    assert_codegen_loaded_pure("native_listen_shared_port_range_faults");
}

/* gitea #195: HTTP/1.1 keep-alive -- persistent connections over
 * `http.serve`/`_handle_conn`. Every case is a REAL TCP loopback round trip
 * (never a hand-fed string), so assert_codegen_loaded_pure (native == VM)
 * pairs with assert_case_vm_int (the absolute pin parity alone cannot give,
 * the same S3/S4/S5 reasoning about http's shared-AST class of bug). Each
 * case's own docstring in codegen.velo carries the full argument. */
static void
test_codegen_http_keepalive_two_requests_one_conn_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_two_requests_one_conn");
    assert_case_vm_int("native_http_keepalive_two_requests_one_conn", 111);
}
/* gitea #256: a HEAD response carries the real Content-Length but ZERO
 * body bytes -- the writer's job, not the handler's -- so the very next
 * GET on the same keep-alive connection still parses clean. */
static void
test_codegen_http_keepalive_head_then_get_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_head_then_get");
    assert_case_vm_int("native_http_keepalive_head_then_get", 1110);
}
static void
test_codegen_http_keepalive_close_ends_connection_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_close_ends_connection");
    assert_case_vm_int("native_http_keepalive_close_ends_connection", 1111);
}
static void
test_codegen_http_keepalive_http10_closes_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_http10_closes");
    assert_case_vm_int("native_http_keepalive_http10_closes", 111);
}
static void
test_codegen_http_keepalive_pipelined_both_answered_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_pipelined_both_answered");
    assert_case_vm_int("native_http_keepalive_pipelined_both_answered", 11);
}
static void
test_codegen_http_keepalive_idle_closes_silently_native(void)
{
    assert_codegen_loaded_pure("native_http_keepalive_idle_closes_silently");
    assert_case_vm_int("native_http_keepalive_idle_closes_silently", 11);
}
static void
test_codegen_http_keepalive_max_conns_counts_connections_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_keepalive_max_conns_counts_connections");
    assert_case_vm_int("native_http_keepalive_max_conns_counts_connections",
                       211);
}
static void
test_codegen_http_keepalive_handler_close_ends_connection_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_keepalive_handler_close_ends_connection");
    assert_case_vm_int("native_http_keepalive_handler_close_ends_connection",
                       111);
}

/* gitea #195 review (SHOULD-FIX 1): a FAULT on a request AFTER the first of
 * a keep-alive connection stays CONTAINED (gitea #134 CF-S3) -- the new
 * per-connection loop state (`served`, `conn_open`) does not change that.
 * See the case's own docstring in codegen.velo for the full argument and
 * the value's derivation. */
static void
test_codegen_http_keepalive_second_request_fault_is_contained_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_keepalive_second_request_fault_is_contained");
    assert_case_vm_int(
        "native_http_keepalive_second_request_fault_is_contained", 2111);
}

/* gitea #196: HTTP chunked transfer encoding -- decoding a chunked REQUEST
 * body and a streamed (chunked) response writer. Every case is a REAL TCP
 * loopback round trip (never a hand-fed string), so assert_codegen_loaded_
 * pure (native == VM) pairs with assert_case_vm_int (the absolute pin
 * parity alone cannot give). Each case's own docstring in codegen.velo
 * carries the full argument. */
static void
test_codegen_http_chunked_request_round_trip_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_request_round_trip");
    assert_case_vm_int("native_http_chunked_request_round_trip", 11);
}
static void
test_codegen_http_chunked_request_split_across_reads_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_chunked_request_split_across_reads");
    assert_case_vm_int("native_http_chunked_request_split_across_reads", 11);
}
static void
test_codegen_http_chunked_malformed_size_400_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_malformed_size_400");
    assert_case_vm_int("native_http_chunked_malformed_size_400", 11);
}
static void
test_codegen_http_chunked_te_and_cl_400_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_te_and_cl_400");
    assert_case_vm_int("native_http_chunked_te_and_cl_400", 11);
}
static void
test_codegen_http_chunked_unsupported_coding_501_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_unsupported_coding_501");
    assert_case_vm_int("native_http_chunked_unsupported_coding_501", 33);
}
static void
test_codegen_http_chunked_oversize_413_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_oversize_413");
    assert_case_vm_int("native_http_chunked_oversize_413", 11);
}
static void
test_codegen_http_chunked_response_client_decodes_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_response_client_decodes");
    assert_case_vm_int("native_http_chunked_response_client_decodes", 111);
}
static void
test_codegen_http_chunked_pipelined_with_second_request_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_chunked_pipelined_with_second_request");
    assert_case_vm_int("native_http_chunked_pipelined_with_second_request", 11);
}
/* pin (i): the incremental writer trio from a hand-written accept loop;
 * an empty write_chunk("") writes nothing (gitea #196 review S3/S4).
 * RESTORED NATIVE by gitea #329 (was VM-only since gitea #306, under the
 * name http_chunked_writer_trio_vm_only -- see the case's own docstring
 * for the full argument): write_response_chunked's `headers: List[Header]`
 * argument now crosses the sync-call-to-async boundary by COPY, gated on
 * REQ_READ_ONLY (the crossing table's SYNC_ASYNC_ARG /
 * CG_CROSS_CONTAINER cell, codegen_cross.c) instead of declining, so the
 * whole trio lowers again. */
static void
test_codegen_http_chunked_writer_trio_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_writer_trio");
    assert_case_vm_int("native_http_chunked_writer_trio", 11);
}
/* gitea #329 census pin (a): a sync-call-to-async List argument the
 * callee only reads. See the case's own docstring. */
static void
test_codegen_sync_call_container_arg_read_admitted(void)
{
    assert_codegen_value("native_sync_call_container_arg_read_admitted", 6);
}
/* gitea #329 census pin (b): a sync-call-to-async List argument the
 * callee MUTATES. An earlier BORROW draft was a measured heap-use-after-free;
 * the frame borrow (gitea #967 S2) lowers it ASan-clean. */
static void
test_codegen_sync_call_container_arg_write_admitted(void)
{
    assert_codegen_value("borrow_container_arg_write", 4139);
}

/* gitea #502: a body held across a growth that moves its chunk
 * (tests/lang_cases/codegen/43_list_growth.velo). */
static void
test_codegen_list_growth_in_turn(void)
{
    assert_codegen_value("native_list_growth_in_turn", 200050005);
}

static void
test_codegen_list_growth_while_iterating(void)
{
    assert_codegen_value("native_list_growth_while_iterating", 53334);
}

static void
test_codegen_list_growth_in_compound_rhs(void)
{
    assert_codegen_value("native_list_growth_in_compound_rhs", 820003);
}

static void
test_codegen_list_growth_fresh_in_scope(void)
{
    assert_codegen_value("native_list_growth_fresh_in_scope", 129999);
}

static void
test_codegen_list_growth_struct_field(void)
{
    assert_codegen_value("native_list_growth_struct_field", 59999);
}

static void
test_codegen_list_growth_across_parks(void)
{
    assert_codegen_value("native_list_growth_across_parks", 59999);
}

static void
test_codegen_list_growth_in_generator(void)
{
    assert_codegen_value("native_list_growth_in_generator", 87);
}

static void
test_codegen_list_growth_during_render(void)
{
    assert_codegen_value("native_list_growth_during_render", 7);
}

/* gitea #175: reads of a container or Tensor argument, each case mutating the
 * argument after the call (tests/lang_cases/codegen/
 * 42_sync_call_container_reads.velo). */
static void
test_codegen_sync_call_set_args_read_admitted(void)
{
    assert_codegen_value("native_sync_call_set_args_read_admitted", 6020);
}

static void
test_codegen_sync_call_dict_args_read_admitted(void)
{
    assert_codegen_value("native_sync_call_dict_args_read_admitted", 1056);
}

static void
test_codegen_sync_call_list_args_read_admitted(void)
{
    assert_codegen_value("native_sync_call_list_args_read_admitted", 1448);
}

/* A List argument forwarded with an omitted default and by keyword. */
static void
test_codegen_sync_call_list_arg_forward_default(void)
{
    assert_codegen_value("native_sync_call_list_arg_forward_default", 423);
}

/* Keywords out of declaration order: admitted when the bound parameter only
 * reads, declined when it is returned. */
static void
test_codegen_sync_call_list_arg_forward_kw_order(void)
{
    assert_codegen_value("native_sync_call_list_arg_forward_kw_order", 823);
    assert_codegen_gate_declines(
        "native_sync_call_list_arg_forward_kw_alias_declines", 133);
}

static void
test_codegen_sync_call_tensor_args_read_admitted(void)
{
    assert_codegen_value("native_sync_call_tensor_args_read_admitted", 368);
}

static void
test_codegen_sync_call_tensor_view_args_admitted(void)
{
    assert_codegen_value("native_sync_call_tensor_view_args_admitted", 46);
}

static void
test_codegen_sync_call_struct_field_containers_read_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_struct_field_containers_read_admitted", 11);
}

static void
test_codegen_sync_call_container_read_faults(void)
{
    assert_fault_position("native_sync_call_dict_missing_key_faults",
                          "return d[\"zz\"]");
    assert_fault_position("native_sync_call_tensor_oob_faults", "return a[i]");
}

static void
test_codegen_sync_call_captured_arg_declines(void)
{
    assert_codegen_declines("native_sync_call_list_captured_declines", 51);
    assert_codegen_declines("native_sync_call_dict_captured_declines", 51);
    assert_codegen_declines("native_sync_call_tensor_captured_declines", 51);
    assert_codegen_declines("native_sync_call_struct_field_captured_declines",
                            51);
}

static void
test_codegen_sync_call_container_alias_declines(void)
{
    assert_codegen_declines(
        "native_sync_call_container_loopvar_stored_declines", 1);
    assert_codegen_declines("native_sync_call_tensor_view_alias_declines", 6);
    assert_codegen_declines("native_sync_call_mut_tensor_write_declines", 7);
    /* A written Dict argument borrows in the caller's frame (gitea #967
     * S2); an Array/Tensor one still declines. */
    assert_codegen_value("borrow_container_dict_get_alias", 1);
    assert_codegen_value("borrow_container_mut_dict_augmented", 2);
}

static void
test_codegen_sync_call_loop_var_outlives_loop_declines(void)
{
    assert_codegen_declines("native_sync_call_loop_var_outlives_nested", 2);
    assert_codegen_declines("native_sync_call_loop_var_outlives_struct", 9);
    assert_codegen_declines("native_sync_call_loop_var_outlives_lambda", 3);
    assert_codegen_declines("native_sync_call_loop_var_outlives_forward", 2);
    assert_codegen_declines("native_sync_call_loop_var_outlives_receiver", 2);
    assert_codegen_declines("native_sync_call_loop_var_outlives_bare_binding",
                            2);
}

static void
test_codegen_sync_call_dict_loop_value(void)
{
    assert_codegen_declines("native_sync_call_dict_loop_value_list_declines",
                            2);
    assert_codegen_declines("native_sync_call_dict_loop_value_struct_declines",
                            9);
    assert_codegen_declines("native_sync_call_dict_loop_value_lambda_declines",
                            3);
    assert_codegen_value("native_sync_call_dict_loop_value_admitted", 3);
}

static void
test_codegen_sync_call_sibling_loops_admitted(void)
{
    assert_codegen_value("native_sync_call_sibling_loops_admitted", 12);
}

/* gitea #329 census pin (c): a sync-call-to-async List argument forwarded
 * BARE into a further ORDINARY spawn -- safe (the grandchild's own spawn
 * deep-copies), not declined. See the case's own docstring. */
static void
test_codegen_sync_call_container_arg_forward_spawn_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_container_arg_forward_spawn_admitted", 44);
}
/* gitea #306 review Should-fix S3: NATIVE coverage for write_chunk/
 * write_chunk_end ALONE, added back when the trio above was demoted (see
 * its own docstring) and kept even after gitea #329 restored it: a
 * DIFFERENT shape (no container argument at all). ALSO pins review
 * Blocker B1's fix in the shipped consumer (write_chunk's own frame: str =
 * _chunk_frame(data) bind). */
static void
test_codegen_http_write_chunk_trio_native(void)
{
    assert_codegen_loaded_pure("native_http_write_chunk_trio");
    assert_case_vm_int("native_http_write_chunk_trio", 11);
}
/* gitea #363: binary (bytes) HTTP bodies. serialize_response_bytes renders
 * both kinds of Response byte-exactly (10 exact checks); serialize_response
 * FAULTS on a binary one (both backends reach the same fault -- the whole
 * pin, as in the status-out-of-range case); the server echoes NUL/0xff
 * bodies over ONE keep-alive connection and streams a binary chunked reply
 * (srv_n*100 + 6 checks); write_chunk_bytes frames binary chunks from a
 * hand-written accept loop, and the public write_response sends a binary
 * Response (exact byte counts, exact bodies). */
static void
test_codegen_http_bytes_serialize_native(void)
{
    assert_codegen_loaded_pure("native_http_bytes_serialize");
    assert_case_vm_int("native_http_bytes_serialize", 10);
}

static void
test_codegen_http_bytes_serialize_str_faults_native(void)
{
    assert_codegen_loaded_pure("native_http_bytes_serialize_str_faults");
    assert_case_vm_fails("native_http_bytes_serialize_str_faults");
}

static void
test_codegen_http_bytes_keepalive_echo_native(void)
{
    assert_codegen_loaded_pure("native_http_bytes_keepalive_echo");
    assert_case_vm_int("native_http_bytes_keepalive_echo", 106);
}

static void
test_codegen_http_bytes_write_chunk_native(void)
{
    assert_codegen_loaded_pure("native_http_bytes_write_chunk");
    assert_case_vm_int("native_http_bytes_write_chunk", 111);
}

/* gitea #257: a response_source body is PULLED by the server's connection
 * task and written chunk by chunk (docs/http-server-design.md section 12).
 * incremental: the source gates chunk N+1 on the client having READ chunk
 * N, so a buffering writer would starve the client (srv_n*1000 + 111);
 * disconnect: an endless source stops being pulled once the client hangs
 * up and serve returns (1111); backpressure: a client that never reads
 * bounds the pulls by the socket buffers and write_timeout ends the stream
 * (1111); head/keep-alive/bytes: a HEAD never pulls, a GET and the binary
 * twin stream exact frames over one connection (1015); serialize_response
 * FAULTS on a sourced response. chan_field_read pins the gate widening the
 * gated source needed: a Chan FIELD passed to len/send is a READ for the
 * sync-call-to-async receiver and struct-argument walkers. */
static void
test_codegen_http_source_incremental_native(void)
{
    assert_codegen_loaded_pure("native_http_source_incremental");
    assert_case_vm_int("native_http_source_incremental", 1111);
}

/* gitea #485: streamed/pulled bodies to an HTTP/1.0 client are
 * close-delimited (no chunk framing, no keep-alive); HTTP/1.1 still chunks. */
static void
test_codegen_http10_streamed_close_delimited_native(void)
{
    assert_codegen_loaded_pure("native_http10_streamed_close_delimited");
    assert_case_vm_int("native_http10_streamed_close_delimited", 6006);
}

static void
test_codegen_http_source_disconnect_stops_pulls_native(void)
{
    assert_codegen_loaded_pure("native_http_source_disconnect_stops_pulls");
    assert_case_vm_int("native_http_source_disconnect_stops_pulls", 1111);
}

static void
test_codegen_http_source_backpressure_stalled_reader_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_source_backpressure_stalled_reader");
    assert_case_vm_int("native_http_source_backpressure_stalled_reader", 1111);
}

static void
test_codegen_http_source_head_keepalive_bytes_native(void)
{
    assert_codegen_loaded_pure("native_http_source_head_keepalive_bytes");
    assert_case_vm_int("native_http_source_head_keepalive_bytes", 1015);
}

static void
test_codegen_http_source_serialize_faults_native(void)
{
    assert_codegen_loaded_pure("native_http_source_serialize_faults");
    assert_case_vm_fails("native_http_source_serialize_faults");
}

static void
test_codegen_http_source_bytes_serialize_faults_native(void)
{
    assert_codegen_loaded_pure("native_http_source_bytes_serialize_faults");
    assert_case_vm_fails("native_http_source_bytes_serialize_faults");
}

/* The latent compiler bug #257 exposed: a protocol reached only as a field
 * type, whose one call site the post-prune re-check drops (`_handle_conn`
 * in a program that never serves), kept a signature rtype from the FIRST,
 * freed typeinfo; the dispatch helper read it. Red only under ASan (the
 * asan_runtime_tier rung) -- typecheck.c now stamps every protocol
 * signature up front. */
static void
test_codegen_http_import_without_serve_native(void)
{
    assert_codegen_loaded_pure("native_http_import_without_serve");
    assert_case_vm_int("native_http_import_without_serve", 1);
}

static void
test_codegen_sync_async_chan_field_read_native(void)
{
    assert_codegen_loaded_pure("native_sync_async_chan_field_read");
    assert_case_vm_int("native_sync_async_chan_field_read", 1);
}

/* gitea #306 review Blocker B1 used to decline a timed sock_write whose data
 * operand was an inline CALL (socket_park_bind_ok's sock_write_operand_
 * cheap_ok); gitea #328 fixed the underlying re-evaluation at the root and
 * lifted that gate, so this case (renamed from error_timed_sock_write_data_
 * must_be_cheap) is now an ordinary accepted parity case -- see its own
 * docstring in tests/lang_cases/codegen/. */
static void
test_codegen_timed_sock_write_data_inline_call_ok(void)
{
    assert_codegen("native_timed_sock_write_data_inline_call_ok");
}
/* gitea #328: the direct pin for the write-park operand-capture fix -- an
 * effectful data operand (a counter bump) must run EXACTLY ONCE even though
 * the write-park re-enters many times against a large payload. See the
 * case's own docstring for the full argument (assert_codegen_value, not
 * assert_codegen, because a shared wrong count would still pass a plain
 * differential check). */
static void
test_codegen_sock_write_data_evaluated_once(void)
{
    assert_codegen_value("native_sock_write_data_evaluated_once", 1);
}
/* gitea #328: the read-side twin -- a timed sock_read's `sock`/`max` are
 * captured once, not re-lowered on every re-entry; see the case's own
 * docstring. */
static void
test_codegen_sock_read_operands_evaluated_once(void)
{
    assert_codegen_value("native_sock_read_operands_evaluated_once", 1);
}
/* gitea #328: the accept-side twin (shared by sock_recv) -- see the case's
 * own docstring. */
static void
test_codegen_accept_sock_evaluated_once(void)
{
    assert_codegen_value("native_accept_sock_evaluated_once", 1);
}
/* pin (j): uppercase hex + ;ext + a fake terminator inside data, a bad
 * chunk terminator (400), nine hex digits (400), an EMPTY
 * Transfer-Encoding value (501 -- presence, not value; review B2). */
static void
test_codegen_http_chunked_decoder_edge_cases_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_decoder_edge_cases");
    assert_case_vm_int("native_http_chunked_decoder_edge_cases", 44);
}
/* pin (k): two chunked requests pipelined and dribbled on one keep-alive
 * connection -- pins the per-request _ChunkDecode reset (second review). */
static void
test_codegen_http_chunked_two_chunked_pipelined_native(void)
{
    assert_codegen_loaded_pure("native_http_chunked_two_chunked_pipelined");
    assert_case_vm_int("native_http_chunked_two_chunked_pipelined", 11);
}
/* gitea #194: http.Router served over loopback -- two hits, a query-string
 * hit, a 404, a 405 with a deduplicated Allow. */
static void
test_codegen_http_router_dispatch_native(void)
{
    assert_codegen_loaded_pure("native_http_router_dispatch");
    assert_case_vm_int("native_http_router_dispatch", 55);
}
/* gitea #256: a Router with only a GET row serves HEAD on that path
 * automatically; an explicit HEAD row still overrides it; a GET-only
 * path's 405 now names HEAD in its Allow too. */
static void
test_codegen_http_router_head_dispatches_get_native(void)
{
    assert_codegen_loaded_pure("native_http_router_head_dispatches_get");
    assert_case_vm_int("native_http_router_head_dispatches_get", 44);
}
/* gitea #240: listen(0) binds an EPHEMERAL port and sock_port reads it
 * back; the client connects to the port delivered over a channel. No fixed
 * port anywhere. */
static void
test_codegen_sock_port_ephemeral_native(void)
{
    assert_codegen_loaded_pure("native_sock_port_ephemeral");
    assert_case_vm_int("native_sock_port_ephemeral", 11);
}
/* gitea #240: an AF_UNIX listener answers 0 (silent), a TCP one a port. */
static void
test_codegen_sock_port_unix_is_zero_native(void)
{
    assert_codegen_loaded_pure("native_sock_port_unix_is_zero");
    assert_case_vm_int("native_sock_port_unix_is_zero", 10);
}
/* gitea #255: sock_shutdown_write shuts down only the WRITE half -- reads
 * (either direction) still work, a further write on the shut-down side
 * fails as an ordinary IoError. */
static void
test_codegen_sock_shutdown_write_half_close_native(void)
{
    assert_codegen_loaded_pure("native_sock_shutdown_write_half_close");
    assert_case_vm_int("native_sock_shutdown_write_half_close", 111);
}
/* gitea #246: a File spawn argument is MOVED on the VM too -- the child's
 * exit closes it (fd count via /proc/self/fd restored), plain return and
 * contained fault alike. */
static void
test_codegen_file_spawn_move_closes_at_child_exit_native(void)
{
    assert_codegen_loaded_pure("native_file_spawn_move_closes_at_child_exit");
    assert_case_vm_int("native_file_spawn_move_closes_at_child_exit", 11);
    (void)remove("velo_246_move.tmp");
}
static void
test_codegen_file_spawn_move_contained_fault_closes_native(void)
{
    assert_codegen_loaded_pure("native_file_spawn_move_contained_fault_closes");
    assert_case_vm_int("native_file_spawn_move_contained_fault_closes", 11);
    (void)remove("velo_246_fault.tmp");
}
/* gitea #87 (backlog §42's remaining item): the with-file desugar's own
 * `open(...)!` -- a LET whose rhs is a TRYPROP, but wrapped by
 * parse_with_file into ONE BLOCK (the LET, the `defer: close`, and the
 * spliced body) before it is spliced into the Domain body as a single
 * statement. domain_branch_ok's LET-TRYPROP-root arm only ever saw this
 * escape when it sat at ITS OWN level directly; buried one BLOCK deeper it
 * declined ("an escape buried inside this statement has no walker arm in
 * a Domain body") because nothing recursed into the BLOCK to expose it.
 * The fix is a matching BLOCK arm in domain_branch_ok (codegen_gate_domain.c)
 * and emit_async_branch (codegen_async_branch.c), each recursing the SAME
 * grammar into the nested block. Five shapes: the OK half, the with-file's own
 * `!` escaping (joining a still-running sibling first, same as
 * examples/escape_join.velo's invariant), a DIFFERENT `!` escaping from
 * inside the with-file's spliced body (the close-defer's error-exit
 * path), the same buried `!` one level inside a park loop's body, and a
 * `break` crossing the with-file's defer scope from inside that loop. Each
 * folds an fd-count-restored check (`path.dir_request`, #246's own
 * before/after-EQUALITY discipline -- the counts are never printed) into
 * its return value. */
static void
test_codegen_domain_with_file_tryprop_ok_native(void)
{
    assert_codegen_loaded_pure("native_domain_with_file_tryprop_ok");
    assert_case_vm_int("native_domain_with_file_tryprop_ok", 71);
    (void)remove("velo_87_ok.tmp");
}
static void
test_codegen_domain_with_file_tryprop_escapes_joins_child_native(void)
{
    assert_codegen_loaded_pure(
        "native_domain_with_file_tryprop_escapes_joins_child");
    assert_case_vm_int("native_domain_with_file_tryprop_escapes_joins_child",
                       1);
}
static void
test_codegen_domain_with_file_body_escape_closes_native(void)
{
    assert_codegen_loaded_pure("native_domain_with_file_body_escape_closes");
    assert_case_vm_int("native_domain_with_file_body_escape_closes", 1);
    (void)remove("velo_87_body_escape.tmp");
}
static void
test_codegen_domain_with_file_in_park_loop_native(void)
{
    assert_codegen_loaded_pure("native_domain_with_file_in_park_loop");
    assert_case_vm_int("native_domain_with_file_in_park_loop", 31);
    (void)remove("velo_87_loop.tmp");
}
static void
test_codegen_domain_with_file_break_closes_native(void)
{
    assert_codegen_loaded_pure("native_domain_with_file_break_closes");
    assert_case_vm_int("native_domain_with_file_break_closes", 11);
    (void)remove("velo_87_break.tmp");
}
/* gitea #87 review Should-fix 1: desugar_unpack (parser.c) produces the
 * IDENTICAL spliced-BLOCK-as-statement shape as with-file, so a
 * destructuring unpack whose rhs is itself fallible, buried in a Domain
 * body, needed no further code change -- the BLOCK arm is generic
 * recursion -- just coverage the first pass was missing. */
static void
test_codegen_domain_unpack_tryprop_ok_native(void)
{
    assert_codegen_loaded_pure("native_domain_unpack_tryprop_ok");
    assert_case_vm_int("native_domain_unpack_tryprop_ok", 14);
}
/* gitea #87 review Should-fix 2: async_branch_ok (the with-Domain, coop-
 * loop / async-if-branch gate) got a matching BLOCK arm too. The first of
 * this pair is the weak half (no park inside the with-file body -- the
 * sync fallback already lowered this shape, so it is regression coverage
 * rather than teeth); the second is the strong half AND a genuine second
 * regression this review round found: a REAL park (`sleep`) buried inside
 * the with-file body reached the new BLOCK arm for real and exposed that
 * `native_block_park_count` (the statement-kind walker sizing the
 * resumable-state array) had no BLOCK arm either, so it silently
 * under-counted the hidden park and `--emit-c` aborted with `Assertion
 * '!state_drift' failed` -- MEASURED, not reasoned. Fixed alongside by
 * giving native_block_park_count the same BLOCK arm. */
static void
test_codegen_coop_with_file_ok_native(void)
{
    assert_codegen_loaded_pure("native_coop_with_file_ok");
    assert_case_vm_int("native_coop_with_file_ok", 31);
    (void)remove("velo_87_coop.tmp");
}
static void
test_codegen_coop_with_file_body_park_native(void)
{
    assert_codegen_loaded_pure("native_coop_with_file_body_park");
    assert_case_vm_int("native_coop_with_file_body_park", 31);
    (void)remove("velo_87_coop2.tmp");
}
/* The Domain-side twin of the state_drift finding above: this exact shape
 * already aborted `--emit-c` on the FIRST gitea #87 commit (before this
 * review-round follow-up), since domain_branch_ok / emit_async_branch's
 * BLOCK arms admit+emit a park buried in a with-file body while
 * native_block_park_count (shared by native_domain_park_count) still
 * under-counted it. */
static void
test_codegen_domain_with_file_body_park_native(void)
{
    assert_codegen_loaded_pure("native_domain_with_file_body_park");
    assert_case_vm_int("native_domain_with_file_body_park", 5);
    (void)remove("velo_87_parkcount.tmp");
}
/* gitea #194: a COMPOSITE (a struct implementing a protocol and
 * dispatching through that same protocol inside its implementing method)
 * stack-overflowed the emitter -- node_is_proto_async_dispatch reset the
 * depth budget per hop. Socket-free so the crash is all the case is
 * about. */
static void
test_codegen_protocol_composite_self_dispatch_native(void)
{
    assert_codegen("native_protocol_composite_self_dispatch");
    assert_case_vm_int("native_protocol_composite_self_dispatch", 14);
}

/* gitea #133: a protocol-dispatched call whose implementing method PARKS now
 * LOWERS, as a sync-call-to-async whose callee the receiver's tag selects.
 * Every case's own docstring in codegen.velo carries its argument; the
 * common one is that the OBSERVABLE is the INTERLEAVING, not the value — a
 * caller that failed to park would still compute the right answer, so these
 * pins turn on the exact output ORDER a second task's print produces. */
static void
test_codegen_protocol_method_parks_native(void)
{
    assert_codegen("native_protocol_method_parks");
}

/* One parking implementation and one that cannot park: both arms of the
 * dispatch switch spawn, and the pin is the pair of answers in order. */
static void
test_codegen_protocol_dispatch_mixed_native(void)
{
    assert_codegen("native_protocol_dispatch_mixed");
}

/* gitea #275: the non-parking arm's `_run` wrapper restores every one of
 * its own params as a plain C local, and with no park in that arm's own
 * body there is no before-a-park save-back to read one back — so a param
 * the body never itself reads (self, or any other argument) was a bare
 * declared-then-unreferenced local, -Wunused-variable, FATAL in
 * tools/codegen_parity.cflags. Family: self alone unread, a non-self
 * param unread, three implementations mixing both. */
static void
test_codegen_protocol_dispatch_mixed_unread_self_native(void)
{
    assert_codegen("native_protocol_dispatch_mixed_unread_self");
}
static void
test_codegen_protocol_dispatch_mixed_unread_param_native(void)
{
    assert_codegen("native_protocol_dispatch_mixed_unread_param");
}
static void
test_codegen_protocol_dispatch_three_mixed_native(void)
{
    assert_codegen("native_protocol_dispatch_three_mixed");
}

/* gitea #276: a mixed dispatch's non-parking arm may itself spawn a plain,
 * never-parking task from inside its own `with Domain()`. That callee's
 * ONLY path to a task struct + run_fn was the explicit spawn edge from the
 * spawning body -- cg_spawn_graph_build's child-shape derivation used to
 * take that edge from a plain TASK body only, never a struct METHOD body,
 * so the callee's struct/run_fn were never emitted while the spawn site
 * still named them: undeclared-symbol C, tools/parity.sh exit 4. Family:
 * the protocol-dispatch flagship, a non-protocol sibling (plain method,
 * direct call, no dispatch), and a regression guard where both arms
 * spawn a plain task. */
static void
test_codegen_protocol_dispatch_mixed_spawns_plain_task_native(void)
{
    assert_codegen("native_protocol_dispatch_mixed_spawns_plain_task");
}
static void
test_codegen_method_spawns_plain_task_native(void)
{
    assert_codegen("native_method_spawns_plain_task");
}
static void
test_codegen_protocol_dispatch_mixed_both_spawn_plain_task_native(void)
{
    assert_codegen("native_protocol_dispatch_mixed_both_spawn_plain_task");
}

/* The two remaining block contexts a park has to be walked through. */
static void
test_codegen_protocol_dispatch_in_loop_native(void)
{
    assert_codegen("native_protocol_dispatch_in_loop");
}
static void
test_codegen_protocol_dispatch_in_domain_native(void)
{
    assert_codegen("native_protocol_dispatch_in_domain");
}

/* A FAULT inside the dispatched child. assert_case_vm_fails is the absolute
 * half assert_codegen cannot give: a fault leaves no int to compare, so
 * without it "both wrongly succeed" would read as a match. */
static void
test_codegen_protocol_dispatch_fault_native(void)
{
    assert_case_vm_fails("native_protocol_dispatch_fault");
    assert_codegen("native_protocol_dispatch_fault");
}

/* A Domain deadline cancelling a child parked inside a dispatched method:
 * the ABSENCE of the method's own print is the assertion. */
static void
test_codegen_protocol_dispatch_deadline_cancels_native(void)
{
    assert_codegen("native_protocol_dispatch_deadline_cancels");
    assert_case_vm_int("native_protocol_dispatch_deadline_cancels", 7);
}

/* An ALL-SYNC protocol keeps the PLAIN thunk and is untouched by #133 (the
 * byte-identical measurement is recorded in the case's docstring and in
 * docs/http-server-design.md; this case is the behavioural half). */
static void
test_codegen_protocol_dispatch_all_sync_plain_native(void)
{
    assert_codegen("native_protocol_dispatch_all_sync_plain");
}

/* gitea #133's motivating shape through `serve`/`Handler` now LOWERS —
 * the whole accept loop with a parking dispatched handler, which took
 * three rulings to reach (the #133 dispatch hop, then #90 part 1's
 * native-struct RESULT, then #90 part 2's read-only by-ref ARGUMENT). It
 * was a DECLINE pin through all three; this is the flip. assert_case_vm_int
 * beside the parity call because the answer is an interleaving of two
 * tasks and 11 is the only value that means "the server served and the
 * client saw a 200". */
static void
test_codegen_http_serve_handler_parks_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_handler_parks");
    assert_case_vm_int("native_http_serve_handler_parks", 11);
}

/* ...and the residue it USED TO carry, closed by gitea #155: a handler
 * that reads a BY-REF field of the request (`req.headers`) now LOWERS
 * too. The named difference from the case above (which only touches
 * scalar/str fields) collapses to "which fields", not "whether by-ref
 * fields work at all". */
static void
test_codegen_http_serve_handler_byref_field_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_serve_handler_byref_field_admitted");
    assert_case_vm_int("native_http_serve_handler_byref_field_admitted", 11);
}

/* ...and WRITING through a by-ref field one call deeper, on a `mut` copy of
 * the request: the flow-precise H1 (gitea #991) admits it, since nothing the
 * handler returns derives from the request it borrows. */
static void
test_codegen_http_serve_handler_byref_field_writes_admitted(void)
{
    assert_codegen_loaded_pure("borrow_http_serve_handler_byref_field_writes");
    assert_case_vm_int("borrow_http_serve_handler_byref_field_writes", 11);
}

/* A sync callee's result built with builtin calls (`append`, `str`, `len`)
 * over a borrowed struct or list of structs shares nothing with it, so a
 * parking callee takes the argument by borrow natively (gitea #1599). */
static void
test_codegen_sync_call_result_built_by_builtins_is_fresh(void)
{
    assert_codegen_loaded_pure_value(
        "sync_call_result_built_by_builtins_is_fresh", 236);
}

/* `d.cancel()` under an `if` / `match` in a Domain body and its select arms
 * (gitea #1577). The prints pin that each cancel is taken: a cancelled
 * child never prints `finished`, the uncancelled run (mode 3) does. */
static void
test_codegen_domain_cancel_under_if_in_select_arms(void)
{
    assert_codegen_loaded_pure_out("domain_cancel_under_if_in_select_arms",
                                   "cancel if\ncancel match\nfinished 5\n"
                                   "cancel case\ncancel after\n");
}

/* `d.cancel()` inside a park-free `while` / `for` of a Domain body, in every
 * block context (gitea #1625, 129_domain_cancel_in_loop.velo). Only the
 * uncancelled run prints `finished`. */
static void
test_codegen_domain_cancel_in_loop(void)
{
    assert_codegen_loaded_pure_out("domain_cancel_in_loop",
                                   "cancel while\ncancel for\nfinished 1\n9\n"
                                   "4\n9\n20 22\n4\n3\n8\n26\n");
    assert_codegen_loaded_pure_out("domain_cancel_in_loop_under_parks",
                                   "3\n6\n6\n");
}

/* `d.cancel()` inside a park-free `for` over a lazy generator or a File in a
 * Domain body (gitea #1637, 129_domain_cancel_in_loop.velo): the loop takes
 * the walker's lazy-pull / File arm. Only the uncancelled runs print
 * `finished`; a generator owing a close prints `closed` at every exit. */
static void
test_codegen_domain_cancel_in_lazy_loop(void)
{
    assert_codegen_loaded_pure_out(
        "domain_cancel_in_lazy_loop",
        "cancel elif\nclosed\nclosed\ncancel while\nclosed\nclosed\n"
        "closed\ncancel break\nclosed\n30 32 26\nclosed\nclosed\n"
        "finished 1\n32\ndeferred 1\ndeferred 2\ndeferred 3\n32 38 32\n"
        "cancel file\n17 15\nfinished 3\n17\n6\n9\nfinished 5\n9\n");
    (void)remove("cancel_in_lazy_loop.tmp");
}

/* A fallible pull whose body parks in a Domain body, its `!` leaving the
 * Domain (the propagate path takes the drain-join above the loop), and an
 * async callee called from a select arm in a Domain body (gitea #1646,
 * 132_domain_pull_select_calls.velo). Absolute stdout. */
static void
test_codegen_domain_fallible_pull_parks(void)
{
    assert_codegen_loaded_pure_out(
        "domain_fallible_pull_parks",
        "defer 1\nfinished 1\nok 1\nfinished 2\nok 11\nfinished 3\nok 1\n"
        "defer 3\nok 3\nok 13\nok 3\ndefer 3\nfinished 1\nbad at three\n"
        "finished 2\nbad at three\nfinished 3\nbad at three\n");
}

static void
test_codegen_domain_select_arm_calls(void)
{
    assert_codegen_loaded_pure_out(
        "domain_select_arm_calls",
        "shout 41\nshout 4\nshout 9\n41 4 9\n5\n8\n");
}

/* The edges the propagate path's move crosses (gitea #1646), outside and in
 * a Domain body, and more select-arm call shapes. Absolute stdout. */
static void
test_codegen_domain_fallible_pull_edges_outside(void)
{
    assert_codegen_loaded_pure_out(
        "domain_fallible_pull_edges_outside",
        "defer 1\nok 1\nok 10\nok 4\ndefer 3\nok 3\nok 63\n"
        "bad at three\nerrdefer 3\ndefer 3\nbad at three\n"
        "bad at three\nbad at three\n");
}

static void
test_codegen_domain_fallible_pull_edges(void)
{
    assert_codegen_loaded_pure_out(
        "domain_fallible_pull_edges",
        "finished 1\nok 1\nfinished 2\nok 10\nfinished 10\n"
        "finished 11\nok 21\nfinished 1\nok 3\nfinished 2\nok 63\n"
        "finished 10\nfinished 11\nfinished 12\nok 33\nerrdefer 3\n"
        "finished 1\nbad at three\nfinished 2\nbad at three\n"
        "finished 10\nfinished 11\nfinished 12\nbad at three\n");
}

static void
test_codegen_domain_select_arm_call_shapes(void)
{
    assert_codegen_loaded_pure_out("domain_select_arm_call_shapes",
                                   "4\nok 1\nbad two\n105\n");
}

/* gitea #305, RFC 9112 section 3.2: an HTTP/1.1 request with no `Host`
 * header (or more than one) is a 400; HTTP/1.0 (which predates `Host`
 * being mandatory) still parses with none. All three over the pure
 * `parse_request` entry point -- no loader/socket involved. */
static void
test_codegen_http_parse_missing_host_400_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_missing_host_400");
    assert_case_vm_int("native_http_parse_missing_host_400", 400);
}

static void
test_codegen_http_parse_duplicate_host_400_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_duplicate_host_400");
    assert_case_vm_int("native_http_parse_duplicate_host_400", 400);
}

static void
test_codegen_http_parse_http10_no_host_ok_native(void)
{
    assert_codegen_loaded_pure("native_http_parse_http10_no_host_ok");
    assert_case_vm_int("native_http_parse_http10_no_host_ok", 4);
}

/* gitea #305: the SOCKET-accumulation path (`_handle_conn`) enforces the
 * same Host check over a real loopback connection, not just the pure
 * parser above -- both funnel through the shared `_parse_headers`. */
static void
test_codegen_http_serve_missing_host_400_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_missing_host_400");
    assert_case_vm_int("native_http_serve_missing_host_400", 11);
}

/* gitea #305, RFC 9110 section 10.1.1: `Expect: 100-continue` gets an
 * interim `100 Continue` written BEFORE the server reads the body --
 * MEASURED as ORDERING (the client withholds the body until it has read
 * the interim reply), which is what actually distinguishes this from the
 * pre-#305 stall the issue reports (curl waiting ~1s on any upload over
 * ~1 KB). The `EchoHandler` also proves the server went on to read the
 * body correctly afterward. */
static void
test_codegen_http_serve_expect_continue_then_response_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_serve_expect_continue_then_response");
    assert_case_vm_int("native_http_serve_expect_continue_then_response", 11);
}

/* gitea #305, RFC 9110 section 10.1.1: an `Expect` value other than
 * `100-continue` is a 417, and no interim `100 Continue` is ever
 * written -- checked negatively (the case's own client asserts ` 100 `
 * is ABSENT) as well as positively. */
static void
test_codegen_http_serve_expect_unknown_417_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_expect_unknown_417");
    assert_case_vm_int("native_http_serve_expect_unknown_417", 11);
}

/* gitea #305, RFC 9110 section 5.6.7: every serialized response carries
 * a `Date` header in IMF-fixdate, checked by FORMAT (a regex over the
 * value `serialize_response` renders) rather than an exact value, since
 * the value is the current time and an exact-value pin would be flaky by
 * construction. */
static void
test_codegen_http_response_date_header_format_native(void)
{
    assert_codegen_loaded_pure("native_http_response_date_header_format");
    assert_case_vm_int("native_http_response_date_header_format", 3);
}

/* gitea #307: HTTP graceful stop, five pins over `serve`/`serve_ready`'s
 * new trailing `stop`/`drain_timeout` parameters -- see each case's own
 * docstring (tests/lang_cases/codegen/) for the full scenario. */
static void
test_codegen_http_stop_inflight_completes_native(void)
{
    assert_codegen_loaded_pure("native_http_stop_inflight_completes");
    assert_case_vm_int("native_http_stop_inflight_completes", 11);
}
static void
test_codegen_http_stop_refuses_new_connection_native(void)
{
    assert_codegen_loaded_pure("native_http_stop_refuses_new_connection");
    assert_case_vm_int("native_http_stop_refuses_new_connection", 11);
}
static void
test_codegen_http_stop_stuck_handler_drain_deadline_native(void)
{
    assert_codegen_loaded_pure("native_http_stop_stuck_handler_drain_deadline");
    assert_case_vm_int("native_http_stop_stuck_handler_drain_deadline", 11);
}
static void
test_codegen_http_stop_closes_idle_keepalive_native(void)
{
    assert_codegen_loaded_pure("native_http_stop_closes_idle_keepalive");
    assert_case_vm_int("native_http_stop_closes_idle_keepalive", 11);
}
static void
test_codegen_http_stop_no_fd_leak_native(void)
{
    assert_codegen_loaded_pure("native_http_stop_no_fd_leak");
    assert_case_vm_int("native_http_stop_no_fd_leak", 11);
}

/* gitea #90 part 2: a NATIVE struct passed BY REFERENCE into a sync call
 * to an async task, admitted on the read-only proof param_is_read_only —
 * the SAME predicate the receiver has always been admitted on, generalised
 * from a method's first parameter to any struct parameter. The three
 * refusals below are the fence's real content: a callee that WRITES a
 * field (the measured divergence — VM 808, native would say 807), one that
 * RETURNS the argument (no write anywhere, and still a divergence, which
 * is why the walk refuses the bare name in every position), and a struct
 * that is read-only but cannot cross the boundary at all. */
static void
test_codegen_sync_call_struct_arg_native(void)
{
    assert_codegen_value("native_sync_call_struct_arg", 2407);
}

static void
test_codegen_sync_call_struct_arg_method_native(void)
{
    assert_codegen_value("native_sync_call_struct_arg_method", 207);
}

/* Graduated by gitea #454 (was ..._writes_declines): the write through a
 * `mut` struct argument now BORROWS, so native reads back the same 808. */
static void
test_codegen_sync_call_struct_arg_writes_admitted(void)
{
    assert_codegen_value("borrow_sync_call_struct_arg_writes", 808);
}

static void
test_codegen_sync_call_struct_arg_returns_declines(void)
{
    assert_codegen_declines("native_sync_call_struct_arg_returns_declines",
                            9999);
}

/* Graduated by gitea #454 (was ..._uncrossable_declines): a read-only
 * struct argument that is not boundary-copyable now BORROWS. */
static void
test_codegen_sync_call_struct_arg_uncrossable_admitted(void)
{
    assert_codegen_value("borrow_sync_call_struct_arg_uncrossable", 5);
}

/* gitea #170: the read-only proof now sees THROUGH a plain sync callee —
 * a struct argument forwarded BARE to a non-async task whose own parameter
 * is (recursively) read-only counts as a READ at the outer level too. Each
 * case's own docstring in codegen.velo carries the specific shape; the
 * common thread is param_is_read_only_rec, called by node_uses_binding_
 * beyond_reads' new CALL arm and threading a visited-set + depth cap
 * (CG_ROP_MAX_CHAIN) through call_forward_target's chain of plain,
 * non-async, non-generic, exactly-arity-matched, keyword-free callees. */
static void
test_codegen_sync_call_struct_arg_forward_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_admitted", 1707);
}

static void
test_codegen_sync_call_struct_arg_forward_writes_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_forward_writes", 808);
}

static void
test_codegen_sync_call_struct_arg_forward_mut_param_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_forward_mut_param", 707);
}

static void
test_codegen_sync_call_struct_arg_forward_stores_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_forward_stores", 107);
}

static void
test_codegen_sync_call_struct_arg_forward_returns_declines(void)
{
    assert_codegen_declines(
        "native_sync_call_struct_arg_forward_returns_declines", 9999);
}

static void
test_codegen_sync_call_struct_arg_forward_chain_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_chain_admitted",
                         1007);
}

static void
test_codegen_sync_call_struct_arg_forward_chain_writes_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_forward_chain_writes", 808);
}

static void
test_codegen_sync_call_struct_arg_forward_parks_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_parks_admitted",
                         707);
    assert_codegen_declines(
        "native_sync_call_struct_arg_forward_parks_escape_declines", 707);
}

static void
test_codegen_sync_call_struct_arg_forward_field_list_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_forward_field_list_admitted", 607);
}

static void
test_codegen_sync_call_struct_arg_forward_kwarg_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_forward_kwarg", 707);
}

static void
test_codegen_sync_call_struct_arg_forward_default_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_default_admitted",
                         1707);
}

static void
test_codegen_sync_call_struct_arg_forward_generic_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_generic_admitted",
                         9907);
}

static void
test_codegen_sync_call_struct_arg_forward_recursive_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_forward_recursive_admitted", 707);
}

/* gitea #207 S2: a struct argument forwarded bare into a METHOD call now
 * lowers through the read-only proof's method arm (the concrete-receiver
 * half) -- gitea #170 had deliberately left method callees to the
 * bare-name rule. 807 absolute. */
static void
test_codegen_sync_call_struct_arg_forward_method_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_forward_method_admitted",
                         807);
}

/* gitea #178: a sync call to a callee that OPENS A DOMAIN. The blanket
 * "callee opens a Domain (#60 slice 4)" refusal in async_callee_fences_ok
 * is gone — it mirrored a child fence native_spawn_ok itself stopped
 * carrying once #60 slice 3 made owner-ness and child-ness independent
 * axes — and the alias-freedom proof below it carries the real question,
 * unchanged. These pin the three ROOT positions the family admits, the
 * result shapes, the depth, the two fault-ish edges, and the two declines
 * that stay: the CALLER-side Domain rule (a different rule) and the bare
 * spawn-forward of a by-ref argument (a conservative one, measured). */
static void
test_codegen_sync_call_domain_callee_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee", 14);
}

static void
test_codegen_sync_call_domain_callee_match_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_match", 100);
}

static void
test_codegen_sync_call_domain_callee_bare_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_bare", 14);
}

static void
test_codegen_sync_call_domain_callee_struct_result_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_struct_result", 1406);
}

static void
test_codegen_sync_call_domain_callee_fallible_struct_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_fallible_struct", 182);
}

static void
test_codegen_sync_call_domain_callee_grandchildren_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_grandchildren", 52);
}

/* The FAULT edge. assert_case_vm_fails is the absolute half assert_codegen
 * cannot give: a fault leaves no int to compare, so "both wrongly succeed"
 * would otherwise read as a match. */
static void
test_codegen_sync_call_domain_callee_fault_native(void)
{
    assert_case_vm_fails("native_sync_call_domain_callee_fault");
    assert_codegen("native_sync_call_domain_callee_fault");
}

/* DEC-FP-9: a deadline expiring inside the callee's Domain is NOT a fault.
 * The ABSENCE of the cancelled child's print is the assertion (assert_codegen
 * compares the two runs' OUTPUT as well as their value); 7 is the value. */
static void
test_codegen_sync_call_domain_callee_deadline_cancels_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_deadline_cancels", 7);
}

static void
test_codegen_sync_call_domain_callee_sequence_and_loop_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_sequence_and_loop",
                         218);
}

static void
test_codegen_sync_call_domain_callee_in_domain_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_in_domain", 10);
}

/* The CALLER-side rule #178 does not touch, pinned beside the widening so
 * the two halves cannot be confused: a Domain-BEARING caller's top-level
 * call root has no nursery to spawn against and still declines. */
static void
test_codegen_sync_call_domain_callee_beside_domain_declines(void)
{
    assert_codegen_value("native_sync_call_domain_callee_beside_domain", 10);
}

static void
test_codegen_sync_call_domain_callee_chain_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_chain", 11);
}

static void
test_codegen_sync_call_domain_callee_method_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_method", 8);
}

static void
test_codegen_sync_call_domain_callee_dispatch_native(void)
{
    assert_codegen_value("native_sync_call_domain_callee_dispatch", 614);
}

static void
test_codegen_sync_call_domain_callee_struct_arg_read_native(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_struct_arg_read_admitted", 1206);
}

/* gitea #181: the WIDENING itself — a bare spawn-forward of the by-ref
 * struct argument is now a READ, admitted on the same deep-copy proof
 * gitea #178's own census recorded when this shape still declined
 * (`native_sync_call_domain_callee_struct_arg_spawn_forward_declines`, the
 * name this test function used to carry). */
static void
test_codegen_sync_call_domain_callee_struct_arg_spawn_forward_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_struct_arg_spawn_forward_admitted",
        1206);
}

/* gitea #181's second admitted shape: a struct's by-ref LIST FIELD
 * forwarded bare into a spawn. */
static void
test_codegen_sync_call_domain_callee_struct_field_list_spawn_forward(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_struct_field_list_spawn_forward", 63);
}

/* gitea #181: the same struct forwarded bare into TWO separate children —
 * each gets its own deep copy. */
static void
test_codegen_sync_call_domain_callee_struct_arg_two_spawns(void)
{
    assert_codegen_value("native_sync_call_domain_callee_struct_arg_two_spawns",
                         1112226);
}

/* gitea #181: the classifier's own accept-loop shape — one spawned child
 * per iteration, each forwarding the struct bare. */
static void
test_codegen_sync_call_domain_callee_struct_arg_spawn_forward_loop(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_struct_arg_spawn_forward_loop", 36);
}

/* gitea #181's keyword-argument spawn inside a parking callee: the struct
 * crosses by the frame borrow (gitea #967) and the spawn snapshots it, so it
 * lowers. */
static void
test_codegen_sync_call_domain_callee_struct_arg_kwarg_spawn_admitted(void)
{
    assert_codegen_value("borrow_domain_callee_struct_arg_kwarg_spawn", 1206);
}

/* gitea #178 x #125: the sync call makes `main` async, so the argv entry
 * form `main(argv: List[str])` still declines by #125's own name. This pins
 * the `sys.args()` idiom applications use meanwhile, beside a Domain-opening
 * callee — comparison-only, since the answer reads the harness's argv rather
 * than the case's (the case docstring carries the argument). */
static void
test_codegen_sync_call_domain_callee_sys_args_main_native(void)
{
    assert_codegen_loaded_pure("native_sync_call_domain_callee_sys_args_main");
}

/* gitea #207 S2 (DEC-207-10 (a)): a Domain-opening callee that sync-calls
 * ITSELF now LOWERS. This was gitea #178's review-fix crash blocker: before
 * the cycle guard, async_callee_fences_ok's callee-side task_is_native(serve)
 * re-entered the SAME gate for the SAME declaration with no bound, SIGSEGV
 * at ~43000 frames; the guard then declined the re-entry by name. The guard
 * is unchanged -- the re-entry is still found on the first frame -- but it
 * answers PROVISIONALLY now, and the emitter's hidden spawn of a task's own
 * state machine is ordinary C (measured: every recursive shape emitted and
 * agreed with the VM with the fence simply deleted). assert_codegen_value:
 * an ABSOLUTE 6 beside the VM == native diff. */
static void
test_codegen_sync_call_domain_callee_self_recursive_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_self_recursive_admitted", 6);
}

/* gitea #207 S2, the MUTUAL shape: two Domain-opening callees that
 * sync-call each other lower. The visited SET finds the cycle at depth 2;
 * the memo caches only the root (`a`), so `b`'s provisional-dependent
 * verdict is re-derived against `a`'s final one. */
static void
test_codegen_sync_call_domain_callee_mutual_recursive_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_mutual_recursive_admitted", 6);
}

/* gitea #207 S2: the PRE-EXISTING (pre-#178) crash class -- a plain
 * (non-Domain) task, effectively async only via a call to an async leaf,
 * that sync-calls itself -- lowers by the same guard-and-admit mechanism,
 * since the guard sits in task_inst_is_native's own re-entry. */
static void
test_codegen_sync_call_nondomain_self_recursive_admitted(void)
{
    assert_codegen_value("native_sync_call_nondomain_self_recursive_admitted",
                         3);
}

/* gitea #207 S2 at THREE DEEP (a -> b -> c -> a): the SAME visited set finds
 * the cycle from `c`'s frame; `b` and `c` lean on the provisional answer
 * and are cached tentatively until `a` is final. 12 absolute. */
static void
test_codegen_sync_call_domain_callee_recursive_three_deep_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_recursive_three_deep_admitted", 12);
}

/* gitea #207 S2: the recursive callee is reachable only THROUGH a plain
 * (non-async-looking) helper that is effectively async purely via the call
 * graph (task_is_async_eff). The cycle is found one gate-frame INSIDE the
 * helper's own check -- the guard is keyed on the DECLARATION on the stack,
 * not a syntactic "opens a Domain" shortcut -- and the helper, an implicit
 * owner per the #47 chain rule, spawns `serve` from its own top level. */
static void
test_codegen_sync_call_domain_callee_recursive_via_helper_admitted(void)
{
    assert_codegen_value(
        "native_sync_call_domain_callee_recursive_via_helper_admitted", 6);
}

/* gitea #207 S2 (DEC-207-10 (a)), THE shape the slice exists for: a
 * protocol COMPOSITE whose implementing method is a PARKING dispatch
 * through its own protocol -- `http.Router.handle` once a row parks (a
 * mounted resource's `ask`). A recursive sync-call-to-async through the
 * tag switch, plus the receiver proof's new method arm (`r.h.handle(req)`
 * on a tracked loop variable, every satisfier's `self` and bare-forwarded
 * `req` read-only, chain-guarded on the (decl, param) pair). Real run-time
 * recursion: an inner router sits in a row of the outer one. 409. */
static void
test_codegen_sync_call_proto_composite_async_self_dispatch(void)
{
    assert_codegen_value("native_sync_call_proto_composite_async_self_dispatch",
                         409);
}

/* gitea #207 S2: the whole MOUNT shape without sockets -- a row's satisfier
 * `ask`s a request channel held in ITS OWN FIELD, answered by a resource
 * task. Pins the receiver proof's `Chan` FIELD read and `ask` PAYLOAD
 * admissions beside the dispatch arm; the inbox is closed at the end so the
 * resource's recv faults inside `Domain(isolate=True)` (the S2 example's own
 * ending). 10 absolute. */
static void
test_codegen_sync_call_proto_dispatch_ask_chan_field_resource(void)
{
    assert_codegen_value(
        "native_sync_call_proto_dispatch_ask_chan_field_resource", 10);
}

/* gitea #207 S2, the method arm's CONCRETE-receiver half: `self.helper(k)`
 * where the helper parks -- a method call ON the receiver used to land in
 * the bare-mention rule unconditionally. 9 absolute. */
static void
test_codegen_sync_call_self_method_call_admitted(void)
{
    assert_codegen_value("native_sync_call_self_method_call_admitted", 9);
}

/* gitea #207 S2, the method arm's receiver: a satisfier that writes
 * through `self` (via its own `mut self` helper) in the fan-out of
 * `r.h.handle(req)` borrows the caller's row object in the caller's frame
 * (gitea #967), so the write counts natively as on the VM: 409. */
static void
test_codegen_sync_call_method_on_tracked_receiver_mut_self_admitted(void)
{
    assert_codegen_value("borrow_method_on_tracked_receiver_mut_self", 409);
}

/* gitea #207 S2, the method arm's ARGUMENT fence: `req` forwarded bare into
 * a dispatch whose satisfier RETURNS it (the gitea #90 share-vs-copy
 * result class) declines by name. VM 442; native must decline. */
static void
test_codegen_sync_call_method_forward_arg_returned_declines(void)
{
    assert_codegen_declines(
        "native_sync_call_method_forward_arg_returned_declines", 442);
}

/* gitea #207 S2 review Blocker: a DENSE parking cycle (sixteen ring
 * members, two call sites each) must be gated in well under a second. The
 * first cycle-admitting gate re-derived every provisional-dependent frame
 * once per call site -- exponential, a timeout at fourteen members; the
 * tentative memo (task_inst_is_native's doc) gates the ring once. 5. */
static void
test_codegen_sync_call_dense_parking_cycle_admitted(void)
{
    assert_codegen_value("native_sync_call_dense_parking_cycle_admitted", 5);
}

/* gitea #207 S2: the cycle memo's "root does not lower" case -- `a` (the
 * root) fails its own fence after `b`'s tentative TRUE was recorded against
 * it; the tentative must be dropped, not promoted, and the program must
 * decline by name on both entries (never crash, never emit). VM 5. */
static void
test_codegen_sync_call_cycle_root_fails_declines(void)
{
    assert_codegen_declines("native_sync_call_cycle_root_fails_declines", 5);
}

/* gitea #170 over the REAL `http.Response` struct: this pins the
 * forwarding mechanism on the real struct AND the mutate-after-forward
 * divergence the whole family exists to refuse, narrowed (as of this
 * slice) to a callee that only touches scalar/str fields directly —
 * `write_response_tls`/`serialize_response` themselves, which ALSO read
 * `r.headers` (a `List[Header]` field), are now admitted too by gitea
 * #155 (test_codegen_tls_http_round_trip pins that shape end-to-end,
 * over real TLS). Loaded through the real loader (http is pure velo — no
 * @extern — so this needs no libffi gating), and compared by OUTPUT
 * rather than an absolute return value: the case prints, it does not
 * return an int. */
static void
test_codegen_sync_call_struct_arg_forward_http_response_native(void)
{
    assert_codegen_loaded_pure(
        "native_sync_call_struct_arg_forward_http_response_admitted");
}

/* gitea #155: the general by-ref FIELD sweep. Each case's own docstring in
 * codegen.velo carries the specific admitted/declined form; the common
 * thread is node_uses_binding_beyond_reads' new FOR / CALL-len / INDEX arms
 * and the helper predicates (expr_is_tracked_container, ct_len_readable,
 * ct_elem_immutable_shareable, field_list_reads_ok) they share. */
static void
test_codegen_sync_call_struct_arg_field_iter_scalar_native(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_field_iter_scalar_admitted", 8);
}

static void
test_codegen_sync_call_struct_arg_field_len_native(void)
{
    assert_codegen_value("native_sync_call_struct_arg_field_len_admitted", 3);
}

static void
test_codegen_sync_call_struct_arg_field_index_native(void)
{
    assert_codegen_value("native_sync_call_struct_arg_field_index_admitted", 1);
}

static void
test_codegen_sync_call_struct_arg_field_nested_list_native(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_field_nested_list_admitted", 9);
}

static void
test_codegen_sync_call_struct_arg_field_loopvar_stored_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_loopvar_stored", 2);
}

static void
test_codegen_sync_call_struct_arg_field_alias_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_alias", 2);
}

static void
test_codegen_sync_call_struct_arg_field_append_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_append", 3);
}

static void
test_codegen_sync_call_struct_arg_field_element_parks_hoists(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_field_element_parks_hoists", 2);
}

static void
test_codegen_sync_call_struct_arg_field_element_readonly_callee_native(void)
{
    assert_codegen_value(
        "native_sync_call_struct_arg_field_element_readonly_callee_admitted",
        4);
}

static void
test_codegen_sync_call_struct_arg_field_tensor_admitted(void)
{
    assert_codegen_value("native_sync_call_struct_arg_field_tensor_admitted",
                         4);
}

/* gitea #155's FOR-arm shapes (a sibling use of the ORIGINAL binding beside
 * the loop variable): the read-only proof still refuses them, but the frame
 * borrow (gitea #967) carries each without a copy, so they lower and agree
 * with the VM. */
static void
test_codegen_sync_call_struct_arg_field_sibling_use_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_sibling_use", 2);
}

static void
test_codegen_sync_call_struct_arg_field_sibling_use_struct_elem_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_sibling_use_struct_elem", 2);
}

static void
test_codegen_sync_call_struct_arg_field_nested_for_sibling_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_nested_for_sibling", 5);
}

static void
test_codegen_sync_call_struct_arg_field_if_arm_sibling_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_if_arm_sibling", 2);
}

static void
test_codegen_sync_call_struct_arg_field_else_after_break_sibling_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_else_after_break_sibling", 2);
}

static void
test_codegen_sync_call_struct_arg_field_index_write_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_index_write", 1);
}

static void
test_codegen_sync_call_struct_arg_field_index_alias_write_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_index_alias_write", 1);
}

static void
test_codegen_sync_call_struct_arg_field_range_len_bound_sibling_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_range_len_bound_sibling", 3);
}

static void
test_codegen_sync_call_struct_arg_field_forwarded_mut_sort_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_forwarded_mut_sort", 3);
}

static void
test_codegen_sync_call_struct_arg_field_nested_comprehension_admitted(void)
{
    assert_codegen_value("borrow_struct_arg_field_nested_comprehension", 3);
}

/* gitea #90 part 1: a sync call to an async task may now hand back a NATIVE
 * velo struct. Each case's own docstring in codegen.velo carries its
 * argument; the common one is that the fence it lifts was about ALIASING
 * (the VM shares the callee's object, a spawn deep-copies it), and that
 * async_call_inputs_alias_free — which runs BEFORE the result fence — is
 * what makes the two indistinguishable: a callee nothing of the caller's
 * reaches by reference can only return a value it built itself.
 *
 * assert_codegen_value, not assert_codegen, wherever the case has no
 * import: these programs are dominated by a COPY both backends perform
 * from one predicate, which is exactly the shape that produces a wrong
 * answer the two SHARE (see assert_codegen_value's own doc). */
static void
test_codegen_sync_call_struct_result_native(void)
{
    assert_codegen_value("native_sync_call_struct_result", 1408);
}

/* The same crossing with BY-REFERENCE fields (str, List, Tensor), so the
 * deep copy — not a flat memcpy — is what is pinned. A shallow crossing
 * reads the child's freed arena: garbage under parity alone, a loud
 * use-after-free under tools/parity-asan.sh (run over this case). */
static void
test_codegen_sync_call_struct_result_byref_fields_native(void)
{
    assert_codegen_value("native_sync_call_struct_result_byref_fields", 2354);
}

/* Through a METHOD on a concrete receiver: the receiver crossing and the
 * `self` fence are unchanged, the struct RESULT is the new half. */
static void
test_codegen_sync_call_struct_result_method_native(void)
{
    assert_codegen_value("native_sync_call_struct_result_method", 2042);
}

/* Through a PROTOCOL dispatch (gitea #133's shape): the result fence is
 * discharged once per reachable implementation, so one inadmissible
 * implementation would decline the whole switch. */
static void
test_codegen_sync_call_struct_result_dispatch_native(void)
{
    assert_codegen_value("native_sync_call_struct_result_dispatch", 2040554);
}

/* BIND-THEN-RETURN: the struct crosses two await boundaries in a row. */
static void
test_codegen_sync_call_struct_result_chain_native(void)
{
    assert_codegen_value("native_sync_call_struct_result_chain", 904);
}

/* The NEGATIVE half, and the reason the widening is a PREDICATE rather
 * than a ctype test: a struct with a field the boundary copy cannot
 * deep-copy (a List of List) still declines. */
static void
test_codegen_sync_call_struct_uncopyable_declines(void)
{
    assert_codegen_declines("native_sync_call_struct_uncopyable_declines", 2);
}

/* gitea #134 CF-S3: `serve` now opens `Domain(isolate=True)`, so a
 * handler's FAULT is CONTAINED -- logged once, its own connection's
 * socket closed by its own teardown, every OTHER connection served
 * normally, the accept loop running to `max_conns` (see the case's own
 * docstring in codegen.velo for the measured peer observation and the
 * DEC-CF-5 argument). Replaces the abort-all pin this case's name
 * echoes (`..._fault_cancels_all`, pre-#134); `assert_case_vm_int` on
 * top of `assert_codegen_loaded_pure` because `main` now returns a real
 * value instead of faulting. */
static void
test_codegen_http_serve_handler_fault_is_contained_native(void)
{
    assert_codegen_loaded_pure("native_http_serve_handler_fault_is_contained");
    assert_case_vm_int("native_http_serve_handler_fault_is_contained", 3011);
}

/* gitea #134 CF-S3 review Blocker: the ownership-model pin for the fix
 * itself, no `http`/fault involved -- a spawned child returns WITHOUT
 * closing its MOVED Socket argument, and the peer must observe EOF at
 * the CHILD's own exit, not only once the spawner's own pool eventually
 * tears down. See the case's own docstring in codegen.velo for the
 * measured pre-fix divergence (101 -> 1) this pins against. */
static void
test_codegen_socket_spawn_move_closes_at_child_exit(void)
{
    assert_codegen_value("native_socket_spawn_move_closes_at_child_exit", 101);
}

/* gitea #134 CF-S3 review Blocker: the pin that actually SEES the bug
 * `..._fault_is_contained`'s own ordering could not -- with `max_conns=2`
 * and the second connection not even attempted until AFTER the crashed
 * one's result is awaited, `serve`'s accept loop is PROVABLY still
 * parked, nowhere near its own return, when the assertion runs. See the
 * case's own docstring in codegen.velo for the measured pre-fix HANG
 * (not a wrong value) this pins against. */
static void
test_codegen_http_serve_handler_fault_closes_promptly_native(void)
{
    assert_codegen_loaded_pure(
        "native_http_serve_handler_fault_closes_promptly");
    assert_case_vm_int("native_http_serve_handler_fault_closes_promptly", 201);
}

/* Backlog #40's pin: a defer mutating the returned variable must not
 * change the caller-visible value — the return captures FIRST, on the
 * main, sync-helper, and fallible ok-wrap paths alike. */
static void
test_codegen_defer_return_capture(void)
{
    assert_codegen("native_defer_return_capture");
}

static void
test_codegen_defer_faulting_return(void)
{
    assert_codegen("native_defer_faulting_return");
}

static void
test_codegen_fallible_stmt_in_defer_body(void)
{
    assert_codegen("native_fallible_stmt_in_defer_body");
}

/* WHERE a fault inside a defer body is blamed (gitea #421): at the defer's
 * own faulting statement, on both backends, on every edge that runs a defer
 * — the VM always stamped it; natively only the #154 cancel-time landings
 * did, so a normal-exit defer fault fell through to the CALLER's statement
 * (or, in `main`, to no position at all). The cancel edge is pinned by the
 * defer_on_cancel_*fault_in_defer cases. `!` and `fail` inside a defer body
 * are compile errors on both backends, so they have no position to pin. */
static void
test_codegen_defer_fault_position(void)
{
    assert_fault_position_after("native_fallible_stmt_in_defer_body",
                                "z = ys[9]", "body\nD1\n");
    assert_fault_position_after("native_defer_fault_position_errdefer",
                                "z = ys[9]", "ED1\n");
    assert_fault_position_after("native_defer_fault_position_loop_iteration",
                                "z = ys[i]", "it\n0\nit\n1\nit\n2\n");
    assert_fault_position_after("native_defer_fault_position_break_edge",
                                "z = ys[i + k]", "0\n");
    assert_fault_position_after("native_defer_fault_position_domain",
                                "z = ys[9]", "in\nD1\n");
    /* The reverse direction: the block's defer runs on the fault edge
     * (§10) and its statements must not claim the site of the return that
     * faulted. */
    assert_fault_position_after(
        "native_defer_fault_position_domain_escape_return", "return ys[9]",
        "D1\n");
    assert_fault_position_after("native_defer_fault_position_main_nested",
                                "z = ys[9]", "body\nD1\n");
    assert_fault_position_after("native_defer_fault_position_parking_callee",
                                "z = ys[9]", "woke\nD1\n");
    assert_fault_position("native_defer_fault_position_method", "z = ys[9]");
}

/* A fault-position row on an ill-typed case is refused with the checker's own
 * message instead of reading as a position mismatch (gitea #371). */
static void
test_codegen_fault_position_refuses_compile_error(void)
{
    velo_lang_loaded_t bad = {0};
    velo_lang_eval_diag_t d = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_case_load_src("\"\"\"m\"\"\"\n"
                                             "task main() -> int:\n"
                                             "    \"\"\"d\"\"\"\n"
                                             "    x: int = \"s\"\n"
                                             "    return x\n",
                                             "cg371_bad", &bad, &d));
    char msg[VELO_LANG_EVAL_ERROR_MAX + 64];
    TEST_ASSERT_FALSE(
        codegen_program_checks_clean(bad.merged, msg, sizeof msg));
    TEST_ASSERT_NOT_NULL(strstr(msg, "compile error at 4:"));
    velo_lang_loaded_free(&bad);

    velo_lang_loaded_t good = {0};
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_case_load("codegen",
                                         "fault_position_match_head_assign",
                                         &good, &d));
    TEST_ASSERT_TRUE(
        codegen_program_checks_clean(good.merged, msg, sizeof msg));
    velo_lang_loaded_free(&good);
}

/* WHERE a fault inside a user dunder that a statement runs IMPLICITLY is
 * blamed (gitea #416): at the dunder's own faulting statement, on both
 * backends, as for an explicit call (innermost wins; #183/#387). The VM runs
 * the dunder in a sub-VM and used to blame the triggering statement. One row
 * per trigger shape: set/dict literal, add/remove/in, d[k], d[k]=v, d.get,
 * the comprehensions, and __str__ under an f-string and str(). */
static void
test_codegen_dunder_fault_position(void)
{
    assert_fault_position("fault_position_dunder_hash_set_literal",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_set_add",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_set_in",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_set_remove",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_dict_literal",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_dict_setitem",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_dict_getitem",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_dict_get_method",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_set_comprehension",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_hash_dict_comprehension",
                          "return 10 // self.v");
    assert_fault_position("fault_position_dunder_eq_set_literal",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_set_add",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_set_in",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_dict_literal",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_dict_setitem",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_dict_getitem",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_eq_set_comprehension",
                          "return 10 // (self.v - o.v) == 0");
    assert_fault_position("fault_position_dunder_str_fstring",
                          "return f\"{10 // self.v}\"");
    assert_fault_position("fault_position_dunder_dict_getitem_missing",
                          "return d[K(1)]");
    assert_fault_position("fault_position_dunder_print_file",
                          "return f\"{10 // self.v}\"");
    assert_fault_position("fault_position_dunder_str_call",
                          "return f\"{10 // self.v}\"");
}

/* The fault ORDER of a missing-element / missing-key operation (gitea #403):
 * a derived struct set's remove() of a missing element, and an augmented
 * `d[k] += f()` / `xs[i] += f()` whose READ faults BEFORE the operand runs --
 * so the operand's print must not appear (the native stdout before the fault
 * is pinned as ""), on the key kinds, the list and the Array. Shape 1 (the
 * derived set) did not reproduce on this base: its row pins the fault
 * position only. */
static void
test_codegen_fault_order_missing_element(void)
{
    assert_fault_position("fault_position_derived_set_remove_missing",
                          ".remove(K(5))");
    assert_fault_position("fault_position_dict_aug_missing_scalar_key",
                          "[5] += bump()");
    assert_fault_position("fault_position_dict_aug_missing_str_key_float",
                          "[\"z\"] -= bump()");
    assert_fault_position("fault_position_list_aug_out_of_range",
                          "[5] += bump()");
    assert_fault_position("fault_position_array_aug_out_of_range",
                          "[i] += bump()");
    assert_codegen_out("aug_hit_runs_operand_once", "rhs\nrhs\n");
    /* gitea #443: the field twins. An augmented `p.v += f()` through a None
     * receiver faults at the READ ("field access on None"), so `f` never runs
     * (stdout ""), on a local, a nested chain and a list element; a plain
     * `p.v = f()` runs `f` first and faults at the store ("field assignment on
     * None"), the VM's order (stdout "rhs\n"). The message half of
     * assert_fault_position pins the text against the VM's own. */
    assert_fault_position("fault_position_none_field_aug_operand",
                          ".v += bump()");
    assert_fault_position("fault_position_none_field_aug_nested",
                          ".v += bump()");
    assert_fault_position("fault_position_none_field_aug_list_elem",
                          ".v += bump()");
    assert_fault_position_after("fault_position_none_field_set_runs_operand",
                                ".v = bump()", "rhs\n");
    assert_fault_position_after(
        "fault_position_none_field_set_nested_runs_operand", ".v = bump()",
        "rhs\n");
    assert_codegen_out("none_field_write_hit_runs_operand_once",
                       "rhs\nrhs\nrhs\nrhs\n");
    assert_codegen("none_field_write_typed_values");
}

/* A `mut` container parameter that is only REBOUND in the callee (gitea #452):
 * the rebind is local on both backends and the emitted C compiles (it used to
 * fail -Werror=unused-but-set-parameter). Absolute output, then the
 * differential. */
void
test_codegen_mut_param_rebind(void)
{
    assert_codegen_out("mut_param_rebind",
                       "[1, 2, 3]\n{\"k\": 2}\n{1}\n3\nkeep\n1\n"
                       "29\n[1, 2, 3]\n"
                       "5\n[1, 2, 3]\n4\n[1, 2, 3, 0]\n"
                       "9\n[1, 2, 3, 0]\n"
                       "2\n[1, 2, 3, 0]\n3\n3\n1\n");
}

/* gitea #423 (#563 S9, DEC-563-6 (a) + DEC-570-3 (a)): a sync-called parking
 * callee beside a spawned SIBLING orders as the VM's inline frames do, on
 * both backends, pinned as ABSOLUTE stdout (docs/lang/execution-order.md D2:
 * a class-D order, exact at `--cores 1` only -- the harness's single core).
 * Natively the callee is a hidden spawn; the runtime hands off at its three
 * edges (types.h velo_credit_record_t::sync_call) and the cancel chain's
 * CALL_JOIN waits for the call's own future. Before S9 native printed
 * `sib start, parkee start, sib mid, parkee end, after call, sib end`,
 * `sib defer, parkee defer` and `parkee defer, sib defer, block defer`. */
void
test_codegen_sync_call_sibling_order(void)
{
    assert_codegen_out("sync_call_sibling_order_uncancelled",
                       "parkee start\nsib start\nparkee end\nafter call\n"
                       "sib mid\nsib end\ntotal 3\n");
    assert_fault_position_after("sync_call_sibling_order_deadline",
                                "t = scd_parkee()",
                                "parkee start\nsib start\nparkee defer\n"
                                "block defer\nsib defer\n");
    assert_codegen_out("sync_call_sibling_order_owner_cancelled",
                       "parkee start\nsib start\nparkee defer\nblock defer\n"
                       "sib defer\nafter\n");
    /* The callee is READY (coop-yielding), not parked, when the cancel
     * sweep lands: velo_scheduler_move_task_front (review-found: without
     * it native printed `sib defer, parkee defer`, deterministically). */
    assert_fault_position_after("sync_call_sibling_order_coop_deadline",
                                "t = scr_parkee()",
                                "parkee start\nsib start\nparkee defer\n"
                                "sib defer\n");
    /* Chained hand-offs: a sync call inside a sync-called callee, each
     * beside its own scope's sibling (diverged on master at the first
     * start). */
    assert_codegen_out("sync_call_sibling_order_nested",
                       "middle start\ninner start\nsib1 start\nsib2 start\n"
                       "inner end\ninner defer\nmiddle after\nsib1 mid\n"
                       "sib2 mid\nsib1 end\nsib1 defer\nsib2 end\n"
                       "sib2 defer\nmiddle defer\nafter call\ntotal 6\n");
    /* gitea #616: NESTED sync calls under a CANCEL -- every open Domain's
     * children are signalled innermost Domain first, through the sync-call
     * chain (docs/lang/README.md "A cancelled task runs its cleanup", rule
     * 1): velo_nursery_cancel descends the chain natively. Before #616
     * native printed `inner defer, sib1 defer, sib2 defer, middle defer`
     * (the outer sweep tail-queued sib1 before middle ran and signalled
     * sib2). */
    assert_fault_position_after("sync_call_sibling_order_nested_deadline",
                                "t = snd_middle()",
                                "middle start\ninner start\nsib1 start\n"
                                "sib2 start\ninner defer\nsib2 defer\n"
                                "sib1 defer\nmiddle defer\n");
    assert_fault_position_after("sync_call_sibling_order_nested3_deadline",
                                "t = sn3_middle()",
                                "leaf start\nsib1 start\nsib2 start\n"
                                "sib3 start\nleaf defer\nd3 block defer\n"
                                "sib3 defer\nsib2 defer\nsib1 defer\n"
                                "inner defer\nd2 block defer\n"
                                "middle defer\nd block defer\n");
    assert_fault_position_after(
        "sync_call_sibling_order_nested_two_siblings_deadline",
        "t = sn2_middle()",
        "inner start\nsib1a start\nsib1b start\nsib2a start\n"
        "sib2b start\ninner defer\nsib2a defer\nsib2b defer\n"
        "sib1a defer\nsib1b defer\nmiddle defer\n");
    assert_codegen_out("sync_call_sibling_order_nested_owner_cancelled",
                       "inner start\nsib1 start\nsib2 start\ninner defer\n"
                       "d2 block defer\nsib2 defer\nsib1 defer\n"
                       "middle defer\nd block defer\nouter defer\ndone\n");
}

/* gitea #207 S2, the E1 cell: a struct (or a protocol's satisfier) holding a
 * `Chan` field crosses INTO a child natively, the channel shared by pointer;
 * it never crosses OUT (a result, a channel element), where the VM refuses
 * it at run time and the C backend declines. */
static void
assert_vm_faults_native_declines(const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, NULL),
        name);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(loaded.merged, sink, &cdiag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc, name);
    velo_lang_loaded_free(&loaded);
}

void
test_codegen_native_struct_with_chan_field(void)
{
    assert_codegen_out("native_struct_with_chan_field_spawn_arg", "7\n");
    assert_codegen_out("native_protocol_with_chan_field_spawn_arg", "0\n42\n");
    assert_vm_faults_native_declines("native_chan_field_result_declines");
    assert_codegen_value("native_chan_field_elem_shares", 5);
    assert_vm_faults_native_declines("native_chan_field_proto_result_declines");
}

/* gitea #207 S1: request channels — `Chan[Req, Resp]`, `ask` / `reply`, the
 * per-task owed-reply obligation (docs/http-resources-design.md §6). Every
 * row pins the ABSOLUTE output, then the VM/native differential; the three
 * fault rows pin both backends' fault position AND text. The native_ask_*
 * corpus also runs under tools/parity-asan.sh (ctest codegen_parity_asan),
 * which is where the cancelled-asker and undelivered-call rows earn their
 * place: their defect class is a UAF/leak parity cannot see. */
void
test_codegen_native_request_channels(void)
{
    assert_codegen_out("native_ask_reply_roundtrip", "r1\nr2\nr3\n");
    assert_codegen_out("native_ask_reply_struct_payload",
                       "200 /c 1 2\n200 /c 2 2\n200 /c 3 2\n");
    assert_codegen_out("native_ask_reply_three_askers_dawdler",
                       "conn 2 got 200\nconn 3 got 300\nconn 1 got 100\n"
                       "mismatches 0\n");
    assert_codegen_out("native_ask_bounded_inbox_parks",
                       "ask 1\nask 2\nask 3\nresource go 1\n"
                       "resource took 1\ngot 101\nresource took 2\n"
                       "got 102\nresource took 3\ngot 103\n");
    assert_fault_position("native_reply_without_pending_faults",
                          "reply(inbox, 1)");
    assert_fault_position("native_recv_twice_owed_faults",
                          "b: int = recv(inbox)");
    assert_fault_position("native_reply_twice_faults", "reply(inbox, a * 3)");
    assert_codegen_out("native_ask_resource_faults_pending_fails", "done\n");
    assert_codegen_out("native_ask_asker_cancelled_reply_dropped",
                       "replied\ndone\n");
    assert_codegen_out("native_ask_undelivered_call_reclaimed", "done\n");
    assert_codegen_out("native_ask_reply_block_contexts", "deferred\n2162\n");
    assert_codegen_out("native_ask_reply_more_contexts",
                       "one\nn2\nn10\nn11\nn12\n");
    assert_codegen_out("native_ask_reply_with_file", "v4\n");
    assert_codegen_out("native_ask_select_arm", "42\n");
    assert_codegen_out("native_ask_loop_first", "14\n");
    /* Review B1: a sync callee replying / taking a call works on its
     * caller's owed table natively, as a VM frame does (gitea #1638). */
    assert_codegen_value("native_reqchan_sync_helper_replies", 42);
    assert_codegen_value("native_reqchan_sync_method_replies", 42);
    assert_codegen_value("native_reqchan_sync_helper_recvs", 42);
    /* Review B2: the value before the channel checks. */
    assert_fault_position_after("native_ask_value_before_closed_check",
                                "r: int = ask(inbox, noisy(3))", "built 3\n");
    assert_fault_position("native_ask_value_fault_wins",
                          "r: int = ask(inbox, 10 // z)");
    /* Review S1: a request channel specializes apart from a plain one. */
    assert_codegen_out("native_ask_generic_chan_specializes", "1\n");
    assert_codegen_out("native_ask_held_request_freed_on_cancel", "done\n");
    /* gitea #479: a close fails the queued calls (and wakes a parked asker
     * into the closed fault) — `closed 0` and no witness line. */
    assert_codegen_out("native_ask_close_fails_queued_calls",
                       "closed 0\ndone\n");
    assert_codegen_out("native_ask_close_fails_queued_and_parked_byref",
                       "re a 1\nclosed 0\ndone\n");
    /* gitea #479 DEC-479-1 (c): a resource that RETURNS without closing —
     * once the run is quiescent with main joining, the queued calls fail
     * (`done`, not the deadlock report); a successor still drains them
     * while its supervisor runs (no over-failing). */
    assert_codegen_out("native_ask_return_fails_queued_calls",
                       "answered 10\nreturning 3\ndone\n");
    assert_codegen_out("native_ask_return_successor_drains",
                       "successor 2\nsum 60\n");
    assert_codegen_out("native_ask_return_fails_queued_and_parked_byref",
                       "re a 1\nreturning 1\ndone\n");
    /* gitea #483: the asker's fault wording follows the reply future's code. */
    assert_fault_position_msg(
        "native_ask_close_message_closed", "r: int = ask(inbox, 1)",
        "ask(): the call was never taken (the channel was closed or its "
        "receiver ended)");
    assert_fault_position_msg_after(
        "native_ask_return_message_never_taken", "r: int = ask(inbox, 1)",
        "returning\n",
        "ask(): the call was never taken (the channel was closed or its "
        "receiver ended)");
    assert_fault_position_after("native_ask_return_message_unanswered",
                                "r: int = ask(inbox, 1)", "took 1\n");
    /* gitea #505: at the quiescence only the calls no live task can still
     * take fail — a LIVE receiver parked elsewhere keeps its queue and
     * answers it, a receiver that RETURNED leaves its queue unheld. */
    assert_codegen_out("native_ask_quiescence_fails_only_unreceived",
                       "serving\nanswered 10\nanswered 20\ndone\n");
    assert_codegen_out("native_ask_quiescence_returned_receiver",
                       "first 2\nserving\nanswered 10\nanswered 20\ndone\n");
    assert_codegen_out("native_ask_quiescence_owner_receives",
                       "serving\nanswered 10\nanswered 20\ndone\n");
    /* ...when nothing is unheld the coarse rule still fails every queued
     * call, and an untrackable receive keeps the coarse rule outright; both
     * then report the #482 deadlock (rc 1, the oracle's and the driver's). */
    assert_codegen_out("native_ask_quiescence_fallback_held", "waiting\n");
    assert_codegen_out("native_ask_quiescence_untrackable_alias", "serving\n");
}

/* gitea #482: a DEADLOCK — the run ends with tasks parked and nothing able
 * to wake them — is a runtime error on both backends (the oracle's rc and
 * the driver's "E"), and single-core the run first cancels and drains the
 * entry's tree, so every parked task's defer runs (the finalization half;
 * codegen_parity_asan runs these instrumented). */
void
test_codegen_native_deadlock_reported(void)
{
    assert_codegen_out("native_deadlock_recv_nobody_sends",
                       "before\nmain cleanup\n");
    assert_codegen_out("native_deadlock_join_parked_child", "child cleanup\n");
}

/* gitea #206 S1a (DEC-206-3): the pure-velo `hashlib.sha1` and `base64`
 * modules against the FIPS 180 and RFC 4648 §10 vectors, compiled AND run on
 * both backends. Absolute expectations (one digit per vector / row), so a
 * wrong digest or a lax decoder fails even when the backends agree. Both
 * modules are pure velo (no @extern), so the VM oracle needs no libffi. */
void
test_codegen_native_sha1_fips_vectors(void)
{
    assert_codegen_loaded_pure_value("native_sha1_fips_vectors", 111111);
}
void
test_codegen_native_base64_rfc4648(void)
{
    assert_codegen_loaded_pure_value("native_base64_rfc4648", 7071010);
}
void
test_codegen_native_http_query_helpers(void)
{
    /* gitea #1357: url_decode/url_encode/parse_query/parse_query_all/
     * query_of; 18 rows, each one digit (1 = held). */
    assert_codegen_loaded_pure_value("native_http_query_helpers",
                                     111111111111111111LL);
}

/* gitea #206 S1b: the WebSocket handshake + codec over loopback, compiled AND
 * run on both backends, each with an absolute expectation. The `websocket`
 * module imports `tls` (a host-symbol @extern; `secrets` supplies the
 * client's mask keys and handshake nonce), so the VM oracle needs libffi: these
 * ride the FFI-gated assert_codegen_tls_value (its gate is libffi, not TLS). */
void
test_codegen_native_ws_accept_key_rfc6455(void)
{
    /* Pure: RFC 6455 §1.3's accept-key vector + is_upgrade's ten rows. */
    assert_codegen_loaded_pure_value("native_ws_accept_key_rfc6455",
                                     1111111111LL);
}
void
test_codegen_native_ws_echo_loopback(void)
{
    /* text, binary, raw pong, fragmented+interleaved ping, the length-form
     * boundaries, Close 1000 echoed; then the one accepted connection. */
    assert_codegen_tls_value("native_ws_echo_loopback", 11111111LL);
}
void
test_codegen_native_ws_handshake_refusals(void)
{
    /* pass-through without ws= (byte-identical status+body), 403, 426 with
     * its version header, bad key 400, pipelined 400; accepted 1 and 5. */
    assert_codegen_loaded_pure_value("native_ws_handshake_refusals",
                                     1111111115LL);
}
void
test_codegen_native_ws_codec_rejects(void)
{
    /* 14 protocol violations each answered with the right Close (1002 /
     * 1007 / 1009, the 1009 from the header alone) + the non-fatal idle
     * timeout. */
    assert_codegen_tls_value("native_ws_codec_rejects", 15);
}
void
test_codegen_native_ws_close_no_double_echo(void)
{
    /* ws_recv(closing=True) returns the peer's Close without echoing it:
     * the server saw 1001 and the client read NOTHING after its Close. */
    assert_codegen_tls_value("native_ws_close_no_double_echo", 10010);
}
void
test_codegen_native_ws_connect_failures(void)
{
    /* ws_connect: non-101 -> WsError(status line, 0, 0) with host_header=,
     * the dialled socket closed (the server joins promptly), and a refused
     * connect -> WsError(_, 0, io != 0). */
    assert_codegen_tls_value("native_ws_connect_failures", 1111);
}
void
test_codegen_native_wss_echo_loopback(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #206 S2: wss over the checked-in fixtures -- ws_connect_tls,
     * the _tls sends (a 70000-byte message crosses the TLS short-write
     * loop both ways), ws_recv_tls's ping answer and closing=True; client
     * digits 11111, then the server's session end code 1000. */
    assert_codegen_tls_args_value("native_wss_echo_loopback",
                                  g_tls_fixture_words, 2, 1111101000LL);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_select_readable_push_while_reading(void)
{
    /* gitea #461: one select over the socket AND a pushed message; 1 ack +
     * 2 pushes on the server, the client saw both pushes then the ack. */
    assert_codegen_value("native_select_readable_push_while_reading", 121);
}
void
test_codegen_native_select_readable_futureless_timeout(void)
{
    /* A Domain-less (light) task's select: timeout, data, then EOF. */
    assert_codegen_value("native_select_readable_futureless_timeout", 1);
}
void
test_codegen_native_select_readable_cancel_parked(void)
{
    /* A task parked on the arm is cancelled by `d.cancel()` and by a block
     * deadline, and unwinds through its defer, on both backends. */
    assert_codegen_value("native_select_readable_cancel_parked", 2);
}
void
test_codegen_native_select_readable_block_deadline(void)
{
    /* The block's deadline cancels its children, not the owner's own wait
     * on the socket. */
    assert_codegen_value("native_select_readable_block_deadline", 1);
}
void
test_codegen_native_select_readable_contexts(void)
{
    /* top level, elif, while, for, match arm, nested select, Domain body,
     * with-file block, struct method. */
    assert_codegen_value("native_select_readable_contexts", 1);
    /* The with-file arm writes into the cwd; clean up after it (gitea #506,
     * the trace_vm_yield_in_with precedent). */
    (void)remove("velo_cg_select_readable_ctx.txt");
}
void
test_codegen_native_select_readable_escapes(void)
{
    /* return / break / fail out of a readable arm. */
    assert_codegen_value("native_select_readable_escapes", 113);
}
void
test_codegen_native_select_readable_tls_buffered(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* A TlsConn readable arm fires on bytes already decrypted in the
     * session (SSL_pending), not after its 2000ms timeout. */
    assert_codegen_tls_args_value("native_select_readable_tls_buffered",
                                  g_tls_fixture_words, 2, 11);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_select_readable_tls_stale_fd(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* A readable arm over a TlsConn whose Socket is closed fires (POLLNVAL
     * is "ready"), rather than spinning until its timeout. */
    assert_codegen_tls_args_value("native_select_readable_tls_stale_fd",
                                  g_tls_fixture_words, 2, 13);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_ws_push_select(void)
{
    /* gitea #461: the websocket push recipe -- one select over the client's
     * socket and the next progress line; 11111 + end code 1000. */
    assert_codegen_tls_value("native_ws_push_select", 1);
}
void
test_codegen_native_http_handler_chan_field(void)
{
    /* gitea #476: a plain Handler holding a bounded Chan, served through
     * serve_ready; handle's send parks on the FIELD operand. 111. */
    assert_codegen_loaded_pure_value("native_http_handler_chan_field", 111);
}
void
test_codegen_native_ws_push_handler_chan_field(void)
{
    /* gitea #476: the ws= push recipe with the Chan held by the WsHandler;
     * session recvs from its field, then the #461 select loop. */
    assert_codegen_tls_value("native_ws_push_handler_chan_field", 1);
}
void
test_codegen_native_chan_park_field_operand(void)
{
    /* gitea #476: send/recv parks whose channel operand is a (nested)
     * struct field read, under the chan-cap latch. */
    assert_codegen_value("native_chan_park_field_operand", 1);
}
void
test_codegen_native_chan_park_field_none(void)
{
    /* gitea #476 review: a field operand over a None struct faults before
     * the park (bounded send and recv), never a NULL channel. */
    assert_codegen("native_chan_park_field_none_send");
    assert_codegen("native_chan_park_field_none_recv");
}
void
test_codegen_native_receiver_nested_field_read(void)
{
    /* A sync call to an async method whose body reads a NESTED field chain
     * of its receiver: the copy tier, the borrow tier, a None link, and a
     * chain ending in a by-ref value appended to through a local alias (the
     * frame borrow, gitea #967). */
    assert_codegen_out("receiver_nested_field_read", "x 12\n");
    assert_codegen_out("receiver_nested_field_read_rw", "hits 9\n");
    assert_codegen_out("receiver_nested_field_read_none", "got\n");
    assert_codegen_value("borrow_receiver_nested_byref_read", 3);
}
void
test_codegen_native_chan_field_methods(void)
{
    /* send / recv / close on a Chan field of `self` inside struct methods. */
    assert_codegen_value("chan_field_method_send_recv", 79);
    assert_codegen_value("chan_field_method_parks_twice", 214);
    assert_codegen_value("chan_field_method_two_fields", 1320);
    assert_codegen_value("chan_field_method_recv_loop", 156);
    assert_codegen_value("chan_field_method_bounded_send_parks", 556);
    /* 7 * 10 + 8; the third receive faults (exit 1) before its print. */
    assert_codegen_out("chan_field_method_closed_drain", "78\n");
    assert_codegen_value("chan_field_method_reassigned_field", 9);
    assert_codegen_value("chan_field_method_after_join", 1);
    assert_codegen_value("borrow_chan_field_assign_after_join", 51);
}
void
test_codegen_native_ws_codec_fuzz(void)
{
    /* 200 seeded messages echoed identically; one connection accepted. */
    assert_codegen_tls_value("native_ws_codec_fuzz", 2001);
}

/* A faulting `__str__` under print writes NOTHING (gitea #439). Each case
 * prints "pre", then a print whose render runs a `__str__` that divides by
 * zero, then "post": stdout must be exactly "pre\n" on BOTH backends (the VM
 * through a captured print stream) — not the dunder's fault-edge default
 * ("k0"), the earlier arguments, or a lone newline — and "post" never appears.
 * Both backends' fault position is the dunder's own statement (#416).
 * The f-string and enum rows are REGRESSION GUARDS only: their `__str__` runs
 * while the argument is evaluated, where the argument guard already skipped
 * the write; the single/middle/list/dict/sum/file rows reach the staging. */
static void
test_codegen_print_faulting_str_writes_nothing(void)
{
    const char *needle = "return f\"k{10 // self.v}\"";
    const char *names[] = {
        "print_faulting_str_single",        "print_faulting_str_middle_arg",
        "print_faulting_str_fstring",       "print_faulting_str_in_list",
        "print_faulting_str_in_dict_value",
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        assert_fault_position_impl(names[i], needle, "pre\n", true);
    }
    /* The sum arm (CT_SUM render): the variant's dunder faults. */
    assert_fault_position_impl("print_faulting_str_sum",
                               "return f\"b{10 // self.v}\"", "pre\n", true);
    /* print(file=): the File holds exactly the earlier line. The VM runs
     * first and the native run re-creates the file ("w"), so what is left is
     * the NATIVE run's content. */
    remove("velo_cg_print_staged.tmp");
    assert_fault_position_impl("print_faulting_str_to_file", needle, "", true);
    {
        FILE *pf = fopen("velo_cg_print_staged.tmp", "rb");
        TEST_ASSERT_NOT_NULL_MESSAGE(pf, "the native run wrote no file");
        char got[64] = {0};
        size_t gn = fread(got, 1, sizeof got - 1, pf);
        fclose(pf);
        got[gn] = '\0';
        TEST_ASSERT_EQUAL_STRING_MESSAGE("pre\n", got,
                                         "print_faulting_str_to_file");
        remove("velo_cg_print_staged.tmp");
    }
    assert_fault_position_impl("print_faulting_str_enum",
                               "return f\"m{10 // int(self)}\"", "pre\n", true);
}

static void
test_codegen_local_declared_in_defer_body(void)
{
    assert_codegen("native_local_declared_in_defer_body");
}

static void
test_codegen_defer_local_in_suspending_task(void)
{
    assert_codegen("native_defer_local_in_suspending_task");
}

static void
test_codegen_generic_struct_17_insts(void)
{
    assert_codegen("native_generic_struct_17_insts");
}

static void
test_codegen_dict_enum_key(void)
{
    assert_codegen("native_dict_enum_key");
}

static void
test_codegen_dict_bool_key(void)
{
    assert_codegen("native_dict_bool_key");
}

static void
test_codegen_dict_char_key(void)
{
    assert_codegen("native_dict_char_key");
}

static void
test_codegen_dict_enum_key_spawn_arg(void)
{
    assert_codegen("dict_enum_key_spawn_arg");
}

static void
test_codegen_float_container_print(void)
{
    assert_codegen("native_float_container_print");
}

static void
test_codegen_dict_ii_print(void)
{
    assert_codegen("native_dict_ii_print");
}

static void
test_codegen_dict_nested_value(void)
{
    assert_codegen("native_dict_nested_value");
}

static void
test_codegen_dict_comp_filtered(void)
{
    assert_codegen("native_dict_comp_filtered");
}

static void
test_codegen_dict_struct_key(void)
{
    assert_codegen("native_dict_struct_key");
}

static void
test_codegen_dict_struct_key_only(void)
{
    assert_codegen("native_dict_struct_key_only");
}

static void
test_codegen_tuple_field(void)
{
    assert_codegen("native_tuple_field");
}

static void
test_codegen_tuple_print(void)
{
    assert_codegen("native_tuple_print");
}

static void
test_codegen_tuple_field_only_string(void)
{
    assert_codegen("native_tuple_field_only_string");
}

static void
test_codegen_tuple_generic_arg(void)
{
    assert_codegen("native_tuple_generic_arg");
}

static void
test_codegen_tuple_in_container(void)
{
    assert_codegen("native_tuple_in_container");
}

static void
test_codegen_tuple_generator(void)
{
    assert_codegen("native_tuple_generator");
}

/* gitea #218: `==`/`!=` on a List of Tuples (and a Dict's VALUE, the same
 * mechanism) used to decline natively — tuples ride a container's int64
 * slot as an ARENA POINTER (the struct_is_native elimination arc), and the
 * container-equality emitter's raw-slot dispatch (velo_cglist_i64_eq and
 * its Dict siblings) had no case for a tuple-typed element/value, so the
 * gate never admitted the shape at all (the per-shape tuple `_eq` helper
 * existed for a BARE tuple's own `==` but nothing called it for a
 * container element). Fixed by emitting three per-shape container
 * variants beside each shape's by-value `_eq` (emit_tuple_container_eq,
 * codegen.c: `_list_eq`/`_dict_eq`/`_dict_ii_eq`), gated by the SAME
 * tuple_shape_eq_ok predicate (now shared, not three independent copies of
 * the "every position is natively comparable" loop) that decides whether
 * the by-value `_eq` gets emitted at all — a Set is not widened here: a
 * Set[Tuple] dedups through the composite key rules instead
 * (docs/composite-keys-design.md).
 * Each assert_codegen_value pins an ABSOLUTE result rather than only VM
 * parity (CLAUDE.md: parity alone cannot tell a real fix from a shared
 * wrong answer), covering: equal lists (distinct allocations, so a raw
 * pointer-slot compare — the pre-fix behaviour — would say unequal),
 * different length, same length with one differing element, `!=`, a
 * str-keyed Dict value with the two dicts' entries inserted in OPPOSITE
 * order (proving the key-driven walk does not assume index alignment), an
 * int-keyed Dict value with bool/float positions, a three-position tuple
 * (arity is not hardcoded to two), and a float tuple position's IEEE
 * semantics ([nan] != [nan], [-0.0] == [0.0] — inherited from the by-value
 * `_eq`'s own plain-double `==`, not a byte-for-byte struct compare that
 * would get both wrong the opposite way). */
void
test_codegen_container_tuple_eq(void)
{
    assert_codegen_value("native_list_tuple_eq", 9);
    assert_codegen_value("native_dict_si_tuple_value_eq", 10);
    assert_codegen_value("native_dict_ii_tuple_value_eq", 1);
    assert_codegen_value("native_list_tuple3_eq", 1);
    assert_codegen_value("native_list_tuple_float_position_eq", 10);
}

/* gitea #300: `==`/`!=` on a NESTED container (List[List[T]],
 * Dict[K, List[T]], List[Dict[..]], to any depth) used to decline
 * natively — unlike a tuple element (#218), a List/Dict element has NO
 * per-shape STRUCT TYPE and no fixed by-value `_eq`, since every List is
 * `velo_list_i64` and every str-keyed Dict `velo_cgdict` regardless of
 * what it holds; the container-equality gate's element-ctype check simply
 * had no case for "the element is itself a container". Fixed by a
 * RECURSIVE mint (emit_nest_container_eq, named by emit_nest_cname) that
 * walks index/key-by-key and dispatches each element/value by its own
 * type — a fixed GLOBAL helper (velo_cglist_i64_eq and its str/f64
 * siblings) for a scalar/str/float leaf, the #218 per-shape helper for a
 * TUPLE leaf, or (recursively) this same mint family one level deeper —
 * unified under ONE predicate both the gate and the emitter now share
 * (container_value_eq_ok, codegen_gate.c/codegen.c), generalizing
 * tuple_shape_eq_ok rather than sitting beside it as a fourth ad hoc
 * arm. Each assert_codegen_value pins an ABSOLUTE result (CLAUDE.md:
 * parity alone cannot tell a real fix from a shared wrong answer),
 * covering: 2-deep and 3-deep List[List[...]] (equal, a differing leaf
 * element, and a length mismatch at an OUTER level), a str-keyed Dict
 * value with the two dicts' entries inserted in OPPOSITE order (the
 * key-driven walk does not assume index alignment), the int-keyed Dict
 * twin, a List whose element is a Dict, the UNIFORM-tuple shape
 * (`List[Tuple[int, int]]`, which the checker collapses onto a plain
 * `List[List[int]]` and so reaches this SAME mechanism rather than
 * #218's — the exact gap #300 was filed to close), and float IEEE
 * semantics inside a nested list ([nan] != [nan], [-0.0] == [0.0]). A
 * duplicate-definition regression this feature shipped WITH (a uniform
 * tuple and a genuine nested list share one C representation but are
 * DIFFERENT front-end types, so the per-program dedup keys on the
 * RENDERED NAME rather than velo_lang_type_eq — see nest_eq_cname_buf's
 * own doc) is pinned by its OWN case,
 * native_nested_list_and_uniform_tuple_shape_collision_eq — NOT by
 * native_uniform_tuple_as_nested_list_eq and native_nested_list_eq
 * running elsewhere in this same suite, since each `@case` is its own
 * INDEPENDENT compilation (its own cg_t, its own dedup array): neither
 * alone can catch a collision that only happens when BOTH shapes are
 * minted into ONE program (velo-reviewer finding, 2026-09-26 — an
 * earlier version of this comment claimed the coverage the two separate
 * cases do not actually provide). The collision case puts both `==`
 * operators in ONE `main()` for exactly that reason; a name-collision
 * regression there fails to COMPILE, not merely mis-assert. */
void
test_codegen_nested_container_eq(void)
{
    assert_codegen_value("native_nested_list_eq", 9);
    assert_codegen_value("native_nested_list3_eq", 1);
    assert_codegen_value("native_dict_si_list_value_eq", 10);
    assert_codegen_value("native_dict_ii_list_value_eq", 1);
    assert_codegen_value("native_list_dict_si_eq", 1);
    assert_codegen_value("native_uniform_tuple_as_nested_list_eq", 1);
    assert_codegen_value("native_nested_list_float_nan_negzero_eq", 101);
    assert_codegen_value(
        "native_nested_list_and_uniform_tuple_shape_collision_eq", 11);
}

static void
test_codegen_sync_call_to_async(void)
{
    assert_codegen("native_sync_call_to_async");
}

static void
test_codegen_sync_call_in_domain(void)
{
    assert_codegen("native_sync_call_in_domain");
}

static void
test_codegen_sync_call_domain_only(void)
{
    assert_codegen("native_sync_call_domain_only");
}

static void
test_codegen_sync_call_chan_owner(void)
{
    assert_codegen("native_sync_call_chan_owner");
}

/* gitea #242: a `Chan[T]` ARGUMENT crossing a PLAIN SYNC CALL to an async
 * task -- chan_arg_shares_task_boundary's admission in
 * async_call_inputs_alias_free. ABSOLUTE values throughout (assert_codegen_
 * value, never bare assert_codegen): the two backends could share a wrong
 * answer if the channel crossing silently dropped or duplicated a value,
 * which assert_codegen (VM-vs-native agreement only) would not catch. */
static void
test_codegen_sync_call_chan_arg_sibling_sends(void)
{
    assert_codegen_value("native_sync_call_chan_arg_sibling_sends", 9);
}

static void
test_codegen_sync_call_chan_arg_forwards_to_own_spawn(void)
{
    assert_codegen_value("native_sync_call_chan_arg_forwards_to_own_spawn", 14);
}

static void
test_codegen_sync_call_chan_arg_sibling_recvs(void)
{
    assert_codegen_value("native_sync_call_chan_arg_sibling_recvs", 20);
}

static void
test_codegen_sync_call_chan_arg_bounded_backpressure(void)
{
    assert_codegen_value("native_sync_call_chan_arg_bounded_backpressure", 27);
}

static void
test_codegen_sync_call_chan_arg_str_element(void)
{
    assert_codegen_value("native_sync_call_chan_arg_str_element", 15);
}

static void
test_codegen_sync_call_chan_arg_struct_element(void)
{
    assert_codegen_value("native_sync_call_chan_arg_struct_element", 22);
}

static void
test_codegen_sync_call_chan_arg_closed_drained_after(void)
{
    assert_codegen_value("native_sync_call_chan_arg_closed_drained_after", 14);
}

static void
test_codegen_sync_call_chan_arg_forwarded_into_own_sync_call(void)
{
    assert_codegen_value(
        "native_sync_call_chan_arg_forwarded_into_own_sync_call", 20);
}

/* gitea #248: async_call_inputs_alias_free had a disjunct for a `Chan[T]`
 * argument (chan_arg_shares_task_boundary, gitea #242) but none for a
 * PROTOCOL/SUM one, so it fell into the catch-all and declined every such
 * call outright — found live in gitea #241 (the http.serve wrapper). The
 * VM runs the blocked call against the caller's own {tag, obj} velo_cgproto
 * IN PLACE; the spawn hands the child a velo_cgproto_copy DEEP COPY, so this
 * is admitted on exactly the struct arm's own proof (param_is_read_only) —
 * a bare forward into the callee's OWN spawn counts as a read (gitea #181,
 * AST-shape only, so it applies to a protocol/sum binding unchanged), while
 * ANY method call or `match` directly on the tracked binding does not.
 *
 * Each case's own docstring in codegen.velo records a review finding worth
 * repeating here: `pt` (the CALLEE's own declared parameter type) is what
 * routes a call into this arm, not the caller's argument's own ctype — so a
 * case whose local is declared with the CONCRETE struct type reaches this
 * arm exactly the same way a `Handler`-typed local does (param_ctype reads
 * the callee's declaration either way), and does NOT by itself prove the
 * WHOLE-FAMILY boundary check (cgproto_type_crosses_boundary_ok) is being
 * consulted rather than the single-struct one (struct_crosses_boundary_ok)
 * — only a program where the two checks actually disagree can prove that;
 * see _widened_struct_family_declines below. */
static void
test_codegen_sync_call_protocol_arg_forward_to_spawn(void)
{
    assert_codegen_value("native_sync_call_protocol_arg_forward_to_spawn", 42);
}

static void
test_codegen_sync_call_protocol_arg_widened_struct_family_declines(void)
{
    assert_codegen_declines(
        "native_sync_call_protocol_arg_widened_struct_family_declines", 5);
}

static void
test_codegen_sync_call_protocol_arg_method_declines(void)
{
    assert_codegen_declines("native_sync_call_protocol_arg_method_declines", 1);
}

static void
test_codegen_sync_call_protocol_arg_uncrossable_declines(void)
{
    assert_codegen_declines(
        "native_sync_call_protocol_arg_uncrossable_declines", 5);
}

static void
test_codegen_sync_call_sum_arg_forward_to_spawn(void)
{
    assert_codegen_value("native_sync_call_sum_arg_forward_to_spawn", 20);
}

static void
test_codegen_sync_call_protocol_arg_used_after_call(void)
{
    assert_codegen_value("native_sync_call_protocol_arg_used_after_call",
                         111112);
}

/* gitea #284: a Socket argument crosses a sync-call-to-async boundary as a
 * BORROW (async_call_inputs_alias_free's new CT_SOCKET/CT_FILE arm,
 * node_spawns_with_bare_name's own doc, codegen.c) -- the caller uses the
 * SAME socket again right after the call returns, and closes it itself. */
static void
test_codegen_sync_call_socket_arg_used_after_call(void)
{
    assert_codegen_value("native_sync_call_socket_arg_used_after_call", 7);
}

/* gitea #284: the File twin -- same borrow, same emitter flag
 * (`borrow_handles`, codegen_async.c), a different pool. */
static void
test_codegen_sync_call_file_arg_used_after_call(void)
{
    assert_codegen_value("native_sync_call_file_arg_used_after_call", 302);
    /* Written into the CWD by the .velo program itself (gitea #149; the
     * language has no file-delete builtin), same idiom as
     * native_file_move_spawn_writer above. */
    (void)remove("native_sync_call_file_arg_used_after_call.tmp");
}

/* gitea #284, the #246 fd-count discipline applied to the new borrow: a
 * single task's own listen/connect/accept/close sequence, so the count
 * cannot race a sibling's own still-open fd. Imports `path`, so this goes
 * through the real loader (assert_codegen_loaded_pure_value), like the File
 * move case's own fd-count pin above. */
static void
test_codegen_sync_call_socket_arg_fd_count_restored(void)
{
    assert_codegen_loaded_pure_value(
        "native_sync_call_socket_arg_fd_count_restored", 30301);
}

/* gitea #167 — a sync call to a PARKING velo task as a `match` SUBJECT.
 *
 * ABSOLUTE values, not bare assert_codegen: the subject is filled by the
 * SAME two halves the `x = f(...)` binding goes through
 * (lower_native_async_call_root + emit_async_await_park_into), so a fault in
 * that shared lowering is one both backends could share — and
 * assert_codegen, which compares them to each other, is blind to a wrong
 * answer they share by construction. */
static void
test_codegen_match_subject_call_to_async(void)
{
    assert_codegen_value("native_match_subject_call_to_async", 11);
}

static void
test_codegen_match_subject_call_str(void)
{
    assert_codegen_value("native_match_subject_call_str", 7);
}

static void
test_codegen_match_subject_call_in_domain(void)
{
    assert_codegen_value("native_match_subject_call_in_domain", 60);
}

static void
test_codegen_match_subject_call_loop(void)
{
    assert_codegen_value("native_match_subject_call_loop", 106);
}

static void
test_codegen_match_subject_call_nested(void)
{
    assert_codegen_value("native_match_subject_call_nested", 1000);
}

/* gitea #243: a parking, fallible SOCKET-PARK builtin (sock_read/sock_recv)
 * or a channel `recv` used DIRECTLY as a `match` SCRUTINEE, mirroring the
 * #156 (`tls`) and #167 (a user task/method) hoists just above but for the
 * two remaining syntactic park builtins. ABSOLUTE values, not bare
 * assert_codegen, for the same reason #167's own comment gives just above:
 * the subject is filled by the SAME shared emitter the ordinary
 * `x = <op>(...)` binding goes through (emit_async_socket_park_into /
 * emit_async_socket_read_park_into / emit_async_recv_park_into), so a fault
 * in that shared lowering could be one both backends share — comparing them
 * to each other would be blind to a wrong answer they share by
 * construction. */
static void
test_codegen_match_subject_sock_read_ok(void)
{
    assert_codegen_value("native_match_subject_sock_read_ok", 1);
}

static void
test_codegen_match_subject_sock_read_timeout(void)
{
    assert_codegen_value("native_match_subject_sock_read_timeout", 1);
}

static void
test_codegen_match_subject_sock_recv(void)
{
    assert_codegen_value("native_match_subject_sock_recv", 1);
}

static void
test_codegen_match_subject_recv_chan_int(void)
{
    assert_codegen_value("native_match_subject_recv_chan_int", 6);
}

static void
test_codegen_match_subject_recv_chan_str(void)
{
    assert_codegen_value("native_match_subject_recv_chan_str", 11);
}

static void
test_codegen_match_subject_sock_read_if_body(void)
{
    assert_codegen_value("native_match_subject_sock_read_if_body", 1);
}

static void
test_codegen_match_subject_sock_read_method_body(void)
{
    assert_codegen_value("native_match_subject_sock_read_method_body", 1);
}

/* gitea #243 review Blocker: a hoisted match-subject park's own OPERANDS
 * must be re-vetted (match_subject_park_hoist_ok), not just its callee's
 * name/kind -- else a park-bearing argument or a side-effecting recv
 * channel expression reaches an emitter that either emits uncompilable C
 * or evaluates a side effect more than once (a silent DIVERGENCE). The
 * parking argument hoists to a binding first (gitea #310). */
static void
test_codegen_match_subject_sock_read_arg_parks_hoists(void)
{
    assert_codegen_value("native_match_subject_sock_read_arg_parks_hoists", 1);
}

/* A call-valued channel under a recv match subject runs once (the park
 * hoist binds it ahead of the park), so "pick" prints once on both. */
static void
test_codegen_match_subject_recv_nonident_chan(void)
{
    assert_codegen_value("native_match_subject_recv_nonident_chan", 5);
}

static void
test_codegen_match_subject_call_struct(void)
{
    assert_codegen_value("native_match_subject_call_struct", 5);
}

static void
test_codegen_match_subject_call_byref_arg(void)
{
    assert_codegen_value("native_match_subject_call_byref_arg", 50);
}

/* gitea #171 WIDENED hoisted_async_call_ok to a dotted (method) callee, once
 * the root fix (task_boundary_needs_proto_copy) made a fallible method's own
 * boundary crossing safe to admit anywhere. This was
 * `test_codegen_match_subject_method_declines` (a pinned refusal): the
 * BINDING form's fallible-method lowering emitted uncompilable C, so
 * admitting the identical callee here would have traded a decline for
 * broken C rather than for a lowering (match_subject_async_call_ok's old
 * doc carried the measurement). This method is non-fallible and so never
 * touched that bug — it declined only because the shape test was
 * IDENT-only.
 *
 * A SECOND decline used to sit here too — call_to_async_ok's by-ref-
 * ARGUMENT fence (#90's crossing) — and gitea #170 is exactly why it
 * doesn't anymore: see test_codegen_match_subject_call_byref_deep_admitted
 * just below, which used to be this test's `_declines` sibling. */
static void
test_codegen_match_subject_method_admitted(void)
{
    assert_codegen_value("native_match_subject_method_admitted", 80);
}

/* gitea #171's own root shape, pinned with an ABSOLUTE value rather than
 * merely a non-decline: a FALLIBLE parking struct METHOD as the hoisted
 * `match` SUBJECT. Before the root fix this exact shape's BINDING-form twin
 * emitted an implicit `velo_cgproto_copy` declaration and a `velo_cgproto`
 * assigned from an `int` (program_needs_proto_copy never asked a struct/enum
 * METHOD whether its own boundary crossing needed the definition) — a fault
 * here would have surfaced as either a compile error (assert_codegen alone
 * would have caught it) or a wrong VALUE (which only assert_codegen_value
 * catches), so this is the absolute-value pin CLAUDE.md's own codegen-parity
 * rule asks for. */
static void
test_codegen_match_subject_fallible_method_admitted(void)
{
    assert_codegen_value("native_match_subject_fallible_method_admitted", 5);
}

/* gitea #170 FLIPPED THIS CASE from decline to admit, and it is the first
 * REAL (pre-existing, not authored for #170's own sweep) program the
 * transitive read-only proof was found to widen: `use`'s body forwards its
 * struct argument `r` bare to `again(r)`, and `again`'s own body reads only
 * `r.path` — a `str` field, already admitted by the pre-#170 rule — so the
 * forward is now provably read-only. Before #170, `use(r)`'s bare-name
 * mention of `r` as `again`'s argument declined regardless of what `again`
 * did with it, which is the exact gap #170 closes. Was
 * `native_match_subject_call_byref_deep_declines` /
 * `assert_codegen_declines(..., 5)`; both backends now agree on 5. */
static void
test_codegen_match_subject_call_byref_deep_admitted(void)
{
    assert_codegen_value("native_match_subject_call_byref_deep_admitted", 5);
}

/* gitea #169 — a sync call to a PARKING velo task as a BARE DISCARDED
 * STATEMENT. `hoisted_async_call_ok` extends #167's `match`-subject predicate
 * to this second position; the same reasoning for ABSOLUTE values applies
 * unchanged (the statement and the binding/subject positions share the same
 * emit_async_await_park_into body, so a fault in it is one every position
 * could share, and assert_codegen alone would be blind to that). */
static void
test_codegen_expr_stmt_call_error_half_discarded(void)
{
    assert_codegen_value("native_expr_stmt_call_error_half_discarded", 6);
}

static void
test_codegen_expr_stmt_call_none(void)
{
    assert_codegen_value("native_expr_stmt_call_none", 15);
}

static void
test_codegen_expr_stmt_call_in_domain(void)
{
    assert_codegen_value("native_expr_stmt_call_in_domain", 21);
}

static void
test_codegen_expr_stmt_call_loop(void)
{
    assert_codegen_value("native_expr_stmt_call_loop", 60);
}

static void
test_codegen_expr_stmt_call_matcharm(void)
{
    assert_codegen_value("native_expr_stmt_call_matcharm", 33);
}

static void
test_codegen_expr_stmt_call_byref_arg(void)
{
    assert_codegen_value("native_expr_stmt_call_byref_arg", 77);
}

static void
test_codegen_expr_stmt_call_sequence(void)
{
    assert_codegen_value("native_expr_stmt_call_sequence", 11);
}

/* gitea #171 widened this position's own shape test alongside the `match`
 * subject's (they share hoisted_async_call_ok). Was
 * `test_codegen_expr_stmt_dotted_declines`: a non-IDENT (dotted/method)
 * callee, held back for the measured reason the BINDING form's
 * fallible-method lowering emitted uncompilable C — now fixed at the root
 * (task_boundary_needs_proto_copy), so the dotted shape test itself could
 * finally widen. call_to_async_ok's by-ref-ARGUMENT fence (#90's crossing,
 * widened for List/Set/Dict by #329) is exercised at THIS position by
 * test_codegen_expr_stmt_byref_container_arg_admitted just below — it
 * used to be the one remaining decline here and is now admitted. */
static void
test_codegen_expr_stmt_dotted_method_admitted(void)
{
    assert_codegen_value("native_expr_stmt_dotted_method_admitted", 80);
}

/* gitea #171's own root shape as a bare DISCARDED statement: the fulfil path
 * deep-copies the error union's error half through velo_cgproto_copy
 * whether or not the caller ever reads the result — an absolute-value pin
 * (not merely a non-decline) because a fault in task_boundary_needs_proto_copy
 * would surface as a compile error OR a wrong value depending on which half
 * of the union it mis-detects, and only the former is visible to a bare
 * assert_codegen. */
static void
test_codegen_expr_stmt_fallible_dotted_method_admitted(void)
{
    assert_codegen_value("native_expr_stmt_fallible_dotted_method_admitted",
                         80);
}

/* gitea #329: RENAMED from native_expr_stmt_byref_mutable_declines (it
 * pinned the sync-call-to-async argument fence's then-categorical List/
 * Set/Dict decline at a DISCARDED EXPR_STMT call root; #329's widening --
 * the crossing table's SYNC_ASYNC_ARG / CG_CROSS_CONTAINER cell,
 * COPY gated on REQ_READ_ONLY -- admits a READ-ONLY List argument
 * at this root shape now, the same proof the LET-bound census pins use.
 * See codegen_cross.c's cross_sync_async_arg for why a MUTATING callee
 * still declines here (a measured ASan finding, not an unbuilt proof). */
static void
test_codegen_expr_stmt_byref_container_arg_admitted(void)
{
    assert_codegen_value("native_expr_stmt_byref_container_arg_admitted", 6);
}

/* The per-iteration future reclaim's EMISSION pin. Await-bearing programs
 * cannot run under this harness's in-process VM oracle (see the slice-2
 * note above test_codegen_edges_selection), so BEHAVIOR parity lives in the
 * system codegen-parity suite (examples async_await_loop.velo — recycled —
 * and async_await_reread.velo — the gate-declined re-read shape); this grep
 * proves the recycle is (and is not) EMITTED. A lost recycle regresses
 * silently to the pool-until-end-of-run growth; a recycle where the gate
 * must decline reads a NULLed binding forever (review repro: parked owner,
 * silent zero), not a crash. */
static void
test_codegen_future_recycle(void)
{
    /* Eligible: every occurrence of h is a spawn-bind LHS or a plain-await
     * operand, one await per mint. */
    char *text = emit_program_text("\"\"\"m\"\"\"\n"
                                   "task w(n: int) -> int:\n"
                                   "    \"\"\"c\"\"\"\n"
                                   "    return n * 2\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"loop\"\"\"\n"
                                   "    mut total: int = 0\n"
                                   "    with Domain() as d:\n"
                                   "        mut i: int = 0\n"
                                   "        while i < 3:\n"
                                   "            h = spawn w(i) inside d\n"
                                   "            v: int = await h\n"
                                   "            total = total + v\n"
                                   "            i = i + 1\n"
                                   "    return total\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_lang_future_recycle("),
                                 "a loop's awaited, consumed future "
                                 "binding must recycle at the await");
    free(text);

    /* Declined: a double await of ONE mint — the second await must re-read
     * the still-live cell; a recycle at the first would be a UAF. */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task w2() -> int:\n"
                             "    \"\"\"c\"\"\"\n"
                             "    return 21\n"
                             "task main() -> int:\n"
                             "    \"\"\"double await\"\"\"\n"
                             "    mut total: int = 0\n"
                             "    with Domain() as d:\n"
                             "        h = spawn w2() inside d\n"
                             "        a: int = await h\n"
                             "        b: int = await h\n"
                             "        total = a + b\n"
                             "    return total\n");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_lang_future_recycle("),
        "a twice-awaited single mint must NOT recycle (the second await "
        "re-reads the cell)");
    free(text);

    /* Declined: the binding rides a SELECT — the select machinery polls the
     * cell outside the plain-await path, so it must stay pooled. */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task w3() -> int:\n"
                             "    \"\"\"c\"\"\"\n"
                             "    return 7\n"
                             "task main() -> int:\n"
                             "    \"\"\"select\"\"\"\n"
                             "    mut y: int = 0\n"
                             "    with Domain() as dom:\n"
                             "        f = spawn w3() inside dom\n"
                             "        select:\n"
                             "            case x = await f:\n"
                             "                y = x + 1\n"
                             "    return y\n");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_lang_future_recycle("),
                             "a select-multiplexed future must NOT recycle");
    free(text);

    /* Declined: ONE mint outside the loop, the await inside — one cell, N
     * await executions; the occurrence counts are 1-and-1 but the pairing
     * rule (a mint EARLIER IN THE SAME STATEMENT LIST) must refuse it. */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task w4() -> int:\n"
                             "    \"\"\"c\"\"\"\n"
                             "    return 21\n"
                             "task main() -> int:\n"
                             "    \"\"\"re-read\"\"\"\n"
                             "    mut total: int = 0\n"
                             "    with Domain() as d:\n"
                             "        h = spawn w4() inside d\n"
                             "        mut i: int = 0\n"
                             "        while i < 3:\n"
                             "            v: int = await h\n"
                             "            total = total + v\n"
                             "            i = i + 1\n"
                             "    return total\n");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_lang_future_recycle("),
        "a mint outside the awaiting loop must NOT recycle (one cell, N "
        "await executions)");
    free(text);
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    /* THE VM ORACLE RUNS IN THIS PROCESS, so this process must have the SAME
     * SIGPIPE disposition the compiled side's driver does. The whole argument
     * -- and the case that measured it -- lives on velo_test_ignore_sigpipe
     * itself. */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_codegen_tuple_spawn_copy_emitted);
    RUN_TEST(test_codegen_tuple_select_loop_native);
    RUN_TEST(test_codegen_tuple_await_reassign_native);
    RUN_TEST(test_codegen_chan_byref_tuple);
    RUN_TEST(test_codegen_chan_byref_tuple_undelivered);
    RUN_TEST(test_codegen_chan_shadow_send);
    RUN_TEST(test_codegen_chan_shadow_chan_ctor);
    RUN_TEST(test_codegen_chan_shadow_recv_coexists);
    RUN_TEST(test_codegen_tuple_unpack_native);
    RUN_TEST(test_codegen_for_kv_dict_native);
    RUN_TEST(test_codegen_for_seq_unpack_native);
    RUN_TEST(test_codegen_str_case_ascii_tables);
    RUN_TEST(test_codegen_char_match_native);
    RUN_TEST(test_codegen_str_join_native);
    RUN_TEST(test_codegen_split_basic_native);
    RUN_TEST(test_codegen_split_dynamic_empty_sep_faults_native);
    RUN_TEST(test_codegen_splitlines_basic_native);
    RUN_TEST(test_codegen_split_in_struct_method_native);
    RUN_TEST(test_codegen_split_in_domain_native);
    RUN_TEST(test_codegen_http_parse_get_two_headers_native);
    RUN_TEST(test_codegen_http_parse_post_content_length_body_native);
    RUN_TEST(test_codegen_http_parse_missing_version_native);
    RUN_TEST(test_codegen_http_parse_bad_http_version_native);
    RUN_TEST(test_codegen_http_parse_malformed_http_version_native);
    RUN_TEST(test_codegen_http_parse_header_no_colon_native);
    RUN_TEST(test_codegen_http_parse_bad_content_length_native);
    RUN_TEST(test_codegen_http_parse_incomplete_body_native);
    RUN_TEST(test_codegen_http_parse_error_pos_native);
    RUN_TEST(test_codegen_http_parse_oversize_header_block_native);
    RUN_TEST(test_codegen_http_parse_request_target_at_limit_native);
    RUN_TEST(test_codegen_http_parse_request_target_too_long_native);
    RUN_TEST(test_codegen_http_read_request_loopback_native);
    RUN_TEST(test_codegen_sock_read_timeout_completes_before_deadline);
    RUN_TEST(test_codegen_sock_read_timeout_fires_bounded);
    RUN_TEST(test_codegen_sock_read_timeout_isolate_siblings_unaffected);
    RUN_TEST(test_codegen_sock_read_timeout_cancel_not_timeout);
    RUN_TEST(test_codegen_http_serve_slow_client_408_then_healthy);
    RUN_TEST(test_codegen_sock_write_timeout_completes_before_deadline);
    RUN_TEST(test_codegen_sock_write_timeout_fires_bounded);
    RUN_TEST(test_codegen_sock_write_timeout_isolate_siblings_unaffected);
    RUN_TEST(test_codegen_sock_write_timeout_cancel_not_timeout);
    RUN_TEST(test_codegen_http_serve_slow_write_client_closed_then_healthy);
    RUN_TEST(test_codegen_http_response_200_with_header_native);
    RUN_TEST(test_codegen_http_response_204_empty_body_native);
    RUN_TEST(test_codegen_http_response_error_404_native);
    RUN_TEST(test_codegen_http_response_content_length_replaced_native);
    RUN_TEST(test_codegen_http_response_set_header_replace_vs_append_native);
    RUN_TEST(test_codegen_http_response_unknown_status_reason_native);
    RUN_TEST(test_codegen_http_response_status_out_of_range_faults_native);
    RUN_TEST(test_codegen_http_response_write_loopback_native);
    RUN_TEST(test_codegen_http_response_mixed_case_headers_replaced_native);
    RUN_TEST(test_codegen_http_response_header_value_crlf_faults_native);
    RUN_TEST(test_codegen_http_response_header_name_crlf_faults_native);
    RUN_TEST(test_codegen_fallible_struct_spawn_await_ok);
    RUN_TEST(test_codegen_fallible_struct_spawn_await_err);
    RUN_TEST(test_codegen_fallible_struct_sync_call_to_async_ok);
    RUN_TEST(test_codegen_fallible_struct_sync_call_to_async_err);
    RUN_TEST(test_codegen_fallible_struct_boundary_copy);
    RUN_TEST(test_codegen_fallible_struct_nonparking_spawn);
    RUN_TEST(test_codegen_fallible_struct_select);
    RUN_TEST(test_codegen_fallible_tuple_sync_ok);
    RUN_TEST(test_codegen_fallible_tuple_sync_err);
    RUN_TEST(test_codegen_fallible_tuple_spawn_await_ok);
    RUN_TEST(test_codegen_fallible_tuple_spawn_await_err);
    RUN_TEST(test_codegen_fallible_tuple_sync_call_to_async_ok);
    RUN_TEST(test_codegen_fallible_tuple_sync_call_to_async_err);
    RUN_TEST(test_codegen_fallible_tuple_struct_ok_half);
    RUN_TEST(test_codegen_fallible_tuple_struct_ok_half_err);
    RUN_TEST(test_codegen_tuple_struct_boundary_copy);
    RUN_TEST(test_codegen_fallible_tuple_method);
    RUN_TEST(test_codegen_fallible_tuple_container_ok_half_lowers);
    RUN_TEST(test_codegen_tuple_struct_pos_not_boundary_copyable_lowers);
    RUN_TEST(test_codegen_fallible_tuple_aliasing_declines);
    RUN_TEST(test_codegen_tuple_aliasing_declines);
    RUN_TEST(test_codegen_spawn_arg_tuple_aliasing_declines);
    RUN_TEST(test_codegen_socket_move_accept_loop);
    RUN_TEST(test_codegen_socket_move_child_outlives_parent_statement);
    RUN_TEST(test_codegen_file_move_spawn_writer);
    RUN_TEST(test_codegen_http_serve_dispatch_200_404_native);
    RUN_TEST(test_codegen_http_serve_malformed_400_native);
    RUN_TEST(test_codegen_http_serve_oversize_431_native);
    RUN_TEST(test_codegen_http_error_close_no_rst_native);
    RUN_TEST(test_codegen_http_serve_incomplete_no_hang_native);
    RUN_TEST(test_codegen_http_serve_max_conns_closes_listener_native);
    RUN_TEST(test_codegen_http_serve_ready_signal_native);
    RUN_TEST(test_codegen_http_accept_loops);
    RUN_TEST(test_codegen_http_keepalive_two_requests_one_conn_native);
    RUN_TEST(test_codegen_http_keepalive_head_then_get_native);
    RUN_TEST(test_codegen_http_keepalive_close_ends_connection_native);
    RUN_TEST(test_codegen_http_keepalive_http10_closes_native);
    RUN_TEST(test_codegen_http_keepalive_pipelined_both_answered_native);
    RUN_TEST(test_codegen_http_keepalive_idle_closes_silently_native);
    RUN_TEST(test_codegen_http_keepalive_max_conns_counts_connections_native);
    RUN_TEST(test_codegen_http_keepalive_handler_close_ends_connection_native);
    RUN_TEST(
        test_codegen_http_keepalive_second_request_fault_is_contained_native);
    RUN_TEST(test_codegen_http_chunked_request_round_trip_native);
    RUN_TEST(test_codegen_http_chunked_request_split_across_reads_native);
    RUN_TEST(test_codegen_http_chunked_malformed_size_400_native);
    RUN_TEST(test_codegen_http_chunked_te_and_cl_400_native);
    RUN_TEST(test_codegen_http_chunked_unsupported_coding_501_native);
    RUN_TEST(test_codegen_http_chunked_oversize_413_native);
    RUN_TEST(test_codegen_http_chunked_response_client_decodes_native);
    RUN_TEST(test_codegen_http_chunked_pipelined_with_second_request_native);
    RUN_TEST(test_codegen_http_chunked_writer_trio_native);
    RUN_TEST(test_codegen_sync_call_container_arg_read_admitted);
    RUN_TEST(test_codegen_sync_call_container_arg_write_admitted);
    RUN_TEST(test_codegen_sync_call_container_arg_forward_spawn_admitted);
    RUN_TEST(test_codegen_list_growth_in_turn);
    RUN_TEST(test_codegen_list_growth_while_iterating);
    RUN_TEST(test_codegen_list_growth_in_compound_rhs);
    RUN_TEST(test_codegen_list_growth_fresh_in_scope);
    RUN_TEST(test_codegen_list_growth_struct_field);
    RUN_TEST(test_codegen_list_growth_across_parks);
    RUN_TEST(test_codegen_list_growth_in_generator);
    RUN_TEST(test_codegen_list_growth_during_render);
    RUN_TEST(test_codegen_sync_call_set_args_read_admitted);
    RUN_TEST(test_codegen_sync_call_dict_args_read_admitted);
    RUN_TEST(test_codegen_sync_call_list_args_read_admitted);
    RUN_TEST(test_codegen_sync_call_list_arg_forward_default);
    RUN_TEST(test_codegen_sync_call_list_arg_forward_kw_order);
    RUN_TEST(test_codegen_sync_call_tensor_args_read_admitted);
    RUN_TEST(test_codegen_sync_call_tensor_view_args_admitted);
    RUN_TEST(test_codegen_sync_call_struct_field_containers_read_admitted);
    RUN_TEST(test_codegen_sync_call_container_read_faults);
    RUN_TEST(test_codegen_sync_call_captured_arg_declines);
    RUN_TEST(test_codegen_sync_call_container_alias_declines);
    RUN_TEST(test_codegen_sync_call_loop_var_outlives_loop_declines);
    RUN_TEST(test_codegen_sync_call_sibling_loops_admitted);
    RUN_TEST(test_codegen_sync_call_dict_loop_value);
    RUN_TEST(test_codegen_http_write_chunk_trio_native);
    RUN_TEST(test_codegen_http_bytes_serialize_native);
    RUN_TEST(test_codegen_http_bytes_serialize_str_faults_native);
    RUN_TEST(test_codegen_http_bytes_keepalive_echo_native);
    RUN_TEST(test_codegen_http_bytes_write_chunk_native);
    RUN_TEST(test_codegen_http_source_incremental_native);
    RUN_TEST(test_codegen_http_source_disconnect_stops_pulls_native);
    RUN_TEST(test_codegen_http_source_backpressure_stalled_reader_native);
    RUN_TEST(test_codegen_http_source_head_keepalive_bytes_native);
    RUN_TEST(test_codegen_http10_streamed_close_delimited_native);
    RUN_TEST(test_codegen_http_source_serialize_faults_native);
    RUN_TEST(test_codegen_http_source_bytes_serialize_faults_native);
    RUN_TEST(test_codegen_http_import_without_serve_native);
    RUN_TEST(test_codegen_sync_async_chan_field_read_native);
    RUN_TEST(test_codegen_timed_sock_write_data_inline_call_ok);
    RUN_TEST(test_codegen_sock_write_data_evaluated_once);
    RUN_TEST(test_codegen_sock_read_operands_evaluated_once);
    RUN_TEST(test_codegen_accept_sock_evaluated_once);
    RUN_TEST(test_codegen_http_chunked_decoder_edge_cases_native);
    RUN_TEST(test_codegen_http_chunked_two_chunked_pipelined_native);
    RUN_TEST(test_codegen_http_router_dispatch_native);
    RUN_TEST(test_codegen_http_router_head_dispatches_get_native);
    RUN_TEST(test_codegen_sock_port_ephemeral_native);
#if !defined(_WIN32) /* AF_UNIX is POSIX-only (NEEDS_AF_UNIX) */
    RUN_TEST(test_codegen_sock_port_unix_is_zero_native);
#endif
    RUN_TEST(test_codegen_sock_shutdown_write_half_close_native);
    RUN_TEST(test_codegen_file_spawn_move_closes_at_child_exit_native);
    RUN_TEST(test_codegen_file_spawn_move_contained_fault_closes_native);
    RUN_TEST(test_codegen_domain_with_file_tryprop_ok_native);
    RUN_TEST(test_codegen_domain_with_file_tryprop_escapes_joins_child_native);
    RUN_TEST(test_codegen_domain_with_file_body_escape_closes_native);
    RUN_TEST(test_codegen_domain_with_file_in_park_loop_native);
    RUN_TEST(test_codegen_domain_with_file_break_closes_native);
    RUN_TEST(test_codegen_domain_unpack_tryprop_ok_native);
    RUN_TEST(test_codegen_coop_with_file_ok_native);
    RUN_TEST(test_codegen_coop_with_file_body_park_native);
    RUN_TEST(test_codegen_domain_with_file_body_park_native);
    RUN_TEST(test_codegen_protocol_composite_self_dispatch_native);
    RUN_TEST(test_codegen_protocol_method_parks_native);
    RUN_TEST(test_codegen_protocol_dispatch_mixed_native);
    RUN_TEST(test_codegen_protocol_dispatch_mixed_unread_self_native);
    RUN_TEST(test_codegen_protocol_dispatch_mixed_unread_param_native);
    RUN_TEST(test_codegen_protocol_dispatch_three_mixed_native);
    RUN_TEST(test_codegen_protocol_dispatch_mixed_spawns_plain_task_native);
    RUN_TEST(test_codegen_method_spawns_plain_task_native);
    RUN_TEST(test_codegen_protocol_dispatch_mixed_both_spawn_plain_task_native);
    RUN_TEST(test_codegen_protocol_dispatch_in_loop_native);
    RUN_TEST(test_codegen_protocol_dispatch_in_domain_native);
    RUN_TEST(test_codegen_protocol_dispatch_fault_native);
    RUN_TEST(test_codegen_protocol_dispatch_deadline_cancels_native);
    RUN_TEST(test_codegen_protocol_dispatch_all_sync_plain_native);
    RUN_TEST(test_codegen_http_serve_handler_parks_native);
    RUN_TEST(test_codegen_http_serve_handler_byref_field_native);
    RUN_TEST(test_codegen_http_serve_handler_byref_field_writes_admitted);
    RUN_TEST(test_codegen_sync_call_result_built_by_builtins_is_fresh);
    RUN_TEST(test_codegen_domain_cancel_under_if_in_select_arms);
    RUN_TEST(test_codegen_domain_cancel_in_loop);
    RUN_TEST(test_codegen_domain_cancel_in_lazy_loop);
    RUN_TEST(test_codegen_domain_fallible_pull_parks);
    RUN_TEST(test_codegen_domain_select_arm_calls);
    RUN_TEST(test_codegen_domain_fallible_pull_edges_outside);
    RUN_TEST(test_codegen_domain_fallible_pull_edges);
    RUN_TEST(test_codegen_domain_select_arm_call_shapes);
    RUN_TEST(test_codegen_http_parse_missing_host_400_native);
    RUN_TEST(test_codegen_http_parse_duplicate_host_400_native);
    RUN_TEST(test_codegen_http_parse_http10_no_host_ok_native);
    RUN_TEST(test_codegen_http_serve_missing_host_400_native);
    RUN_TEST(test_codegen_http_serve_expect_continue_then_response_native);
    RUN_TEST(test_codegen_http_serve_expect_unknown_417_native);
    RUN_TEST(test_codegen_http_response_date_header_format_native);
    RUN_TEST(test_codegen_http_stop_inflight_completes_native);
    RUN_TEST(test_codegen_http_stop_refuses_new_connection_native);
    RUN_TEST(test_codegen_http_stop_stuck_handler_drain_deadline_native);
    RUN_TEST(test_codegen_http_stop_closes_idle_keepalive_native);
    RUN_TEST(test_codegen_http_stop_no_fd_leak_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_method_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_writes_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_returns_declines);
    RUN_TEST(test_codegen_sync_call_struct_arg_uncrossable_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_writes_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_mut_param_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_stores_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_returns_declines);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_chain_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_chain_writes_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_parks_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_field_list_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_kwarg_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_default_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_generic_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_recursive_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_method_admitted);
    RUN_TEST(test_codegen_sync_call_domain_callee_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_match_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_bare_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_struct_result_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_fallible_struct_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_grandchildren_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_fault_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_deadline_cancels_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_sequence_and_loop_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_in_domain_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_beside_domain_declines);
    RUN_TEST(test_codegen_sync_call_domain_callee_chain_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_method_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_dispatch_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_struct_arg_read_native);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_struct_arg_spawn_forward_admitted);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_struct_field_list_spawn_forward);
    RUN_TEST(test_codegen_sync_call_domain_callee_struct_arg_two_spawns);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_struct_arg_spawn_forward_loop);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_struct_arg_kwarg_spawn_admitted);
    RUN_TEST(test_codegen_sync_call_domain_callee_sys_args_main_native);
    RUN_TEST(test_codegen_sync_call_domain_callee_self_recursive_admitted);
    RUN_TEST(test_codegen_sync_call_domain_callee_mutual_recursive_admitted);
    RUN_TEST(test_codegen_sync_call_nondomain_self_recursive_admitted);
    RUN_TEST(test_codegen_sync_call_proto_composite_async_self_dispatch);
    RUN_TEST(test_codegen_sync_call_proto_dispatch_ask_chan_field_resource);
    RUN_TEST(test_codegen_sync_call_self_method_call_admitted);
    RUN_TEST(
        test_codegen_sync_call_method_on_tracked_receiver_mut_self_admitted);
    RUN_TEST(test_codegen_sync_call_method_forward_arg_returned_declines);
    RUN_TEST(test_codegen_sync_call_dense_parking_cycle_admitted);
    RUN_TEST(test_codegen_sync_call_cycle_root_fails_declines);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_recursive_three_deep_admitted);
    RUN_TEST(
        test_codegen_sync_call_domain_callee_recursive_via_helper_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_forward_http_response_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_iter_scalar_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_len_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_index_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_nested_list_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_loopvar_stored_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_alias_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_append_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_element_parks_hoists);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_element_readonly_callee_native);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_tensor_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_sibling_use_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_sibling_use_struct_elem_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_nested_for_sibling_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_if_arm_sibling_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_else_after_break_sibling_admitted);
    RUN_TEST(test_codegen_sync_call_struct_arg_field_index_write_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_index_alias_write_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_range_len_bound_sibling_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_forwarded_mut_sort_admitted);
    RUN_TEST(
        test_codegen_sync_call_struct_arg_field_nested_comprehension_admitted);
    RUN_TEST(test_codegen_sync_call_struct_result_native);
    RUN_TEST(test_codegen_sync_call_struct_result_byref_fields_native);
    RUN_TEST(test_codegen_sync_call_struct_result_method_native);
    RUN_TEST(test_codegen_sync_call_struct_result_dispatch_native);
    RUN_TEST(test_codegen_sync_call_struct_result_chain_native);
    RUN_TEST(test_codegen_sync_call_struct_uncopyable_declines);
    RUN_TEST(test_codegen_http_serve_handler_fault_is_contained_native);
    RUN_TEST(test_codegen_socket_spawn_move_closes_at_child_exit);
    RUN_TEST(test_codegen_http_serve_handler_fault_closes_promptly_native);
    RUN_TEST(test_codegen_defer_return_capture);
    RUN_TEST(test_codegen_defer_faulting_return);
    RUN_TEST(test_codegen_fallible_stmt_in_defer_body);
    RUN_TEST(test_codegen_defer_fault_position);
    RUN_TEST(test_codegen_dunder_fault_position);
    RUN_TEST(test_codegen_fault_position_refuses_compile_error);
    RUN_TEST(test_codegen_fault_order_missing_element);
    RUN_TEST(test_codegen_print_faulting_str_writes_nothing);
    RUN_TEST(test_codegen_local_declared_in_defer_body);
    RUN_TEST(test_codegen_defer_local_in_suspending_task);
    RUN_TEST(test_codegen_generic_struct_17_insts);
    RUN_TEST(test_codegen_dict_enum_key);
    RUN_TEST(test_codegen_dict_bool_key);
    RUN_TEST(test_codegen_dict_char_key);
    RUN_TEST(test_codegen_dict_enum_key_spawn_arg);
    RUN_TEST(test_codegen_float_container_print);
    RUN_TEST(test_codegen_dict_ii_print);
    RUN_TEST(test_codegen_dict_nested_value);
    RUN_TEST(test_codegen_dict_comp_filtered);
    RUN_TEST(test_codegen_dict_struct_key);
    RUN_TEST(test_codegen_dict_struct_key_only);
    RUN_TEST(test_codegen_tuple_field);
    RUN_TEST(test_codegen_tuple_print);
    RUN_TEST(test_codegen_tuple_field_only_string);
    RUN_TEST(test_codegen_tuple_generic_arg);
    RUN_TEST(test_codegen_tuple_in_container);
    RUN_TEST(test_codegen_tuple_generator);
    RUN_TEST(test_codegen_container_tuple_eq);
    RUN_TEST(test_codegen_nested_container_eq);
    RUN_TEST(test_codegen_sync_call_to_async);
    RUN_TEST(test_codegen_sync_call_in_domain);
    RUN_TEST(test_codegen_sync_call_domain_only);
    RUN_TEST(test_codegen_sync_call_chan_owner);
    RUN_TEST(test_codegen_sync_call_chan_arg_sibling_sends);
    RUN_TEST(test_codegen_sync_call_chan_arg_forwards_to_own_spawn);
    RUN_TEST(test_codegen_sync_call_chan_arg_sibling_recvs);
    RUN_TEST(test_codegen_sync_call_chan_arg_bounded_backpressure);
    RUN_TEST(test_codegen_sync_call_chan_arg_str_element);
    RUN_TEST(test_codegen_sync_call_chan_arg_struct_element);
    RUN_TEST(test_codegen_sync_call_chan_arg_closed_drained_after);
    RUN_TEST(test_codegen_sync_call_chan_arg_forwarded_into_own_sync_call);
    RUN_TEST(test_codegen_sync_call_protocol_arg_forward_to_spawn);
    RUN_TEST(
        test_codegen_sync_call_protocol_arg_widened_struct_family_declines);
    RUN_TEST(test_codegen_sync_call_protocol_arg_method_declines);
    RUN_TEST(test_codegen_sync_call_protocol_arg_uncrossable_declines);
    RUN_TEST(test_codegen_sync_call_sum_arg_forward_to_spawn);
    RUN_TEST(test_codegen_sync_call_protocol_arg_used_after_call);
    RUN_TEST(test_codegen_sync_call_socket_arg_used_after_call);
    RUN_TEST(test_codegen_sync_call_file_arg_used_after_call);
    RUN_TEST(test_codegen_sync_call_socket_arg_fd_count_restored);
    RUN_TEST(test_codegen_match_subject_call_to_async);
    RUN_TEST(test_codegen_match_subject_call_str);
    RUN_TEST(test_codegen_match_subject_call_in_domain);
    RUN_TEST(test_codegen_match_subject_call_loop);
    RUN_TEST(test_codegen_match_subject_call_nested);
    RUN_TEST(test_codegen_match_subject_sock_read_ok);
    RUN_TEST(test_codegen_match_subject_sock_read_timeout);
    RUN_TEST(test_codegen_match_subject_sock_recv);
    RUN_TEST(test_codegen_match_subject_recv_chan_int);
    RUN_TEST(test_codegen_match_subject_recv_chan_str);
    RUN_TEST(test_codegen_match_subject_sock_read_if_body);
    RUN_TEST(test_codegen_match_subject_sock_read_method_body);
    RUN_TEST(test_codegen_match_subject_sock_read_arg_parks_hoists);
    RUN_TEST(test_codegen_match_subject_recv_nonident_chan);
    RUN_TEST(test_codegen_match_subject_call_struct);
    RUN_TEST(test_codegen_match_subject_call_byref_arg);
    RUN_TEST(test_codegen_match_subject_method_admitted);
    RUN_TEST(test_codegen_match_subject_fallible_method_admitted);
    RUN_TEST(test_codegen_match_subject_call_byref_deep_admitted);
    RUN_TEST(test_codegen_expr_stmt_call_error_half_discarded);
    RUN_TEST(test_codegen_expr_stmt_call_none);
    RUN_TEST(test_codegen_expr_stmt_call_in_domain);
    RUN_TEST(test_codegen_expr_stmt_call_loop);
    RUN_TEST(test_codegen_expr_stmt_call_matcharm);
    RUN_TEST(test_codegen_expr_stmt_call_byref_arg);
    RUN_TEST(test_codegen_expr_stmt_call_sequence);
    RUN_TEST(test_codegen_expr_stmt_dotted_method_admitted);
    RUN_TEST(test_codegen_expr_stmt_fallible_dotted_method_admitted);
    RUN_TEST(test_codegen_expr_stmt_byref_container_arg_admitted);
    RUN_TEST(test_codegen_future_recycle);
    RUN_TEST(test_codegen_mut_param_rebind);
    RUN_TEST(test_codegen_sync_call_sibling_order);
    RUN_TEST(test_codegen_native_request_channels);
    RUN_TEST(test_codegen_native_deadlock_reported);
    RUN_TEST(test_codegen_native_struct_with_chan_field);
    RUN_TEST(test_codegen_native_sha1_fips_vectors);
    RUN_TEST(test_codegen_native_base64_rfc4648);
    RUN_TEST(test_codegen_native_http_query_helpers);
    RUN_TEST(test_codegen_native_ws_accept_key_rfc6455);
    RUN_TEST(test_codegen_native_ws_echo_loopback);
    RUN_TEST(test_codegen_native_ws_handshake_refusals);
    RUN_TEST(test_codegen_native_ws_codec_rejects);
    RUN_TEST(test_codegen_native_ws_codec_fuzz);
    RUN_TEST(test_codegen_native_ws_close_no_double_echo);
    RUN_TEST(test_codegen_native_ws_connect_failures);
    RUN_TEST(test_codegen_native_wss_echo_loopback);
    RUN_TEST(test_codegen_native_select_readable_push_while_reading);
    RUN_TEST(test_codegen_native_select_readable_futureless_timeout);
    RUN_TEST(test_codegen_native_select_readable_cancel_parked);
    RUN_TEST(test_codegen_native_select_readable_block_deadline);
    RUN_TEST(test_codegen_native_select_readable_contexts);
    RUN_TEST(test_codegen_native_select_readable_escapes);
    RUN_TEST(test_codegen_native_select_readable_tls_buffered);
    RUN_TEST(test_codegen_native_select_readable_tls_stale_fd);
    RUN_TEST(test_codegen_native_ws_push_select);
    RUN_TEST(test_codegen_native_http_handler_chan_field);
    RUN_TEST(test_codegen_native_ws_push_handler_chan_field);
    RUN_TEST(test_codegen_native_chan_park_field_operand);
    RUN_TEST(test_codegen_native_chan_park_field_none);
    RUN_TEST(test_codegen_native_receiver_nested_field_read);
    RUN_TEST(test_codegen_native_chan_field_methods);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
