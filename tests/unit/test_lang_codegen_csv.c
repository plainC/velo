/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_csv.c
 * @brief The `csv` stdlib module (gitea #1348, docs/csv-design.md): both
 *        backends answer the ABSOLUTE text below
 *        (tests/lang_cases/codegen/176_csv_core.velo spells each case), a
 *        misused reader or writer faults at csv's own site, the pull
 *        loop gives each row's memory back, and `@derive[csv]` decodes and
 *        encodes typed rows (178_csv_derive.velo), and its sources and
 *        sinks read and write rows (179_csv_sources.velo), and `sniff`
 *        finds a sample's dialect (181_csv_sniff.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>  /* remove */
#include <stdlib.h> /* setenv, _putenv_s */

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h" /* velo_case_load */
#include "unity.h"

#if VELO_CG_RUNS

/* RFC 4180 and beyond: quoted delimiters, line ends and doubled quotes,
 * a blank line as `[]`, CRLF / LF / a lone CR, a final line without its
 * terminator, a quote inside an unquoted field, the BOM, NUL as data. */
void
test_csv_read_rows(void)
{
    assert_codegen_loaded_pure_out("csv_read_rows", "3:[a][b][c]\n"
                                                    "3:[1][x,y][say \"hi\"]\n"
                                                    "--\n"
                                                    "2:[multi<LF>line][2]\n"
                                                    "0:\n"
                                                    "3:[last][no][terminator]\n"
                                                    "--\n"
                                                    "2:[a][]\n"
                                                    "2:[][]\n"
                                                    "1:[]\n"
                                                    "1:[lone]\n"
                                                    "1:[cr]\n"
                                                    "--\n"
                                                    "3:[ab\"c][5'11\"][\"]\n"
                                                    "--\n"
                                                    "--\n"
                                                    "2:[bom][first]\n"
                                                    "2:[été][x<NUL>y]\n");
}

/* line(), record() and is_done(), and each error at its 1-based line and
 * byte column: text after a closing quote, an unterminated quote where it
 * OPENED, invalid UTF-8 (the record the byte is in); CsvError's str. */
void
test_csv_read_positions(void)
{
    assert_codegen_loaded_pure_out(
        "csv_read_positions", "1 1 2 False\n"
                              "2 2 2 False\n"
                              "4 3 0 False\n"
                              "5 4 2 False\n"
                              "True\n"
                              "3:3 record 2 [] text after a closing quote\n"
                              "1:3 record 1 [] unterminated quoted field\n"
                              "2:10 record 2 [] text after a closing quote\n"
                              "2:5 record 2 [] invalid UTF-8\n"
                              "3:3 record 3 [] invalid UTF-8\n"
                              "3:2 record 2 [] invalid UTF-8\n"
                              "orders.csv:12:9: record 11, column amount: "
                              "expected an integer, got \"12x\"\n"
                              "3: record 2: bad\n"
                              "unusable\n");
}

/* An error is final: `next` answers it again, naming the file. */
void
test_csv_read_final_error(void)
{
    assert_codegen_loaded_pure_out(
        "csv_read_final_error",
        "a\n"
        "in.csv:2:4: record 2: text after a closing quote\n"
        "in.csv:2:4: record 2: text after a closing quote\n"
        "in.csv:2:4: record 2: text after a closing quote\n");
}

/* The presets, skip_initial_space, the lenient reading, an escape char,
 * Excel's `sep=` line (after a BOM, not when malformed, not with
 * honor_sep=False, an unusable one an error) and comment lines. */
void
test_csv_dialects(void)
{
    assert_codegen_loaded_pure_out(
        "csv_dialects",
        "3:[a][b c][q\tq]\n"
        "3:[a\tb][c\\d][e<LF>f]\n"
        "3:[a][b;c ][d]\n"
        "2:[abc\"d\"][x]\n"
        "2:[a\"b][c]\n"
        "2:[a][b,c]\n"
        "2:[1][2]\n"
        "2:[x][y]\n"
        "1:[sep=;x]\n"
        "1:[x;y]\n"
        "1:[sep=;]\n"
        "1:[a;b]\n"
        "2:[a][b]\n"
        "2:[#e][f]\n"
        "row line 3 record 1\n"
        "1:5 sep= names an unusable delimiter: '\"' is used for two roles\n");
}

/* check_dialect answers why a dialect is unusable. */
void
test_csv_check_dialect(void)
{
    assert_codegen_loaded_pure_out(
        "csv_check_dialect",
        "ok\n"
        "ok\n"
        "ok\n"
        "ok\n"
        "unusable: the delimiter must be one byte\n"
        "unusable: the delimiter must be one byte\n"
        "unusable: CR and LF cannot be dialect characters\n"
        "unusable: 'é' is longer than one byte\n"
        "unusable: '\"' is used for two roles\n"
        "unusable: ',' is used for two roles\n"
        "unusable: CR and LF cannot be dialect characters\n"
        "unusable: the decimal_char '\"' has another role\n"
        "ok\n"
        "unusable: quoting needs a quote_char (or quoting=NONE)\n"
        "unusable: quoting needs a quote_char (or quoting=NONE)\n"
        "unusable: the line_terminator is empty\n"
        "ok\n");
}

/* dict_rows: the header row's names, blank rows skipped, a short row
 * padded and extras ignored, `strict` refusing both; a duplicate name. */
void
test_csv_dict_rows(void)
{
    assert_codegen_loaded_pure_out(
        "csv_dict_rows",
        "1|ann|2\n"
        "2||2\n"
        "3|bob|2\n"
        "s.csv:3: record 3, column name: 1 fields, the header has 2\n"
        "2: record 2, column #3: 3 fields, the header has 2\n"
        "1: record 1, column a: duplicate column name \"a\"\n");
}

/* The rows generator, and a fed reader answering None (not done) while
 * its input ends inside a record, a CRLF cut across two chunks. */
void
test_csv_rows_generator(void)
{
    assert_codegen_loaded_pure_out("csv_rows_generator",
                                   "a|b\n"
                                   "c|d\n"
                                   "after 0 rows, done False\n"
                                   "after 0 rows, done False\n"
                                   "after 0 rows, done False\n"
                                   "after 1 rows, done False\n"
                                   "[\"x|y<LF>y|z\", \"1|2\"] True True\n");
}

/* A fed reader answers a short complete record at once, reads `sep=`
 * split across chunks, and a bad byte in a later chunk or File piece is
 * an error at its byte, never a row. */
void
test_csv_streamed_edges(void)
{
    assert_codegen_loaded_pure_out(
        "csv_streamed_edges",
        "row [\"a\", \"b\"]\n"
        "none, done False\n"
        "row [\"c\"]\n"
        "none, done False\n"
        "none, done False\n"
        "none, done False\n"
        "row [\"x\", \"y\"]\n"
        "none, done False\n"
        "row [\"header\", \"1\"]\n"
        "row [\"xx\"]\n"
        "none, done False\n"
        "error 3:1 record 3 invalid UTF-8\n"
        "32768 rows, error 32769:1 record 32769 invalid UTF-8\n");
}

/* max_record_bytes and max_fields, over a text and fed (the fed bound
 * fails once the buffer passes it, not at the end of the input). */
void
test_csv_bounds(void)
{
    assert_codegen_loaded_pure_out(
        "csv_bounds",
        "1:1 record 1 a record longer than 32 bytes\n"
        "2:1 record 2 unterminated quoted field\n"
        "1:9 record 1 more than 4 fields in a record\n"
        "1 rows\n"
        "row [\"ok\"]\n"
        "fed 2:1 record 2 a record longer than 32 bytes after 4 feeds\n");
}

/* A File reader: records cut by its 64 KiB pieces and a 100 KB field
 * longer than one piece. */
void
test_csv_file_reader(void)
{
    assert_codegen_loaded_pure_out("csv_file_reader",
                                   "3003 rows 181794 bytes, last [\"end\", "
                                   "\"x\"] at line 6003 record 3003\n");
}

/* format_row per quoting mode and dialect, and every row reads back. */
void
test_csv_write(void)
{
    assert_codegen_loaded_pure_out(
        "csv_write",
        "a,\"b,c\",\"say \"\"hi\"\"\",\"x<LF>y\",,\"cr<CR>\"<CR><LF>\n"
        "\"\"<CR><LF>\n"
        "<CR><LF>\n"
        "#no, sp<CR><LF>\n"
        "-5,=SUM(A1)<CR><LF>\n"
        "round trip True\n"
        "\"a\",\"b,c\",\"say \"\"hi\"\"\",\"x<LF>y\",\"\",\"cr<CR>\"<LF>\n"
        "\"\"<LF>\n"
        "<LF>\n"
        "\"#no\",\" sp\"<LF>\n"
        "\"-5\",\"=SUM(A1)\"<LF>\n"
        "round trip True\n"
        "a\tb,c\tsay \"hi\"\tx\\<LF>y\t\tcr\\<CR><LF>\n"
        "<LF>\n"
        "#no\t sp<LF>\n"
        "-5\t=SUM(A1)<LF>\n"
        "round trip True\n"
        "a,\"b,c\",\"say \"\"hi\"\"\",\"x<LF>y\",,\"cr<CR>\"<CR><LF>\n"
        "\"\"<CR><LF>\n"
        "<CR><LF>\n"
        "\"#no\",\" sp\"<CR><LF>\n"
        "-5,=SUM(A1)<CR><LF>\n"
        "round trip True\n"
        "a,\"b,c\",\"say \"\"hi\"\"\",\"x<LF>y\",,\"cr<CR>\"<CR><LF>\n"
        "\"\"<CR><LF>\n"
        "<CR><LF>\n"
        "#no, sp<CR><LF>\n"
        "-5,=SUM(A1)<CR><LF>\n"
        "round trip True\n");
}

/* A writer to a File: the BOM, guard_formulas, close. */
void
test_csv_writer(void)
{
    assert_codegen_loaded_pure_out(
        "csv_writer",
        "<BOM>name,formula<CRLF>a,'=1+1<CRLF>b,'-5<CRLF>c,\"'@x,y\"<CRLF>\n");
}

/* What no input can cause FAULTS at csv's one misuse site: an unusable
 * dialect, `feed` on a reader over a text, a field NONE quoting cannot
 * spell, write_row after close, Columns bound for another type. */
static void
assert_misuse_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("csv", 3);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<csv>", "fault(f\"csv: {msg}\")",
                             "before\n", true, msg);
}

