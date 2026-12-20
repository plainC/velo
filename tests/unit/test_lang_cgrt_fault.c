/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_cgrt_fault.c
 * @brief Unit tests for the native backend's carried fault MESSAGE (gitea
 * #384): the bytes a child's failed future carries to a sync-call caller.
 *
 * cgrt.h's helpers are `static inline` and normally reach a program only as
 * emitted C; this file includes the header directly so the copy rules are
 * pinned on their own, independent of any schedule. The end-to-end pin (two
 * children faulting with different FORMATTED messages before the caller
 * resumes) is test_lang_codegen's
 * `sync_call_async_fault_formatted_message_*` cases.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/future.h"
#include "velo/lang/cgfile.h"
#include "velo/lang/cgrt.h"

#include "unity.h"

void
setUp(void)
{
    velo_cgsite_reset();
    velo_cgmsg_reset();
}

void
tearDown(void)
{
}

/* Settle a real future through velo_cgfuture_fail and read it back the way
 * the caller's await edge does — the whole carry, not just the fill. */
static void
carry_and_adopt(int32_t site, const char *msg, const char *own)
{
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_cgfuture_fail(f, VELO_ERROR_LANG_RUNTIME, site, msg, own, "kid", 3);
    velo_cgsite_reset();
    velo_cgmsg_reset();
    (void)velo_cgfault_adopt(f);
    velo_future_release(f);
}

/* THE ISSUE ITSELF: a formatted message is carried as BYTES, so a later
 * formatted fault on this thread cannot change what the caller adopts. */
void
test_formatted_message_survives_a_later_format(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    velo_cgmsgf("first holds %d", 8);
    const char *taken = velo_cgmsg_take(own);
    TEST_ASSERT_EQUAL_PTR(own, taken);

    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_cgfuture_fail(f, VELO_ERROR_LANG_RUNTIME, 7, taken, own, "kid", 3);
    /* The child is gone (its buffer with it), and another task on this
     * thread formats its own fault before the caller resumes. */
    memset(own, 'X', sizeof own);
    velo_cgmsg_reset();
    velo_cgmsgf("second holds %d", 10);

    velo_cgsite_reset();
    velo_cgmsg_reset();
    TEST_ASSERT_TRUE(velo_cgfault_adopt(f));
    TEST_ASSERT_EQUAL_INT32(7, velo_cgsite_get());
    TEST_ASSERT_EQUAL_STRING("first holds 8", velo_cgmsg_get());
    velo_future_release(f);
}

/* The take: a formatted message is COPIED into the task's own buffer, a fixed
 * one is passed through untouched, and nothing latched stays NULL. */
void
test_take_copies_formatted_and_passes_literals(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    TEST_ASSERT_NULL(velo_cgmsg_take(own));

    static const char lit[] = "a fixed wording";
    velo_cgmsg(lit);
    TEST_ASSERT_EQUAL_PTR(lit, velo_cgmsg_take(own));

    velo_cgmsg_reset();
    velo_cgmsgf("count %d", 3);
    TEST_ASSERT_EQUAL_PTR(own, velo_cgmsg_take(own));
    TEST_ASSERT_EQUAL_STRING("count 3", own);
}

/* A short formatted message is carried EXACTLY, and one that just fits the
 * room (NUL included) is not cut. */
void
test_short_and_exactly_fitting_messages_are_exact(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    strcpy(own, "reshape must preserve the element count");
    carry_and_adopt(3, own, own);
    TEST_ASSERT_EQUAL_STRING("reshape must preserve the element count",
                             velo_cgmsg_get());

    memset(own, 'a', VELO_CG_FAULT_CARRY_MAX - 1);
    own[VELO_CG_FAULT_CARRY_MAX - 1] = '\0';
    carry_and_adopt(3, own, own);
    TEST_ASSERT_EQUAL_STRING(own, velo_cgmsg_get());
}

/* A message longer than the room is CUT with the visible marker: the kept
 * prefix is the message's own, and the whole fits the room. */
