/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgrt.h
 * @brief The C backend's fixed, program-independent codegen RUNTIME.
 *
 * `domain.velo`'s C backend (codegen.c) lowers a program to boxing-free native
 * C. Some of what it needs is fixed runtime support — checked arithmetic, the
 * collection helpers, etc. — that could be expanded inline into every emitted
 * `.c`. The pieces that are pure, program-independent text live here instead,
 * as `static inline` functions the generated C `#include`s: the compiler still
 * inlines them (identical native code, no call cost), but the definition lives
 * once, in a real compiled + tidied header rather than a string literal.
 *
 * This header holds the ARENA-FREE support: the CHECKED ARITHMETIC behind `//`,
 * `%`, `**`, `<<`, `>>`, and float `/` (each latches a first-wins runtime error
 * on a bad operand — a zero divisor, a negative exponent/shift — and yields a
 * zero, so the caller tests the shared `velo_error_code_t` once); the scalar
 * abs/min/max helpers; and the by-value `range`. The integer arithmetic
 * delegates to velo/lang/int_ops.h — the SAME functions the bytecode VM's value
 * layer uses — so the two backends cannot drift. (The arena-backed collection /
 * string runtime lives elsewhere, since it must pull in velo/arena.h.)
 *
 * Header-only and boxing-free by design: it pulls in int_ops.h (a leaf), never
 * value.h, so the generated C never sees the boxed `velo_lang_value_t`.
 */
#ifndef VELO_LANG_CGRT_H
#define VELO_LANG_CGRT_H

#include <math.h>   /* floor (float floor-division) */
#include <stdarg.h> /* va_list (velo_cgmsgf) */
#include <stdbool.h>
#include <stddef.h> /* size_t (velo_cgchan_new_cap) */
#include <stdint.h>
#include <stdio.h>  /* vsnprintf (velo_cgmsgf) */
#include <stdlib.h> /* _Exit (velo_cgmatch_unreachable) */
#include <string.h> /* memcpy (the message take), memset */

#include "velo/chan.h"         /* the close-aware channel ops below */
#include "velo/config.h"       /* VELO_CONFIG_PAYLOAD_MAX (the detail bound) */
#include "velo/exit_restore.h" /* velo_exit_restore_run before _Exit */
#include "velo/future.h"       /* a sync-call callee's fault detail */
#include "velo/lang/cgstr.h"   /* velo_cgstr (fault(msg)) */
#include "velo/lang/crossnote.h"   /* the run-time crossing refusal's wording */
#include "velo/lang/fault_print.h" /* velo_lang_fault_print, _dropped */
#include "velo/lang/faultmsg.h"    /* the shared fault-wording table */
#include "velo/lang/float_ops.h" /* velo_lang_f2i / fround / fdiv / ffloordiv / fpow */
#include "velo/lang/gen_depth.h" /* the shared yield-from delegation cap */
#include "velo/lang/int_ops.h" /* ifloordiv / imod / ipow / iabs / irange_len / irange_sum */
#include "velo/lang/utf8.h"     /* char() validate + print(char) encode */
#include "velo/lang/value.h"    /* VELO_LANG_EVAL_ERROR_MAX (the msg buffer) */
#include "velo/macros.h"        /* VELO_THREAD_LOCAL (the fault-site slot) */
#include "velo/memory_budget.h" /* an OOM a Domain budget refused */
#include "velo/nursery.h"       /* velo_nursery_fail_note (the join text) */
#include "velo/stack_floor.h"   /* the recursion guard */
#include "velo/stop_signal.h"   /* exit() */
#include "velo/task_pipeline.h" /* velo_task_set_fail_note, _cancel_code */
#include "velo/types.h"         /* velo_error_code_t */

/* Latch a first-wins runtime error on the shared status word. Used by the
 * checked arithmetic. */
static inline void
velo_cgrt_fault(velo_error_code_t *velo__err)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
    }
}

/* A built-in fault at a non-arithmetic site (an out-of-range index, a bad
 * open(), a null deref): latches first-wins. Since the error-model removal
 * a fault only latches — nothing catches, the caller's guards skip the
 * rest, and the task dies with the latched record. */
static inline void
velo_cgfault(velo_error_code_t *velo__err)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
    }
}

/* ---------------------------------------------------------------------------
 * Fault POSITIONS (T2b)
 *
 * A fault natively carries WHERE (the message channel lives in its own
 * section below, next to the site slot it mirrors). The emitter numbers each
 * statement's fault edge and writes a `velo__sites[]` table into the generated
 * C; what has to be shared with this fixed runtime is only the row type and
 * the slot the index is latched in.
 *
 * THE SLOT IS THREAD-LOCAL because a fault must be recordable from an emitted
 * HELPER function, which is handed the `velo_error_code_t *` latch and nothing
 * else. A per-task slot would therefore position a fault inside an imported
 * helper at its CALLER's line — the wrong file for the case that matters most.
 * A task is never preempted between its fault and its terminate (a fault path
 * does not park), so one slot per thread is enough; each task run_fn resets it
 * on entry and copies it into its own struct at terminate, which is what keeps
 * a later task from reading a dead one's site.
 *
 * FIRST-WINS, like the error latch itself: unwinding runs the INNERMOST
 * function's fault edge first, and that is the frame the fault is in.
 * ------------------------------------------------------------------------- */

/** One row of the emitted fault-site table: where a fault edge is in source. */
typedef struct velo_cg_site {
    const char *path; /**< Source file, or NULL if the emitter had none. */
    uint32_t line;    /**< 1-based line; 0 = no position recorded. */
    uint32_t col;     /**< 1-based column. */
} velo_cg_site_t;

/** Index into the emitted `velo__sites[]`; 0 = "no site recorded". */
static VELO_THREAD_LOCAL int32_t tl_velo_cg_fault_site;

/** Latch the site of the fault being reported (first-wins). */
static inline void
velo_cgsite(int32_t velo__site)
{
    if (tl_velo_cg_fault_site == 0) {
        tl_velo_cg_fault_site = velo__site;
    }
}

/** A statement HEAD's condition value @p v, passed through; if evaluating it
 *  latched a fault, stamp the statement's own site first. */
static inline _Bool
velo_cghead(_Bool velo__v, const velo_error_code_t *velo__err,
            int32_t velo__site)
{
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(velo__site);
    }
    return velo__v;
}

/** Clear the slot — emitted at the top of every task run_fn entry. */
static inline void
velo_cgsite_reset(void)
{
    tl_velo_cg_fault_site = 0;
}

/** The latched site index (0 when none). */
static inline int32_t
velo_cgsite_get(void)
{
    return tl_velo_cg_fault_site;
}

/* ---------------------------------------------------------------------------
 * Fault MESSAGES
 *
 * A native fault carries WHERE (above), an error CODE and a message, so a
 * faulting native program's stderr line reads `<pos>: runtime error: <msg>`
 * exactly as the VM's identical fault prints it.
 *
 * The slot mirrors the site slot exactly and for the same reasons:
 * THREAD-LOCAL (an emitted HELPER function is handed only the `velo__err`
 * latch, never a task pointer), FIRST-WINS (the innermost fault is the one
 * whose message is reported, matching the site's own first-wins rule), reset
 * at every task run_fn entry beside `velo_cgsite_reset`, and copied out of
 * the thread-local slot into the task's own struct at terminate (codegen.c /
 * codegen_async.c) before the next task on this thread can reset it.
 *
 * Most messages are a FIXED string per fault kind (faultmsg.h's table) and
 * latch through `velo_cgfault_kind`/`velo_cgfault_kind_code` at zero
 * runtime cost (a pointer to a literal). A few bake in a value only known at
 * the fault site -- an element count, a symbol name -- and latch through
 * `velo_cgmsg` (a literal the EMITTER already formatted in, at compile
 * time) or `velo_cgmsgf` (a genuinely runtime-computed value) instead. */

/** Latched message text, or NULL when nothing has latched one (yet, or ever
 *  -- a caller that never classifies its fault leaves this NULL, which is
 *  the message-less posture: a message-less fault still reports its
 *  position with no colon-message half, never a fabricated one). */
static VELO_THREAD_LOCAL const char *tl_velo_cg_fault_msg;

/** A small formatting buffer for the few messages that bake in a runtime
 *  value -- sized BY the VM's own diagnostic buffer's constant
 *  (velo_lang_eval_diag_t.msg, value.h's VELO_LANG_EVAL_ERROR_MAX; one
 *  constant, the one tools/faultmsg_census.sh reads), so
 *  neither side can print what the other would have to truncate. */