void
test_csv_faults(void)
{
    assert_misuse_fault("csv_fault_dialect",
                        "csv: unusable dialect: the delimiter must be one "
                        "byte");
    assert_misuse_fault("csv_fault_feed",
                        "csv: feed on a reader that is not fed (use "
                        "feed_reader)");
    assert_misuse_fault("csv_fault_none_quoting",
                        "csv: a field needs an escape, but the dialect has no "
                        "escape_char");
#if !defined(_WIN32)
    /* removes a file its File holds open, which Windows refuses */
    assert_misuse_fault("csv_fault_write_after_close",
                        "csv: write_row after close");
#endif
    assert_misuse_fault("csv_fault_write_after_close_stdout",
                        "csv: write_row after close");
    assert_misuse_fault("csv_fault_columns_type",
                        "csv: Columns bound for A decode a B");
    assert_misuse_fault("csv_derive_to_csv_fault_dialect",
                        "csv: unusable dialect: the decimal_char must be one "
                        "byte");
    assert_misuse_fault("csv_derive_encode_fault_dialect",
                        "csv: unusable dialect: the decimal_char must be one "
                        "byte");
    assert_misuse_fault("csv_fault_sniff_delimiters",
                        "csv: sniff's delimiters must be ASCII bytes but CR "
                        "and LF");
    assert_misuse_fault("csv_fault_sniff_no_delimiters",
                        "csv: sniff needs at least one delimiter");
}

