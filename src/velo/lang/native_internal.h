/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_internal.h
 * @brief Native registry seam: the helpers and rows shared by the native*.c
 * files.
 *
 * What native.c (the registry table, conversions, containers and strings),
 * native_io.c (files, sockets, stdin and the line builders) and
 * native_debug.c (the `debug` module's rows) call across files. The public
 * registry API is native.h.
 */

#ifndef VELO_LANG_NATIVE_INTERNAL_H
#define VELO_LANG_NATIVE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/faultmsg.h" /* velo_lang_fault_kind_t */
#include "velo/lang/native.h"
#include "velo/lang/type.h" /* velo_lang_type_kind_t */

/* Defined in native.c. */
void nat_fault_text(velo_lang_native_ctx_t *ctx, velo_lang_fault_kind_t kind);
bool nat_arg_is(const velo_lang_native_ctx_t *ctx, size_t i,
                velo_lang_type_kind_t tk);
struct velo_lang_string *nat_str_dup(velo_lang_native_ctx_t *ctx,
                                     const char *src, size_t len);

/* Defined in native_io.c. */
bool nat_open(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out);
bool nat_close(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out);
bool nat_subprocess_socket(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out);
bool nat_listen_shared(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out);
bool nat_listen(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out);
bool nat_sock_send(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_sock_write(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_sock_write_bytes(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out);
bool nat_sock_port(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_sock_peer(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_sock_shutdown_write(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out);
bool nat_stdout(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out);
bool nat_stderr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out);
bool nat_set_stdin(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_set_stdout(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_set_stderr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_pipe(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out);
bool nat_pipe_writer(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out);
bool nat_stdin(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out);

/* The `debug` module's TASK-ENUMERATION cursor. Fourteen rows
 * over one thread-local latch, all int-in/int-out, all reaching the same
 * velo/lang/debuglang.h core the C backend calls directly. ARG_INT rather
 * than ARG_NUMBER for the indexed rows: these take a row number, and
 * NUMBER would admit a float the VM and the emitted C would read
 * differently. */
#define VELO_NATIVE_DEBUG_TASK_ROWS(X)                                         \
    X(tasks_request, 1, 1, INT, INT, NONE, STATE)                              \
    X(tasks_truncated, 0, 0, INT, INT, NONE, STATE)                            \
    X(tasks_id, 1, 1, INT, INT, NONE, STATE)                                   \
    X(tasks_state, 1, 1, INT, INT, NONE, STATE)                                \
    X(tasks_cpu_ns, 1, 1, INT, INT, NONE, STATE)                               \
    X(tasks_memory_bytes, 1, 1, INT, INT, NONE, STATE)                         \
    X(tasks_type, 1, 1, INT, INT, NONE, STATE)                                 \
    X(tasks_priority, 1, 1, INT, INT, NONE, STATE)                             \
    X(tasks_overruns, 1, 1, INT, INT, NONE, STATE)                             \
    X(tasks_capacity, 0, 0, INT, INT, NONE, STATE)                             \
    X(tasks_timeout_ms, 0, 0, INT, INT, NONE, STATE)                           \
    X(unanswered_shown, 0, 0, INT, INT, NONE, STATE)                           \
    X(scheduler_ready_count, 1, 1, INT, INT, NONE, STATE)                      \
    X(num_schedulers, 0, 0, INT, INT, NONE, STATE)

/* The engine's uptime: core owns the timestamp
 * (velo/engine.h's velo_engine_uptime_ns, recorded at velo_init), this
 * row just reaches it through the debug surface's wrapper, exactly as
 * scheduler_ready_count reaches velo/debug.h's wrapper over the
 * scheduler. Nanoseconds, like tasks_cpu_ns — modules/uptime/uptime.velo
 * divides for display. connect_blocking, the one network row, sits beside
 * it. */
#define VELO_NATIVE_DEBUG_ENGINE_ROWS(X)                                       \
    X(uptime_ns, 0, 0, INT, INT, CLOCK, CLOCK)                                 \
    X(connect_blocking, 2, 2, STRING, BOOL, NET, IO)

/* The `debug` module's REPL SURFACE (D2 slices 1-2, DEC-D2-BINDING (c)).
 * Rows over the process-global session, reaching the same
 * velo/lang/debuglang.h core the C backend calls directly — so the two
 * backends cannot answer differently, and the pin is an absolute
 * expectation once per backend (tests/unit/test_lang_debug.c for the VM,
 * the scripted `velo --debug` system case for native).
 *
 * ARG_INT everywhere but `break_set`, for the cursor's own reason: these
 * take line numbers, frame indices and slot indices, and ARG_NUMBER would
 * admit a float the VM reads as a bit pattern and the emitted C converts.
 * `break_set` is the ONE str row, which is why its cname takes the C
 * backend's velo_cgstr while the VM's fn unwraps its own. */
#define VELO_NATIVE_DEBUG_REPL_ROWS(X)                                         \
    X(attached, 0, 0, INT, BOOL, NONE, STATE)                                  \
    X(break_set, 1, 1, STRING, INT, NONE, STATE)                               \
    X(break_clear_all, 0, 0, INT, BOOL, NONE, STATE)                           \
    X(break_count, 0, 0, INT, INT, NONE, STATE)

/* D3-S2: the breakpoint surface DAP's replace-set needs — enumeration
 * (break_line/break_path), clear-while-stopped (break_clear_others), and
 * the DAP pause (interrupt). break_path is the two-symbol str shape
 * frame_path already has. */
#define VELO_NATIVE_DEBUG_DAP_ROWS(X)                                          \
    X(break_line, 1, 1, INT, INT, NONE, STATE)                                 \
    X(break_path, 1, 1, INT, STR, NONE, STATE)                                 \
    X(break_clear_others, 0, 0, INT, INT, NONE, STATE)                         \
    X(interrupt, 0, 0, INT, INT, NONE, STATE)

/* The REPL surface's stop state and a stopped frame's locals. */
#define VELO_NATIVE_DEBUG_STOP_ROWS(X)                                         \
    X(stopped, 0, 0, INT, BOOL, NONE, STATE)                                   \
    X(stop_task_id, 0, 0, INT, INT, NONE, STATE)                               \
    X(stop_line, 0, 0, INT, INT, NONE, STATE)                                  \
    X(stop_col, 0, 0, INT, INT, NONE, STATE)                                   \
    X(stop_nframes, 0, 0, INT, INT, NONE, STATE)                               \
    X(stop_reason, 0, 0, INT, INT, NONE, STATE)                                \
    X(stop_path_len, 0, 0, INT, INT, NONE, STATE)                              \
    X(stop_path_byte, 1, 1, INT, INT, NONE, STATE)                             \
    X(unpausable_hits, 0, 0, INT, INT, NONE, STATE)                            \
    X(frame_locals, 1, 1, INT, INT, NONE, STATE)                               \
    X(local_defined, 2, 2, INT, BOOL, NONE, STATE)                             \
    X(local_kind, 2, 2, INT, INT, NONE, STATE)                                 \
    X(local_int, 2, 2, INT, INT, NONE, STATE)                                  \
    X(local_float, 2, 2, INT, FLOAT, NONE, STATE)                              \
    X(local_bool, 2, 2, INT, BOOL, NONE, STATE)                                \
    X(local_name_len, 2, 2, INT, INT, NONE, STATE)                             \
    X(local_name_byte, 3, 3, INT, INT, NONE, STATE)                            \
    X(local_str_len, 2, 2, INT, INT, NONE, STATE)                              \
    X(local_str_byte, 3, 3, INT, INT, NONE, STATE)                             \
    X(local_str_cap, 0, 0, INT, INT, NONE, STATE)

/* WHICH FUNCTION EACH FRAME IS, AND WHERE (DEC-D2-FRAMES (a)).
 * The module's first str RETURNS: the emitter hands a VELO_NAT_RET_STR
 * row's cname the arena, so each mints its answer rather than aliasing a
 * buffer the next call would clobber (velo/lang/debuglang.h carries what
 * that closed). `frame_name`/`frame_path` therefore take the two-symbol
 * shape `break_set` already has, from the other direction. */
#define VELO_NATIVE_DEBUG_FRAME_ROWS(X)                                        \
    X(frame_name, 1, 1, INT, STR, NONE, STATE)                                 \
    X(frame_path, 1, 1, INT, STR, NONE, STATE)                                 \
    X(frame_line, 1, 1, INT, INT, NONE, STATE)                                 \
    X(frame_col, 1, 1, INT, INT, NONE, STATE)

/* WHAT AN Array/Tensor LOCAL CONTAINS (DEC-D2-STATS (a)): one
 * request that walks the storage and latches, then eight columns that read
 * it. `array_dtype` is the module's third `str` return and takes the same
 * two-symbol shape the frame rows do. */
#define VELO_NATIVE_DEBUG_ARRAY_ROWS(X)                                        \
    X(array_request, 2, 2, INT, INT, NONE, STATE)                              \
    X(array_count, 0, 0, INT, INT, NONE, STATE)                                \
    X(array_nan_count, 0, 0, INT, INT, NONE, STATE)                            \
    X(array_min, 0, 0, INT, FLOAT, NONE, STATE)                                \
    X(array_max, 0, 0, INT, FLOAT, NONE, STATE)                                \
    X(array_mean, 0, 0, INT, FLOAT, NONE, STATE)                               \
    X(array_ndim, 0, 0, INT, INT, NONE, STATE)                                 \
    X(array_dim, 1, 1, INT, INT, NONE, STATE)                                  \
    X(array_dtype, 0, 0, INT, STR, NONE, STATE)

/* The SELECTED-FRAME pair (R7), which `docs/debugger-repl.md` §1.4
 * predicted would be the REPL's first piece of cross-line state. */
#define VELO_NATIVE_DEBUG_SELECT_ROWS(X)                                       \
    X(set_frame, 1, 1, INT, BOOL, NONE, STATE)                                 \
    X(frame, 0, 0, INT, INT, NONE, STATE)                                      \
    X(repl_continue, 0, 0, INT, INT, NONE, STATE)                              \
    X(repl_quit, 0, 0, INT, INT, NONE, STATE)

/* The three STEP rows. Three rows rather than one taking a
 * kind, so velo names what it wants instead of forking
 * velo_lang_debug_step_kind_t's numbers as magic constants; they share one
 * C core, so the three cannot drift. */
#define VELO_NATIVE_DEBUG_STEP_ROWS(X)                                         \
    X(repl_step_into, 0, 0, INT, INT, NONE, STATE)                             \
    X(repl_step_over, 0, 0, INT, INT, NONE, STATE)                             \
    X(repl_step_out, 0, 0, INT, INT, NONE, STATE)

/* The debuggee picker. `tasks` reuses the cursor rows at the
 * top of this block unchanged; these name the scheduler to ask and carry
 * the target set. */
#define VELO_NATIVE_DEBUG_TARGET_ROWS(X)                                       \
    X(debuggee_scheduler, 0, 0, INT, INT, NONE, STATE)                         \
    X(targets_set, 1, 1, INT, INT, NONE, STATE)                                \
    X(targets_default, 0, 0, INT, INT, NONE, STATE)                            \
    X(targets_count, 0, 0, INT, INT, NONE, STATE)                              \
    X(targets_id, 1, 1, INT, INT, NONE, STATE)                                 \
    X(targets_has, 1, 1, INT, BOOL, NONE, STATE)

/* Every `debug` row (native_debug.c over velo/lang/debuglang.h), as
 * X(name, min args, max args, arg kind, return kind, uses, touches): the VM
 * calls nat_debug_<name>, the emitted C velo_debuglang_<name>. */
#define VELO_NATIVE_DEBUG_ROWS(X)                                              \
    VELO_NATIVE_DEBUG_TASK_ROWS(X)                                             \
    VELO_NATIVE_DEBUG_ENGINE_ROWS(X)                                           \
    VELO_NATIVE_DEBUG_REPL_ROWS(X)                                             \
    VELO_NATIVE_DEBUG_DAP_ROWS(X)                                              \
    VELO_NATIVE_DEBUG_STOP_ROWS(X)                                             \
    VELO_NATIVE_DEBUG_FRAME_ROWS(X)                                            \
    VELO_NATIVE_DEBUG_ARRAY_ROWS(X)                                            \
    VELO_NATIVE_DEBUG_SELECT_ROWS(X)                                           \
    VELO_NATIVE_DEBUG_STEP_ROWS(X)                                             \
    VELO_NATIVE_DEBUG_TARGET_ROWS(X)

/* Defined in native_debug.c. */
#define VELO_NATIVE_DEBUG_DECL(name, lo, hi, arg, ret, uses, touches)          \
    bool nat_debug_##name(velo_lang_native_ctx_t *ctx,                         \
                          const velo_lang_value_t *a, size_t n,                \
                          velo_lang_value_t *out);
VELO_NATIVE_DEBUG_ROWS(VELO_NATIVE_DEBUG_DECL)
#undef VELO_NATIVE_DEBUG_DECL

/* Defined in native_setops.c: a Set's element rows, add / remove / discard. */
bool nat_add(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out);
bool nat_set_remove(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_set_discard(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out);

/* Defined in native_setops.c: the Set algebra rows (velo/lang/set_bulk.h). */
bool nat_set_union(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_set_intersection(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out);
bool nat_set_difference(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out);
bool nat_set_symmetric_difference(velo_lang_native_ctx_t *ctx,
                                  const velo_lang_value_t *a, size_t n,
                                  velo_lang_value_t *out);
bool nat_set_update(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_set_intersection_update(velo_lang_native_ctx_t *ctx,
                                 const velo_lang_value_t *a, size_t n,
                                 velo_lang_value_t *out);
bool nat_set_difference_update(velo_lang_native_ctx_t *ctx,
                               const velo_lang_value_t *a, size_t n,
                               velo_lang_value_t *out);
bool nat_set_symmetric_difference_update(velo_lang_native_ctx_t *ctx,
                                         const velo_lang_value_t *a, size_t n,
                                         velo_lang_value_t *out);
bool nat_set_issubset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out);
bool nat_set_issuperset(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out);
bool nat_set_isdisjoint(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out);

/* The list natives (native_list.c): reverse / clear / sort and the element
 * scans, registered under the unwritable list___* names for the scans. */
bool nat_list_reverse(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out);
bool nat_clear(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out);
bool nat_list_sort(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out);
bool nat_list_index(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_list_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out);
bool nat_list_repeat_in(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out);
bool nat_list_remove(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out);

/* The `math` module's rows (native_math.c): one per libm function, as
 * X(C function, arity). Each takes int or float arguments and returns a float;
 * the row's name and its C function are the same libm name, so both backends
 * run the same libm code (the VM through nat_math_<name>, the emitted C by a
 * direct call). A new row is one entry here plus its `@native` declaration in
 * stdlib/math.velo. */
#define VELO_NATIVE_MATH_ROWS(X)                                               \
    X(sqrt, 1)                                                                 \
    X(cbrt, 1)                                                                 \
    X(pow, 2)                                                                  \
    X(hypot, 2)                                                                \
    X(exp, 1)                                                                  \
    X(log, 1)                                                                  \
    X(exp2, 1)                                                                 \
    X(log2, 1)                                                                 \
    X(log10, 1)                                                                \
    X(expm1, 1)                                                                \
    X(log1p, 1)                                                                \
    X(sin, 1)                                                                  \
    X(cos, 1)                                                                  \
    X(tan, 1)                                                                  \
    X(asin, 1)                                                                 \
    X(acos, 1)                                                                 \
    X(atan, 1)                                                                 \
    X(atan2, 2)                                                                \
    X(sinh, 1)                                                                 \
    X(cosh, 1)                                                                 \
    X(tanh, 1)                                                                 \
    X(acosh, 1)                                                                \
    X(asinh, 1)                                                                \
    X(atanh, 1)                                                                \
    X(erf, 1)                                                                  \
    X(erfc, 1)                                                                 \
    X(tgamma, 1)                                                               \
    X(copysign, 2)                                                             \
    X(nextafter, 2)                                                            \
    X(fma, 3)                                                                  \
    X(floor, 1)                                                                \
    X(ceil, 1)                                                                 \
    X(fmod, 2)                                                                 \
    X(remainder, 2)

/* Defined in native_math.c. */
#define VELO_NATIVE_MATH_DECL(fn, arity)                                       \
    bool nat_math_##fn(velo_lang_native_ctx_t *ctx,                            \
                       const velo_lang_value_t *a, size_t n,                   \
                       velo_lang_value_t *out);
VELO_NATIVE_MATH_ROWS(VELO_NATIVE_MATH_DECL)
#undef VELO_NATIVE_MATH_DECL
/* lgamma has its own row: libm's writes signgam (velo/lang/mathlang.h). */
bool nat_math_lgamma(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out);

/* Defined in native_secrets.c. */
bool nat_secrets_os_random(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out);

/* Defined in native_signals.c. */
bool nat_signals_listen(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out);
bool nat_signals_unlisten(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out);

/* Defined in native_sys.c. */
bool nat_sys_argc(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out);
bool nat_sys_argv(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out);
bool nat_sys_has_library(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out);
bool nat_sys_profile(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out);

/* The `subprocess` module's rows (native_subprocess.c over velo/subprocess.h),
 * as X(name, arity, arg kind, return kind, C name, C header, int_args): a spawn
 * built by id; `arg` copies its span to a C string first (int_args bit 0: the
 * id; `cwd`, `setenv` and `unsetenv` likewise). The VM calls
 * nat_subprocess_<name>, the emitted C the C name. */
#define VELO_NATIVE_SUBPROCESS_ROWS(X)                                         \
    X(new, 0, INT, INT, velo_subprocess_new, "velo/subprocess.h", 0u)          \
    X(arg, 2, STRING, INT, velo_subprocesslang_arg,                            \
      "velo/lang/subprocesslang.h", 1u << 0)                                   \
    X(cwd, 2, STRING, INT, velo_subprocesslang_cwd,                            \
      "velo/lang/subprocesslang.h", 1u << 0)                                   \
    X(setenv, 3, STRING, INT, velo_subprocesslang_setenv,                      \
      "velo/lang/subprocesslang.h", 1u << 0)                                   \
    X(unsetenv, 2, STRING, INT, velo_subprocesslang_unsetenv,                  \
      "velo/lang/subprocesslang.h", 1u << 0)                                   \
    X(clear_env, 1, INT, INT, velo_subprocess_clear_env, "velo/subprocess.h",  \
      0u)                                                                      \
    X(start, 2, INT, INT, velo_subprocess_start, "velo/subprocess.h", 0u)      \
    X(code, 1, INT, INT, velo_subprocess_code, "velo/subprocess.h", 0u)        \
    X(free, 1, INT, NONE, velo_subprocess_free, "velo/subprocess.h", 0u)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_SUBPROCESS_TABLE_ROW(fn, arity, kind, ret, cfn, hdr, ints) \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_##kind,                                                      \
     VELO_NAT_RET_##ret,                                                       \
     nat_subprocess_##fn,                                                      \
     "subprocess",                                                             \
     #cfn,                                                                     \
     hdr,                                                                      \
     .int_args = (ints),                                                       \
     .uses = VELO_NAT_USES_PROC,                                               \
     .touches = VELO_NAT_TOUCHES_IO},

/* Defined in native_subprocess.c. */
#define VELO_NATIVE_SUBPROCESS_DECL(fn, arity, kind, ret, cfn, hdr, ints)      \
    bool nat_subprocess_##fn(velo_lang_native_ctx_t *ctx,                      \
                             const velo_lang_value_t *a, size_t n,             \
                             velo_lang_value_t *out);
VELO_NATIVE_SUBPROCESS_ROWS(VELO_NATIVE_SUBPROCESS_DECL)
#undef VELO_NATIVE_SUBPROCESS_DECL

/* The `os` module's rows (native_os.c over velo/lang/oslang.h), as
 * X(name, arity, arg kind, return kind, C name, capability class, int_args):
 * sessions by id, the current session's cwd, and a session's environment
 * table (id -1: the current session's; int_args bit 0: the id). The VM calls
 * nat_os_<name>, the emitted C the C name. */
#define VELO_NATIVE_OS_ROWS(X)                                                 \
    X(session_new, 1, STRING, INT, velo_oslang_session_new, FS, 0u)            \
    X(session_current, 0, INT, INT, velo_oslang_session_current, NONE, 0u)     \
    X(session_close, 1, INT, NONE, velo_oslang_session_close, NONE, 0u)        \
    X(chdir, 1, STRING, INT, velo_oslang_chdir, FS, 0u)                        \
    X(getcwd, 0, INT, STR, velo_oslang_getcwd, FS, 0u)                         \
    X(env_get, 2, STRING, STR, velo_oslang_env_get, ENV, 1u << 0)              \
    X(env_list, 1, INT, STR, velo_oslang_env_list, ENV, 0u)                    \
    X(env_set, 3, STRING, INT, velo_oslang_env_set, ENV, 1u << 0)              \
    X(env_unset, 2, STRING, INT, velo_oslang_env_unset, ENV, 1u << 0)          \
    X(env_clear, 1, INT, INT, velo_oslang_env_clear, ENV, 0u)                  \
    X(fd_limit, 0, INT, INT, velo_oslang_fd_limit, NONE, 0u)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_OS_TABLE_ROW(fn, arity, kind, ret, cfn, uses_class, ints)  \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_##kind,                                                      \
     VELO_NAT_RET_##ret,                                                       \
     nat_os_##fn,                                                              \
     "os",                                                                     \
     #cfn,                                                                     \
     "velo/lang/oslang.h",                                                     \
     .int_args = (ints),                                                       \
     .uses = VELO_NAT_USES_##uses_class,                                       \
     .touches = VELO_NAT_TOUCHES_IO},

/* Defined in native_os.c. */
#define VELO_NATIVE_OS_DECL(fn, arity, kind, ret, cfn, uses_class, ints)       \
    bool nat_os_##fn(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,  \
                     size_t n, velo_lang_value_t *out);
VELO_NATIVE_OS_ROWS(VELO_NATIVE_OS_DECL)
#undef VELO_NATIVE_OS_DECL

/* The `sim` module's rows (native_sim.c over velo/lang/simlang.h), as
 * X(name, arity, arg kind, return kind, C name, capability class, touches):
 * Worlds by id and their journals one field at a time; discarding removes a
 * World's overlay and a write's size stats its copy (FS). A World is process
 * state, so a row of no class touches STATE. The VM calls nat_sim_<name>,
 * the emitted C the C name. */
#define VELO_NATIVE_SIM_ROWS(X)                                                \
    X(world_new, 0, INT, INT, velo_simlang_world_new, NONE, STATE)             \
    X(world_session, 1, INT, INT, velo_simlang_world_session, NONE, STATE)     \
    X(world_discard, 1, INT, NONE, velo_simlang_world_discard, FS, IO)         \
    X(effect_count, 1, INT, INT, velo_simlang_effect_count, NONE, STATE)       \
    X(effect_kind, 2, INT, INT, velo_simlang_effect_kind, NONE, STATE)         \
    X(effect_what, 2, INT, STR, velo_simlang_effect_what, NONE, STATE)         \
    X(effect_path, 2, INT, STR, velo_simlang_effect_path, NONE, STATE)         \
    X(effect_to, 2, INT, STR, velo_simlang_effect_to, NONE, STATE)             \
    X(effect_size, 2, INT, INT, velo_simlang_effect_size, FS, IO)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_SIM_TABLE_ROW(fn, arity, kind, ret, cfn, uses_class, tch)  \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_##kind,                                                      \
     VELO_NAT_RET_##ret,                                                       \
     nat_sim_##fn,                                                             \
     "sim",                                                                    \
     #cfn,                                                                     \
     "velo/lang/simlang.h",                                                    \
     .uses = VELO_NAT_USES_##uses_class,                                       \
     .touches = VELO_NAT_TOUCHES_##tch},

/* Defined in native_sim.c. */
#define VELO_NATIVE_SIM_DECL(fn, arity, kind, ret, cfn, uses_class, tch)       \
    bool nat_sim_##fn(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, \
                      size_t n, velo_lang_value_t *out);
VELO_NATIVE_SIM_ROWS(VELO_NATIVE_SIM_DECL)
#undef VELO_NATIVE_SIM_DECL

/* The `fs` module's rows (native_fs.c over velo/lang/fslang.h), as
 * X(name, arity, argument kind, return kind, int_args, park kind, offload
 * ops, uses class): FILE_FIRST a File first, then strs; STRING strs; either
 * with an int at each bit of int_args. The VM calls nat_fs_<name>, the emitted
 * C velo_fslang_<name>; an OFFLOAD row runs through its ops at a park site. */
#define VELO_NATIVE_FS_ROWS(X)                                                 \
    X(seek, 2, FILE_FIRST, VELO_NAT_RET_INT, 1u << 1, NONE, NULL, FS)          \
    X(tell, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, NONE, NULL, FS)               \
    X(read_at, 3, FILE_FIRST, VELO_NAT_RET_STR, 3u << 1, OFFLOAD,              \
      &g_nat_fs_read_at_offload, FS)                                           \
    X(at_status, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, NONE, NULL, FS)          \
    X(write_at, 3, FILE_FIRST, VELO_NAT_RET_INT, 1u << 1, OFFLOAD,             \
      &g_nat_fs_write_at_offload, FS)                                          \
    X(stat, 2, STRING, VELO_NAT_RET_STR, 1u << 1, OFFLOAD,                     \
      &g_nat_fs_stat_offload, FS)                                              \
    X(stat_file, 1, FILE_FIRST, VELO_NAT_RET_STR, 0u, OFFLOAD,                 \
      &g_nat_fs_stat_file_offload, FS)                                         \
    X(list_dir, 1, STRING, VELO_NAT_RET_STR, 0u, OFFLOAD,                      \
      &g_nat_fs_list_dir_offload, FS)                                          \
    X(walk, 1, STRING, VELO_NAT_RET_STR, 0u, OFFLOAD, &g_nat_fs_walk_offload,  \
      FS)                                                                      \
    X(make_dir, 3, STRING, VELO_NAT_RET_INT, 3u << 1, OFFLOAD,                 \
      &g_nat_fs_make_dir_offload, FS)                                          \
    X(remove_dir, 1, STRING, VELO_NAT_RET_INT, 0u, OFFLOAD,                    \
      &g_nat_fs_remove_dir_offload, FS)                                        \
    X(remove_file, 1, STRING, VELO_NAT_RET_INT, 0u, OFFLOAD,                   \
      &g_nat_fs_remove_file_offload, FS)                                       \
    X(rename, 2, STRING, VELO_NAT_RET_INT, 0u, OFFLOAD,                        \
      &g_nat_fs_rename_offload, FS)                                            \
    X(copy_file, 2, STRING, VELO_NAT_RET_INT, 0u, OFFLOAD,                     \
      &g_nat_fs_copy_file_offload, FS)                                         \
    X(read_all, 1, FILE_FIRST, VELO_NAT_RET_STR, 0u, OFFLOAD,                  \
      &g_nat_fs_read_all_offload, FS)                                          \
    X(read_all_max, 2, FILE_FIRST, VELO_NAT_RET_STR, 1u << 1, OFFLOAD,         \
      &g_nat_fs_read_all_max_offload, FS)                                      \
    X(write_file, 4, STRING, VELO_NAT_RET_INT, 3u << 2, OFFLOAD,               \
      &g_nat_fs_write_file_offload, FS)                                        \
    X(sync, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, OFFLOAD,                      \
      &g_nat_fs_sync_offload, FS)                                              \
    X(close_checked, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, OFFLOAD,             \
      &g_nat_fs_close_checked_offload, FS)                                     \
    X(remove_tree, 1, STRING, VELO_NAT_RET_INT, 0u, OFFLOAD,                   \
      &g_nat_fs_remove_tree_offload, FS)                                       \
    X(try_lock, 2, FILE_FIRST, VELO_NAT_RET_INT, 1u << 1, NONE, NULL, FS)      \
    X(unlock, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, NONE, NULL, FS)             \
    X(map_file, 2, FILE_FIRST, VELO_NAT_RET_INT, 1u << 1, NONE, NULL, FS)      \
    X(unmap, 1, FILE_FIRST, VELO_NAT_RET_INT, 0u, NONE, NULL, FS)              \
    X(chmod, 2, STRING, VELO_NAT_RET_INT, 1u << 1, OFFLOAD,                    \
      &g_nat_fs_chmod_offload, FS)                                             \
    X(disk_free, 1, STRING, VELO_NAT_RET_STR, 0u, OFFLOAD,                     \
      &g_nat_fs_disk_free_offload, FS)                                         \
    X(readlink, 1, STRING, VELO_NAT_RET_STR, 0u, OFFLOAD,                      \
      &g_nat_fs_readlink_offload, FS)                                          \
    X(resolve, 1, STRING, VELO_NAT_RET_STR, 0u, OFFLOAD,                       \
      &g_nat_fs_resolve_offload, FS)                                           \
    X(temp_dir, 0, STRING, VELO_NAT_RET_STR, 0u, NONE, NULL, ENV)              \
    X(temp_name, 1, STRING, VELO_NAT_RET_STR, 0u, NONE, NULL,                  \
      ENV | VELO_NAT_USES_ENTROPY)

/* `open` at a FILE PARK SITE (velo_lang_open_call_t; native_io.c). */
extern const velo_lang_offload_ops_t g_nat_open_offload;
/* The offload rows' park-site lowering (native_fs.c). */
extern const velo_lang_offload_ops_t g_nat_fs_read_at_offload;
extern const velo_lang_offload_ops_t g_nat_fs_write_at_offload;
extern const velo_lang_offload_ops_t g_nat_fs_stat_offload;
extern const velo_lang_offload_ops_t g_nat_fs_stat_file_offload;
extern const velo_lang_offload_ops_t g_nat_fs_list_dir_offload;
extern const velo_lang_offload_ops_t g_nat_fs_walk_offload;
extern const velo_lang_offload_ops_t g_nat_fs_make_dir_offload;
extern const velo_lang_offload_ops_t g_nat_fs_remove_dir_offload;
extern const velo_lang_offload_ops_t g_nat_fs_remove_file_offload;
extern const velo_lang_offload_ops_t g_nat_fs_rename_offload;
extern const velo_lang_offload_ops_t g_nat_fs_copy_file_offload;
extern const velo_lang_offload_ops_t g_nat_fs_read_all_offload;
extern const velo_lang_offload_ops_t g_nat_fs_read_all_max_offload;
extern const velo_lang_offload_ops_t g_nat_fs_write_file_offload;
extern const velo_lang_offload_ops_t g_nat_fs_sync_offload;
extern const velo_lang_offload_ops_t g_nat_fs_close_checked_offload;
extern const velo_lang_offload_ops_t g_nat_fs_remove_tree_offload;
extern const velo_lang_offload_ops_t g_nat_fs_chmod_offload;
extern const velo_lang_offload_ops_t g_nat_fs_disk_free_offload;
extern const velo_lang_offload_ops_t g_nat_fs_readlink_offload;
extern const velo_lang_offload_ops_t g_nat_fs_resolve_offload;

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_FS_TABLE_ROW(fn, arity, kind, ret, ints, pk, ops, ucls)    \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_##kind,                                                      \
     ret,                                                                      \
     nat_fs_##fn,                                                              \
     "fs",                                                                     \
     "velo_fslang_" #fn,                                                       \
     "velo/lang/fslang.h",                                                     \
     VELO_NAT_PARK_##pk,                                                       \
     .int_args = (ints),                                                       \
     .offload = (ops),                                                         \
     .uses = VELO_NAT_USES_##ucls,                                             \
     .touches = VELO_NAT_TOUCHES_IO},

