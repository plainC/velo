/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_bytesrepr.c
 * @brief GOLDEN pins for the shared `bytes` repr codec (velo/lang/bytesrepr.h,
 *        gitea #356 S1, docs/bytes-design.md DEC-B-4).
 *
 * The codec is ONE header-only function pair #include'd verbatim into both
 * domain.velo backends (render.h's walker and cgobj.h's velo_cgstr_repr),
 * which is what makes `print(b)` agree byte for byte — and is also exactly why
 * the VM-vs-native parity pins (test_lang_codegen.c's native_bytes_print_repr)
 * cannot see a WRONG repr: a shared C core means parity cannot catch a shared
 * wrong answer (the TLS/bits.velo lesson). These tests pin the rendered TEXT
 * itself against hand-written expectations, so an edit that breaks both
 * backends identically still fails here. Also the only standalone compile of
 * the header.
 */

#include <string.h>

#include "velo/lang/bytesrepr.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* Render @p n bytes at @p src and assert the repr is exactly @p want — both
 * the sized length (so a caller can size a buffer) and the written text. */
static void
assert_repr(const char *src, size_t n, const char *want)
{
    char buf[256];
    size_t len = velo_bytes_repr_len(src, n);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(strlen(want), len, want);
    TEST_ASSERT_TRUE(len < sizeof buf);
    size_t wrote = velo_bytes_repr_write(buf, src, n);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(len, wrote, want);
    buf[wrote] = '\0';
    TEST_ASSERT_EQUAL_STRING(want, buf);
}

/* Printable ASCII is verbatim; the empty value is `b""`. */
void
test_repr_printable_verbatim(void)
{
    assert_repr("", 0, "b\"\"");
    assert_repr("GET / HTTP/1.1", 14, "b\"GET / HTTP/1.1\"");
    /* The whole printable range 0x20..0x7e except the two escaped bytes. */
    assert_repr(" !#$%&'()*+,-./0123456789:;<=>?@ABCXYZ[]^_`abcxyz{|}~", 53,
                "b\" !#$%&'()*+,-./0123456789:;<=>?@ABCXYZ[]^_`abcxyz{|}~\"");
}

/* Exactly two printable bytes are escaped with a backslash: `"` and `\`. */
void
test_repr_escapes_quote_and_backslash(void)
{
    assert_repr("\"", 1, "b\"\\\"\"");
    assert_repr("\\", 1, "b\"\\\\\"");
    assert_repr("a\"b\\c", 5, "b\"a\\\"b\\\\c\"");
}

/* Every other byte — controls (incl. \n \t \r, which a str would print raw),
 * NUL, DEL, and 0x80..0xff — is `\xHH` in LOWERCASE hex, so what prints is a
 * re-parseable velo literal of the same value and a NUL never vanishes. */
void
test_repr_hex_for_non_printables(void)
{
    assert_repr("\n\t\r", 3, "b\"\\x0a\\x09\\x0d\"");
    assert_repr("\x00", 1, "b\"\\x00\"");
    assert_repr("a\x00z", 3, "b\"a\\x00z\"");
    assert_repr("\x7f", 1, "b\"\\x7f\"");
    assert_repr("\x1f ", 2, "b\"\\x1f \"");
    assert_repr("\x80\xab\xff", 3, "b\"\\x80\\xab\\xff\"");
    /* A NUL followed by a hex-looking digit must not merge: \x00 then `1`. */
    assert_repr("\x00"
                "1",
                2, "b\"\\x001\"");
}

/* The exact text the parity case native_bytes_print_repr prints for its
 * `q` value — the one line of that differential pinned absolutely. */
void
test_repr_mixed_golden(void)
{
    assert_repr("q\"\\\n\t\r\0\x7f\x41", 9,
                "b\"q\\\"\\\\\\x0a\\x09\\x0d\\x00\\x7fA\"");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_repr_printable_verbatim);
    RUN_TEST(test_repr_escapes_quote_and_backslash);
    RUN_TEST(test_repr_hex_for_non_printables);
    RUN_TEST(test_repr_mixed_golden);
    return UNITY_END();
}