/* The pull loop over `next` is a rewind scope: 4 MB of rows grow the peak
 * resident size by far less than the ~40 MB the rows would hold. */
void
test_csv_next_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_loaded_pure_out("csv_next_rss_bounded",
                                   "50000 1890740 True\n");
#endif
}

/* `@derive[csv]` (178_csv_derive.velo): header names matched exactly or
 * normalised, a default or None for a missing column, empty cells per
 * DEC-CSV-17, blank lines skipped, extra and short rows; no header; encode,
 * header and to_csv round-tripping; a decimal comma both ways, to_csv's
 * dialect included. */
void
test_csv_derive_decode(void)
{
    assert_codegen_loaded_pure_out(
        "csv_derive_decode",
        "1|ann|12.5|True|hi|Kind.BULK|L|é|None\n"
        "2|bob, jr|3|False||Kind.RETAIL|None|None|None\n"
        "3||-0|False||Kind.RETAIL|s|z|None\n"
        "4|dan|1000|False||Kind.RETAIL|None|None|None\n"
        "[\"order_id\", \"customer\", \"amount\", \"paid\", \"note\", "
        "\"kind\", \"size\", \"grade\", \"qty\"]\n"
        "[\"1\", \"ann\", \"12.5\", \"true\", \"hi\", \"BULK\", \"L\", \"é\", "
        "\"\"]\n"
        "order_id,customer,amount,paid,note,kind,size,grade,qty|1,ann,12.5,"
        "true,hi,BULK,L,é,|2,\"bob, "
        "jr\",3.0,false,,RETAIL,,,|3,,-0.0,false,,RETAIL,s,z,|4,dan,1000.0,"
        "false,,RETAIL,,,|\n"
        "round trip True\n"
        "1,ann,12.5,true,hi,BULK,L,é,|\n"
        "5|eve|2.25|False||Kind.RETAIL|None|None|None\n"
        "6|fay|7|False||Kind.RETAIL|None|None|None\n"
        "7|gus|1.5|False|None|Kind.RETAIL|None|None|None\n"
        "order_id;customer;amount;paid;note;kind;size;grade;qty|7;gus;1,5;"
        "false;;RETAIL;;;|\n"
        "[\"7\", \"gus\", \"1,5\", \"false\", \"\", \"RETAIL\", \"\", "
        "\"\", \"\"]\n"
        "0\n"
        "0\n");
}

