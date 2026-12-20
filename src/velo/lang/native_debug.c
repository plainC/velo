/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_debug.c
 * @brief Native registry: the `debug` module's rows.
 *
 * The task-enumeration cursor, breakpoint, stop-state, frame and local
 * inspection, array summary, REPL control and debuggee-target rows. Each
 * forwards to velo/lang/debuglang.h; native_internal.h's
 * VELO_NATIVE_DEBUG_ROWS names them.
 */

#include <stddef.h>

#include "velo/lang/debug_session.h" /* velo_lang_debug_stop_reason_t */
#include "velo/lang/debuglang.h" /* the `debug` module's task cursor (D0 s1) */
#include "velo/lang/faultmsg.h"  /* every fixed fault wording */
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h" /* bytes/len (print) + velo_lang_str_cmp (min/max) */
#include "velo/lang/value.h" /* velo_lang_value_kind_t */
#include "velo/macros.h"     /* VELO_STATIC_ASSERT_GLOBAL */
#include "velo/types.h"      /* velo_task_report_state_t */

/* debug.velo's TaskState, StopReason and ValueKind spell out these values
 * member by member. A member inserted into one of these enums moves its last
 * value and stops this file compiling: update the velo enum, then the assert.
 */
VELO_STATIC_ASSERT_GLOBAL(VELO_TASK_REPORT_TIMER == 4,
                          debug_velo_task_state_mirrors_report_state);
VELO_STATIC_ASSERT_GLOBAL(VELO_LANG_DEBUG_STOP_PAUSE == 2,
                          debug_velo_stop_reason_mirrors_stop_reason);
VELO_STATIC_ASSERT_GLOBAL(VELO_LANG_GEN == 17,
                          debug_velo_value_kind_mirrors_value_kind);

/* ---- the `debug` module's TASK-ENUMERATION cursor (D0 slice 1) ----------
 *
 * Thirteen rows over ONE thread-local latch in velo/lang/debuglang.h, which is
 * also the C symbol the code generator emits a direct call to — so both
 * backends run the same cursor and a difference between them is not
 * expressible (and, exactly as for the `bits` module and the deferred gate,
 * that is also why a codegen-parity case cannot catch a wrong answer here: the
 * pin is a controlled task set with an absolute expectation instead).
 *
 * EVERY ROW OF THE CURSOR IS int-in / int-out. A `str`-shaped column would need
 * a pool copy per row and there is none to make: the report protocol carries
 * six scalars and no name, which is DEC-D0-ENUM (c) — a name is a later per-id
 * request. (D2 slice 1's REPL rows, further down, do use `bool`, `float` and
 * one `str` ARGUMENT; the cursor is unchanged.) */