/* Defined in native_fs.c. */
#define VELO_NATIVE_FS_DECL(fn, arity, kind, ret, ints, pk, ops, ucls)         \
    bool nat_fs_##fn(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,  \
                     size_t n, velo_lang_value_t *out);
VELO_NATIVE_FS_ROWS(VELO_NATIVE_FS_DECL)
#undef VELO_NATIVE_FS_DECL

/* Defined in native_bytesconv.c. */
bool nat_array_to_le_bytes(velo_lang_native_ctx_t *ctx,
                           const velo_lang_value_t *a, size_t n,
                           velo_lang_value_t *out);
bool nat_array_from_le_bytes(velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *a, size_t n,
                             velo_lang_value_t *out);
bool nat_fs_read_into(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out);

/* Defined in native_tz.c. */
bool nat_datetime_tz_offset(velo_lang_native_ctx_t *ctx,
                            const velo_lang_value_t *a, size_t n,
                            velo_lang_value_t *out);
bool nat_datetime_tz_abbr(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out);
/* The `regex` module's rows (native_regex.c over velo/lang/regexlang.h), as
 * X(name, arity, return kind, int_args, park kind, park-site ops): str
 * arguments, an int at each bit of int_args. The VM calls nat_regex_<name>,
 * the emitted C velo_regexlang_<name>; `run` steps at a park site. */