void
test_long_message_is_truncated_with_the_marker(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    for (size_t i = 0; i < sizeof own - 1; i++) {
        own[i] = (char)('a' + (i % 26));
    }
    own[sizeof own - 1] = '\0';
    carry_and_adopt(3, own, own);

    const char *got = velo_cgmsg_get();
    TEST_ASSERT_NOT_NULL(got);
    size_t n = strlen(got);
    size_t mark = strlen(VELO_CG_FAULT_CARRY_MARK);
    TEST_ASSERT_EQUAL_size_t(VELO_CG_FAULT_CARRY_MAX - 1, n);
    TEST_ASSERT_EQUAL_STRING(VELO_CG_FAULT_CARRY_MARK, got + n - mark);
    TEST_ASSERT_EQUAL_MEMORY(own, got, n - mark);

    /* One byte over the room is already cut. */
    memset(own, 'b', VELO_CG_FAULT_CARRY_MAX);
    own[VELO_CG_FAULT_CARRY_MAX] = '\0';
    carry_and_adopt(3, own, own);
    got = velo_cgmsg_get();
    n = strlen(got);
    TEST_ASSERT_EQUAL_STRING(VELO_CG_FAULT_CARRY_MARK, got + n - mark);
}

/* The cut never splits a UTF-8 sequence: a multi-byte character straddling
 * the cut point is dropped whole. */
void
test_truncation_backs_off_to_a_utf8_boundary(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    size_t keep = VELO_CG_FAULT_CARRY_MAX - sizeof VELO_CG_FAULT_CARRY_MARK;
    /* 'a' up to one byte before the cut, then a 3-byte sequence
     * ("\xe2\x82\xac", U+20AC) straddling it. */
    memset(own, 'a', sizeof own);
    own[keep - 1] = '\xe2';
    own[keep] = '\x82';
    own[keep + 1] = '\xac';
    own[sizeof own - 1] = '\0';
    carry_and_adopt(3, own, own);

    const char *got = velo_cgmsg_get();
    size_t mark = strlen(VELO_CG_FAULT_CARRY_MARK);
    TEST_ASSERT_EQUAL_size_t(keep - 1 + mark, strlen(got));
    TEST_ASSERT_EQUAL_MEMORY(own, got, keep - 1);
    TEST_ASSERT_EQUAL_STRING(VELO_CG_FAULT_CARRY_MARK, got + keep - 1);
}

/* A FIXED message rides as a pointer; the adopting caller cuts one past the
 * carry like a formatted one, and keeps a short one as the same pointer. */
void
test_literal_rides_as_a_pointer_cut_past_the_carry(void)
{
    static const char lit[] =
        "a fixed wording longer than the carry room: "
        "0123456789012345678901234567890123456789012345678901234567890123456789"
        "0123456789012345678901234567890123456789";
    static const char shortlit[] = "a short fixed wording";
    char own[VELO_CG_FAULT_MSG_MAX] = {0};
    TEST_ASSERT_TRUE(sizeof lit > VELO_CG_FAULT_CARRY_MAX);
    carry_and_adopt(3, shortlit, own);
    TEST_ASSERT_EQUAL_PTR(shortlit, velo_cgmsg_get());
    carry_and_adopt(3, lit, own);
    const char *got = velo_cgmsg_get();
    size_t mark = strlen(VELO_CG_FAULT_CARRY_MARK);
    TEST_ASSERT_EQUAL_size_t(VELO_CG_FAULT_CARRY_MAX - 1 - mark,
                             strlen(got) - mark);
    TEST_ASSERT_EQUAL_MEMORY(lit, got, strlen(got) - mark);
    TEST_ASSERT_EQUAL_STRING(VELO_CG_FAULT_CARRY_MARK,
                             got + strlen(got) - mark);
}

/* No message: only the site rides, and a detail with neither is "nothing to
 * adopt" (the caller falls back to its own statement). */
void
test_site_only_and_empty_details(void)
{
    char own[VELO_CG_FAULT_MSG_MAX] = {0};
    carry_and_adopt(5, NULL, own);
    TEST_ASSERT_EQUAL_INT32(5, velo_cgsite_get());
    TEST_ASSERT_NULL(velo_cgmsg_get());

    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_cgfuture_fail(f, VELO_ERROR_LANG_RUNTIME, 0, NULL, own, "kid", 3);
    velo_cgsite_reset();
    velo_cgmsg_reset();
    TEST_ASSERT_FALSE(velo_cgfault_adopt(f));
    velo_future_release(f);
}

/* A two-row stand-in for an emitted unit's `velo_cg_fault_site`. */
static const velo_cg_site_t k_test_sites[] = {{NULL, 0, 0}, {"m.velo", 12, 5}};

static const velo_cg_site_t *
test_resolve(int32_t i)
{
    return i == 1 ? &k_test_sites[1] : &k_test_sites[0];
}

/* gitea #1318: a settled detail reads back as the fault VALUE's five fields:
 * the task name cut at its mangle joint, the code, the fault line (through
 * the site table), the spawn line and the carried text. */
