/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_zlib.c
 * @brief The `zlib` and `gzip` stdlib modules (docs/zlib-design.md Z1, Z2):
 *        both backends answer the ABSOLUTE text below (tests/lang_cases/
 *        codegen/184_zlib_core.velo and 186_gzip_streams.velo spell each
 *        case): zlib 1.4's compressed bytes per format and level, the
 *        checksums, round-trips, the per-slice and total bounds, every error
 *        code, and every misuse FAULT at the module's one site, a copied
 *        stream's among them; gzip's readers and writers over a File and a
 *        Socket, csv over a `.csv.gz`, and gzip(1) and Python as oracles;
 *        http's Content-Encoding (188_http_gzip.velo) and httpclient's
 *        (189_httpclient_gzip.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The bytes are the same on every platform (gzip's header carries mtime 0
 * and OS 255); Python's zlib answers the same hex and the same lengths and
 * CRC-32s of the 2 KB text. */
void
test_zlib_golden(void)
{
    assert_codegen_loaded_pure_out(
        "zlib_golden",
        "0 0 7801011e00e1ff68656c6c6f2068656c6c6f2068656c6c6f2068656c6c6f20"
        "68656c6c6f0aadff0aef 1146 3415121987\n"
        "0 1 7801cb48cdc9c957c8c04e720100adff0aef 167 3593717646\n"
        "0 6 789ccb48cdc9c957c8c04e720100adff0aef 162 2187961989\n"
        "0 9 78dacb48cdc9c957c8c04e720100adff0aef 162 3458929013\n"
        "1 0 1f8b08000000000004ff011e00e1ff68656c6c6f2068656c6c6f2068656c6c"
        "6f2068656c6c6f2068656c6c6f0a680231661e000000 1158 3870521073\n"
        "1 1 1f8b08000000000004ffcb48cdc9c957c8c04e720100680231661e000000 "
        "179 2697871066\n"
        "1 6 1f8b08000000000000ffcb48cdc9c957c8c04e720100680231661e000000 "
        "174 2818772935\n"
        "1 9 1f8b08000000000002ffcb48cdc9c957c8c04e720100680231661e000000 "
        "174 4143958005\n"
        "2 0 011e00e1ff68656c6c6f2068656c6c6f2068656c6c6f2068656c6c6f206865"
        "6c6c6f0a 1140 2899088981\n"
        "2 1 cb48cdc9c957c8c04e720100 161 1780511145\n"
        "2 6 cb48cdc9c957c8c04e720100 156 1082859912\n"
        "2 9 cb48cdc9c957c8c04e720100 156 1082859912\n"
        "789c030000000001\n"
        "789ccb48cdc9c957c8c04e720100adff0aef\n"
        "3421780262 300286872\n"
        "3421780262 300286872\n"
        "0 1\n");
}

/* Empty, 1 byte and 64 KiB +- 1 of noise and of repeats, through every
 * format one-shot and streamed (chunked feeds, a flush), the totals, AUTO
 * over gzip, and 10 MiB of repeats. */
void
test_zlib_roundtrip(void)
{
    assert_codegen_loaded_pure_out("zlib_roundtrip", "0 0 True True True\n"
                                                     "0 1 True True True\n"
                                                     "0 65535 True True True\n"
                                                     "0 65536 True True True\n"
                                                     "0 65537 True True True\n"
                                                     "1 0 True True True\n"
                                                     "1 1 True True True\n"
                                                     "1 65535 True True True\n"
                                                     "1 65536 True True True\n"
                                                     "1 65537 True True True\n"
                                                     "2 0 True True True\n"
                                                     "2 1 True True True\n"
                                                     "2 65535 True True True\n"
                                                     "2 65536 True True True\n"
                                                     "2 65537 True True True\n"
                                                     "True\n"
                                                     "True True\n");
}

/* 10 MiB of zeros: no `next` answers more than slice_bytes; max_output and
 * max_ratio end the stream with a final error; the one-shot's cap. */
void
test_zlib_slices(void)
{
    assert_codegen_loaded_pure_out(
        "zlib_slices",
        "10209\n"
        "65536 True 10485760 160 True\n"
        "max_output 5 the output is larger than max_output 985 983040\n"
        "again 5 the output is larger than max_output 985\n"
        "max_ratio 6 the output is more than max_ratio times the input "
        "True\n"
        "one-shot 5 the output is larger than max_output 20\n"
        "10485760\n");
}

/* Every err_* code with its message and offset; zero padding after a gzip
 * stream is skipped and bytes after a zlib one ignored. */
void
test_zlib_errors(void)
{
    assert_codegen_loaded_pure_out(
        "zlib_errors", "truncated 2 the input ended inside the stream 15\n"
                       "empty 2 the input ended inside the stream 0\n"
                       "checksum 3 incorrect data check 18\n"
                       "gzip crc 3 incorrect data check 26\n"
                       "header 4 incorrect header check 2\n"
                       "auto header 4 incorrect header check 2\n"
                       "data 1 invalid block type 3\n"
                       "trailing 7 trailing data after the last gzip member "
                       "30\n"
                       "zero padding ok 30\n"
                       "after zlib ok 30\n"
                       "1 2 3 4 5 6 7\n"
                       "finish 2 7 False\n");
}

/* Concatenated gzip members, multi_member=False and unused(), a zlib and a
 * raw stream followed by other bytes. */
void
test_zlib_members(void)
{
    assert_codegen_loaded_pure_out("zlib_members", "True\n"
                                                   "True False True\n"
                                                   "True True\n"
                                                   "False True\n"
                                                   "True True True\n"
                                                   "True True True\n"
                                                   "True 7\n"
                                                   "True True True\n");
}

/* Streams Python wrote decode: a level-9 gzip member with FNAME, an mtime
 * and OS 255, and a level-9 zlib stream, which compress re-makes byte for
 * byte. */
void
test_zlib_python_streams(void)
{
    assert_codegen_loaded_pure_out("zlib_python_streams", "66 True\n"
                                                          "220 True\n"
                                                          "True\n");
}

/* What no input can cause FAULTS at zlib's one misuse site. */
static void
assert_misuse_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("zlib", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<zlib>", "fault(f\"zlib: {msg}\")",
                             "before\n", true, msg);
}

void
test_zlib_faults(void)
{
    assert_misuse_fault("zlib_fault_feed_after_finish",
                        "zlib: feed after finish");
    assert_misuse_fault("zlib_fault_deflater_finished",
                        "zlib: the deflater is finished");
    assert_misuse_fault("zlib_fault_level", "zlib: level must be -1..9, "
                                            "got 10");
    assert_misuse_fault("zlib_fault_window_bits",
                        "zlib: window_bits must be 9..15, got 8");
    assert_misuse_fault("zlib_fault_mem_level",
                        "zlib: mem_level must be 1..9, got 0");
    assert_misuse_fault("zlib_fault_auto_deflater",
                        "zlib: AUTO is a decoding format: a deflater takes "
                        "ZLIB, GZIP or RAW");
    assert_misuse_fault("zlib_fault_max_output",
                        "zlib: max_output must not be negative");
}

/* A started stream's state cannot move: a deep copy, a spawn argument and a
 * channel send each FAULT at the copy's next step, never touch memory. The
 * spawned child faults on its own line (the message: tools/parity.sh); main
 * then fails at its await. */
void
test_zlib_copied_state_faults(void)
{
    static const char *const msg =
        "zlib: a zlib stream cannot be copied or sent to another task; "
        "create it in the task that uses it";
    assert_misuse_fault("zlib_fault_copied", msg);
    assert_misuse_fault("zlib_fault_copied_read", msg);
    assert_misuse_fault("zlib_fault_copied_deflater", msg);
    assert_misuse_fault("zlib_fault_sent", msg);
    assert_fault_position_msg_after("zlib_fault_spawned", "print(await h)",
                                    "before\n", "awaited task failed");
}

/* The loop over `next` is a rewind scope (no Inflater method stores an
 * output): 1 GiB of zeros inflated slice by slice grows the peak resident
 * size by less than 16 MiB on both backends, where keeping the slices would
 * hold the whole GiB. */
void
test_zlib_next_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_loaded_pure_out("zlib_next_rss_bounded",
                                   "1073741824 True True\n");
#endif
}

