/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_emit_lib.c
 * @brief The END-TO-END proof of `velo --emit-lib` + `@export` (EMB1): a C
 *        host calling velo code as an ordinary library.
 *
 * The build runs `velo --emit-lib` on `emit_lib/mathkit.velo`, compiles the
 * emitted translation unit INTO THIS BINARY, and this file `#include`s the
 * generated header and calls the exported functions. Nothing here re-implements
 * or re-parses the emitter's output: the proof is that the code links and
 * answers correctly.
 *
 * WHY IT IS AN INTEGRATION TEST AND NOT A CODEGEN CASE. The codegen-parity
 * suite compiles emitted C against the driver `main` and diffs its stdout
 * against the VM — it can say nothing about a unit that has no `main` and is
 * meant to be called FROM C. The thing that can go wrong here is precisely the
 * thing parity cannot see: a generated header that declares a different
 * signature from the one the unit defines, or a wrapper that faults into the
 * host instead of reporting.
 *
 * The header/unit half is checked by the COMPILER, not by an assertion: the
 * emitted unit `#include`s its own generated header (codegen.c's library-mode
 * include block), so a declaration that disagreed with its definition would
 * fail this file's build.
 *
 * The FAULT half is what the assertions are for. `mathkit_pick(9, &err)` runs
 * an index out of range through the emitted fault seam; the host must survive
 * it, read a non-success code, and get the source position back. That is the
 * v1 embedding contract (velo/lang/cgexport.h), and a host that could not
 * survive a fault would make the surface unusable for the debugger and shell
 * work EMB1 exists to unblock.
 *
 * The OWNERSHIP half (gitea #350 S1, which closed #200) is the rest: a `str` /
 * `bytes` crosses as `velo_export_str_t`, arguments are borrowed and
 * deep-copied for the call, results are deep-copied into a CALLER-OWNED
 * `velo_export_arena_t`, and a fault leaves the zero value and nothing in that
 * arena. S2 widened the same contract to a non-generic STRUCT (a pointer to
 * its generated C mirror, map-threaded both ways so sharing and cycles cross
 * intact) and an enum (by value, as its mirror enum); the struct cases sit
 * after the string ones. Each rule of cgexport.h's contract has a case below,
 * and the whole binary runs under the ASan tier (`asan_runtime_tier`) — which
 * is what turns "the input was freed before the result was read" from a claim
 * into a pin: an aliasing wrapper would be a use-after-free there, not a
 * passing test.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h" /* velo_arena_mark: "nothing left in the arena" */
#include "velo/types.h" /* VELO_SUCCESS */

#include "test_helpers.h" /* velo_get_monotonic_time: the 10^5-list timing */

/* The GENERATED header, written into the build directory by the custom command
 * in tests/integration/CMakeLists.txt. It is the artifact under test. */
#include "mathkit.h"
/* The INFALLIBLE twin (emit_lib/strkit.velo): no fault-site table in its
 * unit, so its wrappers take the position-less latch arm. */
#include "strkit.h"
/* The SUM fixture (emit_lib/astpass.velo, gitea #350 S4): a velo pass over
 * the curated `ast` set — the two sums Expr/Stmt, List[sum], and every other
 * ast field shape, plus a local sum (`Link`) for the cycle and tag pins. */
#include "astpass.h"
/* The NAMES fixture (emit_lib/namekit.velo, gitea #1051): exports named like
 * the unit's own private helpers. */
#include "namekit.h"
/* The hooks mathkit.velo calls back through `@extern`; implemented below,
 * where they make the re-entrant calls the library must refuse and the
 * mid-call overwrite that proves the in-copy. */
#include "emit_lib/mathkit_host.h"
#include "emit_lib/strkit_host.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Under ASan and TSan the allocator REPORTS an oversize request instead of
 * returning NULL (allocator_may_return_null is off by default), so the one
 * test that asks malloc for an impossible size is compiled out there; the
 * sanitizer builds still run everything else in this binary. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VELO_TEST_OVERSIZE_ABORTS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define VELO_TEST_OVERSIZE_ABORTS 1
#endif
#endif

/* What the hook observed on its last call: the error code the RE-ENTRANT
 * mathkit_add reported, and the value it returned. Statics because the hook's
 * signature is the fixture's (`int64_t (int64_t)`), with no room for a
 * context pointer. */
static velo_error_code_t g_reentry_code = VELO_SUCCESS;
static int64_t g_reentry_value = -1;
static int g_reentry_calls = 0;

/* The buffer `snap` was passed, so the scribble hook can overwrite it. */
static char *g_snap_buf = NULL;
static int64_t g_snap_len = 0;

/* Set by strkit's hook: did an infallible body RUN? */
static int g_strkit_body_ran = 0;

int64_t
strkit_host_mark(int64_t n)
{
    g_strkit_body_ran = 1;
    return n;
}

int64_t
mathkit_host_fini_poke(int64_t n)
{
    /* A RE-ENTRANT fini. The body of `reenter_fini` is running on the library
     * arena right now; tearing it down here freed that arena under the body
     * and under the wrapper's rewind (ASan-confirmed heap-use-after-free in
     * review). Rule 5: refused — fini returns without doing anything. */
    mathkit_fini();
    return n + 1;
}

int64_t
mathkit_host_scribble(int64_t n)
{
    /* Overwrite the host's own input buffer MID-CALL. If the body holds a deep
     * copy (rule 1), `snap` still returns the original bytes; if the in-copy
     * were an alias, it would return these. */
    for (int64_t i = 0; i < g_snap_len; i++) {
        g_snap_buf[i] = 'X';
    }
    return n;
}

int64_t
mathkit_host_poke(int64_t n)
{
    /* THE RE-ENTRANT CALL. We are inside mathkit_reenter's body — the library
     * arena is marked, its latch is bound to that wrapper's frame — and we
     * call another export. cgexport.h rule 5 says this is a NAMED fault, not
     * undefined behaviour: the busy flag refuses it with
     * VELO_ERROR_INVALID_ARGUMENT and the zero value. */
    velo_export_err_t inner;
    g_reentry_calls++;
    g_reentry_value = mathkit_add(n, 1, &inner);
    g_reentry_code = inner.code;
    return n * 2;
}

/* Every exported scalar shape, through the C entry points the header declares.
 * The values are the fixture's arithmetic; the point of asserting them is that
 * the velo BODY ran — a wrapper that returned its zero value would pass a
 * "did not crash" test and fail these. */
static void
test_exported_calls_answer(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());

    memset(&err, 0xFF, sizeof err); /* nothing below may read a stale field */
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* EQUAL_FLOAT, not EQUAL_DOUBLE: this vendored Unity is built without
     * double support (the suite's convention — see tests/unit/test_lang_eval.c
     * for the same cast). The velo value is a C double either way; only the
     * comparison narrows. */
    TEST_ASSERT_EQUAL_FLOAT(10.0f, (float)mathkit_scale(2.5, 4.0, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    TEST_ASSERT_TRUE(mathkit_flip(false, &err));
    TEST_ASSERT_FALSE(mathkit_flip(true, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* An arena-allocating body (it builds a List[int]) called through the
     * library's own arena, and the mark/rewind that brackets it. */
    TEST_ASSERT_EQUAL_INT64(10, mathkit_pick(0, &err));
    TEST_ASSERT_EQUAL_INT64(30, mathkit_pick(2, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* A `-> None` export is a void C function; it must still clear the error
     * out-parameter, so a host can test the call the same way as any other. */
    err.code = VELO_ERROR_GENERIC;
    mathkit_ping(7, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    mathkit_fini();
}

/* THE FAULT CONTRACT: an exported call that faults does not take the host with
 * it. It returns the zero value, reports a non-success code, and says WHERE. */
static void
test_a_fault_reaches_the_host(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());

    TEST_ASSERT_EQUAL_INT64(0, mathkit_pick(9, &err)); /* out of range */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* The position comes from the emitted fault-site table, so it names the
     * FIXTURE, not this file. Only the file and a non-zero line are asserted:
     * pinning the exact line would make every edit above it a test failure. */
    TEST_ASSERT_NOT_NULL(err.path);
    TEST_ASSERT_NOT_NULL(strstr(err.path, "mathkit.velo"));
    TEST_ASSERT_GREATER_THAN_UINT32(0u, err.line);

    /* AND THE LIBRARY IS STILL USABLE. The wrapper's latch is per-call, so a
     * fault must not poison the next call — which the emitted entry guard
     * ("return at once if the latch is already set") would do if the latch
     * were shared. */
    TEST_ASSERT_EQUAL_INT64(20, mathkit_pick(1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    mathkit_fini();
}

/* The boot contract the generated header states: init and fini are both
 * idempotent, and a call made outside an initialised window is a named error
 * rather than a walk through an uninitialised arena. */
static void
test_boot_contract(void)
{
    velo_export_err_t err;

    /* Before init. */
    TEST_ASSERT_EQUAL_INT64(0, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    TEST_ASSERT_TRUE(mathkit_init());
    TEST_ASSERT_TRUE(mathkit_init()); /* idempotent */
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    mathkit_fini();
    mathkit_fini(); /* idempotent */

    /* After fini. */
    TEST_ASSERT_EQUAL_INT64(0, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    /* …and it comes back. */
    TEST_ASSERT_TRUE(mathkit_init());
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, &err));
    mathkit_fini();
}

/* The error out-parameter MAY be NULL — the header says so, and a host that
 * has established a call cannot fault may leave it out. The wrapper must not
 * dereference it, on the success path or the fault path. */
static void
test_null_error_out_parameter(void)
{
    TEST_ASSERT_TRUE(mathkit_init());
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, NULL));
    TEST_ASSERT_EQUAL_INT64(0, mathkit_pick(9, NULL)); /* faults, silently */
    TEST_ASSERT_EQUAL_INT64(20, mathkit_pick(1, NULL));
    mathkit_fini();
}

/* RULES 1 AND 2 — a string in, a string out. The input is a malloc'd buffer
 * with NO terminator (`len` is authoritative), FREED before the result is
 * read: a wrapper that aliased the host's bytes into the result would read
 * freed memory here, and under the ASan tier that is a failure rather than a
 * lucky pass. The result is NUL-terminated, lives in the host's arena, and a
 * second result coexists with it — "valid until the arena is reset", not
 * "until the next call". */
static void
test_str_crosses_both_ways(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    char *in = malloc(2);
    TEST_ASSERT_NOT_NULL(in);
    in[0] = 'h'; /* exactly two bytes and NO terminator: the mirror's `len` */
    in[1] = 'i'; /* is what counts, and a wrapper that strlen'd would overrun */
    velo_export_str_t s;
    s.bytes = in;
    s.len = 2;
    velo_export_str_t r = mathkit_shout(arena, s, &err);
    free(in); /* rule 1: the host may free its buffer the moment it returns */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, r.len);
    TEST_ASSERT_EQUAL_MEMORY("hi!", r.bytes, 3);
    TEST_ASSERT_EQUAL_CHAR('\0', r.bytes[3]); /* NUL-terminated on output */

    /* A second result in the SAME arena; the first is still intact. */
    velo_export_str_t r2 =
        mathkit_shout(arena, velo_export_str_from_cstr("yo"), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("yo!", r2.bytes);
    TEST_ASSERT_EQUAL_STRING("hi!", r.bytes);
    TEST_ASSERT_TRUE(r.bytes != r2.bytes);

    /* The legal empty input `{NULL, 0}` is an empty string, not a fault. */
    velo_export_str_t none;
    none.bytes = NULL;
    none.len = 0;
    velo_export_str_t r3 = mathkit_shout(arena, none, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("!", r3.bytes);

    /* Reset drops every value and the arena is reusable. */
    velo_export_arena_reset(arena);
    velo_export_str_t r4 =
        mathkit_shout(arena, velo_export_str_from_cstr("again"), &err);
    TEST_ASSERT_EQUAL_STRING("again!", r4.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A `bytes` value crosses on the same terms as a `str` — the same mirror, the
 * same representation — and embedded NULs survive BOTH directions: `len` is
 * authoritative on input, and the output copies `len` bytes and THEN appends
 * its terminator. */
static void
test_bytes_round_trip_with_embedded_nul(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    velo_export_str_t b;
    b.bytes = "a\0b";
    b.len = 3;
    TEST_ASSERT_EQUAL_INT64(3, mathkit_blen(arena, b, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_str_t e = mathkit_echo_bytes(arena, b, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, e.len);
    TEST_ASSERT_EQUAL_CHAR('a', e.bytes[0]);
    TEST_ASSERT_EQUAL_CHAR('\0', e.bytes[1]); /* the embedded NUL */
    TEST_ASSERT_EQUAL_CHAR('b', e.bytes[2]);
    TEST_ASSERT_EQUAL_CHAR('\0', e.bytes[3]); /* the appended terminator */
    TEST_ASSERT_TRUE(e.bytes != b.bytes);     /* a copy, not the literal */

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 3 — a fault with a by-reference return leaves the type's ZERO value
 * (`{"", 0}`, `bytes` dereferenceable) and NOTHING allocated in the caller's
 * arena: the arena's mark is the same before and after the faulting call. The
 * position still names the fixture, and the library is still usable. */
static void
test_a_str_fault_leaves_the_zero_value(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    /* Something already in the arena, so "nothing allocated" is measured
     * against a non-empty arena rather than an untouched one. */
    velo_export_str_t before =
        mathkit_shout(arena, velo_export_str_from_cstr("ok"), &err);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);

    velo_export_str_t f = mathkit_name_at(arena, 7, &err); /* out of range */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(err.path);
    TEST_ASSERT_NOT_NULL(strstr(err.path, "mathkit.velo"));
    TEST_ASSERT_GREATER_THAN_UINT32(0u, err.line);
    TEST_ASSERT_EQUAL_INT64(0, f.len);
    TEST_ASSERT_NOT_NULL(f.bytes);
    TEST_ASSERT_EQUAL_CHAR('\0', f.bytes[0]);

    velo_arena_mark_t m1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m0.chunk == m1.chunk && m0.offset == m1.offset);
    TEST_ASSERT_EQUAL_STRING("ok!", before.bytes); /* untouched */

    velo_export_str_t ok = mathkit_name_at(arena, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("bob", ok.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 5's NAMED FAULTS: a NULL result arena on a by-reference signature, a
 * malformed string (`bytes == NULL && len != 0`), and a by-reference call
 * before init — each is VELO_ERROR_INVALID_ARGUMENT with the zero value,
 * never a dereference. */
static void
test_named_faults_on_malformed_arguments(void)
{
    velo_export_err_t err;
    velo_export_str_t s = velo_export_str_from_cstr("x");

    /* Before init: the str-returning export answers the zero value too. */
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    velo_export_str_t r = mathkit_shout(arena, s, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    TEST_ASSERT_EQUAL_CHAR('\0', r.bytes[0]);

    TEST_ASSERT_TRUE(mathkit_init());

    r = mathkit_shout(NULL, s, &err); /* no arena to copy the result into */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    TEST_ASSERT_EQUAL_CHAR('\0', r.bytes[0]);

    velo_export_str_t bad;
    bad.bytes = NULL;
    bad.len = 5;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_blen(arena, bad, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    /* A NEGATIVE len is the other malformed value: unguarded, the in-copy
     * allocated `(size_t)-1 + 1` bytes and wrote the terminator at `buf[-1]`
     * (review finding — inside an arena chunk, where ASan sees nothing). */
    bad.bytes = "abc";
    bad.len = -1;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_blen(arena, bad, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    bad.len = -5;
    r = mathkit_shout(arena, bad, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_EQUAL_INT64(0, r.len);

    /* …and none of those poisoned the library. */
    r = mathkit_shout(arena, s, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("x!", r.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 5 / DEC-X-10 — RE-ENTRANCY IS REFUSED, NOT UNDEFINED. `reenter` calls
 * the host hook above through `@extern`; the hook calls `mathkit_add` while
 * `reenter` is still running. The inner call must be refused by name (the
 * busy flag) and return the zero value, the outer call must still answer, and
 * the flag must be clear again afterwards. */
static void
test_a_reentrant_call_is_refused(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());

    g_reentry_calls = 0;
    g_reentry_code = VELO_SUCCESS;
    g_reentry_value = -1;
    TEST_ASSERT_EQUAL_INT64(10, mathkit_reenter(5, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code); /* the OUTER call ran */
    TEST_ASSERT_EQUAL_INT(1, g_reentry_calls);     /* the hook was reached */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, g_reentry_code);
    TEST_ASSERT_EQUAL_INT64(0, g_reentry_value); /* the zero value */

    /* The busy flag is per call: the library is usable again. */
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    mathkit_fini();
}

/* RULE 1's TEETH. Freeing the input after the call cannot see a missing
 * in-copy (the body only reads during the call), so this watches the body
 * MID-CALL: `snap`'s body runs a host hook that overwrites the very buffer it
 * was passed, then returns `s`. Only a body holding its own copy answers the
 * original bytes; replanting the in-copy as an alias makes this fail. */
static void
test_the_body_holds_a_copy_not_the_hosts_bytes(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    g_snap_buf = malloc(3);
    TEST_ASSERT_NOT_NULL(g_snap_buf);
    g_snap_buf[0] = 'a';
    g_snap_buf[1] = 'b';
    g_snap_buf[2] = 'c';
    g_snap_len = 3;
    velo_export_str_t s;
    s.bytes = g_snap_buf;
    s.len = 3;
    velo_export_str_t r = mathkit_snap(arena, s, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_MEMORY("XXX", g_snap_buf, 3); /* the hook did run */
    TEST_ASSERT_EQUAL_STRING("abc", r.bytes);       /* …on OUR buffer only */
    free(g_snap_buf);
    g_snap_buf = NULL;
    g_snap_len = 0;

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 5 for the BOOT PAIR: a re-entrant fini (from a hook, mid-call) is
 * refused — the library stays up and the outer call completes on a live arena.
 * Under the ASan tier, a fini that honoured the call would be a
 * heap-use-after-free here, which is what it was before the guard. */
static void
test_a_reentrant_fini_is_refused(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());

    TEST_ASSERT_EQUAL_INT64(6, mathkit_reenter_fini(5, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* Still initialised: the fini inside was a no-op. */
    TEST_ASSERT_EQUAL_INT64(5, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    mathkit_fini(); /* the real one */
    TEST_ASSERT_EQUAL_INT64(0, mathkit_add(2, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
}

/* THE INFALLIBLE UNIT (strkit): no fault-site table, so its by-reference
 * wrappers bind the latch around the in-copy only and report a fault with no
 * position. The shapes still answer, the result is a NUL-terminated copy in
 * the caller's arena, and the malformed inputs are the same named faults. */
static void
test_an_infallible_str_library_answers(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(strkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    TEST_ASSERT_EQUAL_INT64(
        3, strkit_slen(arena, velo_export_str_from_cstr("abc"), &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    char *in = malloc(2);
    TEST_ASSERT_NOT_NULL(in);
    in[0] = 'o';
    in[1] = 'k';
    velo_export_str_t s;
    s.bytes = in;
    s.len = 2;
    velo_export_str_t r = strkit_ident(arena, s, &err);
    free(in);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, r.len);
    TEST_ASSERT_EQUAL_STRING("ok", r.bytes);

    velo_export_str_t bad;
    bad.bytes = NULL;
    bad.len = 1;
    r = strkit_ident(arena, bad, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    TEST_ASSERT_EQUAL_CHAR('\0', r.bytes[0]);
    TEST_ASSERT_EQUAL_UINT32(0u, err.line); /* position-less, by design */

    velo_export_arena_destroy(arena);
    strkit_fini();
}

/* --- gitea #350 S2: a non-generic STRUCT crosses as a pointer to its C mirror
 * ------------------------------------------------------------------------- */

/* A host-side Point with every field kind a mirror carries, built the way the
 * header asks: DESIGNATED initialisers. */
static struct mathkit_Point
host_point(int64_t x, int64_t y, const char *label, enum mathkit_Color color,
           struct mathkit_Point *next)
{
    struct mathkit_Point p;
    memset(&p, 0, sizeof p);
    p.x = x;
    p.y = y;
    p.label = velo_export_str_from_cstr(label);
    p.color = color;
    p.next = next;
    return p;
}

/* RULES 1 AND 2 FOR A STRUCT — a Point in, a Point out. Every field kind
 * round-trips: int, a str (NUL-terminated on the way out, a COPY, never the
 * host's buffer), an enum (the mirror enum both ways), a None struct pointer
 * (NULL both ways). The host's input is malloc'd and FREED before the result is
 * read — under the ASan tier an aliasing converter is a use-after-free here. */
static void
test_struct_crosses_both_ways(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    char *label = malloc(2);
    TEST_ASSERT_NOT_NULL(label);
    label[0] = 'p'; /* two bytes, NO terminator: a field's `len` counts too */
    label[1] = 'q';
    struct mathkit_Point *in = malloc(sizeof *in);
    TEST_ASSERT_NOT_NULL(in);
    *in = host_point(3, 4, "", mathkit_Color_BLUE, NULL);
    in->label.bytes = label;
    in->label.len = 2;

    struct mathkit_Point *r = mathkit_shift(arena, in, 10, &err);
    free(label); /* rule 1: the host frees its memory the moment it returns */
    free(in);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT64(13, r->x);
    TEST_ASSERT_EQUAL_INT64(4, r->y);
    TEST_ASSERT_EQUAL_INT64(2, r->label.len);
    TEST_ASSERT_EQUAL_STRING("pq", r->label.bytes); /* NUL-terminated copy */
    TEST_ASSERT_EQUAL_INT(mathkit_Color_BLUE, r->color);
    TEST_ASSERT_NULL(r->next); /* None in, NULL out */

    /* A second result in the SAME arena; the first is still intact. */
    struct mathkit_Point q = host_point(1, 1, "z", mathkit_Color_RED, NULL);
    struct mathkit_Point *r2 = mathkit_shift(arena, &q, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, r2->x);
    TEST_ASSERT_EQUAL_STRING("z", r2->label.bytes);
    TEST_ASSERT_EQUAL_STRING("pq", r->label.bytes);
    TEST_ASSERT_TRUE(r != r2);

    /* Reset drops every value and the arena is reusable. */
    velo_export_arena_reset(arena);
    struct mathkit_Point *r3 = mathkit_shift(arena, &q, 5, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(6, r3->x);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A NESTED struct (Line holds two Points) crosses in; a None argument is None
 * (`after` on a chain end returns NULL, no fault). */
static void
test_nested_struct_and_none(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point a = host_point(1, 2, "a", mathkit_Color_RED, NULL);
    struct mathkit_Point b = host_point(4, 6, "b", mathkit_Color_RED, NULL);
    struct mathkit_Line l;
    l.a = &a;
    l.b = &b;
    TEST_ASSERT_EQUAL_INT64(7, mathkit_line_len(arena, &l, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* A chain a -> b: `after(a)` is a copy of b, `after(b)` is None. */
    a.next = &b;
    struct mathkit_Point *nb = mathkit_after(arena, &a, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(nb);
    TEST_ASSERT_EQUAL_INT64(4, nb->x);
    TEST_ASSERT_EQUAL_STRING("b", nb->label.bytes);
    TEST_ASSERT_TRUE(nb != &b); /* a copy in OUR arena, not the host's b */
    TEST_ASSERT_NULL(mathkit_after(arena, &b, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code); /* None, not a fault */

    /* A NULL struct argument is None: `after(None)` faults inside the body
     * (a field read on None) and reports it like any other fault. */
    TEST_ASSERT_NULL(mathkit_after(arena, NULL, &err));
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* SHARING IS PRESERVED ON THE WAY IN: `same(a, b)` is velo's reference
 * identity, so it answers true only when the two parameters were the SAME
 * host struct AND the in-copy mapped both through ONE src->copy map. Two
 * field-identical but distinct structs are distinct inside, as in velo. A
 * neutered map (one copy per argument) fails the first assertion. */
static void
test_aliased_arguments_stay_one_object(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point p = host_point(1, 1, "p", mathkit_Color_RED, NULL);
    struct mathkit_Point q = host_point(1, 1, "p", mathkit_Color_RED, NULL);
    TEST_ASSERT_TRUE(mathkit_same(arena, &p, &p, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_FALSE(mathkit_same(arena, &p, &q, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* …and reached through a field, too: a Line whose ends are one Point. */
    struct mathkit_Line l;
    l.a = &p;
    l.b = &p;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_line_len(arena, &l, &err));

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A CYCLE CROSSES IN INTACT AND THE COPY TERMINATES: three host Points in a
 * ring; `ring_size` walks `next` until it returns to the start. An unthreaded
 * recursive copy would never return; a copy that broke the cycle (fresh nodes
 * per visit) would walk to the 64-step cap instead of answering 3. */
static void
test_a_cyclic_argument_crosses_once(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point a = host_point(1, 0, "a", mathkit_Color_RED, NULL);
    struct mathkit_Point b = host_point(2, 0, "b", mathkit_Color_RED, NULL);
    struct mathkit_Point c = host_point(3, 0, "c", mathkit_Color_RED, NULL);
    a.next = &b;
    b.next = &c;
    c.next = &a;
    TEST_ASSERT_EQUAL_INT64(3, mathkit_ring_size(arena, &a, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* A self-loop is a ring of one; a chain ends at None. */
    c.next = &c;
    TEST_ASSERT_EQUAL_INT64(1, mathkit_ring_size(arena, &c, &err));
    c.next = NULL;
    TEST_ASSERT_EQUAL_INT64(3, mathkit_ring_size(arena, &a, &err));

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A CYCLE AND SHARING CROSS OUT INTACT: `ring(4)` builds a 4-cycle inside and
 * returns its head — following `next` four times from the result lands back on
 * the result, through four DISTINCT nodes, each copied once; `twin(p)` returns
 * a Line whose two ends are the SAME Point object, and they are one pointer in
 * the host's arena too. Every node and string lives in the caller's arena. */
static void
test_a_cyclic_result_is_copied_once(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point *head = mathkit_ring(arena, 4, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(head);
    struct mathkit_Point *cur = head;
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_NOT_NULL(cur);
        TEST_ASSERT_EQUAL_INT64(i, cur->x);
        TEST_ASSERT_EQUAL_INT64(1, cur->label.len);
        TEST_ASSERT_EQUAL_CHAR((char)('0' + i), cur->label.bytes[0]);
        TEST_ASSERT_EQUAL_CHAR('\0', cur->label.bytes[1]);
        TEST_ASSERT_EQUAL_INT(i == 0 ? mathkit_Color_RED : mathkit_Color_GREEN,
                              cur->color);
        /* distinct from every node before it */
        struct mathkit_Point *back = head;
        for (int j = 0; j < i; j++) {
            TEST_ASSERT_TRUE(back != cur);
            back = back->next;
        }
        cur = cur->next;
    }
    TEST_ASSERT_TRUE(cur == head); /* the cycle closes on the SAME node */

    /* A ring of one is a self-loop. */
    struct mathkit_Point *one = mathkit_ring(arena, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_TRUE(one->next == one);

    /* Sharing within one result: both ends of the Line are one pointer. */
    struct mathkit_Point p = host_point(5, 5, "p", mathkit_Color_BLUE, NULL);
    struct mathkit_Line *tw = mathkit_twin(arena, &p, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(tw);
    TEST_ASSERT_NOT_NULL(tw->a);
    TEST_ASSERT_TRUE(tw->a == tw->b);
    TEST_ASSERT_TRUE(tw->a != &p); /* a copy, not the host's struct */
    TEST_ASSERT_EQUAL_STRING("p", tw->a->label.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* An enum VALUE the declaration does not have — what a host passes by mistake
 * (a stale header, a garbage read). Laundered through memcpy rather than cast,
 * because a constant cast out of an enum's range is exactly what the static
 * analyzer flags (clang-analyzer-optin.core.EnumCastOutOfRange), and here the
 * out-of-range value is the point. The size check keeps the launder honest on
 * a compiler whose enum is not int-wide. */
static enum mathkit_Color
bogus_color(int v)
{
    enum mathkit_Color c;
    TEST_ASSERT_EQUAL_size_t(sizeof v, sizeof c);
    memcpy(&c, &v, sizeof c);
    return c;
}

/* An ENUM crosses by value as its mirror enum, both ways; an ordinal the
 * declaration does not have is refused BY NAME (rule 5), as an argument and
 * as a field. */
static void
test_enums_cross_and_bad_ordinals_are_refused(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    TEST_ASSERT_EQUAL_INT(mathkit_Color_GREEN,
                          mathkit_paint(mathkit_Color_RED, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(mathkit_Color_RED,
                          mathkit_paint(mathkit_Color_BLUE, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    TEST_ASSERT_EQUAL_INT(0, (int)mathkit_paint(bogus_color(7), &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    /* …as a FIELD: refused with NULL and nothing left in the arena. */
    struct mathkit_Point bad = host_point(1, 1, "b", bogus_color(42), NULL);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_NULL(mathkit_shift(arena, &bad, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    velo_arena_mark_t m1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m0.chunk == m1.chunk && m0.offset == m1.offset);

    /* …and none of that poisoned the library. */
    TEST_ASSERT_EQUAL_INT(mathkit_Color_BLUE,
                          mathkit_paint(mathkit_Color_GREEN, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A BOOL FIELD IS NORMALISED ON THE WAY IN (review finding). The mirror spells
 * it `int64_t` — the unit's own representation of a bool field — so a host can
 * write any value into it; before the fix `.on = 2` reached the body as a bool
 * that was neither True nor False (`f.on == True` false AND `not f.on` false).
 * The in-converter folds it to 0/1, so `flag_on` answers 1 for every non-zero.
 */
static void
test_a_bool_field_is_normalised(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Flag f;
    f.on = 2;
    TEST_ASSERT_EQUAL_INT64(1, mathkit_flag_on(arena, &f, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    f.on = -1;
    TEST_ASSERT_EQUAL_INT64(1, mathkit_flag_on(arena, &f, &err));
    f.on = 1;
    TEST_ASSERT_EQUAL_INT64(1, mathkit_flag_on(arena, &f, &err));
    f.on = 0;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_flag_on(arena, &f, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 3 FOR A STRUCT — a fault with a struct return leaves NULL and NOTHING
 * allocated in the caller's arena, and RULE 5's named faults hold for the
 * struct shapes: a NULL arena, a malformed string FIELD, a call before init. */
static void
test_a_struct_fault_leaves_null_and_an_untouched_arena(void)
{
    velo_export_err_t err;
    struct mathkit_Point p = host_point(1, 1, "p", mathkit_Color_RED, NULL);

    /* Before init. */
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    TEST_ASSERT_NULL(mathkit_shift(arena, &p, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    TEST_ASSERT_TRUE(mathkit_init());

    /* Something already in the arena, so "nothing allocated" is measured
     * against a non-empty arena rather than an untouched one. */
    struct mathkit_Point *before = mathkit_shift(arena, &p, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);

    struct mathkit_Point *f = mathkit_bad_point(arena, 9, &err); /* faults */
    TEST_ASSERT_NULL(f);
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(err.path);
    TEST_ASSERT_NOT_NULL(strstr(err.path, "mathkit.velo"));
    TEST_ASSERT_GREATER_THAN_UINT32(0u, err.line);
    velo_arena_mark_t m1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m0.chunk == m1.chunk && m0.offset == m1.offset);
    TEST_ASSERT_EQUAL_INT64(2, before->x); /* untouched */

    /* The success arm of the same export. */
    struct mathkit_Point *ok = mathkit_bad_point(arena, 0, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(ok);
    TEST_ASSERT_EQUAL_INT64(7, ok->x);
    TEST_ASSERT_EQUAL_STRING("x", ok->label.bytes);

    /* No arena to copy the result into. */
    TEST_ASSERT_NULL(mathkit_shift(NULL, &p, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    /* A malformed string FIELD: `bytes == NULL && len != 0`, then `len < 0`
     * — each refused before the body runs, with nothing in the arena. */
    struct mathkit_Point bad = host_point(1, 1, "", mathkit_Color_RED, NULL);
    bad.label.bytes = NULL;
    bad.label.len = 3;
    velo_arena_mark_t m2 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_NULL(mathkit_shift(arena, &bad, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    bad.label.bytes = "abc";
    bad.label.len = -1;
    TEST_ASSERT_NULL(mathkit_shift(arena, &bad, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* …nested one level down, through a chain. */
    struct mathkit_Point good = host_point(1, 1, "g", mathkit_Color_RED, &bad);
    TEST_ASSERT_NULL(mathkit_shift(arena, &good, 1, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    velo_arena_mark_t m3 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m2.chunk == m3.chunk && m2.offset == m3.offset);
    /* A legal `{NULL, 0}` field is the empty string, not a fault. */
    bad.label.bytes = NULL;
    bad.label.len = 0;
    struct mathkit_Point *e = mathkit_shift(arena, &bad, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_INT64(0, e->label.len);
    TEST_ASSERT_EQUAL_CHAR('\0', e->label.bytes[0]);

    /* …and none of those poisoned the library. */
    struct mathkit_Point *again = mathkit_shift(arena, &p, 2, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, again->x);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* --- gitea #350 S3: a List[T] crosses BY VALUE as `struct mathkit_List_<T>`
 * ------------------------------------------------------------------------- */

/* The arena is unchanged across a refused or faulted call: the ONE assertion
 * every rule-3 / rule-5 row here makes, written once. */
static void
assert_same_mark(velo_arena_mark_t a, velo_arena_mark_t b)
{
    TEST_ASSERT_TRUE(a.chunk == b.chunk && a.offset == b.offset);
}

/* RULES 1 AND 2 FOR A LIST OF INTS: the host's `items` is a malloc'd array
 * FREED before the result is read (an aliasing in-copy is a use-after-free
 * under the ASan tier), the legal empty inputs `{NULL, 0}` and a non-NULL
 * `items` with `len == 0` are both the empty list, and an empty RESULT is the
 * zero value `{NULL, 0}` on the success path too. */
static void
test_int_list_in_and_an_empty_list_out(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    int64_t *buf = malloc(3 * sizeof *buf);
    TEST_ASSERT_NOT_NULL(buf);
    buf[0] = 1;
    buf[1] = 20;
    buf[2] = 300;
    struct mathkit_List_int xs;
    xs.items = buf;
    xs.len = 3;
    int64_t t = mathkit_total(arena, xs, &err);
    free(buf); /* rule 1: the host frees its array the moment it returns */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(321, t);

    struct mathkit_List_int none;
    none.items = NULL;
    none.len = 0;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_total(arena, none, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    int64_t one = 9;
    xs.items = &one;
    xs.len = 0; /* a non-NULL items with len 0 is also the empty list */
    TEST_ASSERT_EQUAL_INT64(0, mathkit_total(arena, xs, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    struct mathkit_List_int e = mathkit_empty_ints(arena, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NULL(e.items);
    TEST_ASSERT_EQUAL_INT64(0, e.len);
    assert_same_mark(m0, velo_arena_mark(&arena->velo__arena)); /* nothing */

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A List[float] (the slots are bit-punned inside; the host sees doubles both
 * ways) and a List[bool] (a C `bool` element, not the int64 a bool FIELD is)
 * round-trip, the results living in the caller's arena. */
static void
test_float_and_bool_lists_round_trip(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    double fs[3] = {1.0, -3.0, 0.5};
    struct mathkit_List_float xs;
    xs.items = fs;
    xs.len = 3;
    struct mathkit_List_float h = mathkit_halves(arena, xs, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, h.len);
    TEST_ASSERT_NOT_NULL(h.items);
    TEST_ASSERT_TRUE(h.items != fs); /* a copy in OUR arena */
    TEST_ASSERT_EQUAL_FLOAT(0.5f, (float)h.items[0]);
    TEST_ASSERT_EQUAL_FLOAT(-1.5f, (float)h.items[1]);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, (float)h.items[2]);

    bool bs[2] = {true, false};
    struct mathkit_List_bool ys;
    ys.items = bs;
    ys.len = 2;
    struct mathkit_List_bool n = mathkit_nots(arena, ys, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, n.len);
    TEST_ASSERT_FALSE(n.items[0]);
    TEST_ASSERT_TRUE(n.items[1]);
    TEST_ASSERT_EQUAL_FLOAT(0.5f, (float)h.items[0]); /* the first intact */

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A List[str] and a List[bytes]: every element is deep-copied both ways (the
 * host's element buffers are FREED before the results are read), `len` is
 * authoritative per element, an embedded NUL survives, and every output
 * element is NUL-terminated. */
static void
test_str_and_bytes_lists_round_trip(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    char *a = malloc(2);
    char *b = malloc(1);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_NOT_NULL(b);
    a[0] = 'h'; /* no terminators anywhere: `len` is what counts */
    a[1] = 'i';
    b[0] = 'y';
    velo_export_str_t *strs = malloc(2 * sizeof *strs);
    TEST_ASSERT_NOT_NULL(strs);
    strs[0].bytes = a;
    strs[0].len = 2;
    strs[1].bytes = b;
    strs[1].len = 1;
    struct mathkit_List_str ss;
    ss.items = strs;
    ss.len = 2;
    struct mathkit_List_str r = mathkit_shout_all(arena, ss, &err);
    free(a);
    free(b);
    free(strs);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, r.len);
    TEST_ASSERT_EQUAL_INT64(3, r.items[0].len);
    TEST_ASSERT_EQUAL_STRING("hi!", r.items[0].bytes);
    TEST_ASSERT_EQUAL_STRING("y!", r.items[1].bytes);

    velo_export_str_t blobs[2];
    blobs[0].bytes = "a\0b";
    blobs[0].len = 3;
    blobs[1].bytes = NULL; /* the legal empty element */
    blobs[1].len = 0;
    struct mathkit_List_bytes bb;
    bb.items = blobs;
    bb.len = 2;
    struct mathkit_List_int ls = mathkit_lens(arena, bb, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, ls.len);
    TEST_ASSERT_EQUAL_INT64(3, ls.items[0]); /* the embedded NUL counted */
    TEST_ASSERT_EQUAL_INT64(0, ls.items[1]);
    struct mathkit_List_bytes e = mathkit_echo_blobs(arena, bb, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, e.len);
    TEST_ASSERT_EQUAL_INT64(3, e.items[0].len);
    TEST_ASSERT_EQUAL_CHAR('a', e.items[0].bytes[0]);
    TEST_ASSERT_EQUAL_CHAR('\0', e.items[0].bytes[1]); /* the embedded NUL */
    TEST_ASSERT_EQUAL_CHAR('b', e.items[0].bytes[2]);
    TEST_ASSERT_EQUAL_CHAR('\0', e.items[0].bytes[3]);    /* the terminator */
    TEST_ASSERT_TRUE(e.items[0].bytes != blobs[0].bytes); /* a copy */
    TEST_ASSERT_EQUAL_INT64(0, e.items[1].len);
    TEST_ASSERT_NOT_NULL(e.items[1].bytes); /* {"", 0}: dereferenceable */
    TEST_ASSERT_EQUAL_CHAR('\0', e.items[1].bytes[0]);
    TEST_ASSERT_EQUAL_STRING("hi!", r.items[0].bytes); /* still intact */

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A List[Color] crosses as an array of the mirror enum both ways; an ordinal
 * the declaration does not have, in any slot, is refused by name with nothing
 * left in the arena (rule 5, the list twin of the enum-field rule). */
static void
test_enum_list_and_a_bad_ordinal_in_a_slot(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    enum mathkit_Color cs[3] = {mathkit_Color_RED, mathkit_Color_GREEN,
                                mathkit_Color_BLUE};
    struct mathkit_List_Color xs;
    xs.items = cs;
    xs.len = 3;
    struct mathkit_List_Color r = mathkit_next_colors(arena, xs, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, r.len);
    TEST_ASSERT_EQUAL_INT(mathkit_Color_GREEN, r.items[0]);
    TEST_ASSERT_EQUAL_INT(mathkit_Color_BLUE, r.items[1]);
    TEST_ASSERT_EQUAL_INT(mathkit_Color_RED, r.items[2]);

    cs[1] = bogus_color(42);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    r = mathkit_next_colors(arena, xs, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_NULL(r.items);
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    assert_same_mark(m0, velo_arena_mark(&arena->velo__arena));

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A List[Point]: a struct element is a POINTER, a NULL slot is None (counted,
 * not dereferenced), and SHARING is preserved both ways — two slots naming one
 * host struct are one object inside (and so are a slot and a plain struct
 * argument of the same call: one map per call), and `pair(p)` comes back as
 * two slots holding ONE pointer into the caller's arena. */
static void
test_struct_list_sharing_and_none_elements(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point a = host_point(1, 0, "a", mathkit_Color_RED, NULL);
    struct mathkit_Point b = host_point(2, 0, "b", mathkit_Color_RED, NULL);
    struct mathkit_Point *slots[4] = {&a, NULL, &b, NULL};
    struct mathkit_List_Point ps;
    ps.items = slots;
    ps.len = 4;
    struct mathkit_List_int xs = mathkit_xs_of(arena, ps, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(4, xs.len);
    TEST_ASSERT_EQUAL_INT64(1, xs.items[0]);
    TEST_ASSERT_EQUAL_INT64(-1, xs.items[1]); /* None */
    TEST_ASSERT_EQUAL_INT64(2, xs.items[2]);
    TEST_ASSERT_EQUAL_INT64(-1, xs.items[3]);
    TEST_ASSERT_EQUAL_INT64(2, mathkit_count_none(arena, ps, &err));

    /* Sharing IN: slots 0 and 1 the same host struct; slot 0 also the plain
     * `q` argument. A copy per slot would answer 0 on both bits. */
    struct mathkit_Point *same[2] = {&a, &a};
    ps.items = same;
    ps.len = 2;
    TEST_ASSERT_EQUAL_INT64(3, mathkit_same_slots(arena, ps, &a, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct mathkit_Point *diff[2] = {&a, &b};
    ps.items = diff;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_same_slots(arena, ps, &b, &err));
    /* …and a field-identical but distinct struct is distinct, as in velo. */
    struct mathkit_Point a2 = host_point(1, 0, "a", mathkit_Color_RED, NULL);
    struct mathkit_Point *twins[2] = {&a, &a2};
    ps.items = twins;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_same_slots(arena, ps, &a2, &err));

    /* Sharing OUT: two slots, one pointer, a copy in OUR arena. */
    struct mathkit_List_Point pr = mathkit_pair(arena, &a, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, pr.len);
    TEST_ASSERT_NOT_NULL(pr.items[0]);
    TEST_ASSERT_TRUE(pr.items[0] == pr.items[1]);
    TEST_ASSERT_TRUE(pr.items[0] != &a);
    TEST_ASSERT_EQUAL_STRING("a", pr.items[0]->label.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* LIST FIELDS INSIDE A STRUCT, both ways: a Bag's three lists cross in (the
 * host's arrays freed afterwards) and a Bag comes back with every list field
 * filled in the caller's arena, an empty velo list as `{NULL, 0}`. */
static void
test_list_fields_in_a_struct(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Point a = host_point(5, 0, "a", mathkit_Color_RED, NULL);
    struct mathkit_Point b = host_point(7, 0, "b", mathkit_Color_RED, NULL);
    struct mathkit_Point **items =
        (struct mathkit_Point **)malloc(2 * sizeof *items);
    velo_export_str_t *tags = malloc(3 * sizeof *tags);
    double *weights = malloc(1 * sizeof *weights);
    TEST_ASSERT_NOT_NULL(items);
    TEST_ASSERT_NOT_NULL(tags);
    TEST_ASSERT_NOT_NULL(weights);
    items[0] = &a;
    items[1] = &b;
    tags[0] = velo_export_str_from_cstr("x");
    tags[1] = velo_export_str_from_cstr("y");
    tags[2] = velo_export_str_from_cstr("z");
    weights[0] = 2.5;
    struct mathkit_Bag bag;
    bag.items.items = items;
    bag.items.len = 2;
    bag.tags.items = tags;
    bag.tags.len = 3;
    bag.weights.items = weights;
    bag.weights.len = 1;
    int64_t s = mathkit_bag_sum(arena, &bag, &err);
    free((void *)items);
    free(tags);
    free(weights);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(12 + 3 + 1, s);

    struct mathkit_Bag *r = mathkit_mk_bag(arena, 3, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT64(3, r->items.len);
    TEST_ASSERT_EQUAL_INT64(2, r->items.items[2]->x);
    TEST_ASSERT_EQUAL_INT64(3, r->tags.len);
    TEST_ASSERT_EQUAL_STRING("t", r->tags.items[1].bytes);
    TEST_ASSERT_EQUAL_INT64(2, r->weights.len);
    TEST_ASSERT_EQUAL_FLOAT(1.5f, (float)r->weights.items[1]);
    struct mathkit_Bag *z = mathkit_mk_bag(arena, 0, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NULL(z->items.items); /* an empty velo list is {NULL, 0} */
    TEST_ASSERT_EQUAL_INT64(0, z->items.len);
    TEST_ASSERT_NULL(z->tags.items);
    TEST_ASSERT_EQUAL_INT64(2, z->weights.len);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* A CYCLE THROUGH A LIST back to its owner: a Node whose `kids` list holds the
 * node itself crosses IN intact (the map-threaded struct copy sees the node
 * already in progress when the list converter reaches it) and the walk
 * terminates; `ouroboros()` builds the same shape inside and it crosses OUT
 * with `kids.items[0]` pointing at the result itself. */
static void
test_a_list_cycle_to_its_owner_struct(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_Node n;
    struct mathkit_Node *kids[1] = {&n};
    n.label = velo_export_str_from_cstr("n");
    n.kids.items = kids;
    n.kids.len = 1;
    TEST_ASSERT_TRUE(mathkit_self_kid(arena, &n, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct mathkit_Node other;
    other.label = velo_export_str_from_cstr("o");
    other.kids.items = NULL;
    other.kids.len = 0;
    kids[0] = &other;
    TEST_ASSERT_FALSE(mathkit_self_kid(arena, &n, &err));
    TEST_ASSERT_FALSE(mathkit_self_kid(arena, &other, &err));

    struct mathkit_Node *r = mathkit_ouroboros(arena, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT64(1, r->kids.len);
    TEST_ASSERT_TRUE(r->kids.items[0] == r); /* the cycle closes on itself */
    TEST_ASSERT_EQUAL_STRING("o", r->label.bytes);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 5 FOR A LIST: `len < 0`, and `items == NULL` with `len > 0`, are each
 * VELO_ERROR_INVALID_ARGUMENT — as an argument and as a struct FIELD — with
 * the zero value returned and the arena unchanged; a NULL arena and a call
 * before init answer the zero value too. */
static void
test_malformed_lists_are_named_faults(void)
{
    velo_export_err_t err;
    int64_t one = 1;
    struct mathkit_List_int xs;

    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    xs.items = &one;
    xs.len = 1;
    struct mathkit_List_float fs;
    fs.items = NULL;
    fs.len = 0;
    struct mathkit_List_float fr =
        mathkit_halves(arena, fs, &err); /* no init */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_NULL(fr.items);
    TEST_ASSERT_EQUAL_INT64(0, fr.len);

    TEST_ASSERT_TRUE(mathkit_init());
    fr = mathkit_halves(NULL, fs, &err); /* no arena */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_NULL(fr.items);

    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    xs.len = -1;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_total(arena, xs, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    xs.items = NULL;
    xs.len = 2;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_total(arena, xs, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* …as a FIELD: a Bag whose tags are malformed. */
    struct mathkit_Bag bag;
    memset(&bag, 0, sizeof bag);
    bag.tags.items = NULL;
    bag.tags.len = 3;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_bag_sum(arena, &bag, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    bag.tags.len = -4;
    TEST_ASSERT_EQUAL_INT64(0, mathkit_bag_sum(arena, &bag, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* …and a malformed string ELEMENT inside a well-formed list. */
    velo_export_str_t bad[1];
    bad[0].bytes = NULL;
    bad[0].len = 2;
    struct mathkit_List_str ss;
    ss.items = bad;
    ss.len = 1;
    struct mathkit_List_str sr = mathkit_shout_all(arena, ss, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_NULL(sr.items);
    TEST_ASSERT_EQUAL_INT64(0, sr.len);
    assert_same_mark(m0, velo_arena_mark(&arena->velo__arena));

    /* …and none of those poisoned the library. */
    xs.items = &one;
    xs.len = 1;
    TEST_ASSERT_EQUAL_INT64(1, mathkit_total(arena, xs, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* RULE 3 FOR A LIST: a body fault with a list return leaves `{NULL, 0}` and
 * nothing in the caller's arena; the success arm of the same export answers. */
static void
test_a_list_fault_leaves_the_zero_value(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    struct mathkit_List_int before = mathkit_pick_list(arena, 0, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2, before.len);
    TEST_ASSERT_EQUAL_INT64(7, before.items[1]);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);

    struct mathkit_List_int f = mathkit_pick_list(arena, 9, &err); /* faults */
    TEST_ASSERT_NOT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(err.path);
    TEST_ASSERT_NOT_NULL(strstr(err.path, "mathkit.velo"));
    TEST_ASSERT_GREATER_THAN_UINT32(0u, err.line);
    TEST_ASSERT_NULL(f.items);
    TEST_ASSERT_EQUAL_INT64(0, f.len);
    assert_same_mark(m0, velo_arena_mark(&arena->velo__arena));
    TEST_ASSERT_EQUAL_INT64(7, before.items[0]); /* untouched */

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

/* THE 10^5-ELEMENT LIST OF STRUCTS, both ways: iteration is not recursion
 * (a recursive per-element walk would overflow the stack here), and the
 * hashed identity map keeps the crossing linear (S2's linear-scan map made a
 * 10^5-node crossing cost ~2 s each way; a return to that is what the bound
 * catches — the hashed path measures in milliseconds, ASan included). The
 * wall time is printed so a run records it. */
static void
test_a_hundred_thousand_structs_cross_iteratively(void)
{
    velo_export_err_t err;
    const int64_t n = 100000;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    double t0 = velo_get_monotonic_time();
    struct mathkit_List_Point ps = mathkit_make_points(arena, n, &err);
    double t1 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(n, ps.len);
    TEST_ASSERT_NOT_NULL(ps.items);
    TEST_ASSERT_EQUAL_INT64(0, ps.items[0]->x);
    TEST_ASSERT_EQUAL_INT64(n - 1, ps.items[n - 1]->x);
    TEST_ASSERT_TRUE(ps.items[0] != ps.items[1]); /* distinct nodes */
    /* The same list back IN (its 10^5 struct pointers all distinct, so the
     * map holds 10^5 entries — the collision/growth path at scale). */
    double t2 = velo_get_monotonic_time();
    int64_t s = mathkit_sum_x(arena, ps, &err);
    double t3 = velo_get_monotonic_time();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(n * (n - 1) / 2, s);
    printf("  [10^5 List[Point]] out %.3f s, in %.3f s\n", t1 - t0, t3 - t2);
    /* Generous: a quadratic crossing is seconds here even unsanitised. */
    TEST_ASSERT_TRUE((t1 - t0) + (t3 - t2) < 5.0);

    /* SHARING AT SCALE — the hashed map's collision and growth path. Every one
     * of the 10^5 structs appears in TWO slots, so the second half's 10^5
     * lookups must each FIND a key the first half recorded, through every
     * probe chain and every table growth. A map that lost a key on a
     * collision or a rehash copies that struct twice, which both directions
     * see: a second-half slot that is not the first-half pointer on the way
     * out, a `!=` pair inside on the way in. */
    struct mathkit_List_Point d = mathkit_dup_all(arena, ps, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(2 * n, d.len);
    int64_t unshared = 0;
    for (int64_t i = 0; i < n; i++) {
        unshared += d.items[i] != d.items[i + n];
    }
    TEST_ASSERT_EQUAL_INT64(0, unshared);
    TEST_ASSERT_TRUE(d.items[0] != d.items[1]); /* …but distinct nodes */
    TEST_ASSERT_EQUAL_INT64(0, mathkit_twin_mismatches(arena, d, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    mathkit_fini();
}

#ifndef VELO_TEST_OVERSIZE_ABORTS
/* THE BODY RUNS ONLY IF THE IN-COPY SUCCEEDED. An in-copy that cannot allocate
 * latches OOM but hands back the empty sentinel, and a body would run on it
 * (review probe: a 2^46-byte argument latched, the body printed, THEN the
 * call reported OOM). Observed through the scribble hook: if `snap`'s body
 * ran, the host buffer was overwritten. An impossible `len` makes malloc fail
 * outright (glibc refuses anything over PTRDIFF_MAX without touching memory),
 * so this costs no RAM. */
static void
test_an_in_copy_oom_skips_the_body(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(mathkit_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    char buf[3] = {'a', 'b', 'c'};
    g_snap_buf = buf;
    g_snap_len = 3;
    velo_export_str_t s;
    s.bytes = buf;
    s.len = INT64_MAX - 8; /* legal by the guard, impossible to allocate */
    velo_export_str_t r = mathkit_snap(arena, s, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_OUT_OF_MEMORY, err.code);
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    TEST_ASSERT_EQUAL_CHAR('\0', r.bytes[0]);
    TEST_ASSERT_EQUAL_MEMORY("abc", buf, 3); /* the body never ran */
    g_snap_buf = NULL;
    g_snap_len = 0;

    /* …and the library is still usable afterwards. */
    r = mathkit_shout(arena, velo_export_str_from_cstr("x"), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("x!", r.bytes);

    /* THE LIST TWIN (review finding): a `len` no size_t can hold used to WRAP
     * the slot-array request (`(size_t)(1 << 61) * 8` is 0), succeed, and the
     * fill then wrote past the library's own buffer — an ASan SEGV inside the
     * in-converter before the host's array was ever over-read. Now it is the
     * same graceful OOM an arena that cannot grow is, the body skipped, the
     * caller's arena untouched, the library usable afterwards. */
    int64_t four[4] = {1, 2, 3, 4};
    struct mathkit_List_int huge;
    huge.items = four;
    huge.len = (int64_t)1 << 61;
    velo_arena_mark_t lm0 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_EQUAL_INT64(0, mathkit_total(arena, huge, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_OUT_OF_MEMORY, err.code);
    velo_arena_mark_t lm1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(lm0.chunk == lm1.chunk && lm0.offset == lm1.offset);
    huge.len = 4;
    TEST_ASSERT_EQUAL_INT64(10, mathkit_total(arena, huge, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* THE ARM THAT NEEDS THE WRAPPER'S GUARD: mathkit's bodies are fallible
     * and bail on a set latch by themselves, so the assertion above holds
     * with or without the wrapper's check. strkit's body has NO entry guard
     * (no fallible operation anywhere), so only the wrapper's guard keeps it
     * from running on the OOM sentinel — and `mark` tells us whether it did. */
    TEST_ASSERT_TRUE(strkit_init());
    g_strkit_body_ran = 0;
    r = strkit_mark(arena, s, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_OUT_OF_MEMORY, err.code);
    TEST_ASSERT_EQUAL_UINT32(0u, err.line); /* position-less: no site table */
    TEST_ASSERT_EQUAL_INT64(0, r.len);
    TEST_ASSERT_EQUAL_INT(0, g_strkit_body_ran);
    g_strkit_body_ran = 0;
    r = strkit_mark(arena, velo_export_str_from_cstr("ok"), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("ok", r.bytes);
    TEST_ASSERT_EQUAL_INT(1, g_strkit_body_ran); /* the observer observes */
    strkit_fini();

    velo_export_arena_destroy(arena);
    mathkit_fini();
}
#endif

/* --- gitea #350 S4: SUMS, List[sum], and the curated `ast` set ------------
 *
 * emit_lib/astpass.velo imports `ast` and exports a small pass over it. A sum
 * crosses BY VALUE as `struct astpass_ast_Expr { tag; union { ... } as; }`,
 * `tag` the variant's 1-based declaration order (0 = None) — translated by the
 * generated converters to and from the unit's internal struct_index, which is
 * why the tag VALUES are pinned as numbers below: ast declares SourcePos and
 * Type before Ident, so the two numberings differ from the first variant on,
 * and an off-by-one in either switch misreads every node. The cases:
 *   - tags, a sum in/out, SourcePos through a round trip, the None case and
 *     the "a NULL payload is None whatever the tag" rule;
 *   - sharing through a sum round trip (one Ident in two slots stays one);
 *   - an unknown tag — top-level, nested, in a list slot — is a named fault
 *     with the caller's arena untouched;
 *   - List[sum] in/out, a List[sum] FIELD read, a fault with a sum return;
 *   - Stmt/TaskDecl (a struct-pointer field, a List[struct], a List[sum]);
 *   - a CYCLE closing through a sum field, in and out, on a local sum whose
 *     variants' struct_index is nowhere near their tags;
 *   - the PRINTOUT: the same lines the VM twin (astpass_main.velo) prints,
 *     diffed against the one oracle emit_lib/astpass.expected. */

/* Write the out-of-range value @p v into a tag's STORAGE (@p n bytes at
 * @p tag) — what a host that never set, or overwrote, a tag leaves there. Not
 * a cast: converting 99 to the enum type is the out-of-range conversion
 * clang-tidy flags (`EnumCastOutOfRange`) and a compiler may assume never
 * happens, which is precisely the posture the named fault exists to meet. */
static void
tag_poison(void *tag, size_t n, unsigned v)
{
    /* An enum is int-sized on every compiler the generated header targets
     * (gcc, clang, MSVC); asserted rather than assumed, so a short-enum
     * target fails here instead of writing past the tag. */
    TEST_ASSERT_EQUAL_UINT(sizeof v, n);
    memcpy(tag, &v, n);
}

/* The four Expr constructors the inputs need — a tagged pointer each. */
static struct astpass_ast_Expr
ex_none(void)
{
    struct astpass_ast_Expr e;
    e.tag = astpass_ast_Expr_NONE;
    e.as.Ident = NULL;
    return e;
}

static struct astpass_ast_Expr
ex_ident(struct astpass_ast_Ident *i)
{
    struct astpass_ast_Expr e;
    e.tag = astpass_ast_Expr_Ident;
    e.as.Ident = i;
    return e;
}

static struct astpass_ast_Expr
ex_int(struct astpass_ast_Int *i)
{
    struct astpass_ast_Expr e;
    e.tag = astpass_ast_Expr_Int;
    e.as.Int = i;
    return e;
}

static struct astpass_ast_Expr
ex_binary(struct astpass_ast_Binary *b)
{
    struct astpass_ast_Expr e;
    e.tag = astpass_ast_Expr_Binary;
    e.as.Binary = b;
    return e;
}

static struct astpass_ast_Expr
ex_call(struct astpass_ast_Call *c)
{
    struct astpass_ast_Expr e;
    e.tag = astpass_ast_Expr_Call;
    e.as.Call = c;
    return e;
}

/* The inputs the VM twin builds, as host memory: `x` (with a SourcePos), `y`,
 * `1`, `2`, e = ((1 + x) * (y - 2)), c = f(x, e, k=1), and the task
 * `f(a: int) -> List[int]: x: int = 1; return x` plus an empty `g`. Every
 * node is a member here so the pointers between them stay valid. */
typedef struct astpass_inputs {
    struct astpass_ast_SourcePos sp;
    struct astpass_ast_SourcePos *sp_items[1];
    struct astpass_ast_Ident x;
    struct astpass_ast_Ident y;
    struct astpass_ast_Ident f;
    struct astpass_ast_Int one;
    struct astpass_ast_Int two;
    struct astpass_ast_Binary add;
    struct astpass_ast_Binary sub;
    struct astpass_ast_Binary mul;
    struct astpass_ast_Expr e;
    struct astpass_ast_Expr call_args[2];
    struct astpass_ast_KwArg kw;
    struct astpass_ast_KwArg *kw_items[1];
    struct astpass_ast_Call call;
    struct astpass_ast_Expr c;
    struct astpass_ast_Type int_t;
    struct astpass_ast_Type list_t;
    struct astpass_ast_Type empty_t;
    struct astpass_ast_Type *list_args[1];
    struct astpass_ast_Param param;
    struct astpass_ast_Param *params[1];
    struct astpass_ast_Let let;
    struct astpass_ast_Return ret;
    struct astpass_ast_Stmt body[2];
    struct astpass_ast_TaskDecl task;
    struct astpass_ast_TaskDecl empty_task;
} astpass_inputs_t;

static void
astpass_build(astpass_inputs_t *in)
{
    /* DESIGNATED initialisers throughout (design §5): a field appended to a
     * velo struct is appended to its mirror, and these keep compiling. */
    memset(in, 0, sizeof *in);
    struct astpass_ast_SourcePos sp = {
        .path = velo_export_str_from_cstr("f.velo"), .line = 3, .col = 7};
    in->sp = sp;
    in->sp_items[0] = &in->sp;
    struct astpass_ast_Ident x = {.name = velo_export_str_from_cstr("x"),
                                  .pos = {in->sp_items, 1}};
    in->x = x;
    struct astpass_ast_Ident y = {.name = velo_export_str_from_cstr("y")};
    in->y = y;
    struct astpass_ast_Ident f = {.name = velo_export_str_from_cstr("f")};
    in->f = f;
    struct astpass_ast_Int one = {.text = velo_export_str_from_cstr("1")};
    in->one = one;
    struct astpass_ast_Int two = {.text = velo_export_str_from_cstr("2")};
    in->two = two;
    struct astpass_ast_Binary add = {.op = astpass_ast_BinOp_ADD,
                                     .lhs = ex_int(&in->one),
                                     .rhs = ex_ident(&in->x)};
    in->add = add;
    struct astpass_ast_Binary sub = {.op = astpass_ast_BinOp_SUB,
                                     .lhs = ex_ident(&in->y),
                                     .rhs = ex_int(&in->two)};
    in->sub = sub;
    struct astpass_ast_Binary mul = {.op = astpass_ast_BinOp_MUL,
                                     .lhs = ex_binary(&in->add),
                                     .rhs = ex_binary(&in->sub)};
    in->mul = mul;
    in->e = ex_binary(&in->mul);
    in->call_args[0] = ex_ident(&in->x);
    in->call_args[1] = in->e;
    struct astpass_ast_KwArg kw = {.name = velo_export_str_from_cstr("k"),
                                   .value = ex_int(&in->one)};
    in->kw = kw;
    in->kw_items[0] = &in->kw;
    struct astpass_ast_Call call = {.callee = ex_ident(&in->f),
                                    .args = {in->call_args, 2},
                                    .kwargs = {in->kw_items, 1}};
    in->call = call;
    in->c = ex_call(&in->call);
    struct astpass_ast_Type int_t = {.name = velo_export_str_from_cstr("int")};
    in->int_t = int_t;
    in->list_args[0] = &in->int_t;
    struct astpass_ast_Type list_t = {.name = velo_export_str_from_cstr("List"),
                                      .args = {in->list_args, 1}};
    in->list_t = list_t;
    struct astpass_ast_Type empty_t = {.name = velo_export_str_empty()};
    in->empty_t = empty_t;
    struct astpass_ast_Param param = {.name = velo_export_str_from_cstr("a"),
                                      .type_ann = &in->int_t,
                                      .has_type = 1};
    in->param = param;
    in->params[0] = &in->param;
    struct astpass_ast_Let let = {.name = velo_export_str_from_cstr("x"),
                                  .has_type = 1,
                                  .type_ann = &in->int_t,
                                  .has_init = 1,
                                  .init = ex_int(&in->one)};
    in->let = let;
    struct astpass_ast_Return ret = {.has_value = 1, .value = ex_ident(&in->x)};
    in->ret = ret;
    in->body[0].tag = astpass_ast_Stmt_Let;
    in->body[0].as.Let = &in->let;
    in->body[1].tag = astpass_ast_Stmt_Return;
    in->body[1].as.Return = &in->ret;
    struct astpass_ast_TaskDecl task = {.name = velo_export_str_from_cstr("f"),
                                        .params = {in->params, 1},
                                        .has_ret = 1,
                                        .ret_type = &in->list_t,
                                        .body = {in->body, 2},
                                        .has_body = 1};
    in->task = task;
    struct astpass_ast_TaskDecl empty_task = {
        .name = velo_export_str_from_cstr("g"),
        .ret_type = &in->empty_t,
        .has_body = 1};
    in->empty_task = empty_task;
}

static void
test_sums_cross_both_ways_and_translate_their_tags(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);

    /* THE TAG IS THE VARIANT ORDER, 1-based, 0 = None — pinned as NUMBERS.
     * Internally Ident's tag is its struct_index (2: ast declares SourcePos
     * and Type first), so an untranslated or off-by-one tag misreads every
     * node. `Opaque` is a member of BOTH sums and carries each sum's own
     * number. */
    TEST_ASSERT_EQUAL_INT(0, astpass_ast_Expr_NONE);
    TEST_ASSERT_EQUAL_INT(1, astpass_ast_Expr_Ident);
    TEST_ASSERT_EQUAL_INT(2, astpass_ast_Expr_Int);
    TEST_ASSERT_EQUAL_INT(10, astpass_ast_Expr_Binary);
    TEST_ASSERT_EQUAL_INT(11, astpass_ast_Expr_Unary);
    TEST_ASSERT_EQUAL_INT(12, astpass_ast_Expr_Call);
    TEST_ASSERT_EQUAL_INT(23, astpass_ast_Expr_Opaque);
    TEST_ASSERT_EQUAL_INT(1, astpass_ast_Stmt_Let);
    TEST_ASSERT_EQUAL_INT(15, astpass_ast_Stmt_With);
    TEST_ASSERT_EQUAL_INT(16, astpass_ast_Stmt_Match);
    TEST_ASSERT_EQUAL_INT(17, astpass_ast_Stmt_Opaque);
    TEST_ASSERT_EQUAL_INT(1, astpass_Link_Cell);
    TEST_ASSERT_EQUAL_INT(2, astpass_Link_Stop);

    /* A sum IN: the body's `match` saw the translated tags. */
    TEST_ASSERT_EQUAL_INT64(3, astpass_count_binary(arena, in.e, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* A sum OUT: negate rebuilt the spine with each Int under a Unary. */
    struct astpass_ast_Expr r = astpass_negate(arena, in.e, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Binary, r.tag);
    TEST_ASSERT_NOT_NULL(r.as.Binary);
    TEST_ASSERT_EQUAL_INT(astpass_ast_BinOp_MUL, r.as.Binary->op);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Binary, r.as.Binary->lhs.tag);
    struct astpass_ast_Binary *l = r.as.Binary->lhs.as.Binary;
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Unary, l->lhs.tag);
    TEST_ASSERT_EQUAL_INT(astpass_ast_UnOp_NEG, l->lhs.as.Unary->op);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Int, l->lhs.as.Unary->operand.tag);
    TEST_ASSERT_EQUAL_STRING("1", l->lhs.as.Unary->operand.as.Int->text.bytes);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Ident, l->rhs.tag);
    TEST_ASSERT_EQUAL_STRING("x", l->rhs.as.Ident->name.bytes);
    TEST_ASSERT_TRUE(l->rhs.as.Ident != &in.x); /* a copy, not an alias */
    velo_export_str_t s = astpass_render(arena, r, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("(((-1) + x) * (y - (-2)))", s.bytes);

    /* SourcePos survives a round trip: a List[struct] under a sum under a
     * sum, both ways. */
    struct astpass_ast_Expr back = astpass_echo_expr(arena, in.e, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct astpass_ast_Ident *x2 = back.as.Binary->lhs.as.Binary->rhs.as.Ident;
    TEST_ASSERT_EQUAL_STRING("x", x2->name.bytes);
    TEST_ASSERT_EQUAL_INT64(1, x2->pos.len);
    TEST_ASSERT_EQUAL_STRING("f.velo", x2->pos.items[0]->path.bytes);
    TEST_ASSERT_EQUAL_INT64(3, x2->pos.items[0]->line);
    TEST_ASSERT_EQUAL_INT64(7, x2->pos.items[0]->col);
    TEST_ASSERT_EQUAL_INT64(
        0, back.as.Binary->rhs.as.Binary->lhs.as.Ident->pos.len);
    s = astpass_pos_of(arena, ex_ident(&in.x), &err);
    TEST_ASSERT_EQUAL_STRING("f.velo:3:7", s.bytes);
    s = astpass_pos_of(arena, ex_ident(&in.y), &err);
    TEST_ASSERT_EQUAL_STRING("-", s.bytes);

    /* THE NONE CASE: a None in is counted 0; a None out is the zero value
     * — tag NONE and a NULL payload. */
    TEST_ASSERT_EQUAL_INT64(0, astpass_count_binary(arena, ex_none(), &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct astpass_ast_Expr none = astpass_echo_expr(arena, ex_none(), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, none.tag);
    TEST_ASSERT_NULL(none.as.Ident);
    s = astpass_render(arena, none, &err);
    TEST_ASSERT_EQUAL_STRING("<none>", s.bytes);
    /* A NULL payload under a variant tag is None too: `obj` is the test,
     * never the tag (the internal DEC-LG-7 rule, applied at the boundary). */
    struct astpass_ast_Expr hollow = {.tag = astpass_ast_Expr_Binary,
                                      .as = {.Binary = NULL}};
    TEST_ASSERT_EQUAL_INT64(0, astpass_count_binary(arena, hollow, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    none = astpass_echo_expr(arena, hollow, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, none.tag);
    TEST_ASSERT_NULL(none.as.Binary);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

static void
test_sharing_survives_a_sum_round_trip(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);

    /* ONE Ident under two sum slots: the in-copy maps the payload struct, so
     * the body sees one object, and the out-copy maps it again, so the host
     * gets one object in two slots — through both converters. */
    struct astpass_ast_Binary share = {.op = astpass_ast_BinOp_ADD,
                                       .lhs = ex_ident(&in.x),
                                       .rhs = ex_ident(&in.x)};
    struct astpass_ast_Expr r =
        astpass_echo_expr(arena, ex_binary(&share), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Ident, r.as.Binary->lhs.tag);
    TEST_ASSERT_TRUE(r.as.Binary->lhs.as.Ident == r.as.Binary->rhs.as.Ident);
    TEST_ASSERT_TRUE(r.as.Binary->lhs.as.Ident != &in.x);
    /* negate rebuilds the Binary but keeps the untouched Ident subtree: the
     * SAME object in both slots of the new node. */
    r = astpass_negate(arena, ex_binary(&share), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_TRUE(r.as.Binary != &share);
    TEST_ASSERT_TRUE(r.as.Binary->lhs.as.Ident == r.as.Binary->rhs.as.Ident);
    /* square builds the sharing INSIDE: e in both operand slots. */
    r = astpass_square(arena, ex_ident(&in.x), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_BinOp_MUL, r.as.Binary->op);
    TEST_ASSERT_TRUE(r.as.Binary->lhs.as.Ident == r.as.Binary->rhs.as.Ident);
    velo_export_str_t s = astpass_render(arena, r, &err);
    TEST_ASSERT_EQUAL_STRING("(x * x)", s.bytes);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

static void
test_an_unknown_sum_tag_is_a_named_fault(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);

    struct astpass_ast_Expr bad = {.tag = astpass_ast_Expr_NONE,
                                   .as = {.Ident = &in.x}};
    tag_poison(&bad.tag, sizeof bad.tag, 99u);
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    /* Top level. */
    TEST_ASSERT_EQUAL_INT64(0, astpass_count_binary(arena, bad, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    struct astpass_ast_Expr r = astpass_echo_expr(arena, bad, &err);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, r.tag);
    TEST_ASSERT_NULL(r.as.Ident);
    /* Nested under a sum field. */
    struct astpass_ast_Binary deep = {
        .op = astpass_ast_BinOp_ADD, .lhs = ex_ident(&in.x), .rhs = bad};
    TEST_ASSERT_EQUAL_INT64(
        0, astpass_count_binary(arena, ex_binary(&deep), &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* In a List[sum] slot (a Call's args). */
    struct astpass_ast_Expr args[2] = {ex_ident(&in.x), bad};
    struct astpass_ast_Call call = {.callee = ex_ident(&in.f),
                                    .args = {args, 2}};
    TEST_ASSERT_EQUAL_INT64(0,
                            astpass_count_binary(arena, ex_call(&call), &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* As a List[sum] ARGUMENT. */
    struct astpass_List_ast_Expr xs = {args, 2};
    TEST_ASSERT_EQUAL_INT64(0, astpass_count_all(arena, xs, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);
    /* The caller's arena is untouched by every one of them (rule 3)... */
    velo_arena_mark_t m1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m0.chunk == m1.chunk && m0.offset == m1.offset);
    /* ...and the library still answers. */
    TEST_ASSERT_EQUAL_INT64(3, astpass_count_binary(arena, in.e, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

static void
test_lists_of_sums_cross_and_a_sum_fault_leaves_the_zero(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);

    /* List[Expr] IN and OUT, a None element staying None. */
    struct astpass_ast_Expr es[3] = {ex_ident(&in.x), ex_int(&in.one),
                                     ex_none()};
    struct astpass_List_ast_Expr xs = {es, 3};
    struct astpass_List_ast_Expr r = astpass_negate_all(arena, xs, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, r.len);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Ident, r.items[0].tag);
    TEST_ASSERT_EQUAL_STRING("x", r.items[0].as.Ident->name.bytes);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Unary, r.items[1].tag);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Int,
                          r.items[1].as.Unary->operand.tag);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, r.items[2].tag);
    TEST_ASSERT_NULL(r.items[2].as.Ident);
    struct astpass_ast_Expr all[3] = {in.e, ex_none(), in.c};
    struct astpass_List_ast_Expr ys = {all, 3};
    TEST_ASSERT_EQUAL_INT64(6, astpass_count_all(arena, ys, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct astpass_List_ast_Expr empty = {NULL, 0};
    TEST_ASSERT_EQUAL_INT64(0, astpass_count_all(arena, empty, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* A List[sum] FIELD read (Call.args) through a sum return. */
    struct astpass_ast_Expr a = astpass_nth_arg(arena, in.c, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Binary, a.tag);
    velo_export_str_t s = astpass_render(arena, a, &err);
    TEST_ASSERT_EQUAL_STRING("((1 + x) * (y - 2))", s.bytes);
    a = astpass_nth_arg(arena, in.c, 0, &err);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Ident, a.tag);
    TEST_ASSERT_EQUAL_STRING("x", a.as.Ident->name.bytes);
    /* The body's own None (a non-Call) is a NONE result, no fault. */
    a = astpass_nth_arg(arena, ex_ident(&in.x), 0, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, a.tag);

    /* A FAULT with a sum return (index out of range): the zero value
     * {NONE, {NULL}}, a positioned report, nothing left in the arena. */
    velo_arena_mark_t m0 = velo_arena_mark(&arena->velo__arena);
    a = astpass_nth_arg(arena, in.c, 5, &err);
    TEST_ASSERT_TRUE(err.code != VELO_SUCCESS);
    TEST_ASSERT_TRUE(err.line > 0);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_NONE, a.tag);
    TEST_ASSERT_NULL(a.as.Call);
    velo_arena_mark_t m1 = velo_arena_mark(&arena->velo__arena);
    TEST_ASSERT_TRUE(m0.chunk == m1.chunk && m0.offset == m1.offset);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

static void
test_stmt_and_taskdecl_cross(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);

    /* A TaskDecl IN (a List[struct] of Params, a struct-pointer Type with
     * its own List[struct] args, a List[sum] body), a Stmt OUT. */
    struct astpass_ast_Stmt st = astpass_first_stmt(arena, &in.task, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Stmt_Let, st.tag);
    TEST_ASSERT_NOT_NULL(st.as.Let);
    TEST_ASSERT_EQUAL_STRING("x", st.as.Let->name.bytes);
    TEST_ASSERT_EQUAL_INT64(1, st.as.Let->has_init);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Expr_Int, st.as.Let->init.tag);
    TEST_ASSERT_EQUAL_STRING("1", st.as.Let->init.as.Int->text.bytes);
    TEST_ASSERT_NOT_NULL(st.as.Let->type_ann);
    TEST_ASSERT_EQUAL_STRING("int", st.as.Let->type_ann->name.bytes);
    velo_export_str_t s = astpass_stmt_name(arena, st, &err);
    TEST_ASSERT_EQUAL_STRING("Let x", s.bytes);
    s = astpass_stmt_name(arena, in.body[1], &err);
    TEST_ASSERT_EQUAL_STRING("Return", s.bytes);
    s = astpass_ret_type_name(arena, &in.task, &err);
    TEST_ASSERT_EQUAL_STRING("List", s.bytes);
    s = astpass_ret_type_name(arena, &in.empty_task, &err);
    TEST_ASSERT_EQUAL_STRING("", s.bytes);
    /* An empty body: the body's own Pass, a fresh node in the host's arena. */
    st = astpass_first_stmt(arena, &in.empty_task, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(astpass_ast_Stmt_Pass, st.tag);
    TEST_ASSERT_NOT_NULL(st.as.Pass);
    TEST_ASSERT_EQUAL_INT64(0, st.as.Pass->pos.len);
    s = astpass_stmt_name(arena, st, &err);
    TEST_ASSERT_EQUAL_STRING("Pass", s.bytes);
    /* A None Stmt in: the body's `match` matched nothing. */
    struct astpass_ast_Stmt none = {.tag = astpass_ast_Stmt_NONE};
    s = astpass_stmt_name(arena, none, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_STRING("other", s.bytes);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

static void
test_a_cycle_through_a_sum_field_crosses_both_ways(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);

    /* OUT: a ring of three cells whose links are a sum — the cycle closes on
     * the SAME node (copied once, the map threaded through the sum edge). */
    struct astpass_Cell *r = astpass_ring_cells(arena, 3, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT64(1, r->v);
    TEST_ASSERT_EQUAL_INT(astpass_Link_Cell, r->link.tag);
    TEST_ASSERT_EQUAL_INT64(2, r->link.as.Cell->v);
    TEST_ASSERT_EQUAL_INT64(3, r->link.as.Cell->link.as.Cell->v);
    TEST_ASSERT_TRUE(r->link.as.Cell->link.as.Cell->link.as.Cell == r);
    /* IN: the returned ring handed back, and a host-built one — seven steps
     * around a ring of three sums its values seven times over only if the
     * cycle crossed intact (a copy that lost the back-edge ends at None). */
    TEST_ASSERT_EQUAL_INT64(13, astpass_walk(arena, r, 7, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    struct astpass_Cell a = {.v = 1};
    struct astpass_Cell b = {.v = 2};
    struct astpass_Cell c = {.v = 3};
    a.link.tag = astpass_Link_Cell;
    a.link.as.Cell = &b;
    b.link.tag = astpass_Link_Cell;
    b.link.as.Cell = &c;
    c.link.tag = astpass_Link_Cell;
    c.link.as.Cell = &a;
    TEST_ASSERT_EQUAL_INT64(13, astpass_walk(arena, &a, 7, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(3, astpass_walk(arena, &a, 2, &err));

    /* The other variant, out and in. */
    struct astpass_Cell *s =
        astpass_stopped(arena, velo_export_str_from_cstr("why"), &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT64(7, s->v);
    TEST_ASSERT_EQUAL_INT(astpass_Link_Stop, s->link.tag);
    TEST_ASSERT_EQUAL_STRING("why", s->link.as.Stop->why.bytes);
    TEST_ASSERT_EQUAL_INT64(1007, astpass_walk(arena, s, 5, &err));
    struct astpass_Stop stop = {.why = velo_export_str_from_cstr("z")};
    struct astpass_Cell d = {.v = 2,
                             .link = {astpass_Link_Stop, {.Stop = &stop}}};
    TEST_ASSERT_EQUAL_INT64(1002, astpass_walk(arena, &d, 5, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* A zero-initialised sum field is None: the chain ends. */
    struct astpass_Cell lone = {.v = 5};
    TEST_ASSERT_EQUAL_INT64(5, astpass_walk(arena, &lone, 5, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    /* An unknown tag in a sum FIELD. */
    struct astpass_Cell badc = {.v = 1, .link = {astpass_Link_Cell, {&a}}};
    tag_poison(&badc.link.tag, sizeof badc.link.tag, 7u);
    TEST_ASSERT_EQUAL_INT64(0, astpass_walk(arena, &badc, 3, &err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT, err.code);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

/* THE VM/NATIVE AGREEMENT PIN: the same lines emit_lib/astpass_main.velo
 * prints under the VM (tests/system/run_tests.py's
 * emit_lib_astpass_vm_twin_matches_oracle row), produced here through the
 * generated C, diffed against the ONE oracle both read. */
static void
test_astpass_printout_matches_the_vm_oracle(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(astpass_init());
    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    static astpass_inputs_t in;
    astpass_build(&in);
    static char got[4096];
    size_t n = 0;
#define ASTPASS_LINE(...)                                                      \
    do {                                                                       \
        n += (size_t)snprintf(got + n, sizeof got - n, __VA_ARGS__);           \
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);                         \
        TEST_ASSERT_TRUE(n < sizeof got);                                      \
    } while (0)
    struct astpass_ast_Expr none = ex_none();
    ASTPASS_LINE("count_binary=%lld\n",
                 (long long)astpass_count_binary(arena, in.e, &err));
    ASTPASS_LINE("count_binary_none=%lld\n",
                 (long long)astpass_count_binary(arena, none, &err));
    ASTPASS_LINE(
        "negate=%s\n",
        astpass_render(arena, astpass_negate(arena, in.e, &err), &err).bytes);
    ASTPASS_LINE("square=%s\n",
                 astpass_render(
                     arena, astpass_square(arena, ex_ident(&in.x), &err), &err)
                     .bytes);
    ASTPASS_LINE(
        "echo=%s\n",
        astpass_render(arena, astpass_echo_expr(arena, in.e, &err), &err)
            .bytes);
    ASTPASS_LINE(
        "echo_none=%s\n",
        astpass_render(arena, astpass_echo_expr(arena, none, &err), &err)
            .bytes);
    ASTPASS_LINE("pos=%s\n",
                 astpass_pos_of(arena, ex_ident(&in.x), &err).bytes);
    ASTPASS_LINE("pos_none=%s\n",
                 astpass_pos_of(arena, ex_ident(&in.y), &err).bytes);
    ASTPASS_LINE("count_call=%lld\n",
                 (long long)astpass_count_binary(arena, in.c, &err));
    ASTPASS_LINE(
        "nth_arg=%s\n",
        astpass_render(arena, astpass_nth_arg(arena, in.c, 1, &err), &err)
            .bytes);
    struct astpass_ast_Expr es[3] = {ex_ident(&in.x), ex_int(&in.one), none};
    struct astpass_List_ast_Expr xs = {es, 3};
    ASTPASS_LINE("negate_all=%lld\n",
                 (long long)astpass_negate_all(arena, xs, &err).len);
    struct astpass_ast_Expr all[3] = {in.e, none, in.c};
    struct astpass_List_ast_Expr ys = {all, 3};
    ASTPASS_LINE("count_all=%lld\n",
                 (long long)astpass_count_all(arena, ys, &err));
    ASTPASS_LINE("first_stmt=%s\n",
                 astpass_stmt_name(
                     arena, astpass_first_stmt(arena, &in.task, &err), &err)
                     .bytes);
    ASTPASS_LINE("ret_type=%s\n",
                 astpass_ret_type_name(arena, &in.task, &err).bytes);
    ASTPASS_LINE(
        "first_stmt_empty=%s\n",
        astpass_stmt_name(arena,
                          astpass_first_stmt(arena, &in.empty_task, &err), &err)
            .bytes);
    ASTPASS_LINE("walk_ring=%lld\n",
                 (long long)astpass_walk(
                     arena, astpass_ring_cells(arena, 3, &err), 7, &err));
    ASTPASS_LINE(
        "walk_stop=%lld\n",
        (long long)astpass_walk(
            arena, astpass_stopped(arena, velo_export_str_from_cstr("x"), &err),
            5, &err));
#undef ASTPASS_LINE

    FILE *f = fopen(VELO_ASTPASS_EXPECTED, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, VELO_ASTPASS_EXPECTED);
    static char want[4096];
    size_t wn = fread(want, 1, sizeof want - 1, f);
    fclose(f);
    /* The oracle is a checked-in TEXT file: a Windows checkout under
     * core.autocrlf gives it CRLF line ends while the library prints '\n'
     * (MSVC ctest, 2026-10-09). Drop every '\r' so the comparison is about
     * the printout, not the checkout. */
    size_t wj = 0;
    for (size_t wi = 0; wi < wn; wi++) {
        if (want[wi] != '\r') {
            want[wj++] = want[wi];
        }
    }
    want[wj] = '\0';
    TEST_ASSERT_EQUAL_STRING(want, got);

    velo_export_arena_destroy(arena);
    astpass_fini();
}

/* gitea #1051: every `@export` task in namekit.velo is named after one of the
 * unit's private helpers, which once spelled `<stem>_` + `_<op>_<tail>` and so
 * redefined it: the unit did not compile, so this binary did not link. Each
 * export answers its own number, and the helpers it was named after still
 * carry a struct (str, enum, List[int] fields) and a sum both ways. */
static void
test_exports_named_like_private_helpers_answer(void)
{
    velo_export_err_t err;
    TEST_ASSERT_TRUE(namekit_init());
    int64_t (*const fns[])(velo_export_err_t *) = {
        namekit__in_P,   namekit__out_P,      namekit__fields_P,
        namekit__enum_E, namekit__enumvals_E, namekit__enum_ok_E,
        namekit__in_str, namekit__lin_int,    namekit__lout_int,
        namekit__sin_X,  namekit__sout_X,     namekit__variants_X};
    for (size_t i = 0; i < sizeof fns / sizeof fns[0]; i++) {
        TEST_ASSERT_EQUAL_INT64((int64_t)i + 1, fns[i](&err));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    }

    velo_export_arena_t *arena = velo_export_arena_create();
    TEST_ASSERT_NOT_NULL(arena);
    int64_t xs[] = {10, 20};
    struct namekit_P p = {1, {"nk", 2}, namekit_E_N, namekit_ok_E_Q, {xs, 2}};
    struct namekit_P *r = namekit_nk_bump(arena, &p, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_INT64(2, r->x);
    TEST_ASSERT_EQUAL_STRING("nk", r->name.bytes);
    TEST_ASSERT_EQUAL_INT(namekit_E_N, r->e);
    TEST_ASSERT_EQUAL_INT(namekit_ok_E_Q, r->k);
    TEST_ASSERT_EQUAL_INT64(2, r->xs.len);
    TEST_ASSERT_EQUAL_INT64(11, r->xs.items[0]);
    TEST_ASSERT_EQUAL_INT64(21, r->xs.items[1]);

    struct namekit_A a = {7};
    struct namekit_X v = {namekit_X_A, {.A = &a}};
    struct namekit_X w = namekit_nk_flip(arena, v, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);
    TEST_ASSERT_EQUAL_INT(namekit_X_B, w.tag);
    TEST_ASSERT_NOT_NULL(w.as.B);
    TEST_ASSERT_EQUAL_INT64(7, w.as.B->b);

    /* A struct crossing only as a parameter (its constructor and copy
     * unused by the unit). */
    struct namekit_Seen seen = {41};
    TEST_ASSERT_EQUAL_INT64(41, namekit_nk_seen(arena, &seen, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    /* An enum no field holds still crosses as a parameter (no table). */
    TEST_ASSERT_EQUAL_INT64(101, namekit_nk_lone(namekit_Lone_V, &err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err.code);

    velo_export_arena_destroy(arena);
    namekit_fini();
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_boot_contract);
    RUN_TEST(test_exported_calls_answer);
    RUN_TEST(test_a_fault_reaches_the_host);
    RUN_TEST(test_null_error_out_parameter);
    RUN_TEST(test_str_crosses_both_ways);
    RUN_TEST(test_bytes_round_trip_with_embedded_nul);
    RUN_TEST(test_a_str_fault_leaves_the_zero_value);
    RUN_TEST(test_named_faults_on_malformed_arguments);
    RUN_TEST(test_a_reentrant_call_is_refused);
    RUN_TEST(test_the_body_holds_a_copy_not_the_hosts_bytes);
    RUN_TEST(test_a_reentrant_fini_is_refused);
    RUN_TEST(test_an_infallible_str_library_answers);
    RUN_TEST(test_struct_crosses_both_ways);
    RUN_TEST(test_nested_struct_and_none);
    RUN_TEST(test_aliased_arguments_stay_one_object);
    RUN_TEST(test_a_cyclic_argument_crosses_once);
    RUN_TEST(test_a_cyclic_result_is_copied_once);
    RUN_TEST(test_enums_cross_and_bad_ordinals_are_refused);
    RUN_TEST(test_a_bool_field_is_normalised);
    RUN_TEST(test_a_struct_fault_leaves_null_and_an_untouched_arena);
    RUN_TEST(test_int_list_in_and_an_empty_list_out);
    RUN_TEST(test_float_and_bool_lists_round_trip);
    RUN_TEST(test_str_and_bytes_lists_round_trip);
    RUN_TEST(test_enum_list_and_a_bad_ordinal_in_a_slot);
    RUN_TEST(test_struct_list_sharing_and_none_elements);
    RUN_TEST(test_list_fields_in_a_struct);
    RUN_TEST(test_a_list_cycle_to_its_owner_struct);
    RUN_TEST(test_malformed_lists_are_named_faults);
    RUN_TEST(test_a_list_fault_leaves_the_zero_value);
    RUN_TEST(test_a_hundred_thousand_structs_cross_iteratively);
    RUN_TEST(test_sums_cross_both_ways_and_translate_their_tags);
    RUN_TEST(test_sharing_survives_a_sum_round_trip);
    RUN_TEST(test_an_unknown_sum_tag_is_a_named_fault);
    RUN_TEST(test_lists_of_sums_cross_and_a_sum_fault_leaves_the_zero);
    RUN_TEST(test_stmt_and_taskdecl_cross);
    RUN_TEST(test_a_cycle_through_a_sum_field_crosses_both_ways);
    RUN_TEST(test_astpass_printout_matches_the_vm_oracle);
    RUN_TEST(test_exports_named_like_private_helpers_answer);
#ifndef VELO_TEST_OVERSIZE_ABORTS
    RUN_TEST(test_an_in_copy_oom_skips_the_body);
#endif

    return UNITY_END();
}
