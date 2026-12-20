/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file debuglang.h
 * @brief The `debug` stdlib module's C core: ONE latched task cursor per
 *        thread, called by BOTH backends (D0 slice 1).
 *
 * The language half of @ref velo/debug.h. The core surface there is an
 * explicit cursor the caller owns; a velo native cannot own one — it has no
 * receiver and cannot return an array of structs — so the binding keeps ONE
 * cursor per thread and the natives index it. That is the "latched record
 * buffer plus an index accessor per column" `docs/modules.md` predicted a velo
 * `ps` would need, and it is the same idiom D0's later slices use for a
 * stopped frame's locals (DEC-D0-VALUE (b)).
 *
 * EVERY FUNCTION HERE IS SHAPED LIKE ITS ROW'S velo TYPES, because it is a
 * `@native` row's C symbol: the code generator emits a DIRECT CALL to it while
 * the VM reaches the identical function through the row's `fn`. One C core, two
 * representations — which is the only arrangement in which the two backends
 * cannot drift, and equally the reason a codegen-parity case cannot catch a
 * wrong answer HERE (the bits-module lesson, `docs/lang/README.md`). The pins
 * are behavioural: a controlled task set with an ABSOLUTE expectation.
 *
 * The slice-1 cursor is `int64_t` throughout. D2 slice 1's REPL surface adds
 * `bool` and `double` returns (velo `bool` / `float`, whose C spellings the
 * emitted code shares) and ONE `str` argument, which is the one place where a
 * row needs TWO C symbols: a `str` differs by backend — the VM holds a
 * `struct velo_lang_string *`, the emitted C a `velo_cgstr *` — so the row's
 * `cname` names the cgstr form and the VM's `fn` unwraps its own and calls the
 * bytes+len core. That is exactly `velo/lang/pathlang.h`'s arrangement, for its
 * reason.
 *
 * A `str`-RETURNING ROW TAKES THE ARENA FIRST — the root fix D2 slice 1 named
 * and slice 3 did. Until it landed a `@native` row's C function received only
 * the user arguments (`codegen.c`'s call emitter routed a native call through
 * the extern convention), so a `str`-returning one could hand back only storage
 * it owned itself: a static, or a per-thread buffer the next call clobbers.
 * The VM's arm returns an immutable pooled copy, so the two backends would have
 * ALIASED DIFFERENTLY — `a = name(0); b = name(1);` leaving `a == b` natively
 * and distinct on the VM, the backend-divergence class this project pays most
 * for. The emitter now pushes `velo__arena` for exactly the
 * `VELO_NAT_RET_STR` rows (the same thing it already did for a str-returning
 * `@extern` WRAPPER), so such a row MINTS its answer on both sides and neither
 * aliases anything. Two C symbols per row, as the one `str` ARGUMENT already
 * needs: the `cname` takes the arena and returns a `velo_cgstr *`, and the VM's
 * `fn` copies what the `_bytes` twin hands it into its own pool.
 *
 * THE BYTE-AT-A-TIME ROWS BELOW ARE NOT LEGACY. `local_name_*` and
 * `local_str_*` stay a `*_len` / `*_byte` pair because a string LOCAL lives in
 * the paused task's pool and is CAPPED for display (@ref
 * VELO_DEBUGLANG_STR_MAX): the pair is what lets the caller say "truncated"
 * with the true length, which a single `str` return cannot. The frame rows have
 * neither property — a function name and a module path are borrowed text of
 * bounded length — so they are ordinary `str` rows.
 *
 * THE CURSOR IS PER-THREAD, NOT GLOBAL, and it is a fixed-size array rather
 * than an allocation. Per-thread because the report protocol is own-thread by
 * construction and two dispatcher threads may each be running a command;
 * fixed-size because a lazily-allocated thread-local has no portable
 * destructor in C11, so its buffer would be lost when the thread exited —
 * a leak, and one LSan reports. The cost is
 * @ref VELO_DEBUG_REPORT_CAP records of thread-local storage (1.5 KiB) on
 * every thread that links `velo_lang`, paid whether or not it enumerates.
 * That is the honest trade for having nothing to free.
 *
 * THREAD-LOCAL SLOTS LIVE IN A COMPILED UNIT here for the reason
 * velo/lang/print_stream.h records: a generated module is its own translation
 * unit (and may be a dlopen'd plugin), so a header-side `static
 * VELO_THREAD_LOCAL` would give it a private copy of the latch and the request
 * a caller made would be invisible to the accessors it then called.
 */
#ifndef VELO_LANG_DEBUGLANG_H
#define VELO_LANG_DEBUGLANG_H

#include <stdbool.h> /* bool: the predicate rows' return */
#include <stddef.h>  /* size_t: the bytes+len cores of the str rows */
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a str-returning row's first argument */

/**
 * @brief `debug.tasks_request(sched_id)` — enumerate one scheduler's tasks
 *        into this thread's latch.
 *
 * @param sched_id The scheduler to ask. A negative or oversized id is refused
 *                 the same way an unknown one is.
 * @return The number of rows latched (>= 0), or -1 if the scheduler did not
 *         answer — which covers every false arm of the report protocol at
 *         once: no such scheduler, driverless, another requester holding the
 *         slot, or the deadline expiring. A caller that must tell "absent"
 *         from "wedged" asks @ref velo_debuglang_scheduler_ready_count first,
 *         which is precisely what `ps` does to skip an empty id silently and
 *         NAME a wedged one.
 *
 * A false answer EMPTIES the latch, so the accessors below cannot serve the
 * previous request's rows as this one's.
 */
int64_t velo_debuglang_tasks_request(int64_t sched_id);

/** @brief `debug.tasks_truncated()` — tasks the last answer could not fit. */
int64_t velo_debuglang_tasks_truncated(void);

/** @brief `debug.tasks_id(i)` — row @p index's REGISTRY INDEX, the id `kill`
 *  and `proc` accept (see @ref velo_debug_tasks_id). 0 out of range. */
int64_t velo_debuglang_tasks_id(int64_t index);

/** @brief `debug.tasks_state(i)` — a @ref velo_task_report_state_t value. */
int64_t velo_debuglang_tasks_state(int64_t index);

/** @brief `debug.tasks_cpu_ns(i)` — accumulated on-CPU nanoseconds. */
int64_t velo_debuglang_tasks_cpu_ns(int64_t index);

/** @brief `debug.tasks_memory_bytes(i)` — bytes held on its Domain budget. */
int64_t velo_debuglang_tasks_memory_bytes(int64_t index);

/** @brief `debug.tasks_type(i)` — the task-type byte. */
int64_t velo_debuglang_tasks_type(int64_t index);

/** @brief `debug.tasks_priority(i)` — the DECODED scheduling band, i.e. a
 *  `velo.core.TaskPriority` member's value. */
int64_t velo_debuglang_tasks_priority(int64_t index);

/** @brief `debug.tasks_overruns(i)` — the saturating slice-overrun count. */
int64_t velo_debuglang_tasks_overruns(int64_t index);

/** @brief `debug.tasks_capacity()` — rows one request can latch
 *  (@ref VELO_DEBUG_REPORT_CAP). */
int64_t velo_debuglang_tasks_capacity(void);

/** @brief `debug.tasks_timeout_ms()` — the deadline
 *  @ref velo_debuglang_tasks_request waits (@ref VELO_DEBUG_REPORT_TIMEOUT_MS).
 */
int64_t velo_debuglang_tasks_timeout_ms(void);

/** @brief `debug.unanswered_shown()` — how many unanswered schedulers a report
 *  NAMES before the rest are counted (@ref VELO_DEBUG_UNANSWERED_SHOWN). */
int64_t velo_debuglang_unanswered_shown(void);

/** @brief `debug.scheduler_ready_count(sid)` — that scheduler's ready-queue
 *  depth, or -1 if there is no such scheduler (an absent id and an idle one
 *  are different things; see @ref velo_debug_scheduler_ready_count). */
int64_t velo_debuglang_scheduler_ready_count(int64_t sched_id);

/** @brief `debug.num_schedulers()` — how many schedulers the dispatcher told
 *  this command about (@ref velo/lang/command_ctx.h). 0 outside a command. */
int64_t velo_debuglang_num_schedulers(void);

struct velo_cgstr;

/** @brief `debug.connect_blocking(host, port)` — one TCP connect that BLOCKS
 *  the calling thread, closed at once: a true result says the peer answered.
 *  @p port is decimal text. For a shell command's synchronous handler, which
 *  has no engine to park on; everything else uses the parking `connect`. */
bool velo_debuglang_connect_blocking(struct velo_cgstr *host,
                                     struct velo_cgstr *port);

/** @brief The bytes+len core of @ref velo_debuglang_connect_blocking. */
bool velo_debuglang_connect_blocking_bytes(const char *host, size_t host_len,
                                           const char *port, size_t port_len);

/** @brief `debug.uptime_ns()` — nanoseconds since this generation's epoch
 *  (the `uptime` command; the epoch itself: see
 *  @ref velo_engine_uptime_ns), from @ref velo_debug_uptime_ns. Monotonic on
 *  BOTH backends, including a natively compiled program, which never calls
 *  `velo_init`. */
int64_t velo_debuglang_uptime_ns(void);

/* ---------------------------------------------------------------------------
 * THE DEBUG REPL's SURFACE (D2 slice 1, `docs/debugger-repl.md` §7).
 *
 * Every row below is an ordinary `@native` over the PROCESS-GLOBAL SESSION
 * (`velo/lang/vmdebug.h`), which is DEC-D2-BINDING (c): both backends call the
 * identical C, so a disagreement between them is not expressible. The fence D0
 * slices 2-4 held was keyed on the wrong axis — what is VM-only is the
 * DEBUGGEE, not the debugger, and no row here asks about a backend.
 *
 * A ROW IS TOTAL. Every accessor answers a neutral value (0 / false / -1 where
 * that is a documented "no") for a detached session, for no outstanding stop,
 * and for an out-of-range frame, slot or byte index — so `modules/dbg/dbg.velo`
 * may pass a number it read a moment ago without re-checking it, exactly as
 * `velo/lang/vmdebug.h`'s own frame accessors promise.
 * ------------------------------------------------------------------------ */

/** @brief The C backend's `str` (see the file comment's two-representations
 *  note). Only ever a POINTER here, so a forward declaration suffices —
 *  including `cgobj.h` would drag the arena-backed codegen runtime into
 *  `native.c`, which is VM-side and calls none of it. */
struct velo_cgstr;

/** @brief `debug.attached()` — is a debug session attached to this process? */
bool velo_debuglang_attached(void);

/**
 * @brief `debug.break_set(spec)` — set a breakpoint on the ARMED program.
 *
 * ONE `str` ARGUMENT, NOT `(path, line)`, and that is a registry constraint
 * rather than a taste: @ref velo_lang_native_t carries ONE `arg_kind` for the
 * whole row and the checker applies it to every parameter, so a mixed
 * `(str, int)` signature is not expressible today. Taking the verb's own
 * spelling as one string is the honest shape that falls out of it — and it
 * keeps the parse in ONE place for both backends.
 *
 * @param spec `"<line>"`, or `"<path>:<line>"` to name a module. Surrounding
 *             blanks are ignored. A path of `""` means "any user module"
 *             (not a standard-library one, the prelude included; name
 *             `<prelude>` or `<base64>` to reach it), which is what a
 *             single-file program wants, and one longer than
 *             @ref VELO_DEBUGLANG_BREAK_PATH_MAX names no module a program
 *             has.
 * @return the line actually resolved to (`>= 1`, and `>=` the requested one —
 *         the standard "breakpoint moved to line N" behaviour), or a negative
 *         code: -1 no code at or after that line, -2 the line is in a body that
 *         cannot suspend (a generator or a dunder), -3 the breakpoint table is
 *         full, -4 that site already holds a breakpoint, -5 no session is
 *         attached, -6 the spec is not a line (or a path and a line).
 */
int64_t velo_debuglang_break_set(struct velo_cgstr *spec);

/** @brief How long a module path in a break spec may be. ITS OWN CONSTANT, not
 *  the display cap below: one number with two unrelated jobs means tuning how
 *  much of a string LOCAL is shown silently moves how long a PATH may be. */
#define VELO_DEBUGLANG_BREAK_PATH_MAX 512

/** @brief The VM's arm of @ref velo_debuglang_break_set: the same core over a
 *  bytes+length `str`, which is what the VM's pool holds. Neither string form
 *  is NUL-terminated, so this takes the length rather than calling `strlen`. */
int64_t velo_debuglang_break_set_bytes(const char *bytes, size_t len);

/** @brief `debug.break_clear_all()` — forget every breakpoint. False, changing
 *  nothing, while a task is STOPPED (resume first; see
 *  @ref velo_lang_debug_break_clear_all for why un-patching under a paused task
 *  would swallow its next stop). */
bool velo_debuglang_break_clear_all(void);

/** @brief `debug.break_count()` — how many breakpoints are installed. */
int64_t velo_debuglang_break_count(void);

/* ---- D3-S2: the breakpoint surface DAP's replace-set needs -----------------
 *
 * `setBreakpoints` replaces a source's whole breakpoint set at any time,
 * stopped included. To build that on the core a handler needs to READ the
 * current set (enumeration) and to CLEAR while stopped without touching the
 * paused task's own active site. See `docs/dap-design.md` DEC-D3-BREAKPOINTS
 * and `velo/lang/vmdebug.h` for the S2-hazard boundary this rests on. */

/** @brief `debug.break_line(i)` — the 1-based source line of installed
 *  breakpoint @p index, 0-based dense over @ref velo_debuglang_break_count; 0
 *  out of range. */
int64_t velo_debuglang_break_line(int64_t index);

/** @brief `debug.break_path(i)` — the module path of installed breakpoint
 *  @p index, or `""` for the FILE BEING COMPILED (a single-file program's every
 *  breakpoint) and out of range. An ordinary `str` row, like `frame_path`. */
struct velo_cgstr *velo_debuglang_break_path(velo_arena_t *velo__arena,
                                             int64_t index);

/** @brief The VM's arm of @ref velo_debuglang_break_path: the borrowed path and
 *  its length, copied into the VM's pool. NULL (and @p len 0) where the row
 *  answers `""`. @p len must not be NULL. */
const char *velo_debuglang_break_path_bytes(int64_t index, size_t *len);

/** @brief `debug.break_clear_others()` — clear every breakpoint EXCEPT the
 *  stopped task's own active site, returning how many remain (0 or 1).
 *
 *  Unlike @ref velo_debuglang_break_clear_all it NEVER refuses: the S2 hazard
 * is the single site a paused task resumes through, and this leaves exactly
 * that one patched while clearing all the rest — so DAP's replace-while-stopped
 * can proceed. With nothing stopped it clears everything and returns 0. See
 *  @ref velo_lang_debug_break_clear_others for the boundary argument. */
int64_t velo_debuglang_break_clear_others(void);

/**
 * @brief `debug.interrupt()` — stop the running debuggee at its next statement
 *        (the DAP `pause`).
 *
 * The step machinery's patch-all with no depth filter, armed from a running
 * state; the stop it produces has reason 2 (@ref velo_debuglang_stop_reason).
 * Honours the swallowed-stop rules — it only PATCHES sites, never un-patches —
 * so it is safe to arm while the target runs. NO ID: a v1 session controls one
 * target, so a pause stops the debuggee (the DAP layer answers `success:false`
 * for a non-target thread before ever calling this — DEC-D3-THREADS).
 *
 * @return 0 armed; 1 a task is already stopped (no-op — resume or step
 * instead); 2 a pause is already outstanding (no-op); 3 no session; 4 the
 *         statement sites could not be armed.
 */
int64_t velo_debuglang_interrupt(void);

/** @brief `debug.stopped()` — is a task paused at a breakpoint or a step? */
bool velo_debuglang_stopped(void);

/** @brief `debug.stop_task_id()` — the stopped task's REGISTRY INDEX, the id
 *  `kill`/`proc` accept. 0 when nothing is stopped. */
int64_t velo_debuglang_stop_task_id(void);

/** @brief `debug.stop_line()` — 1-based source line of the stopped statement,
 *  or 0. */
int64_t velo_debuglang_stop_line(void);

/** @brief `debug.stop_col()` — 1-based source column, or 0. */
int64_t velo_debuglang_stop_col(void);

/** @brief `debug.stop_nframes()` — call depth at the stop (1 = the entry
 *  task's own body), or 0. */
int64_t velo_debuglang_stop_nframes(void);

/** @brief `debug.stop_reason()` — 0 = a breakpoint, 1 = a step landed here,
 *  2 = an interrupt (DAP pause) landed here (@ref
 *  velo_lang_debug_stop_reason_t). 0 when nothing is stopped, which a caller
 *  tells apart with @ref velo_debuglang_stopped. */
int64_t velo_debuglang_stop_reason(void);

/** @brief `debug.stop_path_len()` — bytes in the stopped module's path, or 0.
 *  0 is also the answer for the FILE BEING COMPILED, whose path the stop event
 *  reports as NULL — a single-file program's every stop. */
int64_t velo_debuglang_stop_path_len(void);

/** @brief `debug.stop_path_byte(i)` — byte @p i of that path, or 0 out of
 *  range. Read a byte at a time because no row here returns a `str`; see the
 *  file comment. */
int64_t velo_debuglang_stop_path_byte(int64_t i);

/** @brief `debug.unpausable_hits()` — breakpoints reached where nothing could
 *  stop (a no-park context, or another task already stopped). The only thing
 *  that tells "your breakpoint was reached somewhere it cannot pause" from
 *  "your line never ran". */
int64_t velo_debuglang_unpausable_hits(void);

/** @brief `debug.frame_locals(frame)` — how many local slots frame @p frame of
 *  the STOPPED task has, temporaries included. 0 when nothing is stopped.
 *  FRAME INDEXING IS 0-BASED FROM THE ENTRY BODY, so the innermost frame — the
 *  one the task stopped in — is `stop_nframes() - 1`. */
int64_t velo_debuglang_frame_locals(int64_t frame);

/** @brief `debug.local_defined(frame, index)` — has the slot been bound yet at
 *  the frame's position? False for an unreached binding AND for a slot that
 *  does not exist; ask @ref velo_debuglang_frame_locals for the difference. */
bool velo_debuglang_local_defined(int64_t frame, int64_t index);

/** @brief `debug.local_kind(frame, index)` — the RUNTIME tag
 *  (@ref velo_lang_value_kind_t); `VELO_LANG_NONE` (0) for an unset slot. */
int64_t velo_debuglang_local_kind(int64_t frame, int64_t index);

/** @brief `debug.local_int(frame, index)` — the slot as an int; 0 unless its
 *  kind is an int. */
int64_t velo_debuglang_local_int(int64_t frame, int64_t index);

/** @brief `debug.local_float(frame, index)` — the slot as a float; 0 unless
 *  its kind is a float. */
double velo_debuglang_local_float(int64_t frame, int64_t index);

/** @brief `debug.local_bool(frame, index)` — the slot as a bool; false unless
 *  its kind is a bool. */
bool velo_debuglang_local_bool(int64_t frame, int64_t index);

/** @brief `debug.local_name_len(frame, index)` — bytes in the slot's SOURCE
 *  NAME, or 0 for a compiler temporary (a `match` subject, a comprehension
 *  collector) and for a slot that does not exist. */
int64_t velo_debuglang_local_name_len(int64_t frame, int64_t index);

/** @brief `debug.local_name_byte(frame, index, i)` — byte @p i of that name, or
 *  0 out of range. The name is a slice of the program's source text, which
 *  outlives the run, so this indexes it in place. */
int64_t velo_debuglang_local_name_byte(int64_t frame, int64_t index, int64_t i);

/** @brief `debug.local_str_len(frame, index)` — the slot's FULL string length
 *  in bytes, or 0 when it is not a string. May exceed what
 *  @ref velo_debuglang_local_str_byte can read (see @ref
 *  VELO_DEBUGLANG_STR_MAX), which is how a caller knows to say "truncated". */
int64_t velo_debuglang_local_str_len(int64_t frame, int64_t index);

/** @brief `debug.local_str_byte(frame, index, i)` — byte @p i of that string,
 *  or 0 out of range or past @ref VELO_DEBUGLANG_STR_MAX. STATELESS: the bytes
 *  are re-copied out of the paused task's pool on every call, which keeps the
 *  row total with no latch to invalidate. */
int64_t velo_debuglang_local_str_byte(int64_t frame, int64_t index, int64_t i);

/** @brief How many bytes of a string local @ref velo_debuglang_local_str_byte
 *  will read. A debugger shows a value, it does not dump a corpus; the length
 *  row still reports the truth so the display can say it truncated. */
#define VELO_DEBUGLANG_STR_MAX 512

/** @brief `debug.local_str_cap()` — @ref VELO_DEBUGLANG_STR_MAX, so a velo
 *  caller reads the bound rather than carrying a second copy of it. The same
 *  ONE-HOME arrangement `tasks_capacity` / `tasks_timeout_ms` have, and for
 *  the same reason: a number spelled in both languages drifts. */
int64_t velo_debuglang_local_str_cap(void);

/* ---- WHICH FUNCTION EACH FRAME IS, AND WHERE (D2 slice 3) ------------------
 *
 * The `bt` / `frame <n>` surface, over @ref velo_lang_debug_frame_name and
 * @ref velo_lang_debug_frame_position — DEC-D2-FRAMES (a), which pulled those
 * two accessors forward from D3 because `stackTrace` is the DAP SPELLING and
 * the datum is the one a backtrace needs.
 *
 * FRAME INDEXING IS THE FAMILY's, unchanged: 0-based from the ENTRY BODY, so
 * frame 0 is the outermost and `stop_nframes() - 1` the innermost. ONE
 * convention across every verb — `locals 0` and `frame 0` name the same frame,
 * and `bt` prints them in that order. */

/** @brief `debug.frame_name(frame)` — the source name of the function that
 *  frame is running, or `""` for a frame the program table cannot name (see
 *  @ref velo_lang_debug_frame_name) and for one that does not exist. A method
 *  reports its BARE name, a static method `P.make`. */
struct velo_cgstr *velo_debuglang_frame_name(velo_arena_t *velo__arena,
                                             int64_t frame);

/** @brief The VM's arm of @ref velo_debuglang_frame_name: the borrowed name
 *  slice and its length, which the caller copies into its own string pool.
 *  NULL (and @p len 0) where the row answers `""`. @p len must not be NULL. */
const char *velo_debuglang_frame_name_bytes(int64_t frame, size_t *len);

/** @brief `debug.frame_path(frame)` — the module path that frame's current
 *  position is in, or `""`. `""` is also what the FILE BEING COMPILED reports
 *  (its path is NULL in the position table), i.e. every frame of a single-file
 *  program — exactly as @ref velo_debuglang_stop_path_len already answers. */
struct velo_cgstr *velo_debuglang_frame_path(velo_arena_t *velo__arena,
                                             int64_t frame);

/** @brief The VM's arm of @ref velo_debuglang_frame_path. @p len must not be
 *  NULL. */
const char *velo_debuglang_frame_path_bytes(int64_t frame, size_t *len);

/** @brief `debug.frame_line(frame)` — 1-based source line the frame is at, or
 *  0 when there is no such frame or its chunk carries no position for it. An
 *  OUTER frame reports the line of its CALL, not of the statement after it
 *  (@ref velo_lang_debug_frame_position carries why). */
int64_t velo_debuglang_frame_line(int64_t frame);

/** @brief `debug.frame_col(frame)` — 1-based source column, or 0. The pair of
 *  @ref velo_debuglang_frame_line, so a backtrace row reads in the same
 *  `path:line:col` shape `where` already prints. */
int64_t velo_debuglang_frame_col(int64_t frame);

/* ---- WHAT AN Array/Tensor LOCAL CONTAINS (D2 slice 4) ----------------------
 *
 * The `inspect <name>` surface, over @ref velo_lang_debug_local_array_stats —
 * DEC-D2-STATS (a): `count`, `min`, `max`, `mean`, `nan_count`, beside the
 * dtype and the shape that say what was reduced.
 *
 * A LATCH AND A COLUMN PER ACCESSOR, which is this file's own idiom (the
 * slice-1 task cursor, and `docs/modules.md`'s prediction for a velo `ps`) and
 * not a convenience here: a velo native has no receiver and cannot return a
 * struct, so nine answers about ONE object have to be nine calls — and nine
 * INDEPENDENT walks would be nine chances for a `min` and a `max` to describe
 * different objects, on top of being O(9n). @ref velo_debuglang_array_request
 * walks once and the columns read what it left.
 *
 * THE ONE STATEFUL FAMILY IN THE REPL SURFACE, and the exception is worth
 * naming because `local_str_byte` deliberately went the other way (it re-copies
 * per byte rather than latching, so there is nothing to invalidate). The
 * difference is cost: a string local is capped at 512 bytes, while an array is
 * unbounded, and re-walking a million elements for each of five columns is not
 * a trade a debugger should make. The latch is made safe the same way the task
 * cursor is — a REFUSED request EMPTIES it, so a column can never serve the
 * previous request's numbers as this one's — and by being read only between a
 * request and the next line, which a REPL's fresh-task-per-line shape enforces.
 * ------------------------------------------------------------------------ */

/**
 * @brief `debug.array_request(frame, index)` — walk slot @p index of frame
 *        @p frame ONCE and latch what it found, for the columns below.
 *
 * @return 0 latched; 1 nothing is stopped (or no session is attached); 2 there
 *         is no such slot in that frame; 3 the slot's binding has not been
 *         reached at the frame's position; 4 the slot holds something that is
 *         not an `Array`/`Tensor`. Every non-zero answer EMPTIES the latch.
 *
 * THE REFUSALS ARE CLASSIFIED HERE, NOT IN velo, and that is the same argument
 * `modules/dbg/dbg.velo`'s value renderer makes for not naming the whole value
 * enum: telling "not an Array" from "not bound yet" in velo would mean forking
 * @c VELO_LANG_ARRAY's number into the module as a magic constant. The three
 * conditions are read from the rows a caller already has
 * (@ref velo_debuglang_frame_locals, @ref velo_debuglang_local_defined,
 * @ref velo_debuglang_local_kind), so nothing new is being decided — only
 * named, in the language where the numbers live.
 *
 * ORDER MATTERS BETWEEN 3 AND 4: an unset slot reads as `None`, so it is
 * "not an Array" too. It is reported as UNBOUND because that is the more
 * informative of two true answers — the same reason
 * @ref velo_lang_debug_local_defined exists at all.
 */
int64_t velo_debuglang_array_request(int64_t frame, int64_t index);

/** @brief `debug.array_count()` — elements the latched view spans; 0 with no
 *  latch. */
int64_t velo_debuglang_array_count(void);

/** @brief `debug.array_nan_count()` — NaN elements, ALWAYS 0 for an
 *  integer-class dtype (a statement about the format, not the data). */
int64_t velo_debuglang_array_nan_count(void);

/** @brief `debug.array_min()` — the smallest NON-NaN element; NaN when every
 *  element is one, and NaN with no latch. See @ref velo_lang_array_stats_t for
 *  why NaNs are excluded here and counted beside instead. */
double velo_debuglang_array_min(void);

/** @brief `debug.array_max()` — the largest non-NaN element; NaN when there is
 *  none. */
double velo_debuglang_array_max(void);

/** @brief `debug.array_mean()` — the arithmetic mean of the non-NaN elements;
 *  NaN when there is none. */
double velo_debuglang_array_mean(void);

/** @brief `debug.array_ndim()` — the latched array's rank; 0 with no latch. */
int64_t velo_debuglang_array_ndim(void);

/** @brief `debug.array_dim(axis)` — extent of @p axis; 0 out of range. The
 *  shape is the OBJECT's, so a view reports its own and a dynamic
 *  `Array[F32]` reports the length it actually has. */
int64_t velo_debuglang_array_dim(int64_t axis);

/** @brief `debug.array_dtype()` — the element format's surface spelling
 *  ("F32", "BF16", …), or `""` with no latch. An ordinary `str` row: the name
 *  is a static string of bounded length, so it has neither of the two
 *  properties that keep `local_str_*` a byte pair. */
struct velo_cgstr *velo_debuglang_array_dtype(velo_arena_t *velo__arena);

/** @brief The VM's arm of @ref velo_debuglang_array_dtype: the borrowed name
 *  and its length, which the caller copies into its own string pool. NULL
 *  (and @p len 0) where the row answers `""`. @p len must not be NULL. */
const char *velo_debuglang_array_dtype_bytes(size_t *len);

/* ---- the REPL's own state, which a `dbg` invocation cannot keep ------------
 *
 * A velo command is a FRESH TASK PER LINE (`docs/debugger-repl.md` §1.4), so
 * anything the REPL must remember between lines lives here and is read back
 * through a row. Slice 1's is what the user asked the DRIVER to do; slice 3
 * adds the SELECTED FRAME, which §1.4 predicted would be the first of these
 * ("an R7 setter/getter pair, not a velo global") and which slice 1 declined to
 * ship because the verb that sets it is `frame <n>`. */

/** @brief What the last dispatched line asked the DRIVER to do. */
typedef enum {
    VELO_DEBUGLANG_REPL_NONE, /**< Nothing: stay at the prompt. */
    /** Leave the prompt; let the debuggee run. Latched by `continue` AND by
        every step verb — the enum names what the DRIVER must do, and a step is
        a resume with a landing condition, so the two are one act to it. */
    VELO_DEBUGLANG_REPL_CONTINUE,
    VELO_DEBUGLANG_REPL_QUIT /**< End the session (the kill is issued). */
} velo_debuglang_repl_request_t;

/**
 * @brief `debug.repl_continue()` — resume the stopped task, if any, and leave
 *        the prompt.
 *
 * ONE ROW FOR BOTH HALVES rather than a bare `resume` beside a prompt latch,
 * because they are one act with two spellings and the pair would be a condition
 * written twice. It is also what makes the FIRST prompt work: before the
 * program has run nothing is stopped, and `continue` there means only "start
 * it" — which is the moment a user sets their breakpoints.
 *
 * @return 1 if a stopped task was resumed, 0 otherwise.
 */
int64_t velo_debuglang_repl_continue(void);

/**
 * @brief `debug.repl_quit()` — ask to end the session, per
 *        DEC-D2-ABANDON-POLICY (c).
 *
 * THE POLICY, NOT THE ACT: the kill is the driver's, issued from its poll hook
 * where a signal can actually be delivered (@ref velo_lang_debug_quit_check
 * carries the argument). This latches the request; the driver reads it back
 * through @ref velo_debuglang_repl_take, kills, waits for the debuggee to
 * finish unwinding, and detaches then.
 *
 * @return 0 accepted, 1 REFUSED because the stopped task is one the program
 *         spawned (the OPEN DEFECT's shape — resume or continue instead),
 *         2 no session is attached.
 */
int64_t velo_debuglang_repl_quit(void);

/**
 * @brief `debug.repl_step_into()` — resume the stopped task and stop again at
 *        the next statement ANYWHERE (D2 slice 2, the `step` verb).
 *
 * THREE ROWS RATHER THAN ONE TAKING A KIND, and the reason is the same one
 * `modules/dbg/dbg.velo`'s value renderer gives for NOT naming the whole value
 * enum: a kind argument would fork @ref velo_lang_debug_step_kind_t's three
 * numbers into velo as magic constants a reader has to look up, where three
 * named rows say what they do and cost one line each. They share one core
 * here, so the three cannot drift.
 *
 * WHAT THE ROW LATCHES: @ref VELO_DEBUGLANG_REPL_CONTINUE, and ONLY on 0. A
 * step is a resume with a landing condition, so the DRIVER's job is identical
 * to a `continue`'s — leave the prompt and let the debuggee run — and the
 * enum names what the driver must do, not which verb was typed. A refusal
 * latches nothing, which is what keeps the prompt up when a user types `step`
 * at the pre-run prompt (where nothing is stopped yet).
 *
 * THE PROGRAM MAY SIMPLY FINISH. A @ref VELO_LANG_DEBUG_STEP_OUT at the entry
 * depth has no shallower frame to land in, and so does a `return` from the
 * entry frame under any kind: the step never completes and the debuggee runs
 * to its end. That is not an error and the row still answers 0 — the driver
 * observes it through @ref velo_lang_debug_debuggee_alive, exactly as it
 * observes the end of a `continue`.
 *
 * A BREAKPOINT OUTRANKS A COINCIDENT STEP. When both wanted the same
 * statement there is one stop, the step is consumed, and
 * @ref velo_debuglang_stop_reason reports the breakpoint — which is what
 * `where` then prints.
 *
 * @return 0 armed and resumed, 1 no task is stopped, 2 no session is attached,
 *         3 the step sites could not be armed. The core also answers "not
 *         stopped" when a DIFFERENT task is (@ref velo_lang_debug_step), which
 *         is unreachable through this row: it takes the id from the stop event
 *         itself, so there is no wrong task to name.
 */
int64_t velo_debuglang_repl_step_into(void);

/** @brief `debug.repl_step_over()` — as @ref velo_debuglang_repl_step_into,
 *  but stop at the next statement AT THIS DEPTH OR SHALLOWER: a call is run
 *  through (the `next` verb). */
int64_t velo_debuglang_repl_step_over(void);

/** @brief `debug.repl_step_out()` — as @ref velo_debuglang_repl_step_into, but
 *  stop at the next statement STRICTLY SHALLOWER: run to the caller (the
 *  `finish` verb). At the entry depth there is no such frame, so the program
 *  runs to completion — see the note there. */
int64_t velo_debuglang_repl_step_out(void);

/**
 * @brief `debug.set_frame(n)` — select frame @p n of the STOPPED task, which
 *        `locals` and `print` then read by default (the `frame <n>` verb).
 *
 * @return true if it was selected, false — changing nothing — when nothing is
 *         stopped or @p n names no frame.
 *
 * THE SELECTION IS CLEARED BY EVERY WAY OUT OF A STOP, which is gdb's own rule
 * (a new stop selects the innermost frame) and is what keeps a stale number
 * from surviving into a stack that lacks it. It is cleared in
 * `debuglang.c` rather than by the driver because every one of those ways is a
 * row in that file — @ref velo_debuglang_repl_continue, the three step rows,
 * and an ACCEPTED @ref velo_debuglang_repl_quit (a refused one keeps the
 * session, the stop and the selection) — so the reset sits beside the latch
 * they set, and a SECOND driver (the S6 shell arm) cannot forget to do it.
 */
bool velo_debuglang_set_frame(int64_t n);

/**
 * @brief `debug.frame()` — the selected frame, or the INNERMOST one when none
 *        has been selected at this stop; -1 when nothing is stopped.
 *
 * The default is what a user means by "locals" with no argument, and it is
 * spelled ONCE here rather than as `stop_nframes() - 1` at each velo call site.
 */
int64_t velo_debuglang_frame(void);

/** @brief CONSUME the pending request. Called by the C driver after it
 *  dispatches a line, and by nobody else — it is not a `@native` row. Answers
 *  @ref VELO_DEBUGLANG_REPL_NONE and leaves the latch clear when there is
 *  none. */
velo_debuglang_repl_request_t velo_debuglang_repl_take(void);

/* ---- WHICH TASK STOPS (D2 slice 5, the debuggee picker) --------------------
 *
 * `tasks` and `target <id>`. The ENUMERATION half needs no new row at all —
 * `tasks_request(sid)` and its columns above are D0 slice 1's cursor, reused
 * unchanged, which is the whole of `docs/debugger-repl.md` §7 S5's promise. It
 * needs one thing the cursor cannot supply, though, and that is the SCHEDULER
 * to ask: `num_schedulers()` reports what a shell dispatcher installed and is 0
 * in a `velo --debug` line, so @ref velo_debuglang_debuggee_scheduler names the
 * debuggee engine's.
 *
 * The TARGET half is @ref velo_lang_debug_targets_set, plus the readers a
 * picker needs to show its own state — a set that can be written and not read
 * is the shape §1.4 predicted would need an R7 pair.
 * ------------------------------------------------------------------------ */

/** @brief `debug.debuggee_scheduler()` — the scheduler the debuggee runs on,
 *  or -1 with no session and before the program starts (the `arm` hook runs
 *  before any scheduler exists). The id `tasks_request` wants; see
 *  @ref velo_lang_debug_debuggee_scheduler for why it is recorded rather than
 *  derived from the calling thread. */
int64_t velo_debuglang_debuggee_scheduler(void);

/**
 * @brief `debug.targets_set(id)` — make @p id the ONLY task a breakpoint stops.
 *
 * ONE ID, WHERE THE C SURFACE TAKES A SET, and that is the verb's shape rather
 * than a gap in the binding. Two reasons, both about v1 rather than about what
 * is convenient: a `@native` row has one `arg_kind` for the whole row and no
 * variadic form, so a set would have to arrive as an add/clear pair; and a v1
 * session STOPS ONE TASK — a second target reaching a breakpoint while one is
 * stopped runs straight through and is counted in
 * @ref velo_lang_debug_unpausable_hits (`velo/lang/vmdebug.h`), so a
 * multi-target verb would silently drop hits under a tally whose message says
 * something else. The slice is a PICKER; the C set stays a set for the v2
 * Domain/nursery subtree pause it exists for (DEC-D0-SCOPE).
 *
 * @return 0 installed; 1 no debug session; 2 @p id is not an id any task can
 *         have (0 or negative, or past the registry). A RANGE guard, and
 *         deliberately not a LIVENESS one: a debuggee's other tasks keep
 * running while the prompt is up, so a liveness check refuses ids that were
 * true one line earlier — and it would refuse the pre-run prompt outright,
 *         which is the only moment at which a target can be installed before a
 *         spawned child reaches its breakpoint. See the implementation for the
 *         measurement.
 */
int64_t velo_debuglang_targets_set(int64_t id);

/** @brief `debug.targets_default()` — restore the DEFAULT target set: the entry
 *  task alone (@ref velo_lang_debug_targets_set with n 0). @return 0, or 1 with
 *  no debug session. */
int64_t velo_debuglang_targets_default(void);

/** @brief `debug.targets_count()` — ids installed. 0 means the DEFAULT (the
 *  entry task alone), never "nothing stops". */
int64_t velo_debuglang_targets_count(void);

/** @brief `debug.targets_id(i)` — installed target @p i's registry index, the
 *  same number `tasks_id` and `stop_task_id` report; 0 out of range. */
int64_t velo_debuglang_targets_id(int64_t index);

/** @brief `debug.targets_has(id)` — would a breakpoint reached by task @p id
 *  stop it? THE ONE COPY OF THE RULE (@ref velo_lang_debug_is_target): a caller
 *  rendering it from `targets_count` and `targets_id` would have to re-derive
 *  the empty-set default, which is a second spelling of the filter the VM
 *  consults. */
bool velo_debuglang_targets_has(int64_t id);

#endif /* VELO_LANG_DEBUGLANG_H */