#define VELO_NATIVE_REGEX_ROWS(X)                                              \
    X(group_count, 2, VELO_NAT_RET_INT, 1u << 1, NONE, NULL)                   \
    X(run, 6, VELO_NAT_RET_STR, 15u << 2, REGEX, &g_nat_regex_run_steps)       \
    X(error_pos, 2, VELO_NAT_RET_INT, 1u << 1, NONE, NULL)                     \
    X(error_rule, 2, VELO_NAT_RET_STR, 1u << 1, NONE, NULL)                    \
    X(line_budget, 2, VELO_NAT_RET_INT, 1u << 1, NONE, NULL)

/* `regex._run_text`'s park-site lowering (native_regex.c). */
extern const velo_lang_offload_ops_t g_nat_regex_run_steps;

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_REGEX_TABLE_ROW(fn, arity, ret, ints, pk, ops)             \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_STRING,                                                      \
     ret,                                                                      \
     nat_regex_##fn,                                                           \
     "regex",                                                                  \
     "velo_regexlang_" #fn,                                                    \
     "velo/lang/regexlang.h",                                                  \
     VELO_NAT_PARK_##pk,                                                       \
     .int_args = (ints),                                                       \
     .offload = (ops),                                                         \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE},

/* Defined in native_regex.c. */
#define VELO_NATIVE_REGEX_DECL(fn, arity, ret, ints, pk, ops)                  \
    bool nat_regex_##fn(velo_lang_native_ctx_t *ctx,                           \
                        const velo_lang_value_t *a, size_t n,                  \
                        velo_lang_value_t *out);