/* Case @p name is refused by the checker with a message holding @p want. */
static void
assert_zlib_refused(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    char msg[512];
    TEST_ASSERT_FALSE_MESSAGE(
        codegen_program_checks_clean(loaded.merged, msg, sizeof msg), name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, want), msg);
    velo_lang_loaded_free(&loaded);
}

/* Z1's review blocker B1: a stream's state holds zlib's pointers, so user code
 * reaches it neither through the field (`_st` is zlib's private field) nor
 * through a struct it builds itself, nor through its own declaration of a
 * zlib row (a row binds only inside `zlib`). */
void
test_zlib_state_unreachable(void)
{
    assert_zlib_refused("zlib_state_write_refused",
                        "field '_st' of Deflater is private to its module");
    assert_zlib_refused("zlib_state_read_refused",
                        "field '_st' of Inflater is private to its module");
    assert_zlib_refused("zlib_deflater_by_hand_refused",
                        "cannot construct Deflater positionally here");
    assert_zlib_refused("zlib_row_outside_module_refused",
                        "the builtin 'info' is bound only inside the standard "
                        "module 'zlib'");
}

/* gitea #2151: a shallow `.copy()` gave a second struct over one stream
 * state, and the two interleaved one stream. Deflater and Inflater are
 * `@nocopy`, so the copy is a compile error, for a holder of a stream too
 * (gzip's reader and writer, a user struct); the copy a helper makes each
 * time a loop calls it is refused at compile time, where an owner check at
 * run time is fooled by the next copy reusing a dead one's address. A stream
 * moved by the program (a rebuilt holder, a growing list and dict, a `mut`
 * parameter, a callee's answer, a List copy sharing its streams) runs on,
 * and a sum whose variant another module declares (svg.Paint's Color) still
 * copies with a marked struct in the program. */