#define VELO_CG_FAULT_MSG_MAX VELO_LANG_EVAL_ERROR_MAX
static VELO_THREAD_LOCAL char tl_velo_cg_fault_msgbuf[VELO_CG_FAULT_MSG_MAX];

/** Clear the message slot -- emitted at the top of every task run_fn entry,
 *  beside `velo_cgsite_reset`. */
static inline void
velo_cgmsg_reset(void)
{
    tl_velo_cg_fault_msg = NULL;
}

/** The latched message, or NULL when none was ever latched. */
static inline const char *
velo_cgmsg_get(void)
{
    return tl_velo_cg_fault_msg;
}

/** Latch a FIXED message, first-wins -- pairs with the position slot's own
 *  first-wins rule (unwinding runs the innermost fault's edge first, and
 *  that is the one both the site and the message must name). */
static inline void
velo_cgmsg(const char *velo__msg)
{
    if (tl_velo_cg_fault_msg == NULL) {
        tl_velo_cg_fault_msg = velo__msg;
    }
}

/** Latch a FORMATTED message, first-wins -- for the handful of faults whose
 *  wording bakes in a value only known at the fault site (a reshape's
 *  element counts). A message already latched (by this call or an inner
 *  one) wins; the format is never evaluated twice.
 *
 * The latched pointer aliases `tl_velo_cg_fault_msgbuf`, a per-THREAD
 * buffer the NEXT formatted fault on this thread overwrites. So nothing
 * keeps that pointer past the task that latched it: the
 * terminate take (`velo_cgmsg_take`) copies the BYTES into the task's own
 * `velo__fault_msgbuf`, and a child's failed future carries bytes, not the
 * pointer (`velo_cgfuture_fail`). Copying the pointer would let
 * a second formatted fault on the same thread before an awaiting caller
 * resumed make that caller report the OTHER fault's text. The format
 * attribute lets -Wformat check a faultmsg.h `_FMT` row at each call. */
static inline void velo_cgmsgf(const char *velo__fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
static inline void
velo_cgmsgf(const char *velo__fmt, ...)
{
    if (tl_velo_cg_fault_msg != NULL) {
        return;
    }
    va_list velo__ap;
    va_start(velo__ap, velo__fmt);
    (void)vsnprintf(tl_velo_cg_fault_msgbuf, sizeof(tl_velo_cg_fault_msgbuf),
                    velo__fmt, velo__ap);
    va_end(velo__ap);
    tl_velo_cg_fault_msg = tl_velo_cg_fault_msgbuf;
}

/** The terminate TAKE of the latched message: a FIXED message
 *  (a literal -- `velo_cgmsg`/`velo_cgfault_kind`) is returned as is; a
 *  FORMATTED one, which aliases this thread's reusable buffer, is copied
 *  into the task's own @p velo__own (`velo__fault_msgbuf`, sized
 *  `VELO_CG_FAULT_MSG_MAX` like the buffer itself, so nothing is cut) and
 *  @p velo__own is returned. NULL when nothing latched. Emitted as
 *  `velo__t->velo__fault_msg = velo_cgmsg_take(velo__t->velo__fault_msgbuf)`
 *  under the field's own `== NULL` first-wins guard. */
static inline const char *
velo_cgmsg_take(char velo__own[VELO_CG_FAULT_MSG_MAX])
{
    const char *velo__m = tl_velo_cg_fault_msg;
    if (velo__m != tl_velo_cg_fault_msgbuf) {
        return velo__m;
    }
    memcpy(velo__own, tl_velo_cg_fault_msgbuf, VELO_CG_FAULT_MSG_MAX);
    velo__own[VELO_CG_FAULT_MSG_MAX - 1] = '\0';
    return velo__own;
}

/* ---------------------------------------------------------------------------
 * A REFUSED crossing (DEC-741 (a), DEC-ND-6)
 *
 * A File / Socket behind a PROTOCOL value cannot cross a task boundary, and
 * the checker cannot see it (the implementors are an open set): the copy's
 * per-value check (the emitted velo_cgrefuse_proto) records WHAT it met here,
 * in the wording the VM's deep copy builds (crossnote.h), and the crossing's
 * emitter reads it after the copy. A channel element also refuses a Chan or
 * shared collection there, which a spawn argument shares: the window says
 * which. THREAD-LOCAL like the fault slots: the check is handed no task.
 * `velo_cgcross_open` before a copy, `velo_cgcross_close` after it, `_fault`
 * to raise the refusal as that edge's fault. Windows nest (the value being
 * copied is evaluated inside its own window and may cross itself).
 * ------------------------------------------------------------------------- */
static VELO_THREAD_LOCAL velo_lang_cross_walk_t tl_velo_cg_cross;
static VELO_THREAD_LOCAL uint64_t tl_velo_cg_cross_modes;

/** Open a refusal window: clear the note and set whether the copy about to
 *  run refuses conduits (@p velo__conduits: a channel element's). */
static inline void
velo_cgcross_open(bool velo__conduits)
{
    memset(&tl_velo_cg_cross, 0, sizeof tl_velo_cg_cross);
    tl_velo_cg_cross_modes =
        (tl_velo_cg_cross_modes << 1) | (velo__conduits ? 1U : 0U);
}

/** Open a channel element's window on a value already evaluated: the
 *  argument is evaluated before the call, so a copy made while building the
 *  value runs outside the window. (The emitted velo_cgcross_arm_proto does
 *  the same for a velo_cgproto.) */
static inline void *
velo_cgcross_arm_ptr(const void *velo__p)
{
    velo_cgcross_open(true);
    return (void *)velo__p;
}

/** Does the copy under way refuse the conduits? (The emitted per-value
 *  checks read it.) */
static inline bool
velo_cgcross_conduits(void)
{
    return (tl_velo_cg_cross_modes & 1U) != 0;
}

/** Close the innermost window: did its copy meet a refused member? */
static inline bool
velo_cgcross_close(void)
{
    tl_velo_cg_cross_modes >>= 1;
    return tl_velo_cg_cross.leaf != NULL;
}

/** Raise the refusal note @p velo__what as a fault of @p velo__edge: "cannot
 *  cross the <edge>: protocol P holds a File at S.f (open set)", as the VM
 *  words it. */
static inline void
velo_cgcross_fault_note(const char *velo__edge, const char *velo__what,
                        velo_error_code_t *velo__err)
{
    char velo__m[VELO_CG_FAULT_MSG_MAX];
    velo_lang_cross_refusal_msg(velo__m, sizeof velo__m, velo__edge,
                                velo__what);
    velo_cgmsgf("%s", velo__m);
    velo_cgfault(velo__err);
}

/** Raise the recorded refusal as a fault of @p velo__edge ("spawn argument",
 *  "channel element", ...). */
static inline void
velo_cgcross_fault(const char *velo__edge, velo_error_code_t *velo__err)
{
    velo_cgcross_fault_note(velo__edge, tl_velo_cg_cross.note.what, velo__err);
    memset(&tl_velo_cg_cross, 0, sizeof tl_velo_cg_cross);
}

/** Open `x.deepcopy()`'s window on a receiver already evaluated: the copy
 *  refuses a File / Socket behind a protocol and shares a conduit, as a spawn
 *  argument's does. (The emitted velo_cgcross_arm_deep_proto does the same
 *  for a velo_cgproto.) */
static inline void *
velo_cgcross_arm_deep_ptr(const void *velo__p)
{
    velo_cgcross_open(false);
    return (void *)velo__p;
}

/** Close `x.deepcopy()`'s window: a refused member faults with "cannot
 *  deep-copy: protocol P holds a File at S.f (open set)", as the VM words
 *  it. */
static inline void
velo_cgcross_deep_close(velo_error_code_t *velo__err)
{
    if (velo_cgcross_close()) {
        char velo__m[VELO_CG_FAULT_MSG_MAX];
        velo_lang_deepcopy_refusal_msg(velo__m, sizeof velo__m,
                                       tl_velo_cg_cross.note.what);
        memset(&tl_velo_cg_cross, 0, sizeof tl_velo_cg_cross);
        velo_cgmsgf("%s", velo__m);
        velo_cgfault(velo__err);
    }
}

/** `x.deepcopy()`'s copy @p velo__p, returned once its window is closed
 *  (velo_cgcross_deep_close). (The emitted velo_cgcross_deep_proto does the
 *  same for a velo_cgproto.) */
static inline void *
velo_cgcross_deep_ptr(void *velo__p, velo_error_code_t *velo__err)
{
    velo_cgcross_deep_close(velo__err);
    return velo__p;
}

/** Keep the recorded refusal for a task on the far side of the edge (a
 *  reply's asker, which faults with it): copied into @p velo__dst, room for a
 *  velo_lang_cross_what_t the caller allocated, and cleared here. A NULL
 *  @p velo__dst (that allocation failed) keeps a fixed note instead, so the
 *  far side still faults. */
static inline const char *
velo_cgcross_keep(char *velo__dst)
{
    const char *velo__kept = "a member that cannot cross";
    if (velo__dst != NULL) {
        memcpy(velo__dst, tl_velo_cg_cross.note.what,
               sizeof tl_velo_cg_cross.note.what);
        velo__dst[sizeof tl_velo_cg_cross.note.what - 1] = '\0';
        velo__kept = velo__dst;
    }
    memset(&tl_velo_cg_cross, 0, sizeof tl_velo_cg_cross);
    return velo__kept;
}

/** A defer body that ran while a FAULT was unwinding (docs/defer-on-cancel-
 *  design.md §10) faulted too: the ORIGINAL fault stays the outcome, so this
 *  one is dropped (debug-logged) and the next defer runs with a clear latch
 *  (DEC-99-2). Its site and message never reach the record: both slots are
 *  first-wins and the original already latched them. */
static inline void
velo_cgfault_drop(velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        velo_lang_fault_dropped(*velo__err, NULL);
        *velo__err = VELO_SUCCESS;
    }
}