bool
nat_debug_tasks_request(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_request(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_truncated(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_truncated());
    return true;
}

bool
nat_debug_tasks_id(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_id(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_state(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_state(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_cpu_ns(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_cpu_ns(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_memory_bytes(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_memory_bytes(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_type(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_type(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_priority(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_priority(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_overruns(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_overruns(a[0].as.i));
    return true;
}

bool
nat_debug_tasks_capacity(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_capacity());
    return true;
}

bool
nat_debug_tasks_timeout_ms(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_tasks_timeout_ms());
    return true;
}

bool
nat_debug_unanswered_shown(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_unanswered_shown());
    return true;
}

bool
nat_debug_scheduler_ready_count(velo_lang_native_ctx_t *ctx,
                                const velo_lang_value_t *a, size_t n,
                                velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_scheduler_ready_count(a[0].as.i));
    return true;
}

bool
nat_debug_num_schedulers(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_num_schedulers());
    return true;
}

bool
nat_debug_connect_blocking(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_connect_blocking_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str),
        velo_lang_str_bytes(a[1].as.str), velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_debug_uptime_ns(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_uptime_ns());
    return true;
}

/* ---- the `debug` module's REPL SURFACE (D2 slices 1-2) ------------------
 *
 * Twenty-nine rows over the process-global SESSION (velo/lang/vmdebug.h), the
 * same one-C-core arrangement the cursor above has and for the same reason: the
 * C backend calls each row's cname directly while the VM reaches the identical
 * function through the `fn` below, so a disagreement is not expressible — and,
 * as ever, that is also why the pin is an absolute expectation once per backend
 * rather than the codegen-parity case alone.
 *
 * TWO SHAPES ARE NEW HERE and each is deliberate. `break_set` takes a `str`, so
 * it needs the two-symbol treatment velo/lang/pathlang.h documents: the row's
 * cname takes the C backend's `velo_cgstr *` while this arm unwraps the VM's
 * own string and calls the shared bytes+len core. And a name, a module path or
 * a string local's value is read a BYTE AT A TIME rather than returned as a
 * `str` — velo/lang/debuglang.h's file comment carries the measurement, but the
 * short of it is that a `@native` row's C function gets no arena, so a
 * str-returning row could only alias storage it owns and the two backends would
 * then disagree about aliasing. Bytes are exact on both. */
bool
nat_debug_attached(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_attached());
    return true;
}

bool
nat_debug_break_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    /* The VM's `str` is a pooled object; the C backend passes a velo_cgstr.
     * Both end in velo_debuglang_break_set_bytes, which is the parser. */
    *out = velo_lang_int(velo_debuglang_break_set_bytes(
        velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    return true;
}

bool
nat_debug_break_clear_all(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_break_clear_all());
    return true;
}

bool
nat_debug_break_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_break_count());
    return true;
}

/* D3-S2: enumeration (break_line), clear-while-stopped (break_clear_others) and
 * the DAP pause (interrupt). break_path is a str row, below with frame_path. */
bool
nat_debug_break_line(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_break_line(a[0].as.i));
    return true;
}

bool
nat_debug_break_clear_others(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_break_clear_others());
    return true;
}

bool
nat_debug_interrupt(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_interrupt());
    return true;
}

bool
nat_debug_stopped(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_stopped());
    return true;
}

bool
nat_debug_stop_task_id(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_task_id());
    return true;
}

bool
nat_debug_stop_line(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_line());
    return true;
}

bool
nat_debug_stop_col(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_col());
    return true;
}

bool
nat_debug_stop_nframes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_nframes());
    return true;
}

bool
nat_debug_stop_reason(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_reason());
    return true;
}

bool
nat_debug_stop_path_len(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_path_len());
    return true;
}

bool
nat_debug_stop_path_byte(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_stop_path_byte(a[0].as.i));
    return true;
}

bool
nat_debug_unpausable_hits(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_unpausable_hits());
    return true;
}

bool
nat_debug_frame_locals(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_frame_locals(a[0].as.i));
    return true;
}