VELO_NATIVE_REGEX_ROWS(VELO_NATIVE_REGEX_DECL)
#undef VELO_NATIVE_REGEX_DECL

/* The `csv` module's record scanner (native_csv.c over velo/lang/csvscan.h),
 * as X(name, arity, return kind, int_args): a str first, an int at each bit
 * of int_args. The VM calls nat_csv_<name>, the emitted C
 * velo_csvscan_<name>; nothing parks. */
#define VELO_NATIVE_CSV_ROWS(X)                                                \
    X(scan_record, 8, VELO_NAT_RET_STR, 0xFEu)                                 \
    X(find_end, 6, VELO_NAT_RET_INT, 0x3Eu)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_CSV_TABLE_ROW(fn, arity, ret, ints)                        \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_STRING,                                                      \
     ret,                                                                      \
     nat_csv_##fn,                                                             \
     "csv",                                                                    \
     "velo_csvscan_" #fn,                                                      \
     "velo/lang/csvscan.h",                                                    \
     VELO_NAT_PARK_NONE,                                                       \
     .int_args = (ints),                                                       \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE},

/* Defined in native_csv.c. */
#define VELO_NATIVE_CSV_DECL(fn, arity, ret, ints)                             \
    bool nat_csv_##fn(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, \
                      size_t n, velo_lang_value_t *out);