/* A bad cell's error at its line and byte column (after a quoted line end,
 * under skip_initial_space), the record and the column name; the header's
 * errors (a missing required column, two columns for one field, strict's
 * unknown column) and strict's ragged rows. */
void
test_csv_derive_errors(void)
{
    assert_codegen_loaded_pure_out(
        "csv_derive_errors",
        "2:5 record 2 [amount] expected a number, got \"12x\"\n"
        "3:7 record 2 [amount] expected a number, got \"x\"\n"
        "1 rows\n"
        "2:1 record 2 [id] empty cell, expected an integer\n"
        "2:5 record 2 [paid] expected true, false, 1 or 0, got \"yes\"\n"
        "2:5 record 2 [kind] expected one of \"RETAIL\", \"BULK\", got "
        "\"SMALL\"\n"
        "2:5 record 2 [grade] expected one character, got \"ab\"\n"
        "2:1 record 2 [id] expected an integer, got \"99999999999999999999\"\n"
        "1:0 record 1 [id] no column for field \"id\" of Order\n"
        "1 rows\n"
        "1:0 record 1 [NAME] columns \"Name\" and \"NAME\" both name field "
        "\"name\"\n"
        "1 rows\n"
        "1:0 record 1 [extra] unknown column \"extra\"\n"
        "3:0 record 3 [name] 1 fields, the header has 2\n"
        "2:0 record 2 [#3] 3 fields, the header has 2\n"
        "2 rows\n"
        "2:3 record 2 [] unterminated quoted field\n"
        "x|y\n"
        "3:1 [id] expected an integer, got \"2x\"\n");
}

/* The big-file door (bind, then from_csv per `next` row of a File reader),
 * decode_rows with and without a header, bind's strict, and a fed reader's
 * bad cell before and after the next feed and with no reader passed. */
void
test_csv_derive_stream(void)
{
    assert_codegen_loaded_pure_out(
        "csv_derive_stream",
        "2000 1999000 3998000\n"
        "1 2 ?\n"
        "3 4 ?\n"
        "5 6 five\n"
        "s.csv:1: record 1, column z: unknown column \"z\"\n"
        "2:3 [y] expected an integer, got \"b\"\n"
        "2:0 [y] expected an integer, got \"b\"\n"
        "0:0 record 0 [y] expected an integer, got \"b\"\n");
}

/* Columns bound for one module's `Row` decoding another module's `Row`
 * FAULTS too: the binding names the declaration, not only its name. */
void
test_csv_derive_columns_across_modules(void)
{
    static const char *const kMod = "\"\"\"other\"\"\"\n"
                                    "import csv\n"
                                    "\n"
                                    "@derive[csv]\n"
                                    "struct Row:\n"
                                    "    \"\"\"q first\"\"\"\n"
                                    "    q: int\n"
                                    "    p: int\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import csv\n"
        "import cdx_mod as other\n"
        "\n"
        "@derive[csv]\n"
        "struct Row:\n"
        "    \"\"\"p first\"\"\"\n"
        "    p: int\n"
        "    q: int\n"
        "\n"
        "task main() -> None ! csv.CsvError | IoError:\n"
        "    \"\"\"x\"\"\"\n"
        "    mut r: csv.CsvReader = csv.reader(\"p,q\\n1,2\\n\")\n"
        "    cols: csv.Columns = csv.bind[Row](r) !\n"
        "    row: List[str] | None = r.next() !\n"
        "    if row is not None:\n"
        "        print(\"before\")\n"
        "        o: other.Row = other.Row.from_csv(row, cols, r) !\n"
        "        print(f\"p={o.p} q={o.q}\")\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cdx", kMod, kMain, &loaded);
    g_cg_expect_out = "before\n";
    assert_codegen_prog(loaded.merged, "csv_derive_columns_across_modules");
    velo_lang_loaded_free(&loaded);
}