bool
nat_debug_local_defined(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_local_defined(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_kind(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_local_kind(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_int(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_local_int(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_float(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_float(velo_debuglang_local_float(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_bool(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_local_bool(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_name_len(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_local_name_len(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_name_byte(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_debuglang_local_name_byte(a[0].as.i, a[1].as.i, a[2].as.i));
    return true;
}

bool
nat_debug_local_str_len(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_local_str_len(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_local_str_byte(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_debuglang_local_str_byte(a[0].as.i, a[1].as.i, a[2].as.i));
    return true;
}

bool
nat_debug_local_str_cap(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_local_str_cap());
    return true;
}

/* ---- which function each frame is, and where (D2 slice 3) ---------------
 *
 * THE MODULE'S FIRST str-RETURNING ROWS, which is the shape slice 1 recorded as
 * impossible and the root fix made ordinary: the emitter now hands a
 * VELO_NAT_RET_STR row's cname the arena (velo/lang/debuglang.h), so the C
 * backend MINTS its answer there and this arm mints the identical bytes in the
 * VM's own pool. Two symbols per row, as the module's one str ARGUMENT already
 * needs, and for the same reason — one object, two representations. */
bool
nat_debug_frame_name(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    const char *bytes = velo_debuglang_frame_name_bytes(a[0].as.i, &len);
    /* COPIED into the pool, never aliased — nat_velo_version's rule, and the
     * same one the C arm follows into the arena: the pool owns every string the
     * VM hands a program. A frame with no name is `""`, not None: the row's
     * type is `str` and the caller tells the cases apart with `len()`. */
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_debug_frame_path(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    const char *bytes = velo_debuglang_frame_path_bytes(a[0].as.i, &len);
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* D3-S2: the enumeration path row — nat_debug_frame_path's shape exactly, one
 * more str the pool owns rather than a buffer the next call would clobber. */
bool
nat_debug_break_path(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len = 0;
    const char *bytes = velo_debuglang_break_path_bytes(a[0].as.i, &len);
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_debug_frame_line(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_frame_line(a[0].as.i));
    return true;
}

bool
nat_debug_frame_col(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_frame_col(a[0].as.i));
    return true;
}

/* ---- what an Array/Tensor local contains (D2 slice 4, DEC-D2-STATS (a)) ---
 *
 * A LATCH AND NINE COLUMNS. `array_request` walks the storage once and the
 * eight accessors read what it left, which is this module's own idiom (the
 * slice-1 task cursor) and here also the only affordable one: nine independent
 * walks of a million-element block would be nine chances for a `min` and a
 * `max` to describe different objects. */
bool
nat_debug_array_request(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_array_request(a[0].as.i, a[1].as.i));
    return true;
}

bool
nat_debug_array_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_array_count());
    return true;
}

bool
nat_debug_array_nan_count(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_array_nan_count());
    return true;
}

bool
nat_debug_array_min(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_float(velo_debuglang_array_min());
    return true;
}

bool
nat_debug_array_max(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_float(velo_debuglang_array_max());
    return true;
}

bool
nat_debug_array_mean(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_float(velo_debuglang_array_mean());
    return true;
}

bool
nat_debug_array_ndim(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_array_ndim());
    return true;
}

bool
nat_debug_array_dim(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_array_dim(a[0].as.i));
    return true;
}

bool
nat_debug_array_dtype(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    size_t len = 0;
    const char *bytes = velo_debuglang_array_dtype_bytes(&len);
    /* COPIED into the pool, never aliased — nat_debug_frame_name's rule, and
     * the one the C arm follows into the arena. A reserved or unlatched format
     * is `""`, not None: the row's type is `str`. */
    struct velo_lang_string *s =
        nat_str_dup(ctx, bytes != NULL ? bytes : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_debug_set_frame(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_set_frame(a[0].as.i));
    return true;
}

bool
nat_debug_frame(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_frame());
    return true;
}

bool
nat_debug_repl_continue(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_repl_continue());
    return true;
}

bool
nat_debug_repl_quit(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_repl_quit());
    return true;
}

bool
nat_debug_repl_step_into(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_repl_step_into());
    return true;
}

bool
nat_debug_repl_step_over(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_repl_step_over());
    return true;
}

bool
nat_debug_repl_step_out(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_repl_step_out());
    return true;
}

/* The debuggee picker (D2 slice 5). No enumeration row here: `tasks` is D0
 * slice 1's cursor above, reused unchanged — these are the SCHEDULER to ask it
 * about, and the target set the picker writes and reads back. */

bool
nat_debug_debuggee_scheduler(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_debuggee_scheduler());
    return true;
}

bool
nat_debug_targets_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_targets_set(a[0].as.i));
    return true;
}

bool
nat_debug_targets_default(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_targets_default());
    return true;
}

bool
nat_debug_targets_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_debuglang_targets_count());
    return true;
}

bool
nat_debug_targets_id(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_debuglang_targets_id(a[0].as.i));
    return true;
}

bool
nat_debug_targets_has(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_debuglang_targets_has(a[0].as.i));
    return true;
}