void
test_zlib_copy_refused(void)
{
    static const char *const msg =
        " is @nocopy: its state cannot be shared by two values, so it has no "
        ".copy() -- make another";
    char want[160];
    snprintf(want, sizeof want, "Deflater%s", msg);
    assert_zlib_refused("zlib_copy_deflater_refused", want);
    assert_zlib_refused("zlib_copy_in_loop_refused", want);
    snprintf(want, sizeof want, "Inflater%s", msg);
    assert_zlib_refused("zlib_copy_inflater_refused", want);
    assert_zlib_refused("zlib_copy_holder_refused",
                        "Framed has no .copy(): it holds Inflater, which is "
                        "@nocopy");
    assert_zlib_refused("zlib_copy_gzip_writer_refused",
                        "GzipWriter has no .copy(): it holds Deflater, which "
                        "is @nocopy");
    assert_zlib_refused("zlib_copy_gzip_reader_refused",
                        "GzipReader has no .copy(): it holds Inflater, which "
                        "is @nocopy");
    assert_codegen_loaded_pure_out("zlib_stream_travels", "300 3304 201 201\n");
    assert_codegen_loaded_pure_out("zlib_nocopy_imported_variant_ok",
                                   "red 0 3\n");
}

/* Is @p prog a file in a directory of PATH? */
static bool
on_path(const char *prog)
{
    const char *path = getenv("PATH");
    char file[1024];
    while (path != NULL && *path != '\0') {
        const char *end = strchr(path, ':');
        size_t n = end != NULL ? (size_t)(end - path) : strlen(path);
        if (n > 0 && n < sizeof file - 64) {
            (void)snprintf(file, sizeof file, "%.*s/%s", (int)n, path, prog);
            FILE *f = fopen(file, "rb");
            if (f != NULL) {
                fclose(f);
                return true;
            }
        }
        path = end != NULL ? end + 1 : NULL;
    }
    return false;
}