/* The big-file door rewinds each typed row: 100000 rows grow the peak
 * resident size by less than 10 MB (keeping them holds about 40 MB). */
void
test_csv_derive_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("csv_derive_rss_bounded",
                                   "100000 14999900000 True\n");
#endif
}

/* A fed reader whose loop reads the socket: a TCP peer whose pieces cut the
 * records (a 200000-byte field among them), and a subprocess's stdout. */
void
test_csv_socket_feed(void)
{
    assert_codegen_loaded_pure_out(
        "csv_socket_feed", "1 [2, 4]\n2 [1, 4]\n4 [1, 200000]\n5 [1, 3]\n"
                           "done True records 4\n1 [1, 1]\n2 [1, 3]\n"
                           "3 [1, 1]\ndone True records 3\nexited 0\n");
}

/* A socket_reader, whose `next` parks for each piece: the same TCP peer and
 * subprocess as csv_socket_feed, then typed rows bound by csv.bind. */
void
test_csv_socket_reader(void)
{
    assert_codegen_loaded_pure_out(
        "csv_socket_reader", "1 [2, 4]\n2 [1, 4]\n4 [1, 200000]\n5 [1, 3]\n"
                             "done True records 4\n1 [1, 1]\n2 [1, 3]\n"
                             "3 [1, 1]\ndone True records 3\nexited 0\n"
                             "2 x,y=1\n3 z=2\nexited 0\n");
}

/* A request/reply peer waits for an answer after a row with a 300000-byte
 * field: `next` answers that row once its record ends, and a peer sending
 * an endless field is stopped at max_record_bytes, the error final; the
 * typed doors take a SocketReader by keyword too. */
void
test_csv_socket_reader_interactive(void)
{
    assert_codegen_loaded_pure_out(
        "csv_socket_reader_keywords",
        "x 1\nk.csv:3:3: 3 b: expected an integer, got \"zz\"\n");
    assert_codegen_loaded_pure_out("csv_socket_reader_interactive",
                                   "1 a [1, 300000]\n2 ok [2, 1]\n");
    assert_codegen_loaded_pure_out(
        "csv_socket_reader_interactive_dialects",
        "esc 1 [1, 70004]\nesc 2 [2]\ncomment 1 [1, 1]\ncomment 2 [2]\n"
        "utf16 1 [1, 70003]\nutf16 2 [2]\ncr 1 [1, 70000]\ncr 2 [1, 1]\n");
    assert_codegen_loaded_pure_out(
        "csv_socket_reader_bound",
        "[\"h\"]\nnet.csv:2:1: record 2: a record longer than 100000 bytes\n"
        "net.csv:2:1: record 2: a record longer than 100000 bytes\n");
}

/* A 1 MiB quoted field of line breaks from a peer writing 1 KiB at a time:
 * the reader reads on past a break inside quotes, so the peak grows by about
 * the field (with an early return at every break it grew by ~540 MB). */
void
test_csv_socket_reader_breaks_rss(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("csv_socket_reader_breaks_rss",
                                   "2 1048577 True\n");
#endif
}

/* The loop over a socket_reader's parking `next` rewinds each row: 10 MB of
 * rows over TCP grow the peak by far less than the rows would hold. */
void
test_csv_socket_reader_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("csv_socket_reader_rss_bounded",
                                   "256000 8296448 True\n");
#endif
}

/* A fed reader whose loop reads the socket itself rewinds each row: 10 MB of
 * rows over TCP grow the peak by far less than the rows would hold. */
void
test_csv_socket_feed_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("csv_socket_feed_rss_bounded",
                                   "256000 8296448 True\n");
#endif
}

/* gitea #2074: the same loop with its socket read and feed in a task
 * `pull(mut r, s)`: the reader's buffer is carried through the call, so the
 * loop still rewinds each row. */
void
test_csv_socket_pull_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    assert_codegen_loaded_pure_out("csv_socket_pull_rss_bounded",
                                   "256000 8296448 True\n");
#endif
}

/* http.response_csv's Text body and a body of rows streamed through
 * response_source, both fetched from a server and parsed back. */
void
test_csv_http_response(void)
{
    assert_codegen_loaded_pure_out(
        "csv_http_response",
        "201 Created\ncontent-type: text/csv; charset=utf-8\n"
        "200 [[\"a\", \"b,c\"]]\n"
        "200 1001 [\"id\", \"name\"] [\"1\", \"n, 1\"] [\"1000\", \"n, "
        "1000\"]\n"
        "served 2\n");
}