VELO_NATIVE_CSV_ROWS(VELO_NATIVE_CSV_DECL)
#undef VELO_NATIVE_CSV_DECL

/* The `zlib` module's rows (native_zlib.c over velo/lang/zliblang.h), as
 * X(name, arity, return kind, argument letters, Array written in place): each
 * argument typed by its declaration (VELO_NAT_ARG_DECLARED) and held to its
 * letter (velo_lang_native_t.decl_args), a stream's state the Array[U8]
 * first. The VM calls nat_zlib_<name>, the emitted C velo_zliblang_<name>. */
#define VELO_NATIVE_ZLIB_ROWS(X)                                               \
    X(state_bytes, 3, INT, "iii", false)                                       \
    X(setup_deflate, 5, INT, "Uiiii", true)                                    \
    X(setup_inflate, 6, INT, "Uiiiii", true)                                   \
    X(deflate, 3, BYTES, "Uyi", true)                                          \
    X(inflate, 5, BYTES, "Uyiii", true)                                        \
    X(info, 2, INT, "Ui", true)                                                \
    X(message, 1, STR, "U", true)                                              \
    X(crc32, 2, INT, "yi", false)                                              \
    X(adler32, 2, INT, "yi", false)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_ZLIB_TABLE_ROW(fn, arity, ret, args, inplace)              \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_zlib_##fn,                                                            \
     "zlib",                                                                   \
     "velo_zliblang_" #fn,                                                     \
     "velo/lang/zliblang.h",                                                   \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE,                                         \
     .decl_args = (args),                                                      \
     .array_in_place = (inplace)},

