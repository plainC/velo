/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/debuglang.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_MAX_TASKS: the target id's range */
#include "velo/debug.h"
#include "velo/ipc.h"              /* velo_ipc_connect_tcp, velo_ipc_close */
#include "velo/lang/array_stats.h" /* velo_lang_array_stats_t */
#include "velo/lang/cgobj.h" /* velo_cgstr's layout — the C backend's str */
#include "velo/lang/command_ctx.h"
#include "velo/lang/debug_session.h" /* the session this file's D2 rows read */
#include "velo/lang/dtype.h" /* velo_dtype_name — the ONE format table */
#include "velo/macros.h"     /* VELO_THREAD_LOCAL */
#include "velo/types.h"      /* velo_task_report_t */

/* The session behind the D2 rows. NULL until the VM side attaches one, which
 * a program that links no VM never does: each row then gives the answer of a
 * detached session, the `none` beside its call. Plain, like the session's own
 * `attached`: a row racing the first attach reads either answer, and both are
 * "no session yet". */
static const velo_lang_debug_session_ops_t *g_session;

#define SESSION_OR(none, call) (g_session != NULL ? g_session->call : (none))

void
velo_lang_debug_session_install(const velo_lang_debug_session_ops_t *ops)
{
    g_session = ops;
}

static struct vm_state_s *
session_vm(void)
{
    return SESSION_OR(NULL, stopped_vm());
}

/* THIS THREAD'S LATCH. Two objects rather than one because the records array
 * is what velo/debug.h asks a caller to own: the cursor points at it and
 * neither allocates. See the header for why it is a fixed array and not a
 * lazily-allocated buffer -- C11 has no portable thread-local destructor, so
 * an allocated one would be lost at thread exit and LSan would (correctly)
 * call that a leak. */
static VELO_THREAD_LOCAL velo_task_report_t tl_records[VELO_DEBUG_REPORT_CAP];

/* THE CAP SIZES PER-THREAD STORAGE, which is not visible where the cap is
 * written. Raising VELO_DEBUG_REPORT_CAP for one consumer's benefit multiplies
 * this array on every thread that links the runtime -- so the ceiling is
 * asserted here, at the array, rather than trusted to a reader of velo/debug.h.
 */
_Static_assert(VELO_DEBUG_REPORT_CAP * sizeof(velo_task_report_t) <= 4096,
               "the per-thread latch grows with VELO_DEBUG_REPORT_CAP");
static VELO_THREAD_LOCAL velo_debug_tasks_t tl_cursor;
static VELO_THREAD_LOCAL bool tl_cursor_ready;

/* The latch, initialised on first use. A thread-local aggregate cannot be
 * initialised with the address of another thread-local at load time (it is not
 * a constant expression on every toolchain velo builds with), so the binding
 * pays one predictable branch per call instead. */
static velo_debug_tasks_t *
cursor(void)
{
    if (!tl_cursor_ready) {
        velo_debug_tasks_init(&tl_cursor, tl_records, VELO_DEBUG_REPORT_CAP);
        tl_cursor_ready = true;
    }
    return &tl_cursor;
}

/* A velo `int` is SIGNED and 64-bit, so every index arriving here may be
 * negative or vast -- vaster than a `size_t` where that is 32 bits, in which
 * case a bare cast would WRAP a huge index onto a valid row. Clamping to a
 * size_t the accessors will reject is what keeps them total: velo/debug.h
 * promises 0 for an out-of-range index, and a negative int64 cast straight to
 * size_t would land inside the array for exactly one value on a 64-bit host if
 * `count` were ever SIZE_MAX. Refusing the negative here rather than relying on
 * that is the cheap, obvious rule. */
static size_t
row_index(int64_t index)
{
    if (index < 0 || (uint64_t)index > (uint64_t)SIZE_MAX) {
        return (size_t)-1; /* never a valid row: count is at most the cap. */
    }
    return (size_t)index;
}

int64_t
velo_debuglang_tasks_request(int64_t sched_id)
{
    if (sched_id < 0 || sched_id > (int64_t)UINT32_MAX) {
        return -1;
    }
    velo_debug_tasks_t *c = cursor();
    if (!velo_debug_tasks_request(c, (uint32_t)sched_id,
                                  VELO_DEBUG_REPORT_TIMEOUT_MS)) {
        return -1;
    }
    return (int64_t)velo_debug_tasks_count(c);
}

int64_t
velo_debuglang_tasks_truncated(void)
{
    return (int64_t)velo_debug_tasks_truncated(cursor());
}