/* A 1 GiB file natively and a 96 MiB one on both backends (the VM reads
 * about 0.2 MB/s in a Debug build) grow the peak by under 64 MiB. */
void
test_csv_big_file(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A failed run never reaches its own remove_file. */
    (void)remove("velo_csv_big.tmp");
    char *words[] = {"96"};
    assert_codegen_loaded_args_out("csv_big_file", words, 1,
                                   "True True True\n");
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", "csv_big_file", &loaded, &diag),
        diag.msg);
    char out[256];
    codegen_compile_run_driver(loaded.merged, DRIVER, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_csv_big.tmp");
    TEST_ASSERT_EQUAL_STRING("True True True\nI 0\n", out);
#endif
}

/* `csv.sniff` (181_csv_sniff.velo): each delimiter, the quote char by
 * where quotes sit, then the delimiter by records, ties to the earlier
 * one, `delimiters=`, Excel's `sep=` (and its error), a last record cut
 * short left out, has_header by Python's heuristic, and no consistent
 * reading an error. */
void
test_csv_sniff(void)
{
    assert_codegen_loaded_pure_out(
        "csv_sniff",
        "[,] [\"] True\n"
        "[;] [\"] True\n"
        "[<TAB>] [\"] True\n"
        "[|] [\"] False\n"
        "[,] ['] False\n"
        "[,] [\"] False\n"
        "[,] [\"] False\n"
        "[,] ['] False\n"
        "[,] [\"] False\n"
        "[,] [\"] False\n"
        "[;] [\"] False\n"
        "[,] [\"] False\n"
        "[,] [\"] False\n"
        "[,] [\"] False\n"
        "[,] [\"] False\n"
        "[,] [\"] True\n"
        "[|] [\"] True\n"
        "[,] [\"] True\n"
        "[,] [\"] True\n"
        "[,] [\"] True\n"
        "[,] [\"] True\n"
        "[,] [\"] False\n"
        "[;] [\"] True\n"
        "[|] [\"] True\n"
        "[\"] ['] True\n"
        "error 1:5 1 [][] sep= names an unusable delimiter: CR and "
        "LF cannot be dialect characters\n"
        "[ ] [\"] True\n"
        "error 0:0 0 [][] no dialect reads the sample as records of "
        "one field count above 1\n"
        "error 0:0 0 [][] no dialect reads the sample as records of "
        "one field count above 1\n"
        "error 0:0 0 [][] no dialect reads the sample as records of "
        "one field count above 1\n"
        "error 0:0 0 [][] no dialect reads the sample as records of "
        "one field count above 1\n"
        "error 0:0 0 [][] no dialect reads the sample as records of "
        "one field count above 1\n"
        "[,] [\"] True\n");
}

/* sniff reads 64 KiB: rows past them do not count, rows within them do,
 * and a character the cut splits is held back. */
void
test_csv_sniff_bounded(void)
{
    assert_codegen_loaded_pure_out(
        "csv_sniff_bounded",
        "65536\n"
        "[,] False\n"
        "[,] False\n"
        "no dialect reads the sample as records of one field count above 1\n"
        "65537\n"
        "[,] True\n");
}

/* One file's rows as each of the three readers (File, text, fed a byte at
 * a time) reads them in 182_csv_encodings.velo. */
#define CSV_ENC_THRICE(rows) rows rows rows
#define CSV_ENC_LATIN1 "1: café|naïve\n2: 1|ü\nend\n"
#define CSV_ENC_CP1252 "1: €5|“q”\n2: a|b\nend\n"
#define CSV_ENC_UTF16 "1: a|é\n2: 😀|b\nend\n"
#define CSV_ENC_UTF8_REPLACE "1: €|😀|�\n2: é|���\n3: �\nend\n"

/* `encoding=` (182_csv_encodings.velo): LATIN1, CP1252 and UTF16 (either
 * BOM, or none: little-endian) and UTF8 under REPLACE through every reader
 * door, a character a piece cuts short held back, and an error's col
 * counting decoded bytes after a skipped BOM. */