/* Defined in native_zlib.c. */
#define VELO_NATIVE_ZLIB_DECL(fn, arity, ret, args, inplace)                   \
    bool nat_zlib_##fn(velo_lang_native_ctx_t *ctx,                            \
                       const velo_lang_value_t *a, size_t n,                   \
                       velo_lang_value_t *out);
VELO_NATIVE_ZLIB_ROWS(VELO_NATIVE_ZLIB_DECL)
#undef VELO_NATIVE_ZLIB_DECL

/* The `sodium` module's rows over velo/lang/sodiumlang.h, as X(name, arity,
 * return kind, argument letters, minted Array's letter, in place, uses,
 * touches): a key is the
 * SENSITIVE `Array[U8]` `_secret_array` mints (DEC-SODIUM-5); every other
 * row reads or writes only its bytes and keeps no pointer to it (zlib's
 * array_in_place audit); the stream init rows also mark their state
 * array move-only (velo_cgarray_mark_move_only). The VM calls
 * nat_sodium_<name>, the emitted C velo_sodiumlang_<name>. */
#define VELO_NATIVE_SODIUM_ROWS(X)                                             \
    X(secret_array, 1, DECLARED_ARRAY, "i", 'U', false, NONE, NONE)            \
    X(random_fill, 1, INT, "U", 0, true, ENTROPY, IO)                          \
    X(copy_in, 2, INT, "Uy", 0, true, NONE, NONE)                              \
    X(copy_out, 1, BYTES, "U", 0, true, NONE, NONE)                            \
    X(wipe, 1, INT, "U", 0, true, NONE, NONE)                                  \
    X(aead_encrypt, 3, BYTES, "Uyy", 0, true, ENTROPY, IO)                     \
    X(aead_decrypt, 4, BYTES, "UyyL", 0, true, NONE, NONE)                     \
    X(secretbox, 2, BYTES, "Uy", 0, true, ENTROPY, IO)                         \
    X(secretbox_open, 3, BYTES, "UyL", 0, true, NONE, NONE)                    \
    X(sign_public, 1, BYTES, "U", 0, true, NONE, NONE)                         \
    X(sign, 3, BYTES, "Uyi", 0, true, NONE, NONE)                              \
    X(verify, 3, INT, "yyy", 0, false, NONE, NONE)                             \
    X(open_signed, 3, BYTES, "yyL", 0, true, NONE, NONE)                       \
    X(x25519_public, 1, BYTES, "U", 0, true, NONE, NONE)                       \
    X(seed_key, 3, INT, "iUy", 0, true, NONE, NONE)                            \
    X(public_ok, 1, INT, "y", 0, false, NONE, NONE)                            \
    X(box, 3, BYTES, "Uyy", 0, true, ENTROPY, IO)                              \
    X(box_open, 4, BYTES, "UyyL", 0, true, NONE, NONE)                         \
    X(seal, 2, BYTES, "yy", 0, false, ENTROPY, IO)                             \
    X(seal_open, 3, BYTES, "UyL", 0, true, NONE, NONE)                         \
    X(kx_session, 5, INT, "iUUUy", 0, true, NONE, NONE)                        \
    X(pwhash_params, 2, INT, "sL", 0, true, NONE, NONE)                        \
    X(kdf, 4, INT, "UisU", 0, true, NONE, NONE)                                \
    X(gh_init, 4, INT, "UiUi", 0, true, NONE, NONE)                            \
    X(gh_update, 2, INT, "Uy", 0, true, NONE, NONE)                            \
    X(gh_digest, 2, BYTES, "Ui", 0, true, NONE, NONE)                          \
    X(stream_init_push, 2, BYTES, "UU", 0, true, ENTROPY, IO)                  \
    X(stream_init_pull, 3, INT, "UUy", 0, true, NONE, NONE)                    \
    X(stream_push, 5, BYTES, "UyyiL", 0, true, NONE, NONE)                     \
    X(stream_pull, 4, BYTES, "UyyL", 0, true, NONE, NONE)

/* The `sodium` module's Argon2 rows, as the rows above plus X(..., the
 * park-site ops): OFFLOAD rows (DEC-SODIUM-9 (a)), run on the offload pool
 * where a call is a park site (velo/lang/file_park_plan.h) and in place
 * everywhere else. None takes an Array. */
