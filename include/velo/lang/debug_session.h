/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file debug_session.h
 * @brief A debug session's vocabulary and the table that reaches one.
 *
 * Runtime side of the runtime/tool boundary
 * (docs/dev/architecture-layers.md); the session itself is velo/lang/vmdebug.h.
 */
#ifndef VELO_LANG_DEBUG_SESSION_H
#define VELO_LANG_DEBUG_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/array_stats.h" /* velo_lang_array_stats_t */
#include "velo/lang/value.h"       /* velo_lang_value_kind_t */

struct vm_state_s;

/**
 * @brief Why a task stopped.
 *
 * THE ANSWER TO "WHO WINS WHEN BOTH WOULD STOP" (D0 slice 3). A pending step
 * and an installed breakpoint can want the same instruction, and there is only
 * one stop to have: the task stops once, the step request is consumed either
 * way, and this field says which reason a debugger should show. A BREAKPOINT
 * outranks a STEP because it is the thing the user asked for BY NAME — a step
 * that happens to land on a breakpoint has arrived where the user was already
 * waiting, and reporting it as an anonymous step would hide that.
 *
 * PAUSE (D3-S2, the DAP `pause` gesture) ranks WITH a step: it is @ref
 * the interrupt entry's landing, so a breakpoint installed on the same
 * statement still wins (the user named it) and a coincident pause reports the
 * breakpoint exactly as a step would. Its reason is distinct only so a debugger
 * can say WHY it stopped — "you pressed pause" rather than "you were stepping".
 * The `debug` module's `StopReason` repeats these values in this order.
 */
typedef enum {
    VELO_LANG_DEBUG_STOP_BREAKPOINT, /**< A breakpoint is installed here. */
    VELO_LANG_DEBUG_STOP_STEP,       /**< A pending step landed here. */
    VELO_LANG_DEBUG_STOP_PAUSE /**< An interrupt (DAP pause) landed here. */
} velo_lang_debug_stop_reason_t;

/**
 * @brief What a step means, expressed against the CALL DEPTH at the stop.
 *
 * All three are one mechanism — "stop at the next statement whose frame count
 * satisfies a predicate" — which is what §3.2 means by "over and out reduce to
 * a comparison the frame stack answers directly". There is deliberately no
 * `stepi`: the position table is per STATEMENT in both backends, and a debugger
 * that stepped by instruction would invent a second unit of source granularity
 * (§3.2, and the slice-3 fence).
 */
typedef enum {
    /** The next statement ANYWHERE — into a call, or out of a return. */
    VELO_LANG_DEBUG_STEP_INTO,
    /** The next statement at this depth or shallower: a call is run through. */
    VELO_LANG_DEBUG_STEP_OVER,
    /** The next statement STRICTLY shallower: run to the caller. */
    VELO_LANG_DEBUG_STEP_OUT
} velo_lang_debug_step_kind_t;

/**
 * @brief What @ref velo_lang_debug_step did.
 *
 * Named rather than a bool for @ref velo_lang_debug_break_t's reason: a
 * debugger says something different about "nothing is stopped" than about "the
 * step sites could not be armed".
 */
typedef enum {
    VELO_LANG_DEBUG_STEP_OK,          /**< Armed and resumed. */
    VELO_LANG_DEBUG_STEP_NOT_STOPPED, /**< No task is stopped, or another is. */
    VELO_LANG_DEBUG_STEP_NO_SESSION,  /**< No session is attached. */
    /** The step sites could not be armed — an allocation failure, or no armed
        program to walk (which a stopped task already implies, so in practice
        the first). */
    VELO_LANG_DEBUG_STEP_NO_MEMORY
} velo_lang_debug_step_t;

/**
 * @brief What the table's `interrupt` entry did (D3-S2, the DAP `pause`).
 *
 * A pause is a step-with-no-depth-filter ARMED FROM A RUNNING STATE — the same
 * patch-all @ref velo_lang_debug_step uses, but there is no stopped task to
 * resume, so its refusals differ from a step's: it declines when a task is
 * ALREADY stopped (you cannot pause what is paused — resume or step instead),
 * and it is a no-op when the same task is already being interrupted.
 */
typedef enum {
    VELO_LANG_DEBUG_INTERRUPT_OK,      /**< Armed; the next target statement
                                          stops, reason @ref
                                          VELO_LANG_DEBUG_STOP_PAUSE. */
    VELO_LANG_DEBUG_INTERRUPT_STOPPED, /**< A task is already stopped: no-op. A
                                          pause has nothing to do while the
                                          program is not running. */
    VELO_LANG_DEBUG_INTERRUPT_PENDING, /**< A pause is already outstanding:
                                          no-op, idempotent. */
    VELO_LANG_DEBUG_INTERRUPT_NO_SESSION, /**< No session is attached. */
    VELO_LANG_DEBUG_INTERRUPT_NO_MEMORY   /**< The statement sites could not be
                                             armed (an allocation failure). */
} velo_lang_debug_interrupt_t;

/**
 * @brief What @ref velo_lang_debug_break_set did.
 *
 * Named rather than a bool because the three failures want three different
 * things said to a user: "there is no code on that line", "you cannot stop
 * there", and "you have too many breakpoints".
 */