void
test_csv_encodings(void)
{
    assert_codegen_loaded_pure_out(
        "csv_encodings",
        CSV_ENC_THRICE(CSV_ENC_LATIN1) CSV_ENC_THRICE(CSV_ENC_CP1252)
            CSV_ENC_THRICE("error 1:5 1 byte 0x81 is not CP1252\n")
                CSV_ENC_THRICE(CSV_ENC_THRICE(CSV_ENC_UTF16))
                    CSV_ENC_THRICE("error 1:4 1 invalid UTF-16: a low "
                                   "surrogate without its high\n")
                        CSV_ENC_THRICE(CSV_ENC_UTF8_REPLACE));
}

/* Malformed input under each `errors=` mode: UTF-8's maximal valid start
 * as one U+FFFD, a cut last character, a BOM before an error, CP1252's
 * undefined byte, LATIN1 total, and UTF-16's four faults. */
void
test_csv_encoding_errors(void)
{
    assert_codegen_loaded_pure_out(
        "csv_encoding_errors",
        "Encoding.UTF8 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-8\n"
        "Encoding.UTF8 Errors.REPLACE\n"
        "  a|�x 1,4\n"
        "  �|b 3,1\n"
        "  end\n"
        "Encoding.UTF8 Errors.BYTES\n"
        "  1,3\n"
        "  1,1\n"
        "  end\n"
        "Encoding.UTF8 Errors.STRICT\n"
        "  a|b 1,1\n"
        "  error 2:3 2 invalid UTF-8\n"
        "Encoding.UTF8 Errors.REPLACE\n"
        "  a|b 1,1\n"
        "  c|� 1,3\n"
        "  end\n"
        "Encoding.UTF8 Errors.BYTES\n"
        "  1,1\n"
        "  1,3\n"
        "  end\n"
        "Encoding.UTF8 Errors.STRICT\n"
        "  error 1:4 1 invalid UTF-8\n"
        "Encoding.CP1252 Errors.STRICT\n"
        "  error 1:3 1 byte 0x81 is not CP1252\n"
        "Encoding.CP1252 Errors.REPLACE\n"
        "  a|�b 1,4\n"
        "  c|d 1,1\n"
        "  end\n"
        "Encoding.LATIN1 Errors.STRICT\n"
        "  a|éb 1,3\n"
        "  end\n"
        "Encoding.LATIN1 Errors.REPLACE\n"
        "  a|éb 1,3\n"
        "  end\n"
        "Encoding.UTF16 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-16: a low surrogate without its high\n"
        "Encoding.UTF16 Errors.REPLACE\n"
        "  a|� 1,3\n"
        "  end\n"
        "Encoding.UTF16 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-16: a high surrogate without its low\n"
        "Encoding.UTF16 Errors.REPLACE\n"
        "  a|�b 1,4\n"
        "  end\n"
        "Encoding.UTF16 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-16: a high surrogate ends the input\n"
        "Encoding.UTF16 Errors.REPLACE\n"
        "  a|� 1,3\n"
        "  end\n"
        "Encoding.UTF16 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-16: a high surrogate ends the input\n"
        "Encoding.UTF16 Errors.REPLACE\n"
        "  a|� 1,3\n"
        "  end\n"
        "Encoding.UTF16 Errors.STRICT\n"
        "  error 1:3 1 invalid UTF-16: an odd byte ends the input\n"
        "Encoding.UTF16 Errors.REPLACE\n"
        "  a|� 1,3\n"
        "  end\n");
}

/* A decoding reader's `next` loop is a rewind scope too: 5 MB of LATIN1
 * rows grow the peak resident size by far less than they would hold. */
void
test_csv_encoding_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_loaded_pure_out("csv_encoding_rss_bounded",
                                   "250000 4000000 True\n");
#endif
}

/* The same through a decoding FED reader: 5 MB of UTF16 fed in 64 KiB
 * pieces. */
void
test_csv_encoding_fed_rss_bounded(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* A sanitizer's quarantine and shadow memory are what VmHWM would read. */
    assert_codegen_loaded_pure_out("csv_encoding_fed_rss_bounded",
                                   "160000 1600000 True\n");
#endif
}

/* gitea #2100: a CR right before undecodable input ends its line, so the
 * record or blank line before it is answered first, through every door; a
 * closing quote or a `sep=;` right before it is still part of a bad line. */