/* A writer's member without a flush is the one-shot's bytes (zlib's own gzip
 * framing) at every level; FNAME as Python's GzipFile writes it at level 6;
 * gzip.compress at level 9 as Python's; several members decode as one. */
void
test_gzip_golden(void)
{
    assert_codegen_loaded_pure_out(
        "gzip_golden",
        "-1 True True\n"
        "0 True True\n"
        "1 True True\n"
        "6 True True\n"
        "9 True True\n"
        "1f8b08080000000000ff646174612e74787400cb48cdc9c957c8c04e720100680231"
        "661e000000\n"
        "1f8b08000000000002ffcb48cdc9c9070086a6103605000000\n"
        "True\n");
}

/* A flushed file read back through readline, next and next_bytes, each the
 * whole text; no slice over zlib.slice_bytes; "" at the end, again; a
 * member's magic split between two reads (the second a read of padding, or
 * a socket's later write); the pieces of a long line. */
void
test_gzip_file_reader(void)
{
    assert_codegen_loaded_pure_out("gzip_file_reader",
                                   "20000 True line 19999 of 20000 True True\n"
                                   "True True\n"
                                   "True True True\n"
                                   "line 0 of 20000\n"
                                   " True\n");
    assert_codegen_loaded_pure_out("gzip_split_magic", "65535 one\ntwo True\n"
                                                       "131071 one\ntwo True\n"
                                                       "socket one two True\n");
    assert_codegen_loaded_pure_out("gzip_readline_pieces",
                                   "[30, 30, 30, 11, 1, 3, 3, 1] True\n");
}

/* Each error through a file reader, final; zero padding skipped; the
 * stream's and the one-shot's max_output. */
void
test_gzip_errors(void)
{
    assert_codegen_loaded_pure_out(
        "gzip_errors",
        "truncated 2 the input ended inside the stream 55 again 2\n"
        "checksum 3 incorrect data check 56 again 3\n"
        "trailing 7 trailing data after the last gzip member 60 again 7\n"
        "padding ok 20000\n"
        "empty 2 the input ended inside the stream 0 again 2\n"
        "header 4 incorrect header check 2 again 4\n"
        "max_output 5 the output is larger than max_output 32 again 5\n"
        "one-shot 5 the output is larger than max_output\n");
}

/* A socket writer to a socket reader: the whole stream, a peer that closes
 * inside the member (err_truncated), and one that stalls (io_timeout's
 * IoError, final); a writer whose peer is gone answers its first IoError
 * to every later write, flush and close. */
void
test_gzip_socket(void)
{
    assert_codegen_loaded_pure_out("gzip_socket",
                                   "5000 lines, last row 4999 True\n"
                                   "2501 lines, then 2 the input ended inside "
                                   "the stream\n");
    assert_codegen_loaded_pure_out("gzip_socket_stall", "io 1504\n"
                                                        "io 1504\n");
    assert_codegen_loaded_pure_out("gzip_socket_write_fail",
                                   "True True True True True\n");
}

/* csv's fed reader over a gzip reader's slices (docs/zlib-design.md 5). */
void
test_gzip_csv(void)
{
    assert_codegen_loaded_pure_out(
        "gzip_csv", "3001 [\"2999\", \"name 2999, with a comma\"]\n");
}

/* POSIX only (PATH split on ':'; skipped elsewhere): gzip(1) and Python
 * decode velo's gzip; velo decodes theirs (gzip -c's
 * FNAME and mtime; Python's FEXTRA, FNAME, FCOMMENT and FHCRC, and a second
 * member) from a file and from a child's stdout. */