/* ---------------------------------------------------------------------------
 * A CALLEE'S fault, carried across a sync-call-to-async await
 *
 * A plain call of a task that parks (`r: int = slow(3)`) lowers natively as
 * spawn + immediate await, while the VM runs the callee in a frame of the
 * CALLER'S own VM — so on the VM a fault inside the callee is an ordinary
 * fault inside a called task, blamed at the callee's own statement with the
 * callee's own message (docs/lang/README.md, "Runtime faults"). Natively the
 * caller only ever saw a FAILED FUTURE, and reported its own call statement
 * with the explicit-await wording.
 *
 * So every child settles a fault through `velo_cgfuture_fail`, which hands
 * the site and message it took at terminate (its `velo__fault_site` /
 * `velo__fault_msg`) along with the code; and a SYNC-CALL await adopts them
 * through `velo_cgfault_adopt`. An EXPLICIT `await h` never adopts — that
 * fault is reported at the `await`, on both backends, by ruling — so the
 * detail is carried always and read only where the VM would have been inside
 * the callee. Both latches are first-wins and the caller's own slots were
 * reset at its run_fn entry, so the adopted values are the ones reported
 * (and, for a chain of sync calls, re-carried by the caller's own terminate:
 * the innermost faulting statement wins, as it does on the VM).
 *
 * The site is an index into the emitted unit's `velo__sites[]`, which caller
 * and callee share (one merged program, one unit). The MESSAGE rides as
 * BYTES when it was formatted: the child's own copy
 * (`velo__fault_msgbuf`) dies with the child, and the thread's formatting
 * buffer may be reformatted by another task before the caller resumes, so a
 * pointer to either named the wrong text. A FIXED message is a literal with
 * static storage and rides as a pointer; the adopting caller (and a child's
 * printed line) cuts one past the carry, since an emitter-formatted literal (a
 * symbol name baked in) can outgrow it. The slots are
 * per THREAD and a task never migrates once queued (velo__nursery_spawn
 * queues a child READY, which no steal takes), so under `VELO_CORES` > 1
 * every task still reads its own thread's slots: a
 * sync-call callee is PINNED (velo/lang/placement.h) and runs on its
 * caller's thread, a placed `parallel for` child latches on the core it was
 * placed on; an `--emit-module` unit runs on the shell's multi-core engine,
 * which is harmless only because module mode reads neither slot. */

/** The fixed head of a carried fault detail. */
typedef struct velo_cg_fault_detail_head {
    int32_t site; /**< `velo__sites[]` index; 0 = the child latched none. */
    uint32_t spawn_line; /**< The line of the child's spawn; 0 = none. */
    const char *lit;     /**< A FIXED (static-storage) message, or NULL. */
    /** The child's task name, a static NUL-terminated literal (a generic
     *  clone's mangled name; the reader cuts it). */
    const char *task;
} velo_cg_fault_detail_head_t;

/** Room for a FORMATTED message's bytes, NUL included -- the one capacity
 *  both backends' carried details share (faultmsg.h). */
#define VELO_CG_FAULT_CARRY_MAX VELO_LANG_FAULT_CARRY_TEXT_MAX

/** What a longer formatted message ends with once cut to fit (faultmsg.h's
 *  `VELO_LANG_FAULT_CARRY_MARK`). */
#define VELO_CG_FAULT_CARRY_MARK VELO_LANG_FAULT_CARRY_MARK

/** The detail a child's failed future carries (opaque to the runtime). */
typedef struct velo_cg_fault_detail {
    velo_cg_fault_detail_head_t head;
    /** A FORMATTED message's bytes (NUL-terminated; empty = none). */
    char text[VELO_CG_FAULT_CARRY_MAX];
} velo_cg_fault_detail_t;

/* An oversized detail would be silently truncated by the future and then
 * quietly rejected by velo_cgfault_adopt's size check; refuse it here. */
_Static_assert(sizeof(velo_cg_fault_detail_t) <= VELO_CONFIG_PAYLOAD_MAX,
               "the fault detail must fit a future's inline payload");

/** Copy @p velo__msg into @p velo__d's text, cutting it to fit with
 *  `VELO_CG_FAULT_CARRY_MARK` when it does not -- the cut backs off to a
 *  UTF-8 boundary so the carried text stays valid UTF-8. */
static inline void
velo_cgfault_detail_set_text(velo_cg_fault_detail_t *velo__d,
                             const char *velo__msg)
{
    velo_lang_fault_text_cut(velo__d->text, sizeof velo__d->text, velo__msg);
}

/** Fill @p velo__d for a fault at @p velo__site with message @p velo__msg
 *  (NULL = none). @p velo__msg is FORMATTED -- and so copied -- exactly when
 *  it points at the task's own @p velo__own buffer (`velo_cgmsg_take`'s
 *  copy); anything else is a static-storage literal and rides as a
 *  pointer. */
static inline void
velo_cgfault_detail_fill(velo_cg_fault_detail_t *velo__d, int32_t velo__site,
                         const char *velo__msg, const char *velo__own)
{
    velo__d->head.site = velo__site;
    velo__d->head.lit = NULL;
    velo__d->text[0] = '\0';
    if (velo__msg == NULL) {
        return;
    }
    if (velo__msg == velo__own) {
        velo_cgfault_detail_set_text(velo__d, velo__msg);
    } else {
        velo__d->head.lit = velo__msg;
    }
}

/** Settle a child's future as FAILED with @p velo__c, carrying the fault's
 *  @p velo__site and @p velo__msg for a sync-call caller to adopt, and the
 *  child's spawn site (@p velo__task, a static literal, and
 *  @p velo__spawn_line) for an `await h ! TaskFault`.
 *  @p velo__own is the child's `velo__fault_msgbuf` (see
 *  velo_cgfault_detail_fill for why it is passed). */
static inline void
velo_cgfuture_fail(velo_future_t *velo__f, velo_error_code_t velo__c,
                   int32_t velo__site, const char *velo__msg,
                   const char *velo__own, const char *velo__task,
                   uint32_t velo__spawn_line)
{
    if (velo__c == VELO_ERROR_LANG_EXIT) {
        (void)velo_promise_fail(velo__f, (int)velo__c); /* exit() reports
                                                           nothing */
        return;
    }
    velo_cg_fault_detail_t velo__d = {0};
    velo_cgfault_detail_fill(&velo__d, velo__site, velo__msg, velo__own);
    velo__d.head.task = velo__task;
    velo__d.head.spawn_line = velo__spawn_line;
    (void)velo_promise_fail_detail(velo__f, (int)velo__c, &velo__d,
                                   sizeof velo__d);
}