#define VELO_NATIVE_SODIUM_PARK_ROWS(X)                                        \
    X(pwhash_str, 3, STR, "sii", 0, false, ENTROPY, IO,                        \
      &g_nat_sodium_pwhash_str_offload)                                        \
    X(pwhash_verify, 2, INT, "ss", 0, false, NONE, NONE,                       \
      &g_nat_sodium_pwhash_verify_offload)                                     \
    X(pwhash_derive, 4, DECLARED_ARRAY, "syii", 'U', false, NONE, NONE,        \
      &g_nat_sodium_pwhash_derive_offload)

/* The Argon2 rows' park-site lowering (native_sodium.c). */
extern const velo_lang_offload_ops_t g_nat_sodium_pwhash_str_offload;
extern const velo_lang_offload_ops_t g_nat_sodium_pwhash_verify_offload;
extern const velo_lang_offload_ops_t g_nat_sodium_pwhash_derive_offload;

/* One g_natives row of VELO_NATIVE_SODIUM_PARK_ROWS (native.c). */
#define VELO_NATIVE_SODIUM_PARK_TABLE_ROW(fn, arity, ret, args, dret, inplace, \
                                          use, touch, ops)                     \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_sodium_##fn,                                                          \
     "sodium",                                                                 \
     "velo_sodiumlang_" #fn,                                                   \
     "velo/lang/sodiumlang.h",                                                 \
     VELO_NAT_PARK_OFFLOAD,                                                    \
     .offload = (ops),                                                         \
     .uses = VELO_NAT_USES_##use,                                              \
     .touches = VELO_NAT_TOUCHES_##touch,                                      \
     .decl_args = (args),                                                      \
     .decl_ret = (dret),                                                       \
     .array_in_place = (inplace)},

/* Defined in native_sodium.c. */
#define VELO_NATIVE_SODIUM_PARK_DECL(fn, arity, ret, args, dret, inplace, use, \
                                     touch, ops)                               \
    bool nat_sodium_##fn(velo_lang_native_ctx_t *ctx,                          \
                         const velo_lang_value_t *a, size_t n,                 \
                         velo_lang_value_t *out);
VELO_NATIVE_SODIUM_PARK_ROWS(VELO_NATIVE_SODIUM_PARK_DECL)
#undef VELO_NATIVE_SODIUM_PARK_DECL

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_SODIUM_TABLE_ROW(fn, arity, ret, args, dret, inplace, use, \
                                     touch)                                    \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_sodium_##fn,                                                          \
     "sodium",                                                                 \
     "velo_sodiumlang_" #fn,                                                   \
     "velo/lang/sodiumlang.h",                                                 \
     .uses = VELO_NAT_USES_##use,                                              \
     .touches = VELO_NAT_TOUCHES_##touch,                                      \
     .decl_args = (args),                                                      \
     .decl_ret = (dret),                                                       \
     .array_in_place = (inplace)},

/* Defined in native_sodium.c. */
#define VELO_NATIVE_SODIUM_DECL(fn, arity, ret, args, dret, inplace, use,      \
                                touch)                                         \
    bool nat_sodium_##fn(velo_lang_native_ctx_t *ctx,                          \
                         const velo_lang_value_t *a, size_t n,                 \
                         velo_lang_value_t *out);
VELO_NATIVE_SODIUM_ROWS(VELO_NATIVE_SODIUM_DECL)
#undef VELO_NATIVE_SODIUM_DECL

/* The `secrets` module's declared rows (native_secrets.c, over
 * velo/lang/sodiumlang.h: compare_digest is libsodium's constant-time
 * compare), as X(name, arity, return kind, argument letters, uses,
 * touches). */
#define VELO_NATIVE_SECRETS_ROWS(X)                                            \
    X(token_bytes, 1, BYTES, "i", ENTROPY, IO)                                 \
    X(compare_digest, 2, INT, "yy", NONE, NONE)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_SECRETS_TABLE_ROW(fn, arity, ret, args, use, touch)        \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_secrets_##fn,                                                         \
     "secrets",                                                                \
     "velo_sodiumlang_" #fn,                                                   \
     "velo/lang/sodiumlang.h",                                                 \
     .uses = VELO_NAT_USES_##use,                                              \
     .touches = VELO_NAT_TOUCHES_##touch,                                      \
     .decl_args = (args)},

/* Defined in native_secrets.c. */
#define VELO_NATIVE_SECRETS_DECL(fn, arity, ret, args, use, touch)             \
    bool nat_secrets_##fn(velo_lang_native_ctx_t *ctx,                         \
                          const velo_lang_value_t *a, size_t n,                \
                          velo_lang_value_t *out);
VELO_NATIVE_SECRETS_ROWS(VELO_NATIVE_SECRETS_DECL)
#undef VELO_NATIVE_SECRETS_DECL

/* The `hashlib` module's BLAKE2b and SHA-2 rows (native_hashlib.c over
 * velo/lang/hashliblang.h), as X(name, arity, return kind, argument letters,
 * minted Array's letter, in place): a streaming hash's state is the
 * SENSITIVE `Array[U8]` `_state` mints, which the rows copy in and out and
 * keep no pointer to (zlib's array_in_place audit). The VM calls
 * nat_hashlib_<name>, the emitted C velo_hashliblang_<name>. */
#define VELO_NATIVE_HASHLIB_ROWS(X)                                            \
    X(state, 1, DECLARED_ARRAY, "i", 'U', false)                               \
    X(init, 6, INT, "iUiyyy", 0, true)                                         \
    X(wipe, 1, INT, "U", 0, true)                                              \
    X(update, 3, INT, "iUy", 0, true)                                          \
    X(digest, 3, BYTES, "iUi", 0, true)                                        \
    X(hash, 6, BYTES, "iyiyyy", 0, false)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_HASHLIB_TABLE_ROW(fn, arity, ret, args, dret, inplace)     \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_hashlib_##fn,                                                         \
     "hashlib",                                                                \
     "velo_hashliblang_" #fn,                                                  \
     "velo/lang/hashliblang.h",                                                \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE,                                         \
     .decl_args = (args),                                                      \
     .decl_ret = (dret),                                                       \
     .array_in_place = (inplace)},

/* Defined in native_hashlib.c. */
#define VELO_NATIVE_HASHLIB_DECL(fn, arity, ret, args, dret, inplace)          \
    bool nat_hashlib_##fn(velo_lang_native_ctx_t *ctx,                         \
                          const velo_lang_value_t *a, size_t n,                \
                          velo_lang_value_t *out);
VELO_NATIVE_HASHLIB_ROWS(VELO_NATIVE_HASHLIB_DECL)
#undef VELO_NATIVE_HASHLIB_DECL

/* The `gzip` module's row (native_zlib.c): `_raw_text(b: bytes) -> str`, the
 * bytes a stream answers as a raw str (as `sock_read` answers one). */
bool nat_gzip_raw_text(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out);

/* The `image` module's rows (native_image.c over velo/lang/imagelang.h), as
 * X(name, arity, return kind, argument letters, minted Array's letter):
 * each argument typed by its declaration and held to its letter, a minted
 * tensor (DECLARED_ARRAY) to the last. The VM calls nat_image_<name>, the
 * emitted C velo_imagelang_<name>. */