void
test_gzip_oracles(void)
{
    if (!on_path("gzip") || !on_path("python3") || !on_path("sh")) {
        TEST_IGNORE_MESSAGE("gzip, python3 or sh is not on PATH");
    }
    assert_codegen_loaded_pure_out("gzip_oracles", "gzip -dc 0\n"
                                                   "python 0\n"
                                                   "gzip -c 0 True\n"
                                                   "child gzip True\n"
                                                   "child python True\n");
}

/* What no input can cause FAULTS at gzip's one misuse site. */
static void
assert_gzip_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("gzip", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<gzip>", "fault(f\"gzip: {msg}\")",
                             "before\n", true, msg);
}

void
test_gzip_faults(void)
{
    assert_gzip_fault("gzip_fault_write_after_close",
                      "gzip: write after close");
    assert_gzip_fault("gzip_fault_flush_after_close",
                      "gzip: flush after close");
    assert_gzip_fault("gzip_fault_name_nul",
                      "gzip: a gzip name cannot hold a NUL byte");
    assert_gzip_fault("gzip_fault_max_bytes",
                      "gzip: max_bytes must be positive, got 0");
}

/* Input that makes no output (64 MiB of empty members, then of zero padding)
 * grows the peak by under 16 MiB on both backends: the reader's read loop
 * stores nothing per piece (400 MB of empty members peaked at 853 MB when it
 * fed each piece to the inflater). */
void
test_gzip_no_output_rss(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("gzip_no_output_rss",
                                   "656e640a 656e640a True\n");
#endif
}

/* THE PIN (docs/zlib-design.md Z2): a 1 GiB `.csv.gz` written through
 * gzip.writer and read back through gzip.file_reader and csv's fed reader
 * grows the peak by under 64 MiB natively; 96 MiB on both backends (the
 * VM's csv reads about 1 MB/s in a Debug build). */
void
test_gzip_big_file(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    (void)remove("velo_gz_big.tmp");
    char *words[] = {"96"};
    assert_codegen_loaded_args_out("gzip_big_file", words, 1,
                                   "True True True\n");
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "gzip_big_file", &loaded, &diag), diag.msg);
    char out[256];
    codegen_compile_run_driver(loaded.merged, DRIVER, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_gz_big.tmp");
    TEST_ASSERT_EQUAL_STRING("True True True\nN\n", out);
#endif
}

/* compress_response's rules (docs/zlib-design.md section 6): which
 * Accept-Encoding values admit gzip (q-values, `*`, `x-gzip`), which content
 * types compress, HEAD (GET's headers), 204, 304, min_bytes, a Vary merged,
 * a body already encoded. */
void
test_http_gzip_rules(void)
{
    assert_codegen_loaded_pure_out(
        "http_gzip_rules", "[gzip] gzip Accept-Encoding\n"
                           "[GZIP;q=0.5] gzip Accept-Encoding\n"
                           "[x-gzip] gzip Accept-Encoding\n"
                           "[deflate, gzip;q=0] - -\n"
                           "[gzip;q=0.000] - -\n"
                           "[*] gzip Accept-Encoding\n"
                           "[*;q=0] - -\n"
                           "[gzip;q=0, *] - -\n"
                           "[br] - -\n"
                           "[] - -\n"
                           "[-] - -\n"
                           "[identity] - -\n"
                           "[br;q=1, gzip;q=0.001] gzip Accept-Encoding\n"
                           "[x-gzip;q=0, gzip] gzip Accept-Encoding\n"
                           "[gzip;q=0, x-gzip;q=0, *] - -\n"
                           "[text/html; charset=utf-8] gzip Accept-Encoding\n"
                           "[application/json] gzip Accept-Encoding\n"
                           "[image/svg+xml] gzip Accept-Encoding\n"
                           "[text/csv] gzip Accept-Encoding\n"
                           "[application/javascript] gzip Accept-Encoding\n"
                           "[image/png] - -\n"
                           "[application/octet-stream] - -\n"
                           "[] gzip Accept-Encoding\n"
                           "HEAD gzip Accept-Encoding\n"
                           "204 - -\n"
                           "304 - -\n"
                           "404 gzip Accept-Encoding\n"
                           "small - -\n"
                           "min_bytes gzip Accept-Encoding\n"
                           "vary gzip Origin, Accept-Encoding\n"
                           "encoded br -\n");
}

