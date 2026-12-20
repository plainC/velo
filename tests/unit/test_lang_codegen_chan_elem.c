/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_chan_elem.c
 * @brief A channel as a channel element, Chan[Chan[T]], or nested in one
 *        (a struct field, a tuple position), on both backends (gitea #1451,
 *        tests/lang_cases/codegen/99_chan_elem.velo), and its release when
 *        the receiving or minting name is rebound (gitea #1482 and #1673,
 *        99_chan_rebind.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. The slot carries a counted reference (velo_chan_retain at the
 * send, adopted into the receiver's pool), so a channel outlives the task that
 * minted it; the sanitizer twins (tools/parity-asan.sh) are what see a
 * dangling or leaked one. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The reply-channel pattern: clients mint reply channels, a server answers. */
void
test_chan_of_chan_reply(void)
{
    assert_codegen_out("chan_of_chan_reply", "3 6033\n");
}

/* The minter ENDS before the receiver uses its channel. */
void
test_chan_of_chan_minter_ends(void)
{
    assert_codegen_out("chan_of_chan_minter_ends", "1 one two three\n");
}

/* Channels sent and never received are released with the outer channel. */
void
test_chan_of_chan_undelivered(void)
{
    assert_codegen_out("chan_of_chan_undelivered", "left 1\n");
}

/* A proxy told its destination through a control channel. */
void
test_chan_of_chan_proxy(void)
{
    assert_codegen_out("chan_of_chan_proxy", "1 2 3 4\n");
}

/* A for over a channel, a match subject, a struct method, a Domain body and
 * a select arm; a send on a closed outer channel faults. */
void
test_chan_of_chan_contexts(void)
{
    assert_codegen_out("chan_of_chan_contexts", "6\nseven\nsel 3\n");
}

/* A received channel is used after a later Domain join, in the minting
 * owner, in a task that mints only a scratch channel, and in a for whose body
 * joins (the pool-free census's post-join rule keeps the pool for each). */
void
test_chan_of_chan_past_join(void)
{
    assert_codegen_out("chan_of_chan_past_join", "5 2\n");
    assert_codegen_out("chan_of_chan_owner_join", "52\n");
    assert_codegen_out("chan_of_chan_for_join", "15\n");
}

/* A generator sends the channels it mints; they outlive it. */
void
test_chan_of_chan_gen(void)
{
    assert_codegen_out("chan_of_chan_gen", "3 0 3 6\n");
}

/* A channel NESTED in a struct or tuple element (slice 3): the envelope
 * counts a reference to each one, so it outlives its minter. */
void
test_chan_member_reply(void)
{
    assert_codegen_out("chan_member_reply", "3 60\n");
    assert_codegen_out("chan_member_tuple", "101 102\n");
}

/* The minter ENDS before the receiver uses the channel it sent in a struct;
 * undelivered structs release the channels they hold. */
void
test_chan_member_lifetime(void)
{
    assert_codegen_out("chan_member_minter_ends", "1 b one two three\n");
    assert_codegen_out("chan_member_undelivered", "1 left 1\n");
    assert_codegen_out("chan_member_tuple_minter_ends", "1 1 5 6 7\n");
}

/* A for over a channel, a struct method, a match on a received sum, a select
 * arm; nested structs, a List of structs, a generator. */
void
test_chan_member_contexts(void)
{
    assert_codegen_out("chan_member_contexts", "3 12\npong pong 9\nsel 3\n");
    assert_codegen_out("chan_member_nested", "o 4321\n");
    assert_codegen_out("chan_member_gen", "3 0 3 6\n");
}

/* A channel in a List, a Dict value, a nested List, a List of tuples, a
 * struct's container field or a struct's tuple field: counted per slot. */
void
test_chan_member_containers(void)
{
    assert_codegen_out("chan_member_list", "3\n");
    assert_codegen_out("chan_member_containers", "221\n8\n");
    assert_codegen_out("chan_member_spawn_arg", "5\n13\n");
    assert_codegen_out("chan_member_tuple_field",
                       "101 102\n1 m 1 5 6 7\n3\n77\n");
}

/* An enum and a char ride the slot by value in every channel context. */
void
test_chan_enum_char_elem(void)
{
    assert_codegen_out("chan_enum_char_elem",
                       "abc\ngreen\nr b\nColor.BLUE None z None\n"
                       "Color.RED q 4 5\nsel 5 Color.RED\n"
                       "True Color.BLUE 2\n[Color.GREEN, Color.RED] 3\n");
}

/* A long reply-channel server's memory stays flat: each receive into `r`
 * releases the channel `r` held (20000 requests held about 8 MiB before). */
void
test_chan_rebind_flat(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* /proc/self/statm is Linux's; a sanitizer's quarantine is what it
     * would read. */
    assert_codegen_out("chan_rebind_flat", "199990000 True\n");
#endif
}

/* The release drops the receiver's reference only: a channel another task
 * received, or whose client has not yet read its reply, lives on. */
void
test_chan_rebind_shared(void)
{
    assert_codegen_out("chan_rebind_shared", "1 1123\n3 306\n");
}

/* A rebind in every block context; names whose value escapes keep the
 * pool's hold and are read after the rebind. */
void
test_chan_rebind_contexts(void)
{
    assert_codegen_out("chan_rebind_contexts", "5721\n10\n322\n1 2 3 4 5 6\n");
}

/* A long-lived client minting a reply channel per request stays flat: each
 * mint into `mine` releases the client's reference to the one before
 * (20000 requests held about 8 MiB before). */
void
test_chan_mint_flat(void)
{
#if defined(__linux__) && !VELO_CG_SANITIZED
    /* As test_chan_rebind_flat: statm is Linux's, unsanitized only. */
    assert_codegen_out("chan_mint_flat", "199990000\n20000 True\n");
#endif
}

/* The minter's release drops its own reference only: a reader sent each
 * minted channel reads it after the minter rebound past it and ended; a
 * close of each minted channel and its rebind never both release it. */
void
test_chan_mint_shared(void)
{
    assert_codegen_out("chan_mint_shared", "5 1165\n1225\n");
}

/* A mint rebinding in every block context; names whose value escapes keep
 * the pool's reference and are read after the rebind. */
void
test_chan_mint_contexts(void)
{
    assert_codegen_out("chan_mint_contexts", "8477\n3321\n778\n1 2 3 4 5 6\n");
}

/* A `for` over a name whose body rebinds it holds its channel to the end:
 * the plan refuses the name (the VM hung on the released channel when it
 * did not); the C backend declines the shape. */
void
test_chan_rebind_for_body(void)
{
    assert_codegen_gate_declines("chan_rebind_for_body", 113003);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_chan_of_chan_reply);
    RUN_TEST(test_chan_of_chan_minter_ends);
    RUN_TEST(test_chan_of_chan_undelivered);
    RUN_TEST(test_chan_of_chan_proxy);
    RUN_TEST(test_chan_of_chan_contexts);
    RUN_TEST(test_chan_of_chan_past_join);
    RUN_TEST(test_chan_of_chan_gen);
    RUN_TEST(test_chan_member_reply);
    RUN_TEST(test_chan_member_lifetime);
    RUN_TEST(test_chan_member_contexts);
    RUN_TEST(test_chan_member_containers);
    RUN_TEST(test_chan_enum_char_elem);
    RUN_TEST(test_chan_rebind_flat);
    RUN_TEST(test_chan_rebind_shared);
    RUN_TEST(test_chan_rebind_contexts);
    RUN_TEST(test_chan_mint_flat);
    RUN_TEST(test_chan_mint_shared);
    RUN_TEST(test_chan_mint_contexts);
    RUN_TEST(test_chan_rebind_for_body);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