/** Settle a CANCELLED child's future: FAILED with VELO_ERROR_DEADLINE when
 *  a Domain deadline was its owner's reason (velo_task_cancel_code),
 *  carrying the child's spawn site (@p velo__task, a static
 *  literal, and @p velo__spawn_line) and no fault site, else BROKEN. The
 *  VM's twin is vm_child_cancel_settle. */
static inline void
velo_cgfuture_cancel(velo_future_t *velo__f,
                     const velo_task_header_t *velo__self,
                     const char *velo__task, uint32_t velo__spawn_line)
{
    if (velo_task_cancel_code(velo__self) != VELO_ERROR_DEADLINE) {
        velo_promise_break(velo__f);
        return;
    }
    velo_cgfuture_fail(velo__f, VELO_ERROR_DEADLINE, 0,
                       velo_lang_fault_text(VELO_LANG_FAULT_DEADLINE_CANCELLED),
                       NULL, velo__task, velo__spawn_line);
}

/** The code a native sync call's await raises for its callee's failed
 *  future @p velo__f: a BROKEN future that carries no detail is the cut
 *  (VELO_LANG_SYNC_CALL_CUT_CODE; a sync-call child carries no cancel
 *  reason, and while its caller runs only that caller's own block expiry
 *  cancels it); the callee's own fault, 305 included, carries detail
 *  (velo_cgfuture_fail) and keeps its code. */
static inline int
velo_cgfuture_sync_call_code(const velo_future_t *velo__f)
{
    unsigned char velo__b;
    int velo__c = velo_future_error(velo__f);
    if (velo__c == VELO_ERROR_FUTURE_BROKEN &&
        velo_future_fail_detail(velo__f, &velo__b, 1) == 0) {
        return VELO_LANG_SYNC_CALL_CUT_CODE;
    }
    return velo__c;
}

/** The generic wording of a sync call's failed await that carries no record
 *  of its own: the cut's code (VELO_LANG_SYNC_CALL_CUT_CODE) reads as the
 *  Domain's own deadline outcome, as the VM's cut does, and any other code as
 *  the awaited task's failure. */
static inline const char *
velo_cgawaited_text(int velo__code)
{
    return velo_lang_fault_text(velo__code == VELO_LANG_SYNC_CALL_CUT_CODE
                                    ? VELO_LANG_FAULT_DEADLINE_CANCELLED
                                    : VELO_LANG_FAULT_AWAITED_TASK_FAILED);
}

/** A FAILING spawned child says which child it is: its task
 *  name, the line it was spawned at and its own fault text, attached to its
 *  completion record for its Domain's join (faultmsg.h builds the one
 *  string). The twin of the VM's lang_vm_child_finish. */
static inline void
velo_cgchild_fail_note(velo_task_header_t *velo__self, const char *velo__name,
                       uint32_t velo__line, const char *velo__msg)
{
    char velo__note[VELO_LANG_FAULT_NOTE_MAX];
    velo_lang_fault_child_note(velo__note, sizeof velo__note, velo__name,
                               strlen(velo__name), velo__line,
                               velo__msg != NULL ? velo__msg : "");
    velo_task_set_fail_note(velo__self, velo__note,
                            velo_lang_fault_is_broken_pipe(velo__msg));
}

/** Copy the first failing child's note of @p velo__n into @p velo__dst
 *  (VELO_LANG_FAULT_NOTE_MAX bytes) BEFORE the scope's fini frees it; empty
 *  when there is none. */
static inline void
velo_cgjoin_note_take(char *velo__dst, const velo_nursery_t *velo__n)
{
    const char *velo__note = velo_nursery_fail_note(velo__n);
    velo__dst[0] = '\0';
    if (velo__note != NULL) {
        (void)snprintf(velo__dst, VELO_LANG_FAULT_NOTE_MAX, "%s", velo__note);
    }
}

/** Adopt a failed SYNC-CALL callee's own site and message (each
 *  first-wins, each only when the callee latched one).
 *
 *  The two are independent on purpose: a child can latch one without the
 *  other (a message-less fault class still carries its site), and requiring
 *  both would report the explicit-await wording for it instead. A fault in
 *  the callee's `return` / `fail` expression carries BOTH
 *  (those statements record their own site after evaluating the value).
 *
 *  @return false when the future carries neither — a broken (cancelled)
 *          child, or a producer that is not a velo task — so the caller
 *          falls back to its own statement and the generic wording. */
static inline bool
velo_cgfault_adopt(const velo_future_t *velo__f)
{
    velo_cg_fault_detail_t velo__d;
    if (velo_future_fail_detail(velo__f, &velo__d, sizeof velo__d) !=
        sizeof velo__d) {
        return false;
    }
    if (velo__d.head.site != 0) {
        velo_cgsite(velo__d.head.site);
    }
    /* A carried FORMATTED message is re-formatted into this thread's buffer
     * (first-wins, like any latch) -- `velo__d` is a stack copy, so it must
     * not be latched by pointer; this task's own terminate take then copies
     * it into its own struct like any formatted message of its own. */
    bool velo__has_text = velo__d.text[0] != '\0';
    if (velo__d.head.lit != NULL) {
        /* A literal past the carry is cut here as the VM cuts it, so a plain
         * call of a parking callee prints the same line on both. */
        if (strlen(velo__d.head.lit) < VELO_CG_FAULT_CARRY_MAX) {
            velo_cgmsg(velo__d.head.lit);
        } else {
            char velo__cut[VELO_CG_FAULT_CARRY_MAX];
            velo_lang_fault_text_cut(velo__cut, sizeof velo__cut,
                                     velo__d.head.lit);
            velo_cgmsgf("%s", velo__cut);
        }
    } else if (velo__has_text) {
        velo_cgmsgf("%s", velo__d.text);
    }
    return velo__d.head.site != 0 || velo__d.head.lit != NULL || velo__has_text;
}

/** Print an awaited child's OWN fault line:
 *  the position and message its failed future carries, through the one
 *  renderer, BEFORE the awaiting task raises its own `awaited task failed`.
 *  An EXPLICIT await (or a select arm) calls it; a sync-call await adopts
 *  the detail instead (velo_cgfault_adopt), since there the callee's fault IS
 *  the caller's. A future that carries no detail (a cancelled child's broken
 *  future, a refused spawn, a producer that is not a velo task) prints
 *  nothing -- the VM's twin (vm.c, vm_child_fault_print) is keyed the same.
 *  @p velo__resolve is the unit's `velo_cg_fault_site` accessor. */
static inline void
velo_cgfault_child_print(const velo_future_t *velo__f,
                         const velo_cg_site_t *(*velo__resolve)(int32_t))
{
    velo_cg_fault_detail_t velo__d;
    if (velo_future_fail_detail(velo__f, &velo__d, sizeof velo__d) !=
        sizeof velo__d) {
        return;
    }
    const velo_cg_site_t *velo__s = velo__resolve(velo__d.head.site);
    const char *velo__m = NULL;
    if (velo__d.head.lit != NULL) {
        /* A FIXED message rides as a pointer, uncut -- but an emitter-baked
         * literal (a method name in METHOD_ON_NONE) can outgrow the carry, and
         * the VM's child line is cut at it: cut the line here by the same rule
         * so the two print the same bytes. */
        velo_lang_fault_text_cut(velo__d.text, sizeof velo__d.text,
                                 velo__d.head.lit);
    }
    if (velo__d.text[0] != '\0') {
        velo__m = velo__d.text;
    }
    velo_lang_fault_print(stderr, velo__s->line > 0 ? velo__s->path : NULL,
                          velo__s->line, velo__s->col, velo__m);
}

/** Read a FAILED future @p velo__f as a child's fault value into
 *  @p velo__out (faultmsg.h velo_lang_task_fault_fill; the VM's twin is
 *  the VM's reader is its twin). A future with no detail reads as the
 *  detail-less value. @p velo__resolve is the unit's `velo_cg_fault_site`. */
static inline void
velo_cgfault_task_read(const velo_future_t *velo__f,
                       const velo_cg_site_t *(*velo__resolve)(int32_t),
                       velo_lang_task_fault_t *velo__out)
{
    velo_cg_fault_detail_t velo__d;
    int velo__c = velo_future_error(velo__f);
    if (velo_future_fail_detail(velo__f, &velo__d, sizeof velo__d) !=
            sizeof velo__d ||
        velo__d.head.task == NULL) {
        velo_lang_task_fault_fill(velo__out, velo__c, NULL, 0, 0, 0, NULL);
        return;
    }
    const velo_cg_site_t *velo__s = velo__resolve(velo__d.head.site);
    const char *velo__m = velo__d.head.lit;
    if (velo__m == NULL) {
        velo__m = velo__d.text;
    }
    velo_lang_task_fault_fill(velo__out, velo__c, velo__d.head.task,
                              strlen(velo__d.head.task), velo__s->line,
                              velo__d.head.spawn_line, velo__m);
}