/* Each body shape through compress_response, decoded: Bytes (a strong ETag
 * weakened), Chunks and ChunksBytes with an empty piece (joined, one
 * member), PulledBytes gzipped as it is pulled (a text source's first wire
 * chunk alone decodes to its first line: each piece is flushed; an empty
 * source is one whole member); two Vary headers joined; a 206 left
 * alone. */
void
test_http_gzip_bodies(void)
{
    assert_codegen_loaded_pure_out(
        "http_gzip_bodies",
        "bytes [\"etag=W/\\\"v1\\\"\", \"content-encoding=gzip\", "
        "\"vary=Accept-Encoding\"] 8000 3330631701\n"
        "chunks [\"content-encoding=gzip\", \"vary=Accept-Encoding\"] 16000 "
        "3764508126\n"
        "chunks-bytes [\"content-encoding=gzip\", \"vary=Accept-Encoding\"] "
        "16000 3764508126\n"
        "pulled-bytes [\"content-encoding=gzip\", \"vary=Accept-Encoding\"] "
        "16000 3764508126\n"
        "pulled 3 line 1 | 4 chunks 21 bytes True\n"
        "pulled 0  | 1 chunks 0 bytes True\n"
        "two varies [\"content-encoding=gzip\", \"vary=Origin, Cookie, "
        "Accept-Encoding\"] 8000 3330631701\n"
        "206 True\n");
}

/* request_body_decoded: identity, gzip, x-gzip, deflate as zlib and as raw,
 * a corrupt body 400, an unknown or listed coding 415, a 4 MiB bomb 413
 * after at most max_body_bytes decoded. */
void
test_http_gzip_body_decoded(void)
{
    assert_codegen_loaded_pure_out(
        "http_gzip_body_decoded",
        "3330631701\n"
        "- ok 8000 3330631701\n"
        "identity ok 8000 3330631701\n"
        "gzip ok 8000 3330631701\n"
        "x-gzip ok 8000 3330631701\n"
        "deflate ok 8000 3330631701\n"
        "raw deflate ok 8000 3330631701\n"
        "corrupt 400 body coding: the input ended inside the stream\n"
        "br 415 unsupported Content-Encoding: br\n"
        "gzip then br 415 unsupported Content-Encoding: gzip, br\n"
        "two 415 unsupported Content-Encoding: gzip, gzip\n"
        "bomb 413 decoded body exceeds max_body_bytes\n");
}

/* POSIX only (PATH split on ':'): serve(compress=True) with a handler that
 * parks (HEAD gets GET's headers on the wire), and a pulled body through
 * compress_response (gzipped, still chunked), against curl and Python;
 * skipped without them. */
void
test_http_gzip_serve(void)
{
    if (!on_path("curl") || !on_path("gzip") || !on_path("python3") ||
        !on_path("sh")) {
        TEST_IGNORE_MESSAGE("curl, gzip, python3 or sh is not on PATH");
    }
    assert_codegen_loaded_pure_out("http_gzip_serve", "content-encoding: gzip\n"
                                                      "vary: Accept-Encoding\n"
                                                      "12000\n"
                                                      "0\n"
                                                      "content-encoding: gzip\n"
                                                      "Content-Length: 73\n"
                                                      "gzip 12000\n"
                                                      "11\n"
                                                      "413\n");
    assert_codegen_loaded_pure_out("http_gzip_streamed",
                                   "content-encoding: gzip\n"
                                   "vary: Accept-Encoding\n"
                                   "Transfer-Encoding: chunked\n"
                                   "94800\n"
                                   "0\n"
                                   "None 94800\n");
}