int64_t
velo_debuglang_tasks_id(int64_t index)
{
    return (int64_t)velo_debug_tasks_id(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_state(int64_t index)
{
    return (int64_t)velo_debug_tasks_state(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_cpu_ns(int64_t index)
{
    return (int64_t)velo_debug_tasks_cpu_ns(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_memory_bytes(int64_t index)
{
    return (int64_t)velo_debug_tasks_mem_bytes(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_type(int64_t index)
{
    return (int64_t)velo_debug_tasks_type(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_priority(int64_t index)
{
    return (int64_t)velo_debug_tasks_priority(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_overruns(int64_t index)
{
    return (int64_t)velo_debug_tasks_overruns(cursor(), row_index(index));
}

int64_t
velo_debuglang_tasks_capacity(void)
{
    return (int64_t)VELO_DEBUG_REPORT_CAP;
}

int64_t
velo_debuglang_tasks_timeout_ms(void)
{
    return (int64_t)VELO_DEBUG_REPORT_TIMEOUT_MS;
}

int64_t
velo_debuglang_unanswered_shown(void)
{
    return (int64_t)VELO_DEBUG_UNANSWERED_SHOWN;
}

int64_t
velo_debuglang_scheduler_ready_count(int64_t sched_id)
{
    if (sched_id < 0 || sched_id > (int64_t)UINT32_MAX) {
        return -1;
    }
    return velo_debug_scheduler_ready_count((uint32_t)sched_id);
}

int64_t
velo_debuglang_num_schedulers(void)
{
    return (int64_t)velo_lang_command_num_schedulers();
}

bool
velo_debuglang_connect_blocking_bytes(const char *host, size_t host_len,
                                      const char *port, size_t port_len)
{
    char buf[256];
    if (host_len >= sizeof buf || port_len == 0 || port_len > 5) {
        return false;
    }
    int portno = 0;
    for (size_t i = 0; i < port_len; i++) {
        if (port[i] < '0' || port[i] > '9') {
            return false;
        }
        portno = portno * 10 + (port[i] - '0');
    }
    memcpy(buf, host, host_len);
    buf[host_len] = '\0';
    int fd = velo_ipc_connect_tcp(buf, portno);
    if (fd < 0) {
        return false;
    }
    velo_ipc_close(fd);
    return true;
}

bool
velo_debuglang_connect_blocking(struct velo_cgstr *host,
                                struct velo_cgstr *port)
{
    return host != NULL && port != NULL &&
           velo_debuglang_connect_blocking_bytes(
               host->velo__bytes, (size_t)host->velo__len, port->velo__bytes,
               (size_t)port->velo__len);
}

int64_t
velo_debuglang_uptime_ns(void)
{
    return (int64_t)velo_debug_uptime_ns();
}

/* ------------------------------------------------- the debug REPL (D2 s1) */

bool
velo_debuglang_attached(void)
{
    return SESSION_OR(false, attached());
}

/* Map @ref velo_lang_debug_break_t onto the one signed int the row returns:
 * OK becomes the RESOLVED line (always >= 1, since a position row is 1-based),
 * everything else a negative code the header enumerates. One int rather than a
 * result plus an out-param because a `@native` row has no out-params — and the
 * resolved line is what a user needs anyway, since a breakpoint MOVES to the
 * next statement at or after the line they asked for. */
static int64_t
break_result(velo_lang_debug_break_t rc, uint32_t line)
{
    switch (rc) {
    case VELO_LANG_DEBUG_BREAK_OK:
        return (int64_t)line;
    case VELO_LANG_DEBUG_BREAK_NO_LINE:
        return -1;
    case VELO_LANG_DEBUG_BREAK_NO_PARK:
        return -2;
    case VELO_LANG_DEBUG_BREAK_FULL:
        return -3;
    case VELO_LANG_DEBUG_BREAK_ALREADY:
        return -4;
    case VELO_LANG_DEBUG_BREAK_NO_SESSION:
        return -5;
    }
    /* Unreachable: every enumerator is handled above, and leaving the switch
     * exhaustive (rather than adding a `default`) is what makes a NEW result
     * kind a compiler warning here instead of a silently mis-reported one. */
    return -6;
}

/* Parse `"<line>"` or `"<path>:<line>"` out of the verb's own spelling, which
 * is what @ref velo_debuglang_break_set takes instead of the `(path, line)`
 * pair the registry cannot express (one arg_kind per row). ONE parser, called
 * by both backends' arms, so the two cannot disagree about what a spec means.
 *
 * The LAST colon splits, not the first: a Windows path carries a drive colon,
 * and the line number never contains one.
 *
 * @param out_path Receives a NUL-terminated module path, or an empty string for
 *                 "any user module" (not a standard-library one; which is what
 * a single-file program wants and what velo_lang_debug_break_at reads a NULL
 *                 as).
 * @return the 1-based line, or 0 when @p bytes is not a line (or a path and a
 *         line) — including a path too long for @p out_path, which could match
 *         no module anyway. */
static uint32_t
break_spec_parse(const char *bytes, size_t len, char *out_path, size_t path_cap)
{
    out_path[0] = '\0';
    /* Trim, so `break  7 ` and `break 7` mean the same thing. A velo `str` is
     * not NUL-terminated, so every walk below is length-bounded. */
    while (len > 0 && (*bytes == ' ' || *bytes == '\t')) {
        bytes++;
        len--;
    }
    while (len > 0 && (bytes[len - 1] == ' ' || bytes[len - 1] == '\t')) {
        len--;
    }
    if (len == 0) {
        return 0;
    }
    size_t split = len;
    for (size_t i = len; i > 0; i--) {
        if (bytes[i - 1] == ':') {
            split = i - 1;
            break;
        }
    }
    const char *digits = bytes;
    size_t ndigits = len;
    if (split < len) {
        if (split + 1 >= path_cap) {
            return 0; /* a path this long names no module the program has. */
        }
        memcpy(out_path, bytes, split);
        out_path[split] = '\0';
        digits = bytes + split + 1;
        ndigits = len - split - 1;
    }
    if (ndigits == 0) {
        return 0;
    }
    uint64_t line = 0;
    for (size_t i = 0; i < ndigits; i++) {
        if (digits[i] < '0' || digits[i] > '9') {
            return 0;
        }
        line = line * 10u + (uint64_t)(digits[i] - '0');
        if (line > UINT32_MAX) {
            return 0; /* no source file has this many lines. */
        }
    }
    return line == 0 ? 0 : (uint32_t)line;
}

int64_t
velo_debuglang_break_set_bytes(const char *bytes, size_t len)
{
    char path[VELO_DEBUGLANG_BREAK_PATH_MAX];
    uint32_t line = break_spec_parse(bytes, len, path, sizeof path);
    if (line == 0) {
        return -6;
    }
    uint32_t resolved = 0;
    velo_lang_debug_break_t rc =
        SESSION_OR(VELO_LANG_DEBUG_BREAK_NO_SESSION,
                   break_at(path[0] != '\0' ? path : NULL, line, &resolved));
    return break_result(rc, resolved);
}

int64_t
velo_debuglang_break_set(struct velo_cgstr *spec)
{
    if (spec == NULL) {
        return -6;
    }
    return velo_debuglang_break_set_bytes(spec->velo__bytes,
                                          (size_t)spec->velo__len);
}

bool
velo_debuglang_break_clear_all(void)
{
    return SESSION_OR(true, break_clear_all());
}

int64_t
velo_debuglang_break_count(void)
{
    return (int64_t)SESSION_OR(0, break_count());
}

/* ---- D3-S2: enumeration + clear-while-stopped + interrupt ------------------
 * The str-returning break_path pair lives with the other str rows below (it
 * needs cgstr_copy); these int rows sit beside break_count. */

int64_t
velo_debuglang_break_line(int64_t index)
{
    if (index < 0 || (uint64_t)index > (uint64_t)SIZE_MAX) {
        return 0;
    }
    return (int64_t)SESSION_OR(0, break_line((size_t)index));
}

int64_t
velo_debuglang_break_clear_others(void)
{
    return (int64_t)SESSION_OR(0, break_clear_others());
}

int64_t
velo_debuglang_interrupt(void)
{
    velo_lang_debug_interrupt_t rc =
        SESSION_OR(VELO_LANG_DEBUG_INTERRUPT_NO_SESSION, interrupt());
    switch (rc) {
    case VELO_LANG_DEBUG_INTERRUPT_OK:
        return 0;
    case VELO_LANG_DEBUG_INTERRUPT_STOPPED:
        return 1;
    case VELO_LANG_DEBUG_INTERRUPT_PENDING:
        return 2;
    case VELO_LANG_DEBUG_INTERRUPT_NO_SESSION:
        return 3;
    case VELO_LANG_DEBUG_INTERRUPT_NO_MEMORY:
        return 4;
    }
    /* Unreachable: the switch is exhaustive, and leaving it so (rather than a
     * default) makes a new enumerator a compiler warning here. */
    return 4;
}

bool
velo_debuglang_stopped(void)
{
    return SESSION_OR(false, stopped(NULL));
}

/* The outstanding stop, or a zeroed event when there is none — which is what
 * makes every stop_* row below TOTAL without each re-testing `stopped`. */
static velo_lang_debug_stop_t
stop_event(void)
{
    velo_lang_debug_stop_t ev = {0};
    (void)SESSION_OR(false, stopped(&ev));
    return ev;
}

int64_t
velo_debuglang_stop_task_id(void)
{
    return (int64_t)stop_event().task_id;
}

int64_t
velo_debuglang_stop_line(void)
{
    return (int64_t)stop_event().line;
}

int64_t
velo_debuglang_stop_col(void)
{
    return (int64_t)stop_event().col;
}

int64_t
velo_debuglang_stop_nframes(void)
{
    return (int64_t)stop_event().nframes;
}

int64_t
velo_debuglang_stop_reason(void)
{
    return (int64_t)stop_event().reason;
}

int64_t
velo_debuglang_stop_path_len(void)
{
    const char *path = stop_event().path;
    return path == NULL ? 0 : (int64_t)strlen(path);
}

int64_t
velo_debuglang_stop_path_byte(int64_t i)
{
    const char *path = stop_event().path;
    if (path == NULL || i < 0) {
        return 0;
    }
    size_t len = strlen(path);
    if ((uint64_t)i >= (uint64_t)len) {
        return 0;
    }
    return (int64_t)(unsigned char)path[i];
}

int64_t
velo_debuglang_unpausable_hits(void)
{
    return (int64_t)SESSION_OR(0, unpausable_hits());
}

/* A velo `int` is signed 64-bit, so a frame or slot index arriving here may be
 * negative or vast. The vmdebug accessors take `int` and are total over it, so
 * clamping OUT OF int's range to a value they will reject is what keeps this
 * layer total too — a bare cast would wrap a huge index onto a valid frame. */
static int
frame_index(int64_t v)
{
    if (v < 0 || v > (int64_t)INT_MAX) {
        return -1;
    }
    return (int)v;
}

int64_t
velo_debuglang_frame_locals(int64_t frame)
{
    return (int64_t)SESSION_OR(0,
                               frame_locals(session_vm(), frame_index(frame)));
}

bool
velo_debuglang_local_defined(int64_t frame, int64_t index)
{
    return SESSION_OR(false, local_defined(session_vm(), frame_index(frame),
                                           frame_index(index)));
}

int64_t
velo_debuglang_local_kind(int64_t frame, int64_t index)
{
    return (int64_t)SESSION_OR(
        VELO_LANG_NONE,
        local_kind(session_vm(), frame_index(frame), frame_index(index)));
}

int64_t
velo_debuglang_local_int(int64_t frame, int64_t index)
{
    return SESSION_OR(
        0, local_int(session_vm(), frame_index(frame), frame_index(index)));
}

double
velo_debuglang_local_float(int64_t frame, int64_t index)
{
    return SESSION_OR(
        0.0, local_float(session_vm(), frame_index(frame), frame_index(index)));
}

bool
velo_debuglang_local_bool(int64_t frame, int64_t index)
{
    return SESSION_OR(false, local_bool(session_vm(), frame_index(frame),
                                        frame_index(index)));
}

int64_t
velo_debuglang_local_name_len(int64_t frame, int64_t index)
{
    uint32_t len = 0;
    const char *name =
        SESSION_OR(NULL, local_name(session_vm(), frame_index(frame),
                                    frame_index(index), &len));
    return name == NULL ? 0 : (int64_t)len;
}

int64_t
velo_debuglang_local_name_byte(int64_t frame, int64_t index, int64_t i)
{
    uint32_t len = 0;
    const char *name =
        SESSION_OR(NULL, local_name(session_vm(), frame_index(frame),
                                    frame_index(index), &len));
    if (name == NULL || i < 0 || (uint64_t)i >= (uint64_t)len) {
        return 0;
    }
    return (int64_t)(unsigned char)name[i];
}

int64_t
velo_debuglang_local_str_len(int64_t frame, int64_t index)
{
    /* The FULL length, which may exceed what _byte can read: the caller needs
     * the truth to say "truncated", and passing a NULL buffer asks for the
     * length alone (velo/lang/vmdebug.h). */
    return (int64_t)SESSION_OR(0, local_str(session_vm(), frame_index(frame),
                                            frame_index(index), NULL, 0));
}

int64_t
velo_debuglang_local_str_byte(int64_t frame, int64_t index, int64_t i)
{
    if (i < 0 || i >= VELO_DEBUGLANG_STR_MAX) {
        return 0;
    }
    /* RE-COPIED PER BYTE, deliberately. A latch keyed on (frame, index) would
     * be O(n) instead of O(n * cap) — but it would also have to be invalidated
     * on every resume, every step and every new stop, and a stale latch here
     * would report the PREVIOUS stop's value under the current stop's name.
     * The cap is 512 bytes and this runs only while a human is reading, so the
     * stateless spelling is bought for nothing. */
    char buf[VELO_DEBUGLANG_STR_MAX + 1];
    size_t full = SESSION_OR(0, local_str(session_vm(), frame_index(frame),
                                          frame_index(index), buf, sizeof buf));
    size_t copied = full < sizeof buf ? full : sizeof buf - 1;
    if ((uint64_t)i >= (uint64_t)copied) {
        return 0;
    }
    return (int64_t)(unsigned char)buf[i];
}

int64_t
velo_debuglang_local_str_cap(void)
{
    return (int64_t)VELO_DEBUGLANG_STR_MAX;
}

/* ---- which function each frame is, and where (D2 slice 3) ---------------- */

/* THE C BACKEND'S `str`, MINTED IN THE CALLER'S ARENA — the root fix D2 slice 1
 * named (velo/lang/debuglang.h) and the reason a str-returning row's cname now
 * takes `velo__arena` at all.
 *
 * DEEP-COPIED rather than aliased, though both of this file's two callers hand
 * over bytes that outlive the run (a function name is a slice of the source; a
 * position row's path is borrowed with the chunk). Copying is what makes the
 * native answer OWN its bytes exactly as the VM's pooled copy does, so the two
 * representations have one ownership story instead of two that happen to agree
 * — and velo_cgstr_dup already appends the NUL and latches an arena OOM into
 * the empty string, which is the convention every other allocating helper
 * follows. The cost is a memcpy of a name, once per backtrace row. */
static velo_cgstr *
cgstr_copy(velo_arena_t *arena, const char *bytes, size_t len)
{
    velo_cgstr src = {bytes != NULL ? bytes : "",
                      bytes != NULL ? (int64_t)len : 0};
    return velo_cgstr_dup(arena, &src);
}

const char *
velo_debuglang_frame_name_bytes(int64_t frame, size_t *len)
{
    uint32_t n = 0;
    const char *name =
        SESSION_OR(NULL, frame_name(session_vm(), frame_index(frame), &n));
    *len = name != NULL ? (size_t)n : 0;
    return name;
}

velo_cgstr *
velo_debuglang_frame_name(velo_arena_t *velo__arena, int64_t frame)
{
    size_t len = 0;
    const char *bytes = velo_debuglang_frame_name_bytes(frame, &len);
    return cgstr_copy(velo__arena, bytes, len);
}

/* The position triple, read ONCE per row. A row that needs one field still asks
 * for all three because velo_chunk_position writes them together and touches
 * nothing on a miss — so the miss arm is the caller's zeroed locals, never a
 * fabricated position. */
static bool
frame_position(int64_t frame, uint32_t *line, uint32_t *col, const char **path)
{
    *line = 0;
    *col = 0;
    *path = NULL;
    return SESSION_OR(false, frame_position(session_vm(), frame_index(frame),
                                            line, col, path));
}

const char *
velo_debuglang_frame_path_bytes(int64_t frame, size_t *len)
{
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    *len = 0;
    if (!frame_position(frame, &line, &col, &path) || path == NULL) {
        /* A NULL path is the FILE BEING COMPILED, which is every frame of a
         * single-file program — the same "" velo_debuglang_stop_path_len
         * answers, and not an error. */
        return NULL;
    }
    *len = strlen(path);
    return path;
}

velo_cgstr *
velo_debuglang_frame_path(velo_arena_t *velo__arena, int64_t frame)
{
    size_t len = 0;
    const char *bytes = velo_debuglang_frame_path_bytes(frame, &len);
    return cgstr_copy(velo__arena, bytes, len);
}

/* D3-S2: the enumeration path row, a str exactly like frame_path — a borrowed,
 * bounded module-path slice, minted on both backends so neither aliases. */
const char *
velo_debuglang_break_path_bytes(int64_t index, size_t *len)
{
    *len = 0;
    if (index < 0 || (uint64_t)index > (uint64_t)SIZE_MAX) {
        return NULL;
    }
    return SESSION_OR(NULL, break_path((size_t)index, len));
}

velo_cgstr *
velo_debuglang_break_path(velo_arena_t *velo__arena, int64_t index)
{
    size_t len = 0;
    const char *bytes = velo_debuglang_break_path_bytes(index, &len);
    return cgstr_copy(velo__arena, bytes, len);
}

int64_t
velo_debuglang_frame_line(int64_t frame)
{
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    (void)frame_position(frame, &line, &col, &path);
    return (int64_t)line;
}

int64_t
velo_debuglang_frame_col(int64_t frame)
{
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    (void)frame_position(frame, &line, &col, &path);
    return (int64_t)col;
}

/* ---- what an Array/Tensor local contains (D2 slice 4) -------------------- */

/* THIS THREAD'S ARRAY LATCH, and the reason it is a latch at all is in the
 * header: nine columns about one object must not be nine walks. Thread-local
 * with the task cursor above and for the identical reason — the driver and the
 * `dbg` task it drives run on ONE thread, and a second dispatcher thread would
 * be inspecting its own stopped task.
 *
 * NO PER-REQUEST "is it valid" FLAG, because the empty DESCRIPTION already is
 * one: a zero count, a rank of 0, NaN in all three number columns and a dtype
 * that is not a format (array.h). Every column below is therefore total over
 * one state instead of over a state and a flag that could disagree with it.
 *
 * `tl_array_ready` beside it is a DIFFERENT thing and not that flag: it is the
 * one-shot INITIALISED bit the `cursor()` idiom above also needs, because a
 * zero-initialised thread-local aggregate is all zeros while the neutral
 * description is NaN in three columns. Every column reads it through
 * `array_latch()`, so it cannot be the column that disagrees. */
static VELO_THREAD_LOCAL velo_lang_array_stats_t tl_array;
static VELO_THREAD_LOCAL bool tl_array_ready;

/* EMPTY THE LATCH, so a refused request cannot leave the previous one's
 * numbers where a column would read them as this one's — velo/debug.h's rule
 * for the task cursor, applied to the second latch in this file.
 *
 * IT IS ALSO THE INITIALISER, the `cursor()` idiom above with a reason of its
 * own: the empty description is NaN in three columns (array.h) and a
 * zero-initialised thread-local aggregate is all ZEROS, so a column read
 * before any request would answer 0.0 — a number — where the contract says
 * "there was no element to answer about". */
static void
array_latch_clear(void)
{
    velo_lang_array_stats_neutral(&tl_array);
    tl_array_ready = true;
}

void
velo_lang_array_stats_neutral(velo_lang_array_stats_t *out)
{
    /* From the bits: `<math.h>`'s NAN is not guaranteed to be a constant a
     * strict-C11 build accepts here, while this pattern is exact and total. */
    double nan_value = velo_dtype_f64_from_bits(UINT64_C(0x7ff8000000000000));
    out->count = 0;
    out->nan_count = 0;
    out->min = nan_value;
    out->max = nan_value;
    out->mean = nan_value;
    out->dtype = VELO_DTYPE_LIMIT;
    out->ndim = 0;
    for (uint8_t i = 0; i < VELO_TENSOR_MAX_RANK; i++) {
        out->shape[i] = 0;
    }
}

/* The latched description, initialised on first use. */
static const velo_lang_array_stats_t *
array_latch(void)
{
    if (!tl_array_ready) {
        array_latch_clear();
    }
    return &tl_array;
}

int64_t
velo_debuglang_array_request(int64_t frame, int64_t index)
{
    struct vm_state_s *vm = session_vm();
    int fr = frame_index(frame);
    int ix = frame_index(index);
    array_latch_clear();
    if (vm == NULL) {
        return 1; /* nothing is stopped, or no session is attached */
    }
    /* THE THREE REFUSALS, read from the rows a caller already has, in the
     * order the header fixes: an unset slot is BOTH unbound and not-an-Array,
     * and "not bound yet" is the more informative of the two true answers. */
    if (ix < 0 || ix >= SESSION_OR(0, frame_locals(vm, fr))) {
        return 2;
    }
    if (!SESSION_OR(false, local_defined(vm, fr, ix))) {
        return 3;
    }
    /* THE ACCESSOR WRITES THE NEUTRAL DESCRIPTION ON ITS OWN FALSE ARM
     * (velo/lang/vmdebug.h), so there is nothing to clear here: it is the same
     * neutral description array_latch_clear writes. Re-clearing
     * would be the one condition spelled twice. */
    if (!SESSION_OR(false, local_array_stats(vm, fr, ix, &tl_array))) {
        return 4;
    }
    return 0;
}

int64_t
velo_debuglang_array_count(void)
{
    return array_latch()->count;
}

int64_t
velo_debuglang_array_nan_count(void)
{
    return array_latch()->nan_count;
}

double
velo_debuglang_array_min(void)
{
    /* THE EMPTY LATCH ANSWERS ITSELF. Its neutral description is a zero count
     * with NaN statistics, so no column below needs a second "no latch" value
     * beside the one the walk already writes — "there was no element to answer
     * about" is one answer, not two. */
    return array_latch()->min;
}

double
velo_debuglang_array_max(void)
{
    return array_latch()->max;
}

double
velo_debuglang_array_mean(void)
{
    return array_latch()->mean;
}

int64_t
velo_debuglang_array_ndim(void)
{
    return (int64_t)array_latch()->ndim;
}

int64_t
velo_debuglang_array_dim(int64_t axis)
{
    const velo_lang_array_stats_t *st = array_latch();
    if (axis < 0 || axis >= (int64_t)st->ndim) {
        return 0;
    }
    return st->shape[axis];
}

const char *
velo_debuglang_array_dtype_bytes(size_t *len)
{
    /* velo_dtype_name is the ONE table (dtype.h), so a format cannot be
     * spelled one way in a diagnostic and another in the debugger. It answers
     * NULL for a reserved id, which no live array carries. */
    const char *name = velo_dtype_name(array_latch()->dtype);
    *len = name != NULL ? strlen(name) : 0;
    return name;
}

velo_cgstr *
velo_debuglang_array_dtype(velo_arena_t *velo__arena)
{
    size_t len = 0;
    const char *bytes = velo_debuglang_array_dtype_bytes(&len);
    return cgstr_copy(velo__arena, bytes, len);
}

/* WHAT THE LAST DISPATCHED LINE ASKED THE DRIVER FOR. Thread-local like this
 * file's cursor, and for the same reason: the driver and the `dbg` task it
 * drives run on ONE thread (the debuggee's), while a second dispatcher thread
 * would be running its own REPL over its own request. */
static VELO_THREAD_LOCAL velo_debuglang_repl_request_t tl_repl_request;

/* THE SELECTED FRAME, +1 — 0 means "none selected, take the innermost". Biased
 * so the zero-initialised thread-local carries the "unselected" state without a
 * second flag beside it on the same fact; the same +1 idiom the VM's own
 * `dbg_resume_at1` uses, for its reason. Thread-local with its siblings above:
 * the driver and the `dbg` task it drives run on ONE thread. */
static VELO_THREAD_LOCAL int64_t tl_repl_frame_p1;

/* LEAVE THE PROMPT AND LET THE DEBUGGEE RUN — the one act `continue` and all
 * three step verbs ask for (a step is a resume with a landing condition), so
 * the latch and the frame reset are spelled ONCE here rather than at four call
 * sites that could drift. The reset is gdb's rule: a new stop selects the
 * innermost frame, and a number chosen against the old stack must not survive
 * into one that may not have it.
 *
 * AN ACCEPTED `repl_quit` CLEARS IT TOO, from its own arm below — this
 * thread-local is process-lifetime and a driver's own state is not, so a
 * session ended at a stop would otherwise hand the NEXT session's first stop a
 * selection its user never made. Unreachable through `velo --debug` (one
 * session per process) and exactly reachable under the S6 shell arm, which is
 * the second driver this arrangement exists for. */
static void
repl_latch_continue(void)
{
    tl_repl_request = VELO_DEBUGLANG_REPL_CONTINUE;
    tl_repl_frame_p1 = 0;
}

bool
velo_debuglang_set_frame(int64_t n)
{
    velo_lang_debug_stop_t ev;
    if (!SESSION_OR(false, stopped(&ev)) || n < 0 || n >= (int64_t)ev.nframes) {
        return false;
    }
    tl_repl_frame_p1 = n + 1;
    return true;
}

int64_t
velo_debuglang_frame(void)
{
    velo_lang_debug_stop_t ev;
    if (!SESSION_OR(false, stopped(&ev))) {
        return -1;
    }
    /* The stored value is RE-BOUND against this stop's depth rather than
     * trusted. It cannot be stale — every way out of a stop clears it — but
     * this family's contract is that a row is TOTAL, and `frame()` must name a
     * frame index that the stop event itself admits.
     *
     * WHICH IS NOT THE SAME AS "the accessors can read it". The depth here is
     * the STOP EVENT's, while the frame accessors bound against the stopped
     * VM's, and those two can disagree: velo_lang_debug_stopped_vm answers NULL
     * for a cleared or recycled registry slot while the stop event still reads
     * true, and `bt` then prints `#k <unnamed> at line 0:0` for every frame.
     * Total, and honestly empty — the same posture slice 1's `frame_locals`
     * takes over the identical gap. */
    if (tl_repl_frame_p1 > 0 && tl_repl_frame_p1 <= (int64_t)ev.nframes) {
        return tl_repl_frame_p1 - 1;
    }
    return (int64_t)ev.nframes - 1;
}

int64_t
velo_debuglang_repl_continue(void)
{
    repl_latch_continue();
    velo_lang_debug_stop_t ev;
    if (!SESSION_OR(false, stopped(&ev))) {
        /* Nothing stopped: this is the FIRST prompt, before the program has
         * run. `continue` there means only "start it", which is the whole
         * reason the first prompt exists — it is where breakpoints are set. */
        return 0;
    }
    return SESSION_OR(false, resume(ev.task_id)) ? 1 : 0;
}

int64_t
velo_debuglang_repl_quit(void)
{
    /* THE POLICY ONLY. The kill itself is the driver's, from a task dispatch:
     * velo_task_signal routes through the caller's own scheduler id, and the
     * pre-run prompt runs before any scheduler is attached, so a kill issued
     * from a `dbg` line there would silently fail and the program would run
     * anyway (velo/lang/vmdebug.h carries the argument). */
    velo_lang_debug_quit_t rc =
        SESSION_OR(VELO_LANG_DEBUG_QUIT_NO_SESSION, quit_check());
    switch (rc) {
    case VELO_LANG_DEBUG_QUIT_OK:
        tl_repl_request = VELO_DEBUGLANG_REPL_QUIT;
        /* THIS ARM ONLY. An accepted quit is a way OUT of the stop, so it
         * clears the selected frame for the reason repl_latch_continue's
         * comment gives — but a REFUSED quit keeps the session, the stop and
         * therefore the selection. */
        tl_repl_frame_p1 = 0;
        return 0;
    case VELO_LANG_DEBUG_QUIT_SPAWNED_CHILD:
        /* REFUSED, and the latch is deliberately NOT set: the session goes on,
         * the prompt comes back, and the user resumes or continues instead. */
        return 1;
    case VELO_LANG_DEBUG_QUIT_NO_SESSION:
        return 2;
    }
    return 2;
}

/* THE ONE CORE THE THREE STEP ROWS SHARE (D2 slice 2). They differ by a single
 * enumerator, so spelling the mapping once is what keeps them from drifting —
 * the same reason velo/lang/debuglang.h gives for having three rows rather than
 * one row taking a kind number.
 *
 * THE TASK ID COMES FROM THE STOP EVENT, and a zeroed one is not special-cased
 * here: velo_lang_debug_step tests the session and then the stop itself, in
 * that order, so a detached session answers NO_SESSION and an un-stopped one
 * NOT_STOPPED without a second copy of either condition living in this file. */
static int64_t
repl_step(velo_lang_debug_step_kind_t kind)
{
    velo_lang_debug_stop_t ev = {0};
    (void)SESSION_OR(false, stopped(&ev));
    velo_lang_debug_step_t rc =
        SESSION_OR(VELO_LANG_DEBUG_STEP_NO_SESSION, step(ev.task_id, kind));
    switch (rc) {
    case VELO_LANG_DEBUG_STEP_OK:
        /* LATCHED ONLY HERE. A refusal must leave the prompt up — `step` at
         * the pre-run prompt is a question, not a request to start the
         * program — and it must leave the SELECTED FRAME alone too, which is
         * the same statement now that the two ride one helper. */
        repl_latch_continue();
        return 0;
    case VELO_LANG_DEBUG_STEP_NOT_STOPPED:
        return 1;
    case VELO_LANG_DEBUG_STEP_NO_SESSION:
        return 2;
    case VELO_LANG_DEBUG_STEP_NO_MEMORY:
        break;
    }
    return 3;
}

int64_t
velo_debuglang_repl_step_into(void)
{
    return repl_step(VELO_LANG_DEBUG_STEP_INTO);
}

int64_t
velo_debuglang_repl_step_over(void)
{
    return repl_step(VELO_LANG_DEBUG_STEP_OVER);
}

int64_t
velo_debuglang_repl_step_out(void)
{
    return repl_step(VELO_LANG_DEBUG_STEP_OUT);
}

velo_debuglang_repl_request_t
velo_debuglang_repl_take(void)
{
    velo_debuglang_repl_request_t req = tl_repl_request;
    tl_repl_request = VELO_DEBUGLANG_REPL_NONE;
    return req;
}

/* -------------------------------------------- which task stops (D2 slice 5)
 *
 * The `tasks` and `target <id>` verbs. Note what is NOT here: the enumeration
 * itself, which is D0 slice 1's cursor at the top of this file, reused with no
 * change at all — `tasks` is `tasks_request(sid)` and its columns. What the
 * cursor cannot supply is the SCHEDULER to ask, so that is the first row below.
 */

int64_t
velo_debuglang_debuggee_scheduler(void)
{
    return SESSION_OR(-1, debuggee_scheduler());
}

int64_t
velo_debuglang_targets_set(int64_t id)
{
    if (!SESSION_OR(false, attached())) {
        return 1;
    }
    /* A RANGE GUARD, DELIBERATELY NOT A LIVENESS ONE — and the first spelling
     * of this row DID check the registry, which was measured wrong twice over.
     *
     * A task is not a stable thing to name. DEC-D2-PROMPT (a) keeps the engine
     * running while the prompt is up, so a debuggee's other tasks are
     * dispatched BETWEEN typed lines: measured on a two-child fixture, `tasks`
     * listed ids 2 and 3 and the very next line's `target 2` found the registry
     * slot already cleared, because both children had run to completion in
     * between. A guard on liveness therefore refuses ids that were true one
     * line earlier.
     *
     * Worse, it refuses the one workflow this verb exists for. A spawned child
     * cannot be named before it exists, and the only moment at which a target
     * can be installed BEFORE the child reaches a breakpoint is the pre-run
     * prompt — where, by construction, no child is registered. Ids are assigned
     * in order and are stable for a given program, so "run it once to read the
     * ids, then target one from the pre-run prompt" is the honest loop, and a
     * liveness check is exactly what would break it.
     *
     * What IS refused is an id no task can ever have. 0 in particular: it is
     * what every UNREGISTERED task reads, so installing it as a target would
     * match all of them at once — the same hazard velo_lang_debug_is_target's
     * own "never id 0" guard closes for the default set.
     *
     * The cost is that a target naming nothing is silent, which is the failure
     * `docs/debugger-repl.md` §7 S1 deviation 12 recorded. It is answered by
     * SHOWING the set rather than by refusing: `target` reports it, and `tasks`
     * marks which LIVE tasks are in it (velo_debuglang_targets_has). */
    if (id <= 0 || id >= (int64_t)VELO_CONFIG_MAX_TASKS) {
        return 2;
    }
    uint64_t one = (uint64_t)id;
    if (!SESSION_OR(false, targets_set(&one, 1))) {
        /* Unreachable with n 1 (the only refusal is n above the cap), and
         * answered rather than dropped, because every other row here is
         * total. */
        return 2;
    }
    return 0;
}

int64_t
velo_debuglang_targets_default(void)
{
    if (!SESSION_OR(false, attached())) {
        return 1;
    }
    (void)SESSION_OR(false, targets_set(NULL, 0));
    return 0;
}

int64_t
velo_debuglang_targets_count(void)
{
    return (int64_t)SESSION_OR(0, targets_count());
}

int64_t
velo_debuglang_targets_id(int64_t index)
{
    if (index < 0) {
        return 0;
    }
    return (int64_t)SESSION_OR(0, target_id((size_t)index));
}

bool
velo_debuglang_targets_has(int64_t id)
{
    if (id < 0) {
        return false;
    }
    return SESSION_OR(false, is_target((uint64_t)id));
}