/** An out-of-memory a Domain's memory budget refused latches as the budget
 *  fault: @p velo__c becomes VELO_ERROR_MEMORY_BUDGET with its wording. The
 *  VM's twin is the budget arm before vm.c's `vm->status = rc`. True when it
 *  latched. Read by every kind-carrying latch below, on its OOM arm only. */
static inline bool
velo_cgfault_budget(velo_error_code_t *velo__c, velo_lang_fault_kind_t velo__k)
{
    int64_t velo__lim = 0;
    if (velo__k != VELO_LANG_FAULT_OOM ||
        !velo_memory_budget_refused_take(&velo__lim)) {
        return false;
    }
    char velo__size[32];
    velo_lang_size_text(velo__lim, velo__size, sizeof velo__size);
    *velo__c = VELO_ERROR_MEMORY_BUDGET;
    velo_cgmsgf(VELO_LANG_FAULT_MEMORY_BUDGET_FMT, velo__size);
    return true;
}

/** The wording of an out-of-memory with no latch to ride (cgobj.h's
 *  velo_cgalloc_die): the budget's, formatted into @p velo__buf, when a
 *  Domain's memory budget refused it, else the OOM row. */
static inline const char *
velo_cgoom_text(char *velo__buf, size_t velo__cap)
{
    int64_t velo__lim = 0;
    if (!velo_memory_budget_refused_take(&velo__lim)) {
        return velo_lang_fault_text(VELO_LANG_FAULT_OOM);
    }
    char velo__size[32];
    velo_lang_size_text(velo__lim, velo__size, sizeof velo__size);
    (void)snprintf(velo__buf, velo__cap, VELO_LANG_FAULT_MEMORY_BUDGET_FMT,
                   velo__size);
    return velo__buf;
}

/** Latch @p velo__k's fixed wording on the generic runtime-fault code,
 *  first-wins -- the kind-carrying twin of the plain `velo_cgfault` below.
 *
 * THE MESSAGE IS LATCHED ONLY WHEN THIS CALL IS THE ONE THAT SETS THE CODE
 * (review Should-fix): the message slot has its OWN first-wins guard inside
 * `velo_cgmsg`, so if the code had already latched from an earlier,
 * NOT-yet-classified fault in the same statement (the plain `velo_cgfault`,
 * which sets no message), a later classified call here would otherwise find
 * the message slot still empty and fill it with ITS OWN kind's text --
 * pairing the first fault's code with the second fault's wording. Gating on
 * the SAME branch that sets the code keeps the two in lockstep: a message
 * is only ever latched beside the code it describes. */
static inline void
velo_cgfault_kind(velo_error_code_t *velo__err, velo_lang_fault_kind_t velo__k)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
        if (!velo_cgfault_budget(velo__err, velo__k)) {
            velo_cgmsg(velo_lang_fault_text(velo__k));
        }
    }
}

/** The `sleep` duration, range-checked as the VM's SLEEP op is:
 *  0..2^32-1 ms, else latch VELO_LANG_FAULT_SLEEP_RANGE and return 0 (the
 *  caller bails on the latch before it parks). Read by the async sleep park
 *  (`emit_async_sleep_park`) -- the one native sleep site; a new sleep
 *  emitter must call this helper. */
static inline uint32_t
velo_cgsleep_ms(int64_t velo__d, velo_error_code_t *velo__err)
{
    if (velo__d < 0 || velo__d > (int64_t)UINT32_MAX) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SLEEP_RANGE);
        return 0;
    }
    return (uint32_t)velo__d;
}

/** Latch @p velo__k's fixed wording alongside a SPECIFIC error code -- the
 *  kind-carrying twin of `velo_cgfault_code` below, for a fault whose code
 *  the VM also reports (chan close, the numeric trap). Returns false so it
 *  can stand where a bool op result is expected, matching its twin. Message
 *  gated the same way `velo_cgfault_kind` is, for the same reason. */
static inline bool
velo_cgfault_kind_code(velo_error_code_t *velo__err, velo_error_code_t velo__c,
                       velo_lang_fault_kind_t velo__k)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = velo__c;
        if (!velo_cgfault_budget(velo__err, velo__k)) {
            velo_cgmsg(velo_lang_fault_text(velo__k));
        }
    }
    return false;
}

/** Latch a SPECIFIC error code alongside a RAW message the emitter already
 *  formatted in at compile time (a struct name, a method name) -- for the
 *  handful of faults whose wording the shared table cannot hold because it
 *  varies per call site, not per fixed kind. Returns false, matching its
 *  two siblings above. Message gated the same way, for the same reason. */
static inline bool
velo_cgfault_code_msg(velo_error_code_t *velo__err, velo_error_code_t velo__c,
                      const char *velo__msg)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = velo__c;
        velo_cgmsg(velo__msg);
    }
    return false;
}

/* fault(msg): the task faults here with @p velo__m's bytes as the message,
 * first-wins like every latch (a fault while evaluating msg keeps its own).
 * Truncated to the message buffer, the VM's nat_fault bound. */
static inline bool
velo_cgfault_msg_str(velo_error_code_t *velo__err, const velo_cgstr *velo__m)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = VELO_ERROR_LANG_RUNTIME;
        int velo__n = velo__m->velo__len > VELO_CG_FAULT_MSG_MAX
                          ? VELO_CG_FAULT_MSG_MAX
                          : (int)velo__m->velo__len;
        velo_cgmsgf("%.*s", velo__n, velo__m->velo__bytes);
    }
    return false;
}

/* exit(code): record the process status, request the global stop (every task
 * runs its cleanup), and unwind this task over its fault edge with the silent
 * VELO_ERROR_LANG_EXIT. First-wins like every latch. */
static inline bool
velo_cgexit(velo_error_code_t *velo__err, int64_t velo__code)
{
    if (*velo__err == VELO_SUCCESS) {
        velo_stop_signal_request_exit((int)(velo__code & 0xff));
        *velo__err = VELO_ERROR_LANG_EXIT;
    }
    return false;
}

/* A Domain join whose scope failed: the silent exit code when some task called
 * exit(), else the "spawned task failed" fault, its wording @p velo__base plus
 * the first failing child's @p velo__note. */
static inline void
velo_cgjoin_fault(velo_error_code_t *velo__err, const char *velo__base,
                  const char *velo__note)
{
    int velo__c;
    if (velo_stop_signal_exit_status(&velo__c)) {
        *velo__err = VELO_ERROR_LANG_EXIT;
        return;
    }
    *velo__err = VELO_ERROR_LANG_RUNTIME;
    char velo__jt[VELO_CG_FAULT_MSG_MAX];
    velo_lang_fault_join_text(velo__jt, sizeof velo__jt, velo__base,
                              velo__note);
    velo_cgmsgf("%s", velo__jt);
}

/* ---------------------------------------------------------------------------
 * The RUNNING TASK'S ERROR LATCH, reachable without a parameter
 *
 * The arena-backed helpers in cgobj.h (and cgfile.h / cgsock.h) take an arena
 * and their operands — most take no `velo_error_code_t *`. An arena allocation
 * that fails therefore has nowhere to report to, which would be a
 * SEGFAULT if the helper wrote through the NULL. Threading a latch parameter
 * through ~30 helper signatures would touch every emission site of each; this
 * slot is the one-copy alternative, and it is the exact shape the fault-site
 * slot above already established.
 *
 * THREAD-LOCAL, and BOUND AT EVERY TASK ENTRY, for the same reason the site
 * slot is reset there: the pointer names one task's `velo__status`, and a task
 * that inherited the previous task's binding would latch into a struct that is
 * not live. The emitter binds it beside `velo_cgsite_reset()` — the
 * running task's own latch in a fallible task, NULL in an infallible one.
 *
 * UNBOUND IS A REAL STATE, not an oversight: a task with no fallible operation
 * carries no `velo__status` at all, so there is nothing to latch into and
 * nothing downstream that would read it. `velo_cgalloc` (cgobj.h) reads the
 * false return as its cue to report and die in place instead.
 * ------------------------------------------------------------------------- */