typedef enum {
    VELO_LANG_DEBUG_BREAK_OK,        /**< Installed; see @c out_line. */
    VELO_LANG_DEBUG_BREAK_NO_LINE,   /**< No position row at or after that line
                                        in that module. */
    VELO_LANG_DEBUG_BREAK_NO_PARK,   /**< The line is in a generator or dunder
                                        body, which cannot suspend. */
    VELO_LANG_DEBUG_BREAK_FULL,      /**< The table is full. */
    VELO_LANG_DEBUG_BREAK_ALREADY,   /**< That exact pc is already patched. */
    VELO_LANG_DEBUG_BREAK_NO_SESSION /**< No session is attached. */
} velo_lang_debug_break_t;

/**
 * @brief Where a task stopped: the event slice 2 promises a debugger.
 *
 * SCALARS AND BORROWED SOURCE TEXT ONLY — deliberately the same discipline as
 * @ref velo_task_report_t, and for the same reason: it holds no pointer into
 * the paused task, so reading it cannot race that task's death. @c path is
 * borrowed from the program's module-path table, which outlives the run.
 */
typedef struct {
    uint64_t task_id; /**< Registry index — the id `kill`/`proc` accept. */
    const char *path; /**< Module path, or NULL for the file being compiled. */
    uint32_t line;    /**< 1-based source line of the stopped statement. */
    uint32_t col;     /**< 1-based source column. */
    int nframes;      /**< Call depth, 1 at the entry task's own body. */
    velo_lang_debug_stop_reason_t reason; /**< Breakpoint or step (slice 3). */
} velo_lang_debug_stop_t;

/** @brief What @ref velo_lang_debug_quit_check answered. */
typedef enum {
    /** The debuggee may be killed. */
    VELO_LANG_DEBUG_QUIT_OK,
    /** REFUSED: the stopped task is not the entry task, i.e. a task the
        program spawned — the OPEN DEFECT's shape (`docs/debugger-core.md`,
        the abandoned-stopped-child use-after-free). */
    VELO_LANG_DEBUG_QUIT_SPAWNED_CHILD,
    VELO_LANG_DEBUG_QUIT_NO_SESSION /**< No session is attached. */
} velo_lang_debug_quit_t;

/**
 * @brief What debuglang.c asks of a debug session.
 *
 * THE RUNTIME/TOOL SEAM. The `debug` module's rows are ordinary runtime calls,
 * so a program importing `debug` links them; the session they read lives in
 * the VM, and an emitted program does not link the VM. The VM side installs
 * this table when a session first attaches, and until then every row answers
 * what a detached session answers. Each field is the like-named
 * `velo_lang_debug_*` of velo/lang/vmdebug.h (`break_line`, `interrupt`,
 * `targets_count`, `target_id`: the like-named statics of vmdebug.c).
 */
typedef struct {
    bool (*attached)(void);
    velo_lang_debug_break_t (*break_at)(const char *path, uint32_t line,
                                        uint32_t *out_line);
    bool (*break_clear_all)(void);
    size_t (*break_count)(void);
    uint32_t (*break_line)(size_t index);
    const char *(*break_path)(size_t index, size_t *out_len);
    size_t (*break_clear_others)(void);
    velo_lang_debug_interrupt_t (*interrupt)(void);
    bool (*stopped)(velo_lang_debug_stop_t *out);
    bool (*resume)(uint64_t task_id);
    velo_lang_debug_step_t (*step)(uint64_t task_id,
                                   velo_lang_debug_step_kind_t kind);
    velo_lang_debug_quit_t (*quit_check)(void);
    uint64_t (*unpausable_hits)(void);
    int64_t (*debuggee_scheduler)(void);
    bool (*targets_set)(const uint64_t *ids, size_t n);
    size_t (*targets_count)(void);
    uint64_t (*target_id)(size_t index);
    bool (*is_target)(uint64_t task_id);
    struct vm_state_s *(*stopped_vm)(void);
    int (*frame_locals)(const struct vm_state_s *vm, int frame);
    const char *(*frame_name)(const struct vm_state_s *vm, int frame,
                              uint32_t *out_len);
    bool (*frame_position)(const struct vm_state_s *vm, int frame,
                           uint32_t *out_line, uint32_t *out_col,
                           const char **out_path);
    const char *(*local_name)(const struct vm_state_s *vm, int frame, int index,
                              uint32_t *out_len);
    bool (*local_defined)(const struct vm_state_s *vm, int frame, int index);
    velo_lang_value_kind_t (*local_kind)(const struct vm_state_s *vm, int frame,
                                         int index);
    int64_t (*local_int)(const struct vm_state_s *vm, int frame, int index);
    double (*local_float)(const struct vm_state_s *vm, int frame, int index);
    bool (*local_bool)(const struct vm_state_s *vm, int frame, int index);
    size_t (*local_str)(const struct vm_state_s *vm, int frame, int index,
                        char *buf, size_t bufsz);
    bool (*local_array_stats)(const struct vm_state_s *vm, int frame, int index,
                              velo_lang_array_stats_t *out);
} velo_lang_debug_session_ops_t;

/**
 * @brief Install the session behind the `debug` rows. The table must outlive
 *        the process. Unsynchronised, as the session's own `attached` flag is:
 *        called before the debuggee's engine starts, and never cleared.
 */
void velo_lang_debug_session_install(const velo_lang_debug_session_ops_t *ops);

#endif /* VELO_LANG_DEBUG_SESSION_H */