#define VELO_NATIVE_IMAGE_ROWS(X)                                              \
    X(compact8, 1, BOOL, "B", 0)                                               \
    X(compact16, 1, BOOL, "W", 0)                                              \
    X(compact_f32, 1, BOOL, "F", 0)                                            \
    X(to_tensor8, 3, DECLARED_ARRAY, "BiD", 'F')                               \
    X(to_tensor16, 3, DECLARED_ARRAY, "WiD", 'F')                              \
    X(to_tensor_f32, 3, DECLARED_ARRAY, "FiD", 'F')                            \
    X(put8, 5, INT, "GiBiD", 0)                                                \
    X(put16, 5, INT, "GiWiD", 0)                                               \
    X(put_f32, 5, INT, "GiFiD", 0)                                             \
    X(from_tensor, 3, DECLARED_ARRAY, "FiD", 'B')                              \
    X(op8, 6, DECLARED_ARRAY, "Biiiii", 'B')                                   \
    X(op16, 6, DECLARED_ARRAY, "Wiiiii", 'W')                                  \
    X(op_f32, 6, DECLARED_ARRAY, "Fiiiii", 'F')                                \
    X(to16_from8, 1, DECLARED_ARRAY, "B", 'W')                                 \
    X(to8_from16, 1, DECLARED_ARRAY, "W", 'B')                                 \
    X(to16_from_f32, 1, DECLARED_ARRAY, "F", 'W')                              \
    X(png_info, 2, INT, "yL", 0)                                               \
    X(png_meta, 3, STR, "yiL", 0)                                              \
    X(png_layers, 2, STR, "yL", 0)                                             \
    X(png_layer_chunk, 4, BYTES, "siyL", 0)                                    \
    X(png_decode8, 3, INT, "yiP", 0)                                           \
    X(png_decode16, 3, INT, "yiR", 0)                                          \
    X(png_encode8, 5, BYTES, "BiisL", 0)                                       \
    X(png_encode16, 5, BYTES, "WiisL", 0)

/* One g_natives row of the table above (native.c). */
#define VELO_NATIVE_IMAGE_TABLE_ROW(fn, arity, ret, args, dret)                \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_DECLARED,                                                    \
     VELO_NAT_RET_##ret,                                                       \
     nat_image_##fn,                                                           \
     "image",                                                                  \
     "velo_imagelang_" #fn,                                                    \
     "velo/lang/imagelang.h",                                                  \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE,                                         \
     .decl_args = (args),                                                      \
     .decl_ret = (dret)},

/* Defined in native_image.c. */
#define VELO_NATIVE_IMAGE_DECL(fn, arity, ret, args, dret)                     \
    bool nat_image_##fn(velo_lang_native_ctx_t *ctx,                           \
                        const velo_lang_value_t *a, size_t n,                  \
                        velo_lang_value_t *out);
VELO_NATIVE_IMAGE_ROWS(VELO_NATIVE_IMAGE_DECL)
#undef VELO_NATIVE_IMAGE_DECL

/* The `path` module's queries over the filesystem. A `str` argument: the C
 * name takes the velo_cgstr form the C backend passes while the VM's fn
 * unwraps its own string, both reaching one core. */
#define VELO_NATIVE_PATH_QUERY_ROWS(X)                                         \
    X(exists, 1, 1, STRING, BOOL, VELO_NAT_USES_FS, IO)                        \
    X(is_file, 1, 1, STRING, BOOL, VELO_NAT_USES_FS, IO)                       \
    X(is_dir, 1, 1, STRING, BOOL, VELO_NAT_USES_FS, IO)                        \
    X(size, 1, 1, STRING, INT, VELO_NAT_USES_FS, IO)                           \
    X(is_symlink, 1, 1, STRING, BOOL, VELO_NAT_USES_FS, IO)

/* Directory listing: a latch and three columns, the `debug` module's
 * tasks_* / array_* cursor idiom (see pathlang.h's doc comment on
 * velo_pathlang_dir_request for the rationale). `dir_name` is this module's
 * first str-RETURNING row, hence the RET_STR arm it shares with
 * debug.frame_name. */
#define VELO_NATIVE_PATH_DIR_ROWS(X)                                           \
    X(dir_request, 1, 1, STRING, INT, VELO_NAT_USES_FS, IO)                    \
    X(dir_truncated, 0, 0, INT, INT, VELO_NAT_USES_FS, IO)                     \
    X(dir_name, 1, 1, INT, STR, VELO_NAT_USES_FS, IO)                          \
    X(dir_is_dir, 1, 1, INT, BOOL, VELO_NAT_USES_FS, IO)

/* The session cwd: `cd`'s and `pwd`'s whole implementation, plus a bare
 * `ls`'s default argument (pathlang.h's section note has the design), and
 * home() and absolute()'s base: text from the current session. */
#define VELO_NATIVE_PATH_SESSION_ROWS(X)                                       \
    X(cwd_get, 0, 0, ANY, STR, VELO_NAT_USES_FS, IO)                           \
    X(cwd_set, 1, 1, STRING, INT, VELO_NAT_USES_FS, IO)                        \
    X(cwd_display, 0, 0, ANY, STR, VELO_NAT_USES_FS, IO)                       \
    X(home, 0, 0, ANY, STR, VELO_NAT_USES_ENV | VELO_NAT_USES_FS, IO)          \
    X(session_cwd, 0, 0, ANY, STR, VELO_NAT_USES_FS, IO)

/* The platform seam: zero arguments, and the answer is fixed when the emitted
 * C is compiled. */
#define VELO_NATIVE_PATH_PLATFORM_ROWS(X)                                      \
    X(is_windows, 0, 0, ANY, BOOL, VELO_NAT_USES_NONE, NONE)

/* Every `path` row (native_path.c over velo/lang/pathlang.h), as
 * X(name, min args, max args, arg kind, return kind, uses, touches) with the
 * uses column a full VELO_NAT_USES_ expression: the VM calls
 * nat_path_<name>, the emitted C velo_pathlang_<name>. */
#define VELO_NATIVE_PATH_ROWS(X)                                               \
    VELO_NATIVE_PATH_QUERY_ROWS(X)                                             \
    VELO_NATIVE_PATH_DIR_ROWS(X)                                               \
    VELO_NATIVE_PATH_SESSION_ROWS(X)                                           \
    VELO_NATIVE_PATH_PLATFORM_ROWS(X)

/* Defined in native_path.c. */
#define VELO_NATIVE_PATH_DECL(name, lo, hi, arg, ret, uses, touches)           \
    bool nat_path_##name(velo_lang_native_ctx_t *ctx,                          \
                         const velo_lang_value_t *a, size_t n,                 \
                         velo_lang_value_t *out);
VELO_NATIVE_PATH_ROWS(VELO_NATIVE_PATH_DECL)
#undef VELO_NATIVE_PATH_DECL

#endif /* VELO_LANG_NATIVE_INTERNAL_H */