/** The running task's error latch, or NULL when the task carries none. */
static VELO_THREAD_LOCAL velo_error_code_t *tl_velo_cg_err;

/** Bind the running task's latch — emitted at every task run_fn entry. */
static inline void
velo_cgerr_bind(velo_error_code_t *velo__err)
{
    tl_velo_cg_err = velo__err;
}

/**
 * Latch @p velo__c on the running task's latch, first-wins.
 * @return false when NO latch is bound, which is the caller's cue that this
 *         fault has no channel to ride and must be reported in place.
 */
static inline bool
velo_cgerr_latch(velo_error_code_t velo__c)
{
    if (tl_velo_cg_err == NULL) {
        return false;
    }
    if (*tl_velo_cg_err == VELO_SUCCESS) {
        *tl_velo_cg_err = velo__c;
    }
    return true;
}

/** The message-carrying twin of `velo_cgerr_latch`: same
 *  latch, same "no bound latch" signal, plus @p velo__k's fixed wording --
 *  latched only when THIS call is the one that sets the code (same reason
 *  `velo_cgfault_kind` gates on it; see that function's comment). */
static inline bool
velo_cgerr_latch_kind(velo_error_code_t velo__c, velo_lang_fault_kind_t velo__k)
{
    if (tl_velo_cg_err == NULL) {
        return false;
    }
    if (*tl_velo_cg_err == VELO_SUCCESS) {
        *tl_velo_cg_err = velo__c;
        if (!velo_cgfault_budget(tl_velo_cg_err, velo__k)) {
            velo_cgmsg(velo_lang_fault_text(velo__k));
        }
    }
    return true;
}

/** The latch of a call refused for depth: cold, so the guard that calls it
 *  is laid out as a compare and a not-taken branch in the caller. */
#if defined(__GNUC__)
__attribute__((cold))
#endif
static inline void
velo_cg_call_depth_fault(velo_error_code_t *velo__err)
{
    velo_cgfault_kind(velo__err, VELO_LANG_FAULT_CALL_DEPTH);
}

/** The recursion guard, emitted ahead of a call that may recurse (a call
 *  inside a cycle of the call graph, or through a function value): below
 *  the thread's stack floor it latches the VM's `call depth exceeded`
 *  instead. The callee then returns at its entry latch check, and the
 *  calling statement's fault edge positions the fault, as the VM's does. */
static inline void
velo_cg_call_depth(velo_error_code_t *velo__err)
{
    if (velo_stack_floor_reached()) {
        velo_cg_call_depth_fault(velo__err);
    }
}

/** The dead fall-through edge of a TOTAL `match` (the VM's
 *  UNREACHABLE opcode, same wording row). The checker proved an arm always
 *  matches (velo_ast_match_is_total), so no well-typed program reaches this.
 *  It rides the bound latch when there is one (the enclosing statement's fault
 *  edge then ends the task); a unit with no latch reports in place and stops,
 *  as velo_cgalloc_die does; with a latch the next latch check ends the task.
 * Needs no `velo__err` in scope, so every match lowering (sync, task step,
 * generator step; fallible or not) emits the same call. */
static inline void
velo_cgmatch_unreachable(void)
{
    if (!velo_cgerr_latch_kind(VELO_ERROR_LANG_RUNTIME,
                               VELO_LANG_FAULT_MATCH_UNREACHABLE)) {
        velo_lang_fault_print(
            stderr, NULL, 0, 0,
            velo_lang_fault_text(VELO_LANG_FAULT_MATCH_UNREACHABLE));
        fflush(NULL);
        velo_exit_restore_run();
        _Exit(1);
    }
}

/* The code-carrying form of velo_cgfault just above, for faults whose
 * SPECIFIC code the VM also reports (parity keys on it — chan close).
 * Returns false so it can stand where a bool op result is expected. */
static inline bool
velo_cgfault_code(velo_error_code_t *velo__err, velo_error_code_t velo__c)
{
    if (*velo__err == VELO_SUCCESS) {
        *velo__err = velo__c;
    }
    return false;
}

/* `Chan(N)`: mint bounded — the cap makes every send on a FULL channel a
 * park point (backpressure). NULL rides through untouched (the mint's OOM
 * check follows). */
static inline struct velo_chan *
velo_cgchan_new_cap(velo_chan_pool_t *velo__pool, size_t velo__cap)
{
    struct velo_chan *velo__ch = velo_chan_new(velo__pool);
    if (velo__ch != NULL) {
        velo_chan_set_limit(velo__ch, velo__cap);
    }
    return velo__ch;
}

/* `Chan(n)` of a computed @p velo__cap. A bad capacity latches and still yields
 * a channel: the rest of the statement may use it before the fault edge. */
static inline struct velo_chan *
velo_cgchan_new_computed(velo_chan_pool_t *velo__pool, int64_t velo__cap,
                         velo_error_code_t *velo__err)
{
    if (!velo_lang_chan_cap_ok(velo__cap)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_CHAN_CAPACITY);
        return velo_chan_new(velo__pool);
    }
    return velo_cgchan_new_cap(velo__pool, (size_t)velo__cap);
}

/* A `Chan()` mint its minting task may itself receive on (the checker's
 * rx_hold): held for the channel's life at the quiescence rule. */
static inline struct velo_chan *
velo_cgchan_rx_owner(struct velo_chan *velo__ch)
{
    velo_chan_rx_hold_owner(velo__ch); /* NULL-safe: an OOM mint */
    return velo__ch;
}

/* `close(ch)`: drop the minting scope's endpoint; a double close latches the
 * VM's exact fault code. */
static inline void
velo_cgchan_close(struct velo_chan *velo__ch, velo_error_code_t *velo__err)
{
    if (!velo_chan_close(velo__ch)) {
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_CHAN_CLOSED,
                                     VELO_LANG_FAULT_CHAN_CLOSE_TWICE);
    }
}

/* close(ch) + the per-iteration reclaim, fused: on a SUCCESSFUL close the
 * cell is recycled (unpooled + freed) on the spot. Emitted ONLY where the
 * census proved the channel local AND owned: minted in the close's own
 * statement list (lockstep with task_mints_chan — the pool below exists
 * only for a minting task), every mention a safe send/recv/close position
 * in that list, close last. The double-close fault path (else) never
 * recycles. The
 * loop `while: ch = Chan(); …; close(ch)` re-mints a fresh cell next pass;
 * without this the pool grew one cell per iteration to end of run. */
static inline void
velo_cgchan_close_recycle(velo_chan_pool_t *velo__pool,
                          struct velo_chan *velo__ch,
                          velo_error_code_t *velo__err)
{
    if (velo_chan_close(velo__ch)) {
        velo_chan_recycle(velo__pool, velo__ch);
    } else {
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_CHAN_CLOSED,
                                     VELO_LANG_FAULT_CHAN_CLOSE_TWICE);
    }
}

/* The LATCH-FIRST scalar send of a fallible program: a send is a
 * side effect another task observes, so it must not happen once the
 * statement has faulted — an argument C evaluated before this call (the
 * channel expression or the value) may have latched, and then @p velo__bits is
 * the fault edge's zero and @p velo__ch may be its NULL. The VM never reaches
 * the send at all. Emitted for a close-free program that threads a latch; a
 * latch-free program keeps the bare velo_chan_send_raw (nothing can fault). */
static inline bool
velo_cgchan_send_latched(struct velo_chan *velo__ch, int64_t velo__bits,
                         // uniform latch signature across the emitted runtime
                         // family; siblings write it
                         // NOLINTNEXTLINE(readability-non-const-parameter)
                         velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return false;
    }
    return velo_chan_send_raw(velo__ch, velo__bits);
}

/* The close-aware scalar send: evaluates the channel ONCE, faults (latched,
 * VM-exact code) instead of enqueueing on a closed channel. Emitted only for
 * a program that CONTAINS a close. Latch-first for velo_cgchan_send_latched's
 * reason. */
static inline bool
velo_cgchan_send_checked(struct velo_chan *velo__ch, int64_t velo__bits,
                         velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return false;
    }
    if (velo_chan_is_closed(velo__ch)) {
        return velo_cgfault_kind_code(velo__err, VELO_ERROR_CHAN_CLOSED,
                                      VELO_LANG_FAULT_CHAN_SEND_CLOSED);
    }
    return velo_chan_send_raw(velo__ch, velo__bits);
}