/* httpclient (docs/zlib-design.md section 6, Z3b): `Accept-Encoding: gzip`
 * sent, gzip, x-gzip, deflate (zlib and raw), several members and a chunked
 * reply decoded with Content-Encoding and Content-Length dropped (an
 * empty Content-Encoding element ignored); br, identity, a coding list and
 * an empty body left as sent; a zlib body failing its checksum reports
 * that, not a raw retry's error; a corrupt or
 * trailing body err_protocol (5); a gzip, zlib or raw bomb err_too_large
 * (7); nothing asked for decompress=False, the caller's own
 * Accept-Encoding, a Range or a HEAD. */
void
test_httpclient_gzip_codings(void)
{
    assert_codegen_loaded_pure_out(
        "httpclient_gzip_codings",
        "3330631701\n"
        "/gzip 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/xgzip 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/deflate 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/raw 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/chunked 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/members 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/br 200 ae=gzip ce=br cl=8000 8000 3330631701\n"
        "/identity 200 ae=gzip ce=identity cl=8000 8000 3330631701\n"
        "/two 200 ae=gzip ce=gzip, gzip cl=69 69 465954217\n"
        "/empty 200 ae=gzip ce=gzip cl=0 0 0\n"
        "/emptyce 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/ceempty 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "/corrupt error 5 reply body coding: the input ended inside the "
        "stream\n"
        "/badsum error 5 reply body coding: incorrect data check\n"
        "/badraw error 5 reply body coding: invalid block type\n"
        "/trailing error 5 reply body coding: trailing data after the last "
        "gzip member\n"
        "/bomb error 7 decoded reply exceeds max_response_bytes\n"
        "/bombchunked error 7 decoded reply exceeds max_response_bytes\n"
        "/deflatebomb error 7 decoded reply exceeds max_response_bytes\n"
        "/rawbomb error 7 decoded reply exceeds max_response_bytes\n"
        "decompress=False 200 ae=- ce=gzip cl=57 57 4287016263\n"
        "own Accept-Encoding 200 ae=gzip ce=gzip cl=57 57 4287016263\n"
        "Range 200 ae=- ce=gzip cl=57 57 4287016263\n"
        "HEAD 200 ae=- ce=gzip cl=57 0 0\n"
        "bytes 200 ae=gzip ce=- cl=- 8000 3330631701\n"
        "bytes raw 200 ae=- ce=deflate cl=45 45 4015401111\n");
}

/* A client_session decodes as the free calls do (decompress=False too);
 * compress_body gzips a request body through both, an empty body stays
 * empty, and the caller's own Content-Encoding beside it is
 * err_bad_request (8). */
void
test_httpclient_gzip_session(void)
{
    assert_codegen_loaded_pure_out(
        "httpclient_gzip_session",
        "post 200 ce=- [ae=gzip ce=- 8000 8000 3330631701] False\n"
        "post gz 200 ce=- [ae=gzip ce=gzip 57 8000 3330631701] False\n"
        "post gz bytes 200 ce=- [ae=- ce=gzip 57 8000 3330631701] False\n"
        "post gz empty 200 ce=- [ae=gzip ce=- 0 0 0] False\n"
        "post gz own error 8 bad request: compress_body with a "
        "Content-Encoding header\n"
        "s get 200 ce=- 8000 3330631701 False\n"
        "s get 200 ce=- 8000 3330631701 True\n"
        "s raw 200 ce=gzip 57 4287016263 True\n"
        "s post gz 200 ce=- [ae=gzip ce=gzip 34 1500 2506612570] True\n"
        "s put gz 200 ce=- [ae=gzip ce=gzip 57 8000 3330631701] True\n"
        "reused 4\n");
}

/* Ten 1 GiB gzip bombs natively (256 MiB on both backends) end
 * err_too_large with the client's peak growing by under 64 MiB; then 20
 * session replies decoding to 16 MiB - 1 each grow it by under 128 MiB
 * (the session loop rewinds; a reply mutated in place made it keep each). */