void
test_task_fault_reads_the_settled_detail(void)
{
    char own[VELO_CG_FAULT_MSG_MAX];
    velo_cgmsgf("index %d out of range", 3);
    const char *taken = velo_cgmsg_take(own);
    velo_future_t *f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_cgfuture_fail(f, VELO_ERROR_LANG_RUNTIME, 1, taken, own,
                       "boxed___G___float", 40);
    memset(own, 'X', sizeof own);
    velo_lang_task_fault_t tf;
    velo_cgfault_task_read(f, test_resolve, &tf);
    TEST_ASSERT_EQUAL_size_t(5, tf.task_len);
    TEST_ASSERT_EQUAL_MEMORY("boxed", tf.task, 5);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, tf.code);
    TEST_ASSERT_EQUAL_UINT32(12, tf.line);
    TEST_ASSERT_EQUAL_UINT32(40, tf.spawn_line);
    TEST_ASSERT_EQUAL_STRING("index 3 out of range", tf.text);
    velo_future_release(f);

    /* A fixed message rides as a pointer and reads back cut alike. */
    static const char lit[] = "a fixed wording";
    f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    velo_cgfuture_fail(f, VELO_ERROR_LANG_RUNTIME, 0, lit, own, "kid", 7);
    velo_cgfault_task_read(f, test_resolve, &tf);
    TEST_ASSERT_EQUAL_size_t(3, tf.task_len);
    TEST_ASSERT_EQUAL_UINT32(0, tf.line);
    TEST_ASSERT_EQUAL_UINT32(7, tf.spawn_line);
    TEST_ASSERT_EQUAL_STRING("a fixed wording", tf.text);
    velo_future_release(f);

    /* A future with no detail reads as the detail-less value. */
    f = velo_future_create();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_TRUE(velo_promise_fail(f, VELO_ERROR_OUT_OF_MEMORY));
    velo_cgfault_task_read(f, test_resolve, &tf);
    TEST_ASSERT_EQUAL_size_t(0, tf.task_len);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_OUT_OF_MEMORY, tf.code);
    TEST_ASSERT_EQUAL_UINT32(0, tf.spawn_line);
    TEST_ASSERT_EQUAL_STRING(VELO_LANG_TASK_FAULT_NO_DETAIL, tf.text);
    velo_future_release(f);
}

/* Under ASan and TSan an oversize request aborts instead of returning NULL,
 * so the forced-failure test is compiled out there. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VELO_TEST_OVERSIZE_ABORTS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define VELO_TEST_OVERSIZE_ABORTS 1
#endif
#endif

#if !defined(VELO_TEST_OVERSIZE_ABORTS)
/* An allocation failure in the file pool (an impossible growth request makes
 * realloc fail) latches the same out-of-memory fault the VM's nat_stdin raises
 * and returns NULL; a healthy pool yields a bound handle and latches nothing.
 */
void
test_stdin_oom_latches_the_vm_fault(void)
{
    velo_lang_file_pool_t pool;
    memset(&pool, 0, sizeof pool);
    pool.cap = SIZE_MAX / 16;
    pool.count = pool.cap;
    velo_error_code_t err = VELO_SUCCESS;
    char own[VELO_CG_FAULT_MSG_MAX];
    TEST_ASSERT_NULL(velo_cg_stdin(&pool, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_OUT_OF_MEMORY, err);
    TEST_ASSERT_EQUAL_STRING(velo_lang_fault_text(VELO_LANG_FAULT_OOM),
                             velo_cgmsg_take(own));
}

#endif

void
test_stdin_success_latches_nothing(void)
{
    velo_lang_file_pool_t pool;
    memset(&pool, 0, sizeof pool);
    velo_error_code_t err = VELO_SUCCESS;
    TEST_ASSERT_NOT_NULL(velo_cg_stdin(&pool, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err);
    velo_lang_file_pool_free(&pool);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_formatted_message_survives_a_later_format);
    RUN_TEST(test_take_copies_formatted_and_passes_literals);
    RUN_TEST(test_short_and_exactly_fitting_messages_are_exact);
    RUN_TEST(test_long_message_is_truncated_with_the_marker);
    RUN_TEST(test_truncation_backs_off_to_a_utf8_boundary);
    RUN_TEST(test_literal_rides_as_a_pointer_cut_past_the_carry);
    RUN_TEST(test_site_only_and_empty_details);
    RUN_TEST(test_task_fault_reads_the_settled_detail);
#if !defined(VELO_TEST_OVERSIZE_ABORTS)
    RUN_TEST(test_stdin_oom_latches_the_vm_fault);
#endif
    RUN_TEST(test_stdin_success_latches_nothing);
    return UNITY_END();
}