void
test_csv_encoding_bare_cr(void)
{
    assert_codegen_loaded_pure_out(
        "csv_encoding_bare_cr",
        "record\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "blank\n"
        "  1: [a]\n"
        "  2: []\n"
        "  error 3:1 3 invalid UTF-8\n"
        "  1: [a]\n"
        "  2: []\n"
        "  error 3:1 3 invalid UTF-8\n"
        "  1: [a]\n"
        "  2: []\n"
        "  error 3:1 3 invalid UTF-8\n"
        "comment\n"
        "  1: [a]\n"
        "  error 3:1 2 invalid UTF-8\n"
        "  1: [a]\n"
        "  error 3:1 2 invalid UTF-8\n"
        "  1: [a]\n"
        "  error 3:1 2 invalid UTF-8\n"
        "sep\n"
        "  error 2:1 1 invalid UTF-8\n"
        "  error 2:1 1 invalid UTF-8\n"
        "  error 2:1 1 invalid UTF-8\n"
        "sep data\n"
        "  error 1:6 1 invalid UTF-8\n"
        "  error 1:6 1 invalid UTF-8\n"
        "  error 1:6 1 invalid UTF-8\n"
        "sep data cp1252\n"
        "  error 1:6 1 byte 0x81 is not CP1252\n"
        "  error 1:6 1 byte 0x81 is not CP1252\n"
        "  error 1:6 1 byte 0x81 is not CP1252\n"
        "crlf\n"
        "  1: [a]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "  1: [a]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "  1: [a]\n"
        "  error 2:1 2 invalid UTF-8\n"
        "quote\n"
        "  error 1:4 1 invalid UTF-8\n"
        "  error 1:4 1 invalid UTF-8\n"
        "  error 1:4 1 invalid UTF-8\n"
        "cp1252\n"
        "  1: [a|b]\n"
        "  error 2:1 2 byte 0x81 is not CP1252\n"
        "  1: [a|b]\n"
        "  error 2:1 2 byte 0x81 is not CP1252\n"
        "  1: [a|b]\n"
        "  error 2:1 2 byte 0x81 is not CP1252\n"
        "utf16\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-16: a low surrogate without its high\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-16: a low surrogate without its high\n"
        "  1: [a|b]\n"
        "  error 2:1 2 invalid UTF-16: a low surrogate without its high\n");
}

/* errors=BYTES skips UTF-8's check, so another encoding with it FAULTS
 * (DEC-CSV-26). */
void
test_csv_encoding_fault(void)
{
    assert_misuse_fault("csv_fault_bytes_encoding",
                        "csv: errors=BYTES skips UTF-8's check, so it needs "
                        "encoding=UTF8");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
#if VELO_CG_RUNS
#if defined(_WIN32)
    (void)_putenv_s("VELO_TEST_CHILD", VELO_TEST_CHILD);
#else
    (void)setenv("VELO_TEST_CHILD", VELO_TEST_CHILD, 1);
#endif
#endif
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_csv_read_rows);
    RUN_TEST(test_csv_read_positions);
    RUN_TEST(test_csv_read_final_error);
    RUN_TEST(test_csv_dialects);
    RUN_TEST(test_csv_check_dialect);
    RUN_TEST(test_csv_dict_rows);
    RUN_TEST(test_csv_rows_generator);
    RUN_TEST(test_csv_streamed_edges);
    RUN_TEST(test_csv_bounds);
    RUN_TEST(test_csv_file_reader);
    RUN_TEST(test_csv_write);
    RUN_TEST(test_csv_writer);
    RUN_TEST(test_csv_faults);
    RUN_TEST(test_csv_next_rss_bounded);
    RUN_TEST(test_csv_derive_decode);
    RUN_TEST(test_csv_derive_errors);
    RUN_TEST(test_csv_derive_stream);
    RUN_TEST(test_csv_derive_columns_across_modules);
    RUN_TEST(test_csv_derive_rss_bounded);
    RUN_TEST(test_csv_socket_feed);
    RUN_TEST(test_csv_socket_feed_rss_bounded);
    RUN_TEST(test_csv_socket_pull_rss_bounded);
    RUN_TEST(test_csv_socket_reader);
    RUN_TEST(test_csv_socket_reader_rss_bounded);
    RUN_TEST(test_csv_socket_reader_interactive);
    RUN_TEST(test_csv_socket_reader_breaks_rss);
    RUN_TEST(test_csv_http_response);
    RUN_TEST(test_csv_big_file);
    RUN_TEST(test_csv_sniff);
    RUN_TEST(test_csv_sniff_bounded);
    RUN_TEST(test_csv_encodings);
    RUN_TEST(test_csv_encoding_errors);
    RUN_TEST(test_csv_encoding_rss_bounded);
    RUN_TEST(test_csv_encoding_fed_rss_bounded);
    RUN_TEST(test_csv_encoding_bare_cr);
    RUN_TEST(test_csv_encoding_fault);
#endif
    return UNITY_END();
}