void
test_httpclient_gzip_bomb_rss(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    char *words[] = {"256"};
    assert_codegen_loaded_args_out("httpclient_gzip_bomb_rss", words, 1,
                                   "7 7 7 7 7 7 7 7 7 7 True\n"
                                   "335544300 True\n");
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "httpclient_gzip_bomb_rss", &loaded, &diag),
        diag.msg);
    char out[256];
    codegen_compile_run_driver(loaded.merged, DRIVER, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_STRING("7 7 7 7 7 7 7 7 7 7 True\n335544300 True\nN\n",
                             out);
#endif
}

/* Python's http.server as the peer: it gzips for velo's Accept-Encoding
 * (decoded) and gunzips velo's compress_body upload; skipped without
 * python3. */
void
test_httpclient_gzip_python(void)
{
    if (!on_path("python3")) {
        TEST_IGNORE_MESSAGE("python3 is not on PATH");
    }
    assert_codegen_loaded_pure_out("httpclient_gzip_python",
                                   "get 200 ce=- 6500 hello python hel\n"
                                   "get raw 200 ce=- 6500 hello python hel\n"
                                   "get own 200 ce=gzip True\n"
                                   "post 200 ce=- 14 got 1800 hello\n"
                                   "post gz 200 ce=- 14 got 1800 hello\n"
                                   "exited 0\n");
}

/* The fuzz smoke (Z4): 40 seeds of a truncation, bit flips, an inserted or
 * deleted run or an appended copy over 13 streams (zlib, gzip and raw of
 * text and zeros, a gzip member with every header field, two members, a
 * 1 MiB FNAME without its NUL, a 64 KiB FEXTRA, 2000 empty members, zlib
 * headers with FDICT and with a window past 32 KiB, which no bit flip
 * reaches), each through decompress AUTO and RAW, ZLIB under a 100000-byte
 * cap (err_too_large), a streamed inflater fed in random pieces and
 * gzip.decompress: the clean corpus, then how many decoded, the
 * count of each error code and a CRC-32 of every outcome in order, the
 * same on both backends. */
void
test_zlib_fuzz_smoke(void)
{
    assert_codegen_loaded_pure_out(
        "zlib_fuzz_smoke",
        "6000:3245150604 131072:2129186253 6000:3245150604 "
        "131072:2129186253 e4 e4 6000:3245150604 12000:517746370 e2 "
        "6000:3245150604 0:0 e1 e4\n"
        "40 113 [0, 861, 474, 204, 913, 26, 0, 9] 3614085005\n");
}
#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_zlib_golden);
    RUN_TEST(test_zlib_roundtrip);
    RUN_TEST(test_zlib_slices);
    RUN_TEST(test_zlib_errors);
    RUN_TEST(test_zlib_members);
    RUN_TEST(test_zlib_faults);
    RUN_TEST(test_zlib_python_streams);
    RUN_TEST(test_zlib_copied_state_faults);
    RUN_TEST(test_zlib_next_rss_bounded);
    RUN_TEST(test_zlib_state_unreachable);
    RUN_TEST(test_zlib_copy_refused);
    RUN_TEST(test_gzip_golden);
    RUN_TEST(test_gzip_file_reader);
    RUN_TEST(test_gzip_errors);
    RUN_TEST(test_gzip_socket);
    RUN_TEST(test_gzip_csv);
    RUN_TEST(test_gzip_oracles);
    RUN_TEST(test_gzip_faults);
    RUN_TEST(test_gzip_no_output_rss);
    RUN_TEST(test_gzip_big_file);
    RUN_TEST(test_http_gzip_rules);
    RUN_TEST(test_http_gzip_bodies);
    RUN_TEST(test_http_gzip_body_decoded);
    RUN_TEST(test_http_gzip_serve);
    RUN_TEST(test_httpclient_gzip_codings);
    RUN_TEST(test_httpclient_gzip_session);
    RUN_TEST(test_httpclient_gzip_bomb_rss);
    RUN_TEST(test_httpclient_gzip_python);
    RUN_TEST(test_zlib_fuzz_smoke);
#endif
    return UNITY_END();
}