/* The RESERVED twins: emitted for a statement-position send
 * in a program with a bounded channel, right after the bounded-send park
 * (codegen_async_park.c) took a slot with velo_chan_send_reserve — so the push
 * consumes that reservation, and every arm that does NOT push gives it back
 * (a latched fault, a closed channel), or the slot would stay reserved and
 * the channel read full forever. Never park between the two. */
static inline bool
velo_cgchan_send_latched_reserved(
    struct velo_chan *velo__ch, int64_t velo__bits,
    // NOLINTNEXTLINE(readability-non-const-parameter)
    velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        velo_chan_send_unreserve(velo__ch);
        return false;
    }
    return velo_chan_send_reserved_raw(velo__ch, velo__bits);
}

static inline bool
velo_cgchan_send_checked_reserved(struct velo_chan *velo__ch,
                                  int64_t velo__bits,
                                  velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        velo_chan_send_unreserve(velo__ch);
        return false;
    }
    if (velo_chan_is_closed(velo__ch)) {
        velo_chan_send_unreserve(velo__ch);
        return velo_cgfault_kind_code(velo__err, VELO_ERROR_CHAN_CLOSED,
                                      VELO_LANG_FAULT_CHAN_SEND_CLOSED);
    }
    return velo_chan_send_reserved_raw(velo__ch, velo__bits);
}

/* The send of a CHANNEL element (Chan[Chan[T]]): the slot carries a counted
 * reference to @p velo__v, taken here and released again when nothing is
 * pushed; the receiver adopts it (velo_cgchan_adopt), the channel's teardown
 * releases it while it is still queued. @p velo__reserved: the bounded-send
 * park took the slot (velo_cgchan_send_*_reserved's contract); @p
 * velo__checked: the program closes channels, so a closed channel faults;
 * @p velo__err is NULL in a program with no latch. */
static inline bool
velo_cgchan_send_chan(struct velo_chan *velo__ch, struct velo_chan *velo__v,
                      bool velo__reserved, bool velo__checked,
                      velo_error_code_t *velo__err)
{
    if (velo__err != NULL && *velo__err != VELO_SUCCESS) {
        if (velo__reserved) {
            velo_chan_send_unreserve(velo__ch);
        }
        return false;
    }
    if (velo__checked && velo_chan_is_closed(velo__ch)) {
        if (velo__reserved) {
            velo_chan_send_unreserve(velo__ch);
        }
        return velo_cgfault_kind_code(velo__err, VELO_ERROR_CHAN_CLOSED,
                                      VELO_LANG_FAULT_CHAN_SEND_CLOSED);
    }
    velo_chan_set_slot_dtor(velo__ch, velo_chan_slot_release);
    velo_chan_retain(velo__v);
    int64_t velo__bits = (int64_t)(intptr_t)velo__v;
    bool velo__ok = velo__reserved
                        ? velo_chan_send_reserved_raw(velo__ch, velo__bits)
                        : velo_chan_send_raw(velo__ch, velo__bits);
    if (!velo__ok) {
        velo_chan_release(velo__v);
    }
    return velo__ok;
}

/* A received CHANNEL element: @p velo__bits is the sender's counted reference,
 * handed to the receiving task's pool (released at its free) so the channel
 * outlives a sender that ended. On OOM the reference is LEAKED, never
 * released: a bound name reads the channel, so releasing could free one
 * still in use. */
static inline void
velo_cgchan_adopt(velo_chan_pool_t *velo__pool, int64_t velo__bits)
{
    (void)velo_chan_pool_adopt(velo__pool,
                               (struct velo_chan *)(intptr_t)velo__bits);
}

/* A received CHANNEL element bound to a name whose previous channel no copy
 * outlives (velo/lang/chan_bind_plan.h): the hold velo_cgchan_adopt just
 * took becomes the name's own (@p velo__slot), releasing the channel the
 * name held before. */
static inline void
velo_cgchan_rebind(velo_chan_pool_t *velo__pool, int64_t *velo__slot,
                   int64_t velo__bits)
{
    velo_chan_pool_rebind(velo__pool, velo__slot,
                          (struct velo_chan *)(intptr_t)velo__bits);
}

/* A `Chan()` MINT bound to a name whose previous channel no copy outlives
 * (velo/lang/chan_bind_plan.h): the mint becomes the name's own hold
 * (@p velo__slot), releasing the channel the name held before. Only when
 * the statement has not faulted (@p velo__err NULL in a program that
 * cannot): a faulted store keeps the name's old channel. */
static inline struct velo_chan *
velo_cgchan_rebind_mint(velo_chan_pool_t *velo__pool, int64_t *velo__slot,
                        struct velo_chan *velo__ch,
                        const velo_error_code_t *velo__err)
{
    if (velo__err == NULL || *velo__err == VELO_SUCCESS) {
        velo_chan_pool_rebind(velo__pool, velo__slot, velo__ch);
    }
    return velo__ch;
}

/* char(cp): validate a code point is a Unicode scalar value; the char itself is
 * the int64 code point (int-represented). Faults on a non-scalar value. Here in
 * the always-present scalar runtime (not cgobj.h) so a char program that uses
 * no strings still resolves it. */
static inline int64_t
velo_cgchar(int64_t velo__cp, velo_error_code_t *velo__err)
{
    if (!velo_utf8_is_scalar(velo__cp)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_CHAR_SCALAR);
        return 0;
    }
    return velo__cp;
}

/* Null-check a struct receiver that is being FIELD-ACCESSED as a TEMPORARY — an
 * inline value that must not be re-evaluated (a call result, `c.unwrap().x`).
 * @p velo__recv is passed BY VALUE, so the expression producing it is evaluated
 * exactly once; a re-usable receiver (an ident, a field read) instead gets the
 * inline `recv != NULL ? recv->f : (fault, 0)` double-read, which a call cannot
 * take. On None this faults the same way and returns @p velo__zero — a caller-
 * supplied FAULT struct of the receiver's type (`&(struct <T>){...}`, every
 * container field its `velo_cg_oom_*` singleton, the rest zero) — so the
 * subsequent field read yields that field's fault-edge value (matching
 * emit_native_zero) rather than dereferencing NULL. */
static inline void *
velo_cgnullchk(void *velo__recv, velo_error_code_t *velo__err, void *velo__zero)
{
    if (velo__recv != NULL) {
        return velo__recv;
    }
    velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET);
    return velo__zero;
}

/** Float division, faulting (and yielding 0.0) on a zero divisor: the rule
 *  is velo_lang_fdiv (float_ops.h), the VM's DIV_FLOAT arm. */
static inline double
velo_cgdiv_f(double velo__a, double velo__b, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    double velo__q = velo_lang_fdiv(velo__a, velo__b, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DIV_ZERO);
        return 0.0;
    }
    return velo__q;
}

/** Float `**`: velo_lang_fpow (float_ops.h), the VM's POW_FLOAT arm. Never
 *  faults (nan/inf like the interpreter), so no latch. */
static inline double
velo_cgpow_f(double velo__a, double velo__b)
{
    return velo_lang_fpow(velo__a, velo__b);
}

/** `int(x)` of a float: velo_lang_f2i (float_ops.h), the VM's rule --
 *  truncate toward zero, or FAULT (yielding 0) for a nan/inf/|x| >= 2^63 that
 *  no int64 holds. The raw `(int64_t)` cast it
 *  replaces was C UB there. */
static inline int64_t
velo_cgf2i(double velo__x, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    int64_t velo__i = velo_lang_f2i(velo__x, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FLOAT_TO_INT);
        return 0;
    }
    return velo__i;
}

/** `round(x)`: velo_lang_fround (float_ops.h; rint, half to even, then the
 *  same fit test and fault as velo_cgf2i). */
static inline int64_t
velo_cgfround(double velo__x, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    int64_t velo__i = velo_lang_fround(velo__x, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FLOAT_TO_INT);
        return 0;
    }
    return velo__i;
}

/** `@flags` enum membership `f in x`: every set bit of f present in x.
 *  A helper (not inline emission) so each operand is evaluated exactly once —
 *  `(x & f) == f` spelled textually would evaluate f twice. Takes int64s; a
 *  C enum argument converts implicitly. */
static inline bool
velo_cg_flags_in(int64_t velo__x, int64_t velo__f)
{
    return (velo__x & velo__f) == velo__f;
}

/**
 * Opaque identity over an int64. The emitter calls this on
 * whichever side of a `==`/`!=` is itself `(x & C)` / `(x | C)` with a
 * literal int operand — a legal velo program can write that shape (`x` is a
 * runtime value, so the comparison is NOT always true/false to the
 * program), but GCC's `-Wtautological-compare` ("bitwise comparison")
 * pattern-matches it purely syntactically: a literal bounds the bitwise op's
 * possible result, and the comparison's OTHER side is also a literal (or
 * folds to one), so the front end flags it before any real analysis of `x`.
 * `tools/codegen_parity.cflags` keeps that warning fatal on purpose — it is
 * the same flag that catches an emitter bug collapsing two distinct source
 * identities onto one C variable (the SELF-comparison form, `a >= a`, which
 * this helper is never used for and must stay reachable). A plain function
 * call breaks only the syntactic match: the front end's STRIP_NOPS looks
 * through a cast but not through a call, so wrapping one operand here hides
 * the bitwise op's literal from the pattern while changing nothing at
 * runtime (verified with gcc 15 at -O0 and -O2: the call inlines away and no
 * warning resurfaces post-inlining, since the check runs on the parsed tree
 * before gimplification).
 */
static inline int64_t
velo_cgbitcmp_opaque(int64_t velo__x)
{
    return velo__x;
}

/**
 * The pointer twin of velo_cgbitcmp_opaque: an opaque identity
 * over a pointer, so a struct's self-comparison `a == a` does not reach GCC's
 * `-Wtautological-compare` as two bare identical operands. A plain call is
 * invisible to the front end's STRIP_NOPS and inlines away.
 */
static inline const void *
velo_cgptrcmp_opaque(const void *velo__p)
{
    return velo__p;
}

/** Floored integer division, faulting (and yielding 0) on a zero divisor. */
static inline int64_t
velo_cgfloordiv_i(int64_t velo__a, int64_t velo__b,
                  velo_error_code_t *velo__err)
{
    if (velo__b == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DIV_ZERO);
        return 0;
    }
    return velo_lang_ifloordiv(velo__a, velo__b);
}

/** Floored modulo, faulting (and yielding 0) on a zero divisor. */
static inline int64_t
velo_cgmod_i(int64_t velo__a, int64_t velo__b, velo_error_code_t *velo__err)
{
    if (velo__b == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_MOD_ZERO);
        return 0;
    }
    return velo_lang_imod(velo__a, velo__b);
}

/** Integer power, faulting (and yielding 0) on a negative exponent. */
static inline int64_t
velo_cgpow_i(int64_t velo__base, int64_t velo__exp,
             velo_error_code_t *velo__err)
{
    if (velo__exp < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_POW_NEG_EXP);
        return 0;
    }
    return velo_lang_ipow(velo__base, velo__exp);
}

/** Left shift, faulting (and yielding 0) on a shift outside [0, 64):
 *  velo_lang_ishl (int_ops.h), the VM's SHL_INT arm. */
static inline int64_t
velo_cgshl_i(int64_t velo__a, int64_t velo__b, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    int64_t velo__r = velo_lang_ishl(velo__a, velo__b, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SHIFT_RANGE);
        return 0;
    }
    return velo__r;
}

/** Arithmetic right shift, faulting (and yielding 0) on a shift outside
 *  [0, 64): velo_lang_ishr (int_ops.h), the VM's SHR_INT arm. */
static inline int64_t
velo_cgshr_i(int64_t velo__a, int64_t velo__b, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    int64_t velo__r = velo_lang_ishr(velo__a, velo__b, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SHIFT_RANGE);
        return 0;
    }
    return velo__r;
}

/** Float modulo `a % b` (sign of the divisor), faulting on a zero divisor:
 *  velo_lang_fmod (float_ops.h), the VM's MOD_FLOAT arm. */
static inline double
velo_cgmod_f(double velo__a, double velo__b, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    double velo__r = velo_lang_fmod(velo__a, velo__b, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_MOD_ZERO);
        return 0.0;
    }
    return velo__r;
}

/** Float floor-division `a // b` -> floor(a / b), faulting on a zero divisor:
 *  velo_lang_ffloordiv (float_ops.h), the VM's FLOORDIV_FLOAT arm. */
static inline double
velo_cgfloordiv_f(double velo__a, double velo__b, velo_error_code_t *velo__err)
{
    int velo__ok = 0;
    double velo__q = velo_lang_ffloordiv(velo__a, velo__b, &velo__ok);
    if (!velo__ok) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DIV_ZERO);
        return 0.0;
    }
    return velo__q;
}

/* --- abs / min / max (scalar) --------------------------------------------- *
 * An all-int min/max compares AS INTEGERS through velo_lang_imin/imax
 * (int_ops.h) and an all-float one as double (a mixed call is a
 * compile error), both matching the VM's nat_minmax. abs is the VM's own
 * velo_lang_iabs, so the INT64_MIN wrap is one rule. */

/** Absolute value: velo_lang_iabs, the VM's rule (abs(INT64_MIN) wraps to
 *  INT64_MIN). */
static inline int64_t
velo_cgabs_i64(int64_t velo__x)
{
    return velo_lang_iabs(velo__x);
}

/** Integer max, compared as integers: velo_lang_imax (int_ops.h), the VM's
 *  all-int nat_minmax arm. */
static inline int64_t
velo_cgmax_i64(int64_t velo__a, int64_t velo__b)
{
    return velo_lang_imax(velo__a, velo__b);
}

/** Integer min, compared as integers: velo_lang_imin (int_ops.h). */
static inline int64_t
velo_cgmin_i64(int64_t velo__a, int64_t velo__b)
{
    return velo_lang_imin(velo__a, velo__b);
}

/** Float max. */
static inline double
velo_cgmax_f64(double velo__a, double velo__b)
{
    return velo__b > velo__a ? velo__b : velo__a;
}

/** Float min. */
static inline double
velo_cgmin_f64(double velo__a, double velo__b)
{
    return velo__b < velo__a ? velo__b : velo__a;
}

/* --- range: a by-value {start, step, len} --------------------------------- *
 * `range(...)` computes len with an overflow-free count formula (step is a
 * positive literal, gated by range_call_ok); the checked getter counts a
 * negative index from the end and computes start + i*step in unsigned to avoid
 * signed overflow (matching velo_lang_range_at). */

typedef struct velo_cgrange {
    int64_t velo__start;
    int64_t velo__step;
    int64_t velo__len;
} velo_cgrange;

/** Build a range value; len is the VM's own count (velo_lang_irange_len,
 *  int_ops.h -- a signed `(stop - start + step - 1) / step`
 *  would wrap to <= 0 on a wide span). The gate admits a positive
 *  int-literal step only (native_range_ok), but the count is total. */
static inline velo_cgrange
velo_cgrange_new(int64_t velo__start, int64_t velo__stop, int64_t velo__step)
{
    velo_cgrange velo__r;
    velo__r.velo__start = velo__start;
    velo__r.velo__step = velo__step;
    velo__r.velo__len =
        velo_lang_irange_len(velo__start, velo__stop, velo__step);
    return velo__r;
}

/** `sum(r, start)` of a range value (velo_lang_irange_sum, the VM's own). */
static inline int64_t
velo_cgrange_sum(velo_cgrange velo__r, int64_t velo__start)
{
    return velo_lang_irange_sum(velo__r.velo__start, velo__r.velo__step,
                                velo__r.velo__len, velo__start);
}

/** `sum(r, start)` of a range value with a float start
 *  (velo_lang_irange_sum_f64, the VM's own). */
static inline double
velo_cgrange_sum_f64(velo_cgrange velo__r, double velo__start)
{
    return velo_lang_irange_sum_f64(velo__r.velo__start, velo__r.velo__step,
                                    velo__r.velo__len, velo__start);
}

/** Checked range indexing: a negative index counts from the end; out of range
 *  latches a runtime error and yields 0. */
static inline int64_t
velo_cgrange_at(velo_cgrange velo__r, int64_t velo__i,
                velo_error_code_t *velo__err)
{
    if (velo__i < 0) {
        velo__i += velo__r.velo__len;
    }
    if (velo__i < 0 || velo__i >= velo__r.velo__len) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        return 0;
    }
    /* start + i*step unsigned: the same rule as velo_lang_range_at (range.c)
     * and velo_lang_islice_at (int_ops.h). */
    return (int64_t)((uint64_t)velo__r.velo__start +
                     (uint64_t)velo__i * (uint64_t)velo__r.velo__step);
}

#endif /* VELO_LANG_CGRT_H */
