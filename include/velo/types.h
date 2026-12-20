/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file types.h
 * @brief Global domain data structure definitions for the Velo project.
 *
 * @details This file serves as the centralized, project-wide data dictionary.
 * It defines the passive "data shapes" and domain models specific to the Velo
 * business logic. To maintain fast compilation speeds and prevent architectural
 * erosion, strict encapsulation boundaries govern this file.
 *
 * @note 🔒 KEEP THIS HEADER LIGHT
 *       Included by many files. No <stdio.h>, <stdlib.h>, <string.h>,
 * <pthread.h>. Use forward declarations for external utilities (e.g.,
 * velo_mutex, spsc_queue). Implementation details belong in source files, not
 * types.
 *
 * @note CRITICAL ARCHITECTURAL GUARDRAILS & CHECKPOINT CRITERIA:
 * Before defining a data type or including a header here, evaluate the
 * following "KEEP" criteria. If a component fails any criteria, it MUST live in
 * its own self-contained module header (e.g., utils/spsc_queue.h).
 *
 * 1. DOMAIN SPECIFICITY CRITERION (Velo-Specific Data Only)
 *    - KEEP ONLY data types that are inherently unique to the Velo application
 *      layer (e.g., velo_task_header_t).
 *    - FORBIDDEN: Generic algorithmic, behavioral, or system data structures.
 *
 * 2. STRUCTURAL PASSIVITY CRITERION (No Embedded Mechanics)
 *    - KEEP ONLY pure, passive data aggregates (Plain Old Data / structural
 *      layouts).
 *    - FORBIDDEN: Behavioral types that govern execution lifecycles, memory
 *      management mechanics, concurrency, or thread synchronization.
 *
 * 3. ZERO COUPLING CRITERION (Forward Declarations for Subsystems)
 *    - KEEP THIS FILE FREE of heavy system dependencies or external component
 *      definitions.
 *    - RULES FOR COMPOSITION: When a domain structure incorporates an external
 *      utility (e.g., an SPSC queue or reference counter), DO NOT include its
 *      header. Use an opaque forward declaration (e.g., `struct SpscQueue;`)
 *      and reference it via pointer.
 *
 * 4. FREESTANDING DEPENDENCY ONLY (Lightweight Footprint)
 *    - ALLOWED INCLUSIONS: Only standard, freestanding, type-defining headers.
 *    - EXAMPLES: <stdint.h> (uint32_t), <stdbool.h> (bool),
 *                <stddef.h> (size_t).
 */
#ifndef VELO_TYPES_H
#define VELO_TYPES_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/limits.h"
#include "velo/macros.h"
#include "velo/ref.h"
#include "velo/version.h"

/* ========================================================================== */
/* MODULE FORWARD DECLARATIONS                                                */
/* ========================================================================== */

/* Isolated concurrency utility; defined in utils/spsc_queue.h */
struct velo_spsc_queue;
struct velo_mutex;
struct velo_cond;
/* Runtime-provisioned per-task storage block (see velo/task.h, the storage
 * spec). Referenced by pointer from the task header; defined below the arena.
 */
struct velo_task_storage_block;
struct velo_nursery;

// ============================================================================
// 1. PRIMITIVE CONSTANTS & MACROS
// ============================================================================

/* VELO_CONFIG_MAX_TASKS and VELO_CONFIG_MAX_SCHEDULERS are defined in config.h
 */

// ============================================================================
// 2. ENUMERATIONS
// ============================================================================

/**
 * @enum velo_error_code_t
 * @brief Structured error classification codes.
 */
// error codes are grouped by category with an explicit base per category (0,
// 100, 200, ...); the rest count up from it
// NOLINTNEXTLINE(cert-int09-c,readability-enum-initial-value)
typedef enum {
    /* ----------------------------------------------------
     * Category 0: Velo Kernel / General Success Codes (0 - 99)
     * ---------------------------------------------------- */
    VELO_SUCCESS = 0,
    VELO_ERROR_GENERIC,
    VELO_ERROR_OUT_OF_MEMORY,
    VELO_ERROR_INVALID_ARGUMENT,
    VELO_ERROR_NOT_IMPLEMENTED,
    VELO_ERROR_MEMORY_BUDGET, /**< An allocation a Domain's memory budget
                                 refused (velo/memory_budget.h): a fault
                                 positioned like VELO_ERROR_OUT_OF_MEMORY. */
    VELO_ERROR_DEADLINE,      /**< A child its Domain's deadline cancelled: the
                                 code its failed future carries
                                 (velo_nursery_expire), read as a value by
                                 `await h ! TaskFault`. */

    /* ----------------------------------------------------
     * Category 1: Scheduler & Work-Stealing Faults (100 - 199)
     * ---------------------------------------------------- */
    VELO_ERROR_SCHEDULER_FULL = 100,
    VELO_ERROR_TASK_NOT_FOUND,
    VELO_ERROR_WORK_STEAL_COLLISION,
    VELO_ERROR_TASK_BLOCKED,       /**< A directly-driven task suspended itself
                                      (see velo_task_drive) — nothing can wake a
                                      task that has no scheduler, so BLOCKED there
                                      is a contract violation, not a state. */
    VELO_ERROR_TASK_NOT_MESSAGING, /**< A LIGHT task tried to park on a mailbox
                                      it does not have (see
                                      VELO_TASK_BLOCK_RECEIVE_CHECKED). Nothing
                                      can wake it — a light owner's nursery
                                      drain returns `outstanding` without
                                      draining — so parking would HANG. Raised
                                      instead. */

    /* ----------------------------------------------------
     * Category 2: Multi-Stack Coroutine Exceptions (200 - 299)
     * ---------------------------------------------------- */
    VELO_ERROR_STACK_OVERFLOW = 200,
    VELO_ERROR_STACK_UNDERFLOW,

    /* ----------------------------------------------------
     * Category 3: Bus / Mailbox Communication Routing (300 - 399)
     * ---------------------------------------------------- */
    VELO_ERROR_BUS_FULL = 300,
    VELO_ERROR_MAILBOX_SATURATED,
    VELO_ERROR_IO_WAITERS_FULL, /**< Scheduler IO-waiter registry is full. */
    VELO_ERROR_TIMERS_FULL,     /**< Scheduler timer registry is full.      */
    VELO_ERROR_FUTURE_AWAITERS_FULL, /**< Scheduler future-waiter registry
                                        full.*/
    VELO_ERROR_FUTURE_BROKEN,        /**< A future was abandoned by its producer
                                        unresolved (see velo_promise_break).        */
    VELO_ERROR_CHAN_CLOSED, /**< A channel op hit a CLOSED channel: send after
                               close, recv on closed-and-empty, or a double
                               close (see velo_chan_close). */
    VELO_ERROR_SEND_WAITERS_FULL, /**< Scheduler send-space registry OOM: a
                                     producer could not park on a full mailbox
                                     (see velo_task_send_wait). Its own code
                                     rather than the future-waiter one — the
                                     park has two allocations behind it (this
                                     table and the wake cell) and neither is
                                     the future REGISTRY, so reporting that
                                     would send a reader to the wrong knob. */

    /* ----------------------------------------------------
     * Category 4: Extension Domain Elements (JSON / Codecs) (1000+)
     * ---------------------------------------------------- */
    VELO_ERROR_JSON_SYNTAX = 1000,
    VELO_ERROR_JSON_MALFORMED,
    VELO_ERROR_JSON_UNEXPECTED_EOF,

    /* ----------------------------------------------------
     * Category 5: Regular Expression Engine (1100+)
     * ---------------------------------------------------- */
    VELO_ERROR_REGEX_SYNTAX = 1100, /**< Malformed pattern at compile time.  */
    VELO_ERROR_REGEX_PROGRAM_FULL,  /**< The program would pass its cap
                                       (VELO_CONFIG_REGEX_MAX_PROGRAM).    */
    VELO_ERROR_REGEX_TOO_MANY_GROUPS, /**< Pattern exceeds MAX_GROUPS.        */
    VELO_ERROR_REGEX_TOO_MANY_THREADS, /**< Matcher exceeds MAX_THREADS.      */
    VELO_ERROR_REGEX_NO_MATCH, /**< Input did not match the pattern.          */
    VELO_ERROR_REGEX_STEP_BUDGET, /**< A match spent its step budget
                                     (VELO_CONFIG_REGEX_MAX_STEPS).      */

    /* ----------------------------------------------------
     * Category 6: Lisp Evaluator (1200+)
     * ---------------------------------------------------- */
    VELO_ERROR_LISP_UNBOUND = 1200, /**< Reference to an unbound symbol.      */
    VELO_ERROR_LISP_NOT_CALLABLE,   /**< Head of a call form is not callable. */
    VELO_ERROR_LISP_BAD_ARITY,      /**< Wrong number of arguments.           */
    VELO_ERROR_LISP_TYPE,           /**< Argument of the wrong value type.    */

    /* ----------------------------------------------------
     * Category 7: domain.velo language front-end (1300+)
     * ---------------------------------------------------- */
    VELO_ERROR_LANG_SYNTAX = 1300, /**< Unrecognised input / malformed token. */
    VELO_ERROR_LANG_INDENT,        /**< Bad indentation (not a multiple of the
                                      unit, tab in indent, or unindent that
                                      matches no enclosing level).             */
    VELO_ERROR_LANG_UNEXPECTED, /**< Parser saw a token it did not expect.  */
    VELO_ERROR_LANG_NAME,       /**< Reference to an unbound name at runtime. */
    VELO_ERROR_LANG_RUNTIME, /**< Runtime fault: type mismatch, divide by zero,
                               unsupported construct.                         */
    VELO_ERROR_LANG_TYPE,    /**< Static type error: an annotation/expression
                               type conflict caught before execution.         */
    VELO_ERROR_LANG_UNSUPPORTED, /**< A construct is not supported in this
                                    position by this backend (e.g. the tree-
                                    walker's nested sleep / with / spawn). NOT a
                                    catchable runtime exception. */
    VELO_ERROR_LANG_MAIN_ERROR,  /**< The entry task `main` returned its ERROR
                                    half (`-> T ! E`): the driver
                                    has already rendered it to stderr (the
                                    error struct's `__str__`, else the opaque
                                    `#<Name>` form) before this rc reached the
                                    caller. DISTINCT from VELO_ERROR_LANG_RUNTIME
                                    (a runtime FAULT) on purpose — a `main`
                                    returning its own programmed error is not
                                    the same event as a divide-by-zero, and the
                                    two must never be confused at the exit-
                                    status/report layer even though both
                                    currently map to process exit 1. */
    VELO_ERROR_LANG_DEADLOCK,    /**< The run ended with tasks still PARKED
                                    and nothing able to wake them:
                                    no task can run and no timer, I/O wait or
                                    message is pending. The host has already
                                    cancelled and drained the task tree
                                    (single-core) before reporting it; a
                                    runtime-error report, process exit 1. */
    VELO_ERROR_LANG_EXIT,        /**< The language's `exit(code)`: the task that
                                    called it unwinds as for a fault, but
                                    reports nothing; the process status is
                                    the code (velo_stop_signal_exit_status). */

    /* ----------------------------------------------------
     * Category 9: File IO (1400+)
     * ---------------------------------------------------- */
    VELO_ERROR_FILE_OPEN =
        1400,               /**< Could not open the file (missing/perms). */
    VELO_ERROR_FILE_READ,   /**< Error while reading the file.            */
    VELO_ERROR_FILE_DENIED, /**< Refused by the --file-root sandbox: an
                                 absolute path under a root, or a relative
                                 one that resolves outside it ('..', or a
                                 symlink that would escape). Distinct from
                                 VELO_ERROR_FILE_OPEN so a caller (and the
                                 escape-test pins) can tell "the sandbox said
                                 no" apart from an ordinary missing file
                                 (backlog #80 slice 80-1). */
    /* The failure kinds of an open (docs/file-api-design.md section 4.5,
     * `fs.ErrorKind`); VELO_ERROR_FILE_OPEN stays every other one. */
    VELO_ERROR_FILE_NOT_FOUND = 1403, /**< No such file or directory. */
    VELO_ERROR_FILE_PERMISSION,       /**< The OS refused the access. */
    VELO_ERROR_FILE_EXISTS,           /**< "x": the path exists. */
    VELO_ERROR_FILE_NOT_DIR,   /**< A path component is not a directory. */
    VELO_ERROR_FILE_IS_DIR,    /**< A directory where a file was wanted. */
    VELO_ERROR_FILE_NOT_EMPTY, /**< A directory that holds entries. */
    VELO_ERROR_FILE_NO_SPACE,  /**< No space or quota left. */
    /** The File has no position to move (a pipe, a socket, a terminal):
     *  `fs.seek`. */
    VELO_ERROR_FILE_NOT_SEEKABLE,
    /** A write to a File failed and nothing checked it: the code of the
     *  fault `close` or a `with` exit raises for a latched write error
     *  (docs/file-api-design.md 4.3), never an IoError's. */
    VELO_ERROR_FILE_WRITE,
    /** Refused by the World the task runs in (velo/world.h): an effect it
     *  cannot simulate, a child process or a socket. An IoError code, so the
     *  program's own error path runs. */
    VELO_ERROR_FILE_SIMULATED,
    /** More bytes than the caller's cap: `fs.read_file`'s `max_bytes`, a
     *  `subprocess.run` stream past `max_output`. An IoError code (the
     *  EXPECTED half): the input is hostile or wrong, not the program. */
    VELO_ERROR_FILE_TOO_LARGE,

    /* ----------------------------------------------------
     * Category 10: Sockets (1500+)
     * ---------------------------------------------------- */
    VELO_ERROR_SOCKET_CONNECT =
        1500,                 /**< connect() failed (refused/absent peer). */
    VELO_ERROR_SOCKET_LISTEN, /**< listen() failed (bind/in-use).        */
    VELO_ERROR_SOCKET_READ,   /**< sock_read() failed (a peer/fd error, not a
                                   bad `max` -- that FAULTS instead). */
    VELO_ERROR_SOCKET_WRITE,  /**< sock_write() failed (a peer/fd error, not a
                                   closed Socket -- that FAULTS instead). */
    VELO_ERROR_SOCKET_READ_TIMEOUT,    /**< sock_read(..., timeout=) hit its
                                      deadline before the fd became readable --
                                      the EXPECTED half of the union (an
                                      `IoError` VALUE), same posture as
                                      VELO_ERROR_SOCKET_READ, never a fault: a
                                      slow client is an ordinary event a server
                                      handles. Distinct from
                                      SOCKET_READ so a caller (and the timeout
                                      pins) can tell "the peer/fd failed" apart
                                      from "the deadline passed with the fd
                                      never becoming ready". */
    VELO_ERROR_SOCKET_WRITE_TIMEOUT,   /**< sock_write(..., timeout=) hit its
                                     deadline before every byte went out -- the
                                     write twin of VELO_ERROR_SOCKET_READ_
                                     TIMEOUT, the EXPECTED half of
                                     the union (an `IoError` VALUE), never a
                                     fault: a client that stops reading (so the
                                     kernel send buffer on this end never
                                     drains) is an ordinary event a server
                                     handles. Distinct from SOCKET_WRITE so a
                                     caller (and the timeout pins) can tell
                                     "the peer/fd failed" apart from "the
                                     deadline passed with the peer never
                                     draining the buffer". */
    VELO_ERROR_SOCKET_ACCEPT_TIMEOUT,  /**< accept(..., timeout=) hit its
                                    deadline before a peer connected -- the
                                    accept twin of VELO_ERROR_SOCKET_READ_
                                    TIMEOUT, the EXPECTED half of
                                    the union (an `IoError` VALUE), never a
                                    fault: it is how a server's accept loop
                                    gets a periodic wakeup to poll a graceful-
                                    stop signal between connections, not an
                                    error condition. A failure to accept is
                                    VELO_ERROR_SOCKET_ACCEPT. */
    VELO_ERROR_SOCKET_WRITE_FD,        /**< sock_write() failed and the peer
                                    did not close or reset the stream: an I/O
                                    error, no kernel memory. Distinct
                                    from SOCKET_WRITE, which a peer that closed
                                    or reset the stream reports, so that a caller
                                    can tell "nobody reads this any more" from
                                    "the bytes were lost". */
    VELO_ERROR_SOCKET_CONNECT_TIMEOUT, /**< connect(..., timeout=) hit its
                                   deadline before the peer answered, the
                                   name lookup included: the EXPECTED half of
                                   the union (an `IoError` VALUE), never a
                                   fault. Distinct from SOCKET_CONNECT so a
                                   caller can tell a refused dial from a
                                   silent one. */
    VELO_ERROR_SOCKET_ACCEPT, /**< accept(..., timeout=) found a peer waiting
                                   but could not take it: the process or the
                                   system is out of descriptors or buffers. The
                                   EXPECTED half (an `IoError` VALUE): the peer
                                   stays queued, so a server backs off and
                                   accepts again. */
    VELO_ERROR_SOCKET_RESOLVER_BUSY, /**< connect() to a name found the name
                                   lookup queue full (many lookups stalled
                                   at once): nothing was dialed. The
                                   EXPECTED half (an `IoError` VALUE), and
                                   local overload, not the peer's answer:
                                   distinct from SOCKET_CONNECT so a caller
                                   backs off and retries instead of treating
                                   the peer as refused. */

    /* ----------------------------------------------------
     * Category 11: Value parsing (1600+)
     * ---------------------------------------------------- */
    VELO_ERROR_PARSE_INT = 1600, /**< int(s): the string did not parse (or
                                      overflowed int64). */
    VELO_ERROR_PARSE_FLOAT,      /**< float(s): the string did not parse.     */
    VELO_ERROR_ENUM_VALUE = 1603, /**< <Enum>.of(n): no member has the value
                                       n (1602 is left unassigned). */

    /* ----------------------------------------------------
     * Category 12: Refinement types (1700+)
     * ---------------------------------------------------- */
    VELO_ERROR_REFINE = 1700, /**< <Refine>.of(v): the value does not satisfy
                                   the refinement's predicate. */

    /* ----------------------------------------------------
     * Category 14: Subprocesses (1900+)
     * ---------------------------------------------------- */
    VELO_ERROR_SUBPROCESS_START = 1900, /**< A command could not be started. */
    VELO_ERROR_SUBPROCESS_NOT_FOUND =
        1901, /**< The program does not exist or is not on PATH. */
    VELO_ERROR_SUBPROCESS_LOST =
        1902, /**< The launcher went away: the outcome is unknown. */
    VELO_ERROR_SUBPROCESS_NO_LAUNCHER =
        1903, /**< This host started no launcher (velo/launcher.h). */
    VELO_ERROR_SUBPROCESS_NO_STREAM =
        1904, /**< A task's slot has no descriptor a child could inherit. */

    /* ----------------------------------------------------
     * Category 13: Numerical guards (1800+)
     * ---------------------------------------------------- */
    VELO_ERROR_TRAP_NUMERIC = 1800 /**< A non-finite value (NaN or +/-Inf) was
                                        stored into an Array/Tensor element
                                        while the numerical guard was armed. Its
                                      own code rather than
                                      VELO_ERROR_LANG_RUNTIME because natively
                                      the code is the WHOLE report beside the
                                      position — there is no message channel to
                                      say which guard fired. */
} velo_error_code_t;

/**
 * @enum velo_task_status_t
 * @brief Execution outcome return codes handled by the scheduler dispatch core.
 */
typedef enum {
    VELO_TASK_STATUS_INIT,  // Allocated but setup not completed.
    VELO_TASK_STATUS_READY, // Setup done, ready to run.
    VELO_TASK_STATUS_YIELD, // Active state
    /**
     * Task has voluntarily suspended itself waiting for an external event.
     * The runtime will NOT automatically re-queue the task when a message
     * arrives — @ref velo_task_send and @ref velo_scheduler_dispatch_inbound
     * set @c sched_state to @ref VELO_TASK_STATUS_READY as a hint, but the
     * task remains off every scheduler queue.
     *
     * STALE AS WRITTEN, and corrected here rather than deleted because the
     * wrong version misled an analysis: NEITHER PATH TOUCHES A PLAIN-BLOCKED
     * TASK'S HEADER ANY MORE. The unconditional hint write was real when this
     * was written and went away with the BLOCKED_RECEIVE wake — both delivery
     * sites now say "plain BLOCKED tasks arrange their own wakeup and are
     * deliberately left untouched". The surviving write is gated on
     * @ref VELO_TASK_STATUS_BLOCKED_RECEIVE; see its documentation below.
     *
     * CONTRACT: this status is RETURNED BY THE REGISTERED PARK PRIMITIVES
     * — @ref velo_io_wait, @ref velo_task_sleep_ms, @ref velo_future_await
     * — each of which enrols the task in a per-scheduler registry that
     * both HOLDS A REFERENCE and performs the re-queue. Hand-returning it
     * is not a supported shape (the bare-park VELO_TASK_BLOCK macro that
     * invited it was removed): a hand-park registers with nobody, needs a
     * hand-arranged keeper reference AND wake, and the scheduler's park
     * arm asserts the keeper in debug builds.
     */
    VELO_TASK_STATUS_BLOCKED,
    /**
     * Specialisation of @ref VELO_TASK_STATUS_BLOCKED set by tasks that are
     * waiting specifically for an inbound mailbox message.
     *
     * Unlike plain @ref VELO_TASK_STATUS_BLOCKED, the runtime DOES wake this
     * task automatically: when a message is delivered into its mailbox (via the
     * local-send shortcut in @ref velo_task_send or by
     * @ref velo_scheduler_dispatch_inbound), the task is transitioned to
     * @ref VELO_TASK_STATUS_READY and re-queued onto its OWN home scheduler.
     * A woken receiver never migrates to another scheduler.  The task therefore
     * does NOT need to arrange its own wakeup — it just needs to return to this
     * state whenever its mailbox is empty.
     *
     * THAT TRANSITION IS NOT A CROSS-THREAD WRITE, though it reads like one:
     * both paths reach the header only on its HOME SCHEDULER'S THREAD —
     * @ref velo_task_send's shortcut fires only when the sender shares the
     * target's scheduler, and dispatch_inbound runs on the draining owner.
     * velo_task_wake_on_message asserts it (debug builds).
     */
    VELO_TASK_STATUS_BLOCKED_RECEIVE,
    VELO_TASK_STATUS_TERMINATING, // Long termination phase on going.
    VELO_TASK_STATUS_SUCCESS,     // Finished or TERMINATED
    VELO_TASK_STATUS_FAILURE, // Encountered an error; terminate immediately.
    /**
     * Not a real run state: the runtime invokes a task's @c run_fn with a light
     * query task in this @c sched_state to ask for its @ref velo_task_info_t.
     * The @c VELO_TASK_ENTRY_* dispatch macros answer it (see task.h); a task
     * never enters this state itself. Kept last so the run-state values above
     * stay stable.
     */
    VELO_TASK_STATUS_INFO,
} velo_task_status_t;

/**
 * @brief Scheduling priority band for a task (see @ref velo_task_header_t
 *        @c priority). The scheduler keeps one ready queue per band and always
 *        runs the highest band (lowest index) with ready work — strict
 * priority. Values are SIGNED, -4 (highest) .. +3 (lowest), NORMAL = 0.
 */
typedef enum {
    VELO_PRIORITY_CRITICAL = -4,  /**< Engine/core system-repair work (resource
                                       exhaustion, structure scaling). Reserved
                                       BY CONVENTION for engine/core code — to
                                       be permission-gated once the security
                                       model exists; until then
                                       the reservation is documented intent,
                                       not enforcement. */
    VELO_PRIORITY_URGENT = -3,    /**< The user's most-important tier — above
                                       HIGH (GCD USER_INITIATED-like). */
    VELO_PRIORITY_HIGH = -2,      /**< Latency-sensitive: runs ahead of the
                                       default. */
    VELO_PRIORITY_UTILITY = -1,   /**< Long-running work that should stay
                                       ahead of the default without competing
                                       with latency-sensitive HIGH — the slot
                                       between NORMAL and HIGH (the signed
                                       space's fourth above-normal slot; the
                                       below-NORMAL side is fully allocated by
                                       LOW/BACKGROUND/DEFERRED). */
    VELO_PRIORITY_NORMAL = 0,     /**< Default for every task — and ZERO on
                                       purpose: the band bits are interpreted
                                       as a SIGNED 3-bit value, so a
                                       memset/calloc-zeroed header sits in the
                                       MIDDLE band by construction. A zeroed
                                       task cannot accidentally claim
                                       the highest band (the hazard an
                                       unsigned mapping has, where 0 is
                                       HIGH). */
    VELO_PRIORITY_LOW = 1,        /**< Bulk: runs only when nothing higher. */
    VELO_PRIORITY_BACKGROUND = 2, /**< Runs on idle — strict priority already
                                       gives "only when every higher band is
                                       empty", so this is pure ordering. */
    VELO_PRIORITY_DEFERRED = 3,   /**< CONDITIONS-GATED lowest band: while the
                                       gate is closed
                                       (velo_priority_set_deferred_enabled),
                                       tasks here may not advance AT ALL —
                                       invisible to dispatch, idle decisions
                                       and work-stealing (never stolen into
                                       execution). The driving example:
                                       electricity-price-gated bulk work. A
                                       single-core engine with ONLY gated
                                       work exits cleanly (nothing else could
                                       reopen the gate); multi-core sleeps,
                                       and reopening broadcasts the work
                                       cond. */
} velo_task_priority_t;

/* THE SIGNED 3-BIT BAND ENCODING. The header's `priority` field
 * stays a uint32_t:3 bitfield — declaring it signed would make MSVC start a
 * NEW storage unit (it splits bitfields of differing declared types) and
 * blow the 64-byte header budget — so the signedness lives at this
 * boundary: STORE truncates to 3 bits (two's complement), LOAD
 * sign-extends, and the ready-band ARRAY index is band + 4 (CRITICAL=-4 ->
 * 0 ... DEFERRED=+3 -> 7; the scan order 0..7 is highest-first
 * unchanged). Zero encodes and decodes to NORMAL. */
#define VELO_PRIORITY_ENCODE(band) ((uint32_t)((band) & 0x7))
#define VELO_PRIORITY_DECODE(bits)                                             \
    ((velo_task_priority_t)((((int)(bits)) ^ 4) - 4))
#define VELO_PRIORITY_BAND_INDEX(band) ((int)(band) + 4)
#define VELO_PRIORITY_FROM_INDEX(idx) ((velo_task_priority_t)((idx) - 4))

// ============================================================================
// 3. LEAF STRUCTURES (Data Containers / Pipelines)
// ============================================================================

/**
 * @struct velo_message_envelope_t
 * @brief Fixed-size structural packet containing data in transit across
 *        threads.
 *
 * This structure resides directly within the pre-allocated memory boundaries of
 * the cross-thread SPSC matrix, eliminating any runtime dynamic memory
 * allocations.
 */
typedef struct {
    /** Globally unique identifier for the target task. */
    int target_task_id;

    /** Globally unique identifier for the calling task. */
    int sender_task_id;

    /** Application-level type descriptor tag. */
    int message_type;

    /** Exact byte count occupied in the payload block. */
    size_t payload_size;

    /** Continuous raw data memory matrix. */
    char payload[VELO_CONFIG_PAYLOAD_MAX];
} velo_message_envelope_t;

/**
 * @struct velo_task_error_t
 * @brief Exception traceback.
 *
 * This structure is a fixed size buffer to hold exception traceback.
 */
typedef struct {
    /** @brief Source file where the failure occurred. */
    const char *error_file;

    /** @brief Line number of the failure. */
    uint32_t error_line;

    /** @brief Application-specific error enumeration. */
    velo_error_code_t error_code;

#if !VELO_CONFIG_TINY
    /** @brief Descriptive failure summary string. */
    char error_msg[64];
#endif
} velo_task_error_t;

// ============================================================================
// 4. TASK CORE STRUCTURES (Depends on Mailboxes and Enums)
// ============================================================================

/**
 * @struct velo_task_mailbox_t
 * @brief Completely non-atomic, thread-isolated storage queue for an individual
 *        task.
 *
 * Because this queue is only touched by the OS worker thread that currently
 * owns the task, it operates entirely using standard non-atomic C instructions
 * with zero multi-core contention.
 */
typedef struct {
    /** @brief Managed array containing active local message handles. */
    velo_message_envelope_t **storage;

    /** @brief Pop position index cursor. */
    size_t head;

    /** @brief Push position index cursor. */
    size_t tail;

    /** @brief Sizing bitmask configured for capacity calculations. */
    size_t mask;
} velo_task_mailbox_t;

/**
 * @struct velo_zero_alloc_bus_t
 * @brief Cache-aligned, lock-free SPSC pipeline for inter-thread message
 *        dispatching.
 *
 * Pinning this structure ensures that exactly one producer thread populates
 * elements via `tail`, while exactly one consumer thread processes elements
 * via `head`.
 *
 */
typedef struct {
    /** @brief Unified layout matrix for pipeline blocks. */
    velo_message_envelope_t slots[VELO_CONFIG_BUS_CAPACITY];

    /** @brief Head read cursor index. Owned by the consumer. */
    _Alignas(VELO_CACHE_LINE_SIZE) atomic_size_t head;

    /** @brief Tail write cursor index. Owned by the producer. */
    _Alignas(VELO_CACHE_LINE_SIZE) atomic_size_t tail;
} velo_zero_alloc_bus_t;

// ============================================================================
// 5. TASK STRUCTURES (Depends on Task core structures and Enums)
// ============================================================================

/**
 * @struct velo_task_slot_t
 * @brief A recorded registry id PLUS the generation it was recorded at —
 * the one spelling of "a child I spawned" (@c velo_nursery_t.children).
 *
 * Ids recycle (velo_task_register), so a bare stored id can come to name a
 * stranger; the pair is only meaningful through the companion predicate
 * @c velo_task_slot_is_current (task_pipeline.h — the struct is passive
 * data so it lives in this dictionary; the test needs the registry, so it
 * lives there).
 */
typedef struct {
    int id;      /**< Registry id at record time; 0 = empty slot. */
    uint8_t gen; /**< g_velo_task_registry_gens[id] at record time. */
} velo_task_slot_t;

/**
 * @struct velo_credit_block_t
 * @brief The per-nursery COMPLETION CREDIT: the
 * atomic done/failed counters a child's terminal path bumps from ANY core,
 * plus the coalesced wake hint for the owner's home scheduler.
 *
 * The counters are the TRUTH of the join; the owner's drain reads them
 * (@c velo_nursery_drain) and credits every record whose state has moved.
 * A cross-core bus envelope as the only carrier of a completion would be
 * LOST by a full 64-slot lane (docs/multicore-runtime-design.md §2.4). Nothing
 * here can be lost: an increment is an atomic RMW, and the wake is a hint that
 * is retried by construction (a coalesced node on the home's hint stack plus
 * @c velo_scheduler_wake, re-posted whenever a later credit finds the flag
 * clear).
 *
 * REFCOUNTED, and that is what makes a child's terminal path safe from any
 * core: the nursery holds one reference (@c velo_nursery_fini drops it),
 * every @ref velo_credit_record_t holds one (dropped when the record frees),
 * and a queued hint holds one (dropped by the home's drain). A block is freed
 * by whichever holder lets go last, so a child that outlives its owner's
 * scope — the give-up edge, a teardown — increments a block nobody reads
 * rather than freed memory. Only @c owner_id / @c owner_gen / @c owner_home
 * are plain: WRITTEN ONCE at creation, before any child can see the block.
 *
 * Passive data in this dictionary; the operations live in task_pipeline.h
 * (@c velo_credit_*).
 */
typedef struct velo_credit_block {
    _Atomic uint32_t done;   /**< Children ended in SUCCESS (seq_cst RMW). */
    _Atomic uint32_t failed; /**< Children ended in FAILURE, or LOST. */
    _Atomic uint32_t refc;   /**< Holders: nursery + records + queued hint. */
    /** The coalescing flag of the cross-core wake: set by the child that
     *  pushes the block onto the owner home's hint stack, cleared by that
     *  home's drain BEFORE it wakes the owner (seq_cst both sides — see the
     *  lost-wakeup argument at velo_credit_post_hint). */
    _Atomic bool hint_queued;
    /** Intrusive link on the home scheduler's hint stack (@c credit_hints):
     *  a Treiber push by any core, a pop-ALL exchange by the home only. */
    _Atomic(struct velo_credit_block *) hint_next;
    int owner_id;        /**< The owner's registry id (the nursery's). */
    uint8_t owner_gen;   /**< Its generation at init (types.h owner_gen). */
    uint32_t owner_home; /**< The owner's home scheduler id, as the nursery
                          *   bound it (read at the first spawn). */
} velo_credit_block_t;

/**
 * @enum velo_credit_state_t
 * @brief The per-child record state (@ref velo_credit_record_t::state): one
 * transition out of PENDING, won by CAS, whoever gets there first.
 */
typedef enum {
    VELO_CREDIT_PENDING = 0, /**< Spawned, not yet ended. */
    VELO_CREDIT_DONE = 1,    /**< Ended in SUCCESS (the child's terminal). */
    VELO_CREDIT_FAILED = 2,  /**< Ended in FAILURE / illegal status. */
    /** Reported COOPERATIVELY (velo_subtask_complete/_fail): the envelope
     *  carries the completion and its payload, so the counters do not. */
    VELO_CREDIT_REPORTED = 3,
    /** Disowned by the owner (velo_nursery_abandon): the child's terminal
     *  credits nothing and wakes nobody. */
    VELO_CREDIT_ABANDONED = 4,
    /** Unregistered without ever ending — a scheduler teardown took the
     *  task. Credited as a failure so a live join cannot hang on it. */
    VELO_CREDIT_LOST = 5
} velo_credit_state_t;

/**
 * @brief The OWNER's memory of a cancel signal to one child (nursery.c
 * velo_nursery_signal_children): a signal to a placed child rides a bus lane
 * that can refuse it, and a refused one is re-sent on the owner's later wakes
 * rather than dropped. Owner-thread only — never read or written by the child.
 */
typedef enum {
    VELO_CREDIT_SIGNAL_NONE = 0, /**< Never signalled. */
    VELO_CREDIT_SIGNAL_SENT = 1, /**< Delivered (inline, or a lane slot). */
    /** Refused by a full lane: owed, re-walked by velo_nursery_drain. */
    VELO_CREDIT_SIGNAL_PENDING = 2
} velo_credit_signal_state_t;

/**
 * @struct velo_credit_record_t
 * @brief One child's completion record: the detail the
 * nursery's join needs — WHICH child ended and HOW — written by the child's
 * terminal path on its own core, read by the owner on its home.
 *
 * Reached by the child through @c g_velo_task_credit[its registry id]
 * (task_pipeline.h), which @c velo__nursery_spawn attaches before the child
 * is published and @c velo_task_unregister detaches as the slot dies — the
 * ONE terminal clear, so every teardown path releases it. Two holders
 * (child + owner); the record frees on the last release and drops its block
 * reference with it. @c block is written once, before publication.
 * @c signal_state is the owner's alone (above): it rides here because the
 * record is the one per-child thing the owner holds that is forgotten with
 * the child's slot, so a recycled id can never inherit an owed signal.
 *
 * @c sync_call marks the child of a SYNC CALL: the
 * implicit spawn behind the C backend's `f(...)` of a parking callee, which
 * the VM runs as frames of the caller. It is THE one predicate the three
 * hand-off edges read (@ref velo_scheduler_queue_task_front): the spawn
 * queues such a child at the band's head, a TERMINATE signal re-queues (a
 * parked one) or moves (a READY one) it there (task_pipeline.c
 * velo_task_apply_signal), and its terminal credit wakes the owner there
 * (velo_credit_settle_terminal). Written ONCE by the owner before the
 * record is published (nursery.c: the seq_cst store into @c g_velo_task_credit
 * is the release edge, and every reader acquire-loads that slot first), so
 * the plain byte is safe on any thread; in practice the readers run on the
 * owner's home, where the never-placed, never-stolen hidden spawn lives.
 * Every other child reads the calloc'd 0.
 *
 * @c gate_pass marks a sync-call child of a DEFERRED caller: the VM runs the
 * callee in the caller's slice, which has already passed the DEFERRED gate,
 * so the child is queued at the head of BACKGROUND and its first dispatch
 * re-bands it DEFERRED and clears the mark (scheduler.c
 * scheduler_take_gate_pass). Written before publication like @c sync_call;
 * read and cleared on the child's home thread.
 */
typedef struct velo_credit_record {
    _Atomic uint8_t state; /**< A @ref velo_credit_state_t. */
    _Atomic uint8_t refc;  /**< 2 at creation: the child and the owner. */
    uint8_t signal_state;  /**< A @ref velo_credit_signal_state_t. */
    uint8_t sync_call;     /**< 1 = a sync-called callee (above). */
    uint8_t gate_pass;     /**< 1 = its first dispatch is ungated (above). */
    velo_credit_block_t *block; /**< The nursery's counters (one ref held). */
    /** A failed child's one-line account of itself: written by
     *  the child's own terminal path BEFORE it settles the record FAILED
     *  (velo_task_set_fail_note), taken by the owner's settle walk AFTER its
     *  acquire load of @c state, then owned by the nursery
     *  (velo_nursery_fail_note). Heap, NULL for a child that never set one;
     *  freed with the record if the owner never took it. */
    char *fail_note;
    /** The note says the child's reader went: it yields to any other. */
    bool fail_note_weak;
    /** WHY the owner cancelled this child, when it said: an error code
     *  (VELO_ERROR_DEADLINE from velo_nursery_expire), 0 for a plain cancel.
     *  Stored by the owner's signal walk BEFORE the TERMINATE it sends
     *  (release), read by the child's terminal path after that signal
     *  arrived (acquire, velo_task_cancel_code). Never set for a sync-call
     *  child: its caller faults at the call, whatever cut it. */
    _Atomic int cancel_code;
} velo_credit_record_t;

typedef struct velo_task velo_task_t;
typedef struct velo_task_header velo_task_header_t;
/** One-shot awaitable value cell; defined in future.h (core layer). Forward-
 *  declared here so the scheduler's future-waiter registry can hold pointers
 *  without this light header pulling in future.h. */
typedef struct velo_future velo_future_t;

/** Opaque QSBR reclamation domain; defined in qsbr.h. Forward-declared so this
 *  light header can hold a scheduler's task-reclamation limbo by pointer. */
typedef struct velo_qsbr_domain velo_qsbr_domain_t;

/** @brief A task's polymorphic execution callback. */
typedef velo_task_status_t (*velo_task_run_fn_t)(velo_task_header_t *);

/* ----------------------------------------------------------------------------
 * Task self-description (info-query seam, backlog #8). Passive records reported
 * through velo_task_request_info (see task.h); declared with VELO_TASK_INFO.
 * velo_version_t comes from velo/version.h. New velo_task_info_t fields MUST be
 * appended (never reordered) so struct_bytes stays a valid forward-compat
 * marker.
 * ------------------------------------------------------------------------- */

/**
 * @brief Boolean traits of a task, OR-combined into @ref
 * velo_task_info_t::flags.
 *
 * Set through the optional @c .flags initialiser of @ref VELO_TASK_INFO. Append
 * new traits as higher bits — never renumber an existing one, so a compiled
 * plugin's flag meanings stay stable.
 */
enum velo_task_flag {
    /** The task creates child tasks at runtime (e.g. via a nursery). */
    VELO_TASK_FLAG_SPAWNS_TASKS = 1u << 0,
    /** Messaging-tier task: it carries a mailbox and can receive messages. */
    VELO_TASK_FLAG_MESSAGING = 1u << 1,
    /** Parks on fd readiness via VELO_TASK_IO_WAIT / VELO_TASK_IO_WAIT_TIMEOUT.
     */
    VELO_TASK_FLAG_IO_WAITER = 1u << 2,
    /** Performs synchronous, potentially-blocking I/O (e.g. stdio, or a
       blocking socket read/write) that can stall its scheduler. Composable with
        @ref VELO_TASK_FLAG_IO_WAITER: a task may park on readiness and then do
       a bounded blocking transfer on the readied fd. */
    VELO_TASK_FLAG_BLOCKING_IO = 1u << 3,
    /** Recurring task: runs a callback on an interval timer (velo_periodic_t).
     */
    VELO_TASK_FLAG_PERIODIC = 1u << 4,
    /* 1u << 5 is retired: never reuse it (a compiled plugin may still set
     * it). */
    /** May suspend on any mechanism (a timer, a channel, a join, a cooperative
     * yield), so it needs an engine to resume it. The general word the four
     * mechanism traits above each imply; a `velo --emit-module` task that
     * lowers to a state machine declares it. */
    VELO_TASK_FLAG_SUSPENDS = 1u << 6,
};

/**
 * @brief One declared dependency of a task: a named capability it requires,
 *        plus the minimum acceptable version of it.
 *
 * Forward-looking metadata for the plugin loader (no runtime resolver yet): a
 * task lists what it needs so a future loader can check the requirement is
 * present at a compatible version before activating the task.
 */
typedef struct {
    const char *name;   /**< Required capability / task-kind name. */
    velo_version_t min; /**< Minimum acceptable version of it. */
} velo_task_dep_t;

/**
 * @brief One service a task exposes: the symmetric counterpart to
 *        @ref velo_task_dep_t.
 *
 * Where @ref velo_task_dep_t lists what a task *requires*, this lists what it
 * *provides* (@ref velo_task_info_t::provides). Forward-looking metadata for
 * the same plugin loader (no runtime resolver yet): a future loader can match a
 * consumer's deps (@c name + @c min) against producers' provides (@c name +
 * @c version) to wire provider ↔ consumer before activating a task.
 */
typedef struct {
    const char *name;       /**< Service / capability name. */
    velo_version_t version; /**< Version of it that this task exposes. */
} velo_task_provide_t;

/**
 * @brief One task kind a task is allowed to spawn.
 *
 * A task declares its spawn manifest (@ref velo_task_info_t::spawns); the spawn
 * API (@ref VELO_NURSERY_SPAWN) refuses to spawn any child whose @c run_fn is
 * not in it. The target may be chosen dynamically among the declared entries —
 * the @c run_fn identity is what the runtime membership check compares.
 */
typedef struct {
    const char *name;          /**< Spawned task-kind name. */
    velo_task_run_fn_t run_fn; /**< Its entry point (identity for the check). */
    velo_version_t version;    /**< Its version. */
} velo_task_spawn_t;

/**
 * @brief A task's resource/scheduling hints.
 *
 * Advisory metadata: all fields are hints, and 0 means "unspecified — use the
 * runtime default". No stack hint: Velo tasks are stackless coroutines.
 *
 * @c default_priority is the one field with a consumer, and only on one path:
 * a domain.velo task declaring `@priority[BAND]` records its band here, and the
 * language's spawn (both backends) APPLIES it to the child before queuing it.
 * For a hand-written C task the same field is still an unread hint — nothing in
 * the engine consults it, so a C task sets its band with
 * @ref velo_task_set_priority. The other fields have no consumer at all.
 */
typedef struct {
    uint32_t heap_hint_bytes; /**< Estimated heap footprint, or 0. */
    uint16_t mailbox_depth;   /**< Desired mailbox capacity, or 0. */
    /**
     * Preferred @ref velo_task_priority_t band, biased by +5 so that 0 stays
     * "unspecified" (bands are SIGNED, -4..+3, so every band maps to 1..8).
     * Encode with @ref VELO_TASK_PRIO_HINT, decode with
     * @ref VELO_TASK_PRIO_HINT_BAND (only when nonzero).
     */
    uint8_t default_priority;
} velo_task_resources_t;

/** @brief Encode a @ref velo_task_priority_t band as a @c default_priority hint
 *         (0 = unspecified). */
#define VELO_TASK_PRIO_HINT(band) ((uint8_t)((int)(band) + 5))
/** @brief Decode a nonzero @c default_priority hint back to its band. */
#define VELO_TASK_PRIO_HINT_BAND(hint) ((velo_task_priority_t)((int)(hint) - 5))

/**
 * @brief One declared I/O capability of a task: a logical channel and the
 * access modes it is permitted on it.
 *
 * A task declares its I/O manifest (@ref velo_task_info_t::io); the I/O API
 * (@ref VELO_TASK_IO_WAIT) refuses a wait whose requested events are not
 * covered by the declared access. Enforcement is by access mode, not by fd (the
 * fd is a runtime value); @c name is for introspection.
 */
typedef struct {
    const char *name; /**< Logical channel name (introspection). */
    uint8_t access;   /**< Permitted access: VELO_IO_READ | VELO_IO_WRITE. */
} velo_task_io_t;

/** @brief Value type of a declared config parameter (@ref velo_task_config_t).
 */
typedef enum {
    VELO_TASK_CONFIG_STR = 0, /**< Text/string. */
    VELO_TASK_CONFIG_INT,     /**< Integer. */
    VELO_TASK_CONFIG_BOOL,    /**< Boolean. */
} velo_task_config_type_t;

/**
 * @brief One tunable parameter a task accepts (@ref velo_task_info_t::config).
 *
 * Forward-looking metadata for the plugin loader / config UI (no runtime binder
 * yet): a task declares the knobs it exposes so a future loader can present and
 * validate them. The default is stored as text and parsed per @c type; that
 * keeps the entry uniform POD regardless of value type.
 */
typedef struct {
    const char *name; /**< Parameter name. */
    uint8_t type;     /**< A @ref velo_task_config_type_t value. */
    const char
        *default_val; /**< Default as text (parsed per @c type), or NULL. */
} velo_task_config_t;

/**
 * @brief Maturity level of a task (@ref velo_task_info_t::stability).
 *
 * @c UNSPECIFIED is 0 so an undeclared task reads as "not stated" rather than
 * falsely claiming a level — consistent with the record's 0/NULL = unspecified
 * convention.
 */
typedef enum {
    VELO_STABILITY_UNSPECIFIED = 0, /**< Not declared (default). */
    VELO_STABILITY_EXPERIMENTAL,    /**< Unstable; may change or break. */
    VELO_STABILITY_BETA,            /**< Usable; API may still change. */
    VELO_STABILITY_STABLE,     /**< Stable; changes go through versioning. */
    VELO_STABILITY_DEPRECATED, /**< Slated for removal; see deprecated_msg. */
} velo_task_stability_t;

/**
 * @brief A host capability a task *requests* (@ref
 * velo_task_info_t::requested_caps).
 *
 * ADVISORY ONLY. This is a self-declared *request*, not a grant and not a
 * security control — a task authors its own info record, so the bitset cannot
 * confine it. It is the build-time-auditable input the future
 * capability-security model (backlog #18) reconciles against what a grantor
 * will actually delegate; real authority is an unforgeable held handle minted
 * there, never this field. Deliberately has no checked accessor, to avoid
 * implying enforcement.
 */
typedef enum {
    VELO_CAP_FS_READ = 1u << 0,  /**< Wants to read the filesystem. */
    VELO_CAP_FS_WRITE = 1u << 1, /**< Wants to write the filesystem. */
    VELO_CAP_NET = 1u << 2,      /**< Wants network access. */
    VELO_CAP_ENV = 1u << 3,      /**< Wants to read the process environment. */
} velo_task_cap_t;

/**
 * @brief Declares one growable coroutine stack in a task's storage spec.
 *
 * The runtime provisions a typed stack of @c depth slots of @c element_size
 * bytes; the @c VELO_TASK_STORE_* macros push/pop it by its index in the spec's
 * @c stacks array. On overflow it grows from the task arena (no fixed cap).
 */
typedef struct {
    const char *name; /**< Label (debugging); the macros index by position.*/
    uint16_t element_size; /**< Bytes per slot. */
    uint16_t depth;        /**< Initial slot count (grows on overflow). */
} velo_task_stack_spec_t;

/**
 * @brief A task's declarative storage spec (the "object storage spec").
 *
 * Carried in @ref velo_task_info_t::storage. A task declares the storage it
 * needs; the runtime provisions it on the task's first dispatch and frees it at
 * teardown (see velo/task.h and docs/task-storage-spec.md). Append-only POD, so
 * new storage kinds can be added without disturbing existing call sites.
 *
 * Provisions a task-lifetime **arena** (reached with @ref velo_task_arena_self)
 * and/or growable typed **stacks** (the @c VELO_TASK_STORE_* macros). A spec
 * that declares stacks always gets an arena (the stacks grow into it), even if
 * @c arena_chunk_size is 0.
 */
typedef struct {
    uint32_t arena_chunk_size; /**< Task-lifetime arena chunk size; 0 ⇒ none. */
    const velo_task_stack_spec_t *stacks; /**< Stack manifest, or NULL. */
    uint8_t stack_count; /**< Number of entries in @c stacks. */
    bool exception;      /**< Provision a retained exception frame (post-mortem
                            inspectable); else the task uses the per-thread
                            fallback frame. */
} velo_task_storage_t;

/**
 * @brief A task's self-description, reported through the info-query seam.
 *
 * Declared with @ref VELO_TASK_INFO (which fills @c velo and @c struct_bytes
 * automatically); read with @ref velo_task_request_info. Forward-compatible:
 * @c struct_bytes records @c sizeof at build time, so a later Velo can append
 * optional fields and a reader can tell which are present.
 *
 * Variable-length metadata (@c deps, @c spawns, @c io, @c provides, @c config,
 * @c tags) is referenced by pointer to a caller-owned @c static @c const array
 * plus a count — never stored inline — so the record stays fixed-size and
 * entirely in read-only data.
 */
// append-only ABI: struct_bytes is the forward-compat marker (see above), so
// fields are never reordered
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
    uint16_t struct_bytes;   /**< sizeof(velo_task_info_t) — forward-compat. */
    velo_version_t velo;     /**< Velo version built against (auto-filled). */
    velo_version_t own;      /**< The task's own version. */
    const char *name;        /**< Short task name. */
    const char *description; /**< One-line description. */
    uint32_t flags;          /**< Bitset of @ref velo_task_flag (0 = none). */
    const velo_task_dep_t *deps;     /**< Declared dependencies, or NULL. */
    uint16_t dep_count;              /**< Number of entries in @c deps. */
    const velo_task_spawn_t *spawns; /**< Declared spawn manifest, or NULL. */
    uint16_t spawn_count;            /**< Number of entries in @c spawns. */
    velo_task_resources_t
        resources;            /**< Resource/scheduling hints (0 = none). */
    const velo_task_io_t *io; /**< Declared I/O capabilities, or NULL. */
    uint16_t io_count;        /**< Number of entries in @c io. */
    const velo_task_provide_t
        *provides;          /**< Declared service manifest, or NULL. */
    uint16_t provide_count; /**< Number of entries in @c provides. */
    const velo_task_config_t
        *config;             /**< Declared parameter schema, or NULL. */
    uint16_t config_count;   /**< Number of entries in @c config. */
    const char *const *tags; /**< Classification labels, or NULL. */
    uint16_t tag_count;      /**< Number of entries in @c tags. */
    const char *author;      /**< Author / maintainer, or NULL. */
    const char *license;     /**< License (SPDX identifier), or NULL. */
    const char *homepage;    /**< Project/homepage URL, or NULL. */
    uint8_t
        stability; /**< A @ref velo_task_stability_t value (0 = unspecified). */
    const char *deprecated_msg; /**< Why/when deprecated, or NULL. */
    uint32_t requested_caps;    /**< Advisory: OR of @ref velo_task_cap_t a task
                                   requests (NOT a grant; see #18). */
    velo_version_t min_velo; /**< Minimum Velo required to load (0.0.0 = any);
                                check with @ref velo_task_abi_compatible. */
    const char *help;        /**< Long-form help text (shell `help <cmd>`), or
                                NULL. */
    velo_task_storage_t storage; /**< Declarative storage spec (0 ⇒ none); the
                                    runtime provisions it on first dispatch. */
} velo_task_info_t;

/**
 * @enum velo_task_tier_t
 * @brief Capability tier of a task header.
 *
 * Task headers form a single-inheritance capability hierarchy: each tier embeds
 * the previous as its first member, so a higher tier is a strict superset of a
 * lower one. The tier is the discriminator the runtime uses to decide which
 * extension blocks a header carries — e.g. messaging code accepts a task only
 * when `tier >= VELO_TASK_TIER_MESSAGING`.
 *
 *   BASE       — runnable only (refc, state, run_fn, queue links, storage).
 *   MESSAGING  — BASE + a private mailbox (@ref velo_messaging_task_header_t).
 *
 * Future tiers (e.g. a typed binary/RPC protocol layer) extend the chain by
 * embedding the messaging header. Numeric values are internal; capability
 * checks use ordered comparison, never equality.
 */
typedef enum {
    VELO_TASK_TIER_BASE = 0,
    VELO_TASK_TIER_MESSAGING = 1,
} velo_task_tier_t;

/**
 * @struct velo_task_header
 * @brief Base polymorphic header for all task objects in the system.
 *
 * This structure acts as an abstract base class interface for the Velo task
 * engine. Any custom or concrete task implementation must embed an instance of
 * this structure as its **very first member** to enable safe pointer upcasting
 * and downcasting using container retrieval arithmetic (e.g., container_of).
 *
 * This is the **light** tier: it carries no mailbox. A task that only runs to
 * completion (or yields) without receiving messages needs nothing more. Tasks
 * that must receive messages embed @ref velo_messaging_task_header_t instead,
 * which adds the mailbox; the runtime distinguishes the two via @c tier.
 *
 * ### Memory Layout & Alignment
 * The bitfield arrangement guarantees tight packing: @c type (a `uint8_t`) and
 * the `uint32_t` state bitfields (@c sched_state, @c user_state, @c overruns,
 * @c timed_out, @c tier, @c report_to, @c owner_gen, @c unwinding,
 * @c priority) pack into the units described at the fields themselves —
 * TWO plain bytes (tier, owner_gen) plus a uint16 and a uint32 bitfield
 * unit, separated by a zero-width field. NOT two 32-bit words any more;
 * the split is what makes the cross-thread reads legal (Q1b slice 2)
 * following the reference counter with no hidden padding before the callback
 * pointer. The total stays within @ref VELO_LIMIT_TASK_HEADER_STRUCT_BYTES,
 * which the static assert below enforces — that limit, not any "single word"
 * claim, is the real guard; new sub-fields are free only while spare bits
 * remain.
 */
struct velo_task_header {
    /**
     * @brief Thread-safe reference counter tracking the life cycle of this
     *        task.
     * Must hit zero before the wrapper object's memory can be safely
     * deallocated.
     */
    velo_ref_t refc;

    /* ---- IMMUTABLE, AND PLAIN MEMBERS ON PURPOSE --------------------- *
     *
     * WRITTEN ONCE, BEFORE THE TASK IS PUBLISHED, then never again — which is
     * the ONLY reason these two may be read from a thread that does not own
     * the task. Everything else in the header belongs to the home scheduler.
     *
     * PLAIN uint8_t, NOT bitfields, and that is the whole point. C11 makes
     * adjacent bitfields in one storage unit the same MEMORY LOCATION, so
     * while `tier` was a bitfield beside the mutable ones, an owner writing
     * `user_state` emitted a read-modify-write spanning it, which TSan
     * reported as a race against velo_task_mailbox_of's cross-thread `tier`
     * read — a race in the ACCESS WIDTH, not in the logic.
     *
     * A DECLARED BASE TYPE DOES NOT FORCE A UNIT BREAK. The first attempt
     * grouped these as `uint16_t tier : 3; uint16_t owner_gen : 8;` beside
     * uint16/uint32 runs; sizeof was unchanged (64) and it looked right, but
     * GCC coalesced all three groups into ONE 8-byte access and the race
     * survived verbatim — measured, the write simply became `size 8 at
     * byte 8` while the read stayed `size 1 at byte 8`. sizeof cannot show
     * you separation. Only distinct non-bitfield members are guaranteed
     * distinct memory locations, so these are plain bytes.
     *
     * Adding a field here is safe only if it is likewise write-once-before-
     * publication AND a plain member; anything mutable belongs below. */

    /**
     * @brief Capability tier (@ref velo_task_tier_t). Discriminates which
     * extension blocks this header carries. A PLAIN BYTE, deliberately NOT
     * sharing a storage unit with
     * @c sched_state and @c user_state at no size cost.
     */
    uint8_t tier;

    /**
     * @brief The GENERATION of the owner registration @c report_to names —
     *        stamped beside it, checked at delivery.
     *
     * Registry indexes recycle, and before this field every consumer of a
     * recorded id carried its own identity guard (the report_to back-link
     * tests, the give-up edge's disown-before-unregister ordering) — an
     * obligation family that had to be re-remembered at every new site. The
     * generation deletes it structurally: @ref velo_task_unregister bumps the
     * slot's generation, so a report routed to a RECYCLED owner slot simply
     * fails the match and delivers nowhere, whatever order the teardown ran
     * in. A PLAIN BYTE beside `tier` (it must not share a memory location with
     * the state fields — see their block comment); the wrap at
     * 256 reuses is a MITIGATION, not a proof — a stale reference must
     * survive 256 recycles of one slot to alias again, against 1 before. */
    uint8_t owner_gen;

/**
 * @brief Ceiling of @ref velo_task_header_t::user_state (10 bits).
 *
 * ONE spelling, read by the field's width, by VELO_TASK_SET_USER_STATE's
 * assert, and by anything that bounds a dispatch label. A cap constant that
 * lives only in a comparison DRIFTS when the field narrows — that is not
 * hypothetical: `overruns` went 6 -> 3 bits in this very slice while its
 * writer kept comparing against the old 63, so it wrapped instead of
 * saturating and every test stayed green.
 */
#define VELO_TASK_USER_STATE_MAX 1023u

/**
 * @brief Ceiling of @ref velo_task_header_t::overruns (3 bits, saturating).
 *
 * See VELO_TASK_USER_STATE_MAX for why this is a named constant and not a
 * literal in the scheduler's comparison.
 */
#define VELO_TASK_OVERRUNS_MAX 7u

    /* ---- HOT UNIT (uint16, 16/16 bits used) --------------------------- *
     * The fields a running task rewrites constantly. Owner-written; the unit
     * is FULL, so a new field needs a bit from one of these or a unit of its
     * own. */

    /**
     * @brief Core scheduler state tracking. Restricted to 5 bits, allowing
     * up to 32 unique internal scheduler states (we use 9).
     */
    uint16_t sched_state : 5;

    /**
     * @brief Dedicated user state space. Gives the task developer 10 bits
     * (values 0..1023) to manage complex internal steps, counters, or
     * multi-phase routines.
     *
     * NARROWED from 12 bits (0..4095) in Q1b slice 2, to fund the immutable
     * unit split above. The bits were affordable because 1023 is ALREADY the
     * hard ceiling for the only unbounded consumer: emitted C's resume
     * dispatch is one switch, and VELO_CG_MAX_TASK_STATES is C11's minimum
     * translation limit on case labels in a single switch (5.2.4.1) — not a
     * velo policy number, and not one that can grow while the output stays
     * standard C. The largest hand-written state machine in the tree uses 60.
     * A task that genuinely needs more is the TASK-SPLIT design item: the
     * compiler cuts it into several tasks, each under the limit, rather than
     * this field getting wider.
     *
     * A state recorded above 1023 TRUNCATES. VELO_TASK_SET_USER_STATE asserts
     * on it in debug builds — silently resuming at the wrong dispatch label
     * is the worst failure this header can produce, and the assert is what
     * makes the narrower field safer than the wider one was.
     */
    uint16_t user_state : 10;

    /**
     * @brief Set when the task was woken because a timeout fired rather than
     * the event it was waiting for (see @ref velo_task_sleep_ms timeout
     * variants
     * @ref VELO_TASK_IO_WAIT_TIMEOUT / @ref velo_task_receive_timeout). Read it
     * on resume via @ref velo_task_timed_out; the runtime sets it on a timer
     * wake and clears it on an fd/message wake. Shares the state word, so it
     * costs no header bytes.
     */
    uint16_t timed_out : 1;

    /* C11 3.14: a ZERO-WIDTH bitfield separates memory locations, and
     * without one every bitfield from sched_state to priority is a SINGLE
     * location — "it is not safe to concurrently update two bit-fields in the
     * same structure if all members declared between them are also
     * bit-fields". `type`, `priority` and `overruns` are read CROSS-THREAD by
     * ps/proc/kill from the shell's thread, so they must not share a location
     * with the state fields the owner rewrites at every park. `type` was a
     * plain uint8_t (its own location, safe) before this slice regrouped it;
     * the separator is what gives that back. It costs ZERO BYTES — the cold
     * unit already begins at the next 32-bit boundary, so task_id stays at
     * offset 16 and the header stays 64 (measured). */
    uint32_t : 0;

    /* ---- COLD UNIT (uint32, 32/32 bits used) -------------------------- *
     * Written rarely (at spawn, or once per overrun) and read by
     * observability — and separated from the hot unit above, so those
     * cross-thread reads are legal. Owner-written; also FULL. */

    /**
     * @brief Discriminator field denoting the specific subclass type of the
     *        task.
     * Occupies exactly 8 bits. Max value of 255 unique types.
     */
    uint32_t type : 8;

    /**
     * @brief Registry id of an owner to notify when this task terminates, or 0
     *        for none (the default).
     *
     * A child→owner back-link — an *id*, never a pointer (it routes through the
     * registry like @ref velo_task_signal, so it stays safe even if the owner
     * is already gone). When non-zero, the scheduler's terminal path calls
     * @ref velo_task_notify_owner before destroying the task: it sends the
     * owner a DONE/FAIL completion and unregisters the task, so the owner (e.g.
     * a nursery) learns its child ended *however* it ends — including an
     * uncaught FAILURE. Cleared by @ref velo_subtask_complete / @ref
     * velo_subtask_fail when the task reports itself, so the terminal path
     * never double-reports.
     *
     * 17 bits covers every registry index (@ref VELO_CONFIG_MAX_TASKS) and
     * packs into the same 32-bit word as @c tier, so it costs no header bytes.
     */
    uint32_t report_to : 17;

    /**
     * @brief Saturating count of slices this task has overrun (cooperative
     * watchdog). The scheduler increments it (saturating at
     * VELO_TASK_OVERRUNS_MAX = 7) whenever a
     * slice runs longer than @ref VELO_CONFIG_SLICE_BUDGET_NS and logs a
     * warning — EXCEPT on a DEDICATED extern-tier scheduler (R4:
     * velo_extern_pool_id_dedicated), where blocking is the declared
     * purpose and the budget does not apply; `cpu_ns` still records the
     * real duration there. Detection/observability only — the runtime
     * cannot preempt the task. Written on the home scheduler thread;
     * read best-effort by `ps`/`proc`.
     *
     * SITS HERE, in the COLD unit, for PACKING — and the run is now THREE
     * units, not two, chosen so each lands on its own storage boundary:
     *   immutable      : tier, owner_gen as PLAIN uint8_t members
     *                    (a bitfield group here does NOT separate them —
     *                     that was the failed first attempt)
     *   hot       uint16: sched_state 5 + user_state 10 + timed_out 1 (16/16)
     *   cold      uint32: type 8 + report_to 17 + overruns 3 +
     *                     unwinding 1 + priority 3                (32/32)
     * The split exists because C11 makes adjacent bitfields in ONE unit the
     * same memory location: while tier sat beside the mutable fields, an
     * owner writing user_state emitted a 7-byte read-modify-write that raced
     * every cross-thread tier read (Q1b slice 2, TSan-measured). The BASE
     * TYPES are load-bearing — a uint32 run of 40 bits spans two units and
     * the header grows 8 bytes; measured, not assumed. The asserted 64-byte
     * budget still has ZERO slack, so any widening must name the bits it
     * takes.
     * The 2026-08-17 renegotiation (owner_gen:8 + priority's third bit)
     * took them from sched_state (16 statuses fit :5 with 2x headroom),
     * user_state (the one bounded consumer is emitted C's 1023-state
     * ceiling, 4x under :12 — values above 4095 now TRUNCATE, so a
     * hand-written task must stay under it), and this field's saturation
     * cap (255 -> 63, and 63 -> 7 in Q1b slice 2 to fund the unit split; a
     * watchdog count that high is the same signal, which is the argument
     * that retired the previous two widths as well).
     */
    uint32_t overruns : 3;

    /**
     * @brief Set once the task has entered its `terminate:` cleanup phase (see
     * @ref VELO_TASK_UNWIND_BEGIN). Cleared only by
     * @ref velo_task_release_unwinding, and only as the bookkeeping that
     * releases the unwinding reference exactly once — never as a way to say "no
     * longer unwinding".
     *
     * That helper is called both by @ref velo_task_destroy AND by each
     * scheduler-teardown finalizer (timer / io / future). Do not shorten this
     * to "cleared by destroy": a PARKED task never reaches `velo_task_destroy`
     * at all — it is off every ready band, so the scheduler's drain loop cannot
     * see it — and assuming otherwise leaked the task whole.
     *
     * It exists because a cleanup phase may SUSPEND. @c sched_state cannot
     * carry "this task is unwinding" across a park: parking overwrites it with
     * @ref VELO_TASK_STATUS_BLOCKED_RECEIVE, and the wake overwrites that with
     * @ref VELO_TASK_STATUS_READY. Without a flag that survives both, a
     * @ref VELO_TASK_SIGNAL_TERMINATE arriving while a task is parked *inside*
     * its own terminate would slip past @c velo_task_apply_signal's idempotence
     * guard and re-dispatch the task to the TOP of its terminate label —
     * running cleanup a second time over resources the first pass already
     * released.
     *
     * Read it via @ref velo_task_is_unwinding. Shares the state word, so it
     * costs no header bytes.
     */
    uint32_t unwinding : 1;

    /**
     * @brief Scheduling priority band bits — the SIGNED band's 3-bit two's-
     * complement encoding (see @ref VELO_PRIORITY_ENCODE / @ref
     * VELO_PRIORITY_DECODE beside @ref velo_task_priority_t; the field
     * stays unsigned because MSVC splits bitfields of differing declared
     * types into separate storage units, which would blow the 64-byte
     * budget). Zero decodes to @ref VELO_PRIORITY_NORMAL, so the DEFAULT is
     * representational — no init line sets it, and a zeroed header sits in
     * the middle band, never the highest. Change via @ref
     * velo_task_set_priority before queuing (it clamps to [-4, +3] and
     * encodes); the scheduler enqueues into
     * ready_bands[VELO_PRIORITY_BAND_INDEX(decoded band)] and always runs
     * the highest band with ready work (strict priority; 8 bands). Packed into
     * the shared state word at no header-byte cost. */
    uint32_t priority : 3;

    /**
     * @brief Compound task identity.  Bits 47–0 are the stable registry
     *        index; bits 63–48 are the home scheduler's sequential ID.
     *        See @ref VELO_TASK_SCHED_ID, @ref VELO_TASK_INDEX, and
     *        @ref VELO_TASK_MAKE_ID.
     */
    uint64_t task_id;

    /**
     * @brief Polymorphic execution callback method.
     *
     * Subclasses assign their custom execution logic to this function pointer.
     * Implementations must receive the pointer to this base header, and can use
     * `VELO_CONTAINER_OF` to recover the concrete task context.
     *
     * @param self Pointer to the executing task header instance.
     * @return The status outcome of the task execution.
     */
    velo_task_status_t (*run_fn)(struct velo_task_header *self);

    /**
     * @brief Intrusive pointer to the next task in the scheduler queue.
     *
     * Points to the subsequent task currently waiting in the ready queue.
     * Will evaluate to NULL if this task is positioned at the tail of the queue
     * or is not actively scheduled.
     */
    struct velo_task_header *next;

    /**
     * @brief Intrusive pointer to the previous task in the scheduler queue.
     *
     * Points to the preceding task currently waiting in the ready queue.
     * Will evaluate to NULL if this task is positioned at the head of the queue
     * or is not actively scheduled.
     */
    struct velo_task_header *prev;

    /**
     * @brief Cumulative CPU time charged to this task, in nanoseconds.
     *
     * The scheduler times each slice (the duration of one @c run_fn call, via
     * @ref velo_clock_now_ns) and adds it here, so this is the task's total
     * on-CPU time across all the slices it has run. Written only on the task's
     * home scheduler thread (in the run loop); diagnostics (`ps`/`proc`) read
     * it best-effort, like @c type / @c priority (a reader on a non-64-bit
     * target may observe a torn value — acceptable for a diagnostic counter).
     */
    uint64_t cpu_ns;

    /**
     * @brief Runtime-provisioned storage block, or NULL.
     *
     * Lazily provisioned on the task's first dispatch from its @ref
     * velo_task_info_t::storage spec (arena, growable stacks, an optional
     * retained exception frame), and freed by the runtime at teardown — like
     * the messaging-tier mailbox, the runtime owns what it provisioned. NULL
     * for tasks that declare no storage (the default). Reached by the running
     * task through a thread-local; see @ref velo_task_arena_self and
     * docs/task-storage-spec.md.
     *
     * The exception frame is not embedded here (~80 B of mostly
     * cold buffer on every task); the active frame is reached through
     * @ref velo_task_exception — a per-thread fallback, or this block's
     * retained frame for a task that opted into one.
     */
    struct velo_task_storage_block *storage;

    /**
     * @brief The task's stream table, NULL for the process defaults.
     *
     * Cold, past the first cache line on purpose. Written before the task is
     * published or by the task itself; see velo/task_stdio.h.
     */
    struct velo_task_stdio *stdio;
};

VELO_STATIC_ASSERT_GLOBAL(sizeof(struct velo_task_header) <=
                              VELO_LIMIT_TASK_HEADER_STRUCT_BYTES,
                          velo_task_header_struct_bloated);

/* `tier` and `owner_gen` must stay PLAIN members — the ONE guard the size
 * assert above cannot give, and the pin for a mistake already made once.
 *
 * They are read cross-thread (velo_task_mailbox_of, from a sender's thread),
 * which is legal ONLY because C11 3.14 makes a non-bit-field its own memory
 * location. The first attempt at this split spelled them
 * `uint16_t tier : 3; uint16_t owner_gen : 8;` — sizeof stayed 64, the header
 * LOOKED right, and the race survived verbatim because a declared base type
 * does not force a storage-unit break and GCC coalesced the groups into one
 * 8-byte access. sizeof cannot show you separation.
 *
 * This assert can: `offsetof` on a bit-field is a CONSTRAINT VIOLATION, so
 * re-applying that mistake fails to COMPILE here rather than silently
 * reintroducing the race. */
VELO_STATIC_ASSERT_GLOBAL(offsetof(struct velo_task_header, tier) !=
                              offsetof(struct velo_task_header, owner_gen),
                          velo_task_header_tier_pair_must_be_plain_members);

/* The narrow bitfields above must keep covering the config ranges they index
 * or clamp — a config raise past either ceiling would otherwise truncate
 * SILENTLY (report_to naming the wrong task, a band aliasing another). */
VELO_STATIC_ASSERT_GLOBAL(VELO_CONFIG_MAX_TASKS <= (1 << 17),
                          velo_report_to_field_too_narrow_for_registry);
/* EXACTLY 1<<3, not merely <=: queue_task's defensive clamp was removed on
 * the strength of "every 3-bit pattern names a band", and a config override
 * to fewer bands would then write past ready_bands[] (review-measured with
 * -DVELO_CONFIG_PRIORITY_BANDS=4: DEFERRED indexed 7 into a 4-slot array).
 * The count is fixed by the field width — it is not a tuning knob. */
VELO_STATIC_ASSERT_GLOBAL(VELO_CONFIG_PRIORITY_BANDS == (1 << 3),
                          velo_priority_bands_must_match_field_width);

/**
 * @struct velo_messaging_task_header
 * @brief Messaging-tier task header: a base header plus a private mailbox.
 *
 * The @ref VELO_TASK_TIER_MESSAGING point of the capability hierarchy. The base
 * header is embedded **first** (offset 0), so a `velo_task_header_t *`
 * recovered from this struct is interchangeable with one from a light task, and
 * @c VELO_CONTAINER_OF over @c base behaves identically.
 *
 * Tasks that need to receive messages embed this as their first member (instead
 * of @ref velo_task_header_t) and initialise it with
 * @ref velo_messaging_task_header_init. The runtime reaches the mailbox
 * generically via @ref velo_task_mailbox_of, which returns NULL for any task
 * below this tier.
 */
typedef struct velo_messaging_task_header {
    velo_task_header_t base;     /**< MUST be first; the light task header. */
    velo_task_mailbox_t mailbox; /**< Private per-task message queue. */
    /** Innermost of the task's live nurseries, each linked to the scope
     *  enclosing it (@c velo_nursery_t::enclosing) — the NURSERY STACK, and the
     *  reason it lives here rather than in a nursery: one task may hold several
     *  scopes at once (nested `with Domain()`), they share ONE mailbox, and a
     *  drain must credit each completion to whichever scope owns that sender.
     *  Reached generically via @ref velo_task_nurseries_of; pushed by
     *  @ref velo_nursery_init and unlinked by @ref velo_nursery_fini, so it is
     *  NULL for the overwhelming majority of tasks and for every task between
     *  scopes.
     *
     *  It sits on the MESSAGING tier, not the base, because a nursery owner
     *  must be messaging tier anyway (its join parks on this mailbox, enforced
     *  in @ref velo_nursery_init) — so a light task could never have a
     *  non-NULL one. Per-task rather than a registry-slot-parallel array
     *  (the shape @c g_task_registry_refs takes) because the stack is reached
     *  from the owner pointer the drain already holds, and 8 bytes per
     *  messaging task is far less than a pointer per @ref VELO_CONFIG_MAX_TASKS
     *  slot. */
    struct velo_nursery *nurseries;
} velo_messaging_task_header_t;

VELO_STATIC_ASSERT_GLOBAL(sizeof(velo_messaging_task_header_t) <=
                              VELO_LIMIT_MESSAGING_TASK_HEADER_STRUCT_BYTES,
                          velo_messaging_task_header_struct_bloated);

// ============================================================================
// 6. ROOT MODULE STRUCTURES (Scheduler Context - Depends on everything else)
// ============================================================================

/**
 * @brief One task's state AS OF THE MOMENT ITS OWNING SCHEDULER LOOKED.
 *
 * A SNAPSHOT, and the word is load-bearing rather than a hedge. The task this
 * describes may have completed and been freed before the caller reads the
 * record; that is expected and harmless, because a record is a COPY of scalars
 * and holds no pointer back to the task. This is what lets the whole report be
 * produced without any cross-thread field read: the OWNER copies its own live
 * tasks out on its own thread, so nothing here is ever read from memory that
 * stopped being a header (which no amount of atomics or field-splitting could
 * fix -- see cmd_ps's history).
 *
 * The scheduler each record came from is implied by which request was filled;
 * a record does not repeat it.
 */
typedef struct {
    uint64_t task_id;   /**< The task's registry id. */
    uint64_t cpu_ns;    /**< Accumulated CPU time charged to it. */
    uint64_t mem_bytes; /**< Bytes it holds on its Domain memory budget; 0
                           outside one (@ref velo_task_memory_bytes). */
    uint8_t type;     /**< Its type byte (printable or not; caller decides). */
    uint8_t priority; /**< Its ENCODED priority word (VELO_PRIORITY_DECODE). */
    uint8_t overruns; /**< Saturating slice-overrun count. */
    uint8_t state;    /**< A @ref velo_task_report_state_t value. */
} velo_task_report_t;

/**
 * @brief One scheduler's pending report request: where to write, and whether
 *        it has been answered.
 *
 * OWNED BY THE REQUESTER, typically on its stack. The scheduler being asked
 * only fills it and publishes @c done; it never frees it and never keeps a
 * pointer past that store.
 *
 * ORDERING THAT IS NOT OPTIONAL: the scheduler CLAIMS the request out of its
 * slot (an atomic exchange) BEFORE filling it, and stores @c done LAST. Claim
 * before you fill is the whole rule. Filling a request still visible in the
 * slot lets a requester that gives up withdraw it mid-fill and return -- taking
 * its stack frame with it, while the fill is still in flight -- and lets the
 * trailing clear wipe a SUCCESSOR's request, stranding that requester until its
 * own timeout. Both were real; the exchange makes the withdraw exact instead.
 */
typedef struct {
    velo_task_report_t *records; /**< Caller-owned array to fill. */
    size_t capacity;             /**< Records @c records can hold. */
    _Atomic size_t count;        /**< Records written (valid once done). */
    _Atomic size_t truncated; /**< Tasks that did not fit (valid once done). */
    _Atomic bool done;        /**< Release-stored last; the completion flag. */
} velo_scheduler_report_req_t;

/**
 * @brief Which of a scheduler's five task sources a report record came from.
 *
 * The letters follow Linux's process-state convention closely enough to read
 * without a legend. A task can be registered in TWO sources at once -- every
 * `*_timeout` park is one of them (velo_task_receive_timeout puts a task on
 * the mailbox-parked list AND the timer heap; the io and future timeouts do
 * the same) -- so a collector must report it ONCE, and these values are in
 * PRECEDENCE ORDER: the first source that claims a task wins. The `debug`
 * module's `TaskState` repeats these values in this order.
 */
typedef enum {
    VELO_TASK_REPORT_READY = 0, /**< 'R': on a ready band, dispatchable. */
    VELO_TASK_REPORT_MAILBOX,   /**< 'S': parked awaiting a message. */
    VELO_TASK_REPORT_IO,        /**< 'D': parked on fd readiness. */
    VELO_TASK_REPORT_FUTURE,    /**< 'W': parked awaiting a future. */
    VELO_TASK_REPORT_TIMER      /**< 'T': parked on a timer alone. */
} velo_task_report_state_t;

/**
 * @brief One entry in a scheduler's IO readiness registry: a task parked on
 * @c fd until it is ready for @c events (VELO_IO_* flags from io.h). Stored as
 * raw fd/events — never @c struct pollfd — to keep @c <poll.h> out of this
 * header.
 */
typedef struct {
    int fd;
    int events;
    velo_task_header_t *task;
} velo_io_waiter_t;

/**
 * @brief One entry in a scheduler's timer registry: a task parked until the
 * monotonic clock reaches @c wake_ns (see timer.h). The registry is a binary
 * min-heap keyed on (@c wake_ns, @c seq): equal deadlines fire in arm order.
 * 24 bytes (was 16): no limits.h budget covers it; the heap is a heap array.
 */
typedef struct {
    uint64_t wake_ns;
    uint64_t seq; /**< arm order: the scheduler's timer_seq at arm time */
    velo_task_header_t *task;
} velo_timer_entry_t;

/**
 * @brief One entry in a scheduler's future-waiter registry: a task parked in
 * @ref VELO_TASK_STATUS_BLOCKED awaiting @c future (see future.h). The producer
 * scans this registry on @ref velo_promise_fulfill / @ref velo_promise_fail to
 * wake every awaiter of a resolved future. Multiple entries may share one
 * @c future (multi-waiter), unlike the at-most-one io/timer registrations.
 * @c or_receive marks a future-OR-message park (velo_future_await_receive):
 * the task is in @ref VELO_TASK_STATUS_BLOCKED_RECEIVE and a message wake
 * cancels this entry.
 */
typedef struct {
    velo_task_header_t *task;
    velo_future_t *future;
    bool or_receive;
} velo_future_waiter_t;

/**
 * @brief One entry in a scheduler's SEND-SPACE registry: the wake future that
 * producers parked by @ref velo_task_send_wait on a full mailbox share, keyed
 * by the registry index of the FULL target task.
 *
 * Note what this entry does NOT hold: a task pointer. A parked producer is
 * enrolled in the FUTURE-waiter registry above (it reached here through
 * @ref velo_future_await), so the task reference, the terminate-time cancel
 * and the teardown finalizer are all that registry's — this table only owns
 * the cell everyone waits on. That is why backpressure adds no fourth
 * per-task park registration to the three the termination contract names
 * (@c task.h); see @ref velo_task_send_wait.
 *
 * One entry per target, not per producer: several producers filling one
 * mailbox share the future and a free slot wakes them all, one wins the
 * retry and the rest re-park — the same wake-all protocol a bounded channel's
 * per-home @c send_waiters[] use (@c chan.h).
 */
typedef struct {
    int target_id;         /**< Registry index of the full target task. */
    velo_future_t *future; /**< The shared wake cell; this table holds one
                              reference. */
} velo_send_waiter_t;

/**
 * One chunk of a scratch bump arena: a contiguous region carved by advancing
 * @c cur. Chunks are chained and kept across @c velo_arena_reset. The payload
 * bytes follow the (alignment-padded) header, except in a chunk made for a
 * request of at least @c chunk_size, whose payload is a block of its own.
 * See @c velo/arena.h.
 */
typedef struct velo_arena_chunk {
    struct velo_arena_chunk
        *next;  /* next chunk (chained, reused across reset) */
    char *base; /* the payload: moves, see velo_arena_grow_last */
    char *cur;  /* next free byte */
    char *end;  /* one past the usable region */
    /* The memory budget the payload is charged to (a reference), NULL when
     * none: a counted arena's chunk is credited back to it when freed or
     * retagged (velo/memory_budget.h). */
    struct velo_memory_budget *budget;
    /* The sensitive spans in [base, cur), NULL when none: they travel with
     * the chunk (an adoption moves them), so no arena keeps a list. */
    struct velo_arena_span *sensitive;
} velo_arena_chunk_t;

/** One SENSITIVE span of a chunk (velo_arena_alloc_sensitive): the arena
 *  zeroes its bytes with velo_secure_zero before it reuses or frees them. */
typedef struct velo_arena_span {
    struct velo_arena_span *next;
    char *at;
    size_t len;
} velo_arena_span_t;

/** One open append tail of a @c velo_arena_t: @c at .. @c limit, the unused
 *  end of an allocation (velo_arena_tail_open). */
typedef struct velo_arena_tail {
    char *at;    /* the next free byte */
    char *limit; /* where the tail stops; NULL in a closed slot */
} velo_arena_tail_t;

/**
 * A per-scheduler scratch bump allocator: a chain of @c velo_arena_chunk_t
 * handed out by advancing a cursor. Single-owner, no-escape, slice-lifetime —
 * see the contract in @c velo/arena.h. Embedded by value in
 * @c velo_scheduler_t (the @c scratch member). Every chunk after @c current
 * is EMPTY: the bump only moves @c current forward, and a rewind or reset
 * empties what follows the mark (velo_arena_borrow_spare and
 * velo_arena_adopt rely on it).
 */
typedef struct velo_arena {
    velo_arena_chunk_t *current; /* active chunk for the bump */
    velo_arena_chunk_t *first; /* head of the chunk list (kept across reset) */
    size_t chunk_size; /* default payload of a freshly-grown chunk; 0 in a
                          per-call region not opened yet */
    /* The open tails (velo_arena_tail_open), most recently used first; the
     * open ones are a prefix, a NULL limit ends it. */
    velo_arena_tail_t tails[VELO_CONFIG_APPEND_TAILS];
    /* A chunk BEFORE @c current with room left, which an allocation that
     * misses @c current may take (velo_arena_adopt leaves it); NULL after a
     * reset or a rewind to a mark at or before it. */
    velo_arena_chunk_t *behind;
    /* A per-call region's lender (velo_arena_borrow_spare): a chunk the
     * region needs is taken from the lender's spares before a malloc. */
    struct velo_arena *lender;
    /* The next arena whose open tail this one's tail queries and closes
     * reach (velo_arena_tail_link): a task's long-lived arena, a per-call
     * region; NULL ends the chain. */
    struct velo_arena *tail_peer;
    /* Holds program values: its chunk events charge the running task's
     * memory budget (velo_arena_set_counted). */
    bool counted;
    /* A rewind kept @c behind: only a per-call region fills it now (what
     * the region keeps outlives the call anyway; a pass's own garbage
     * there would outlive every rewind to a mark taken since). */
    bool behind_for_regions;
} velo_arena_t;

/**
 * A savepoint into a @c velo_arena_t: the cursor position captured by
 * @c velo_arena_mark and restored by @c velo_arena_rewind (see
 * @c velo/arena.h). A passive by-value token.
 */
typedef struct {
    velo_arena_chunk_t *chunk; /* active chunk at mark time (NULL if empty) */
    size_t offset;             /* cursor within @c chunk at mark time       */
} velo_arena_mark_t;

/**
 * One provisioned coroutine stack: a typed bump region [base, max) with the
 * next-free cursor @c top. The @c VELO_TASK_STORE_* macros push/pop it; on
 * overflow @c velo_task_stack_grow doubles it from the owning task's arena and
 * re-points base/top/max (so a raw pointer INTO the stack must not be held
 * across a push — copy values out).
 */
typedef struct {
    char *base;            /* slot 0 */
    char *top;             /* next free byte (base <= top <= max) */
    char *max;             /* one past the usable region */
    uint16_t element_size; /* bytes per slot (from the spec) */
} velo_task_stack_t;

/**
 * Runtime-provisioned per-task storage block, hung off
 * @c velo_task_header::storage. Built from a task's @ref velo_task_storage_t
 * spec on first dispatch and freed at teardown. Carries a task-lifetime arena
 * (reached via @ref velo_task_arena_self), any declared growable stacks, and an
 * optional retained exception frame; the initial stack buffers and the
 * exception frame follow this header inline in the same allocation.
 */
typedef struct velo_task_storage_block {
    velo_arena_t arena; /* task-lifetime arena (also backs stack growth) */
    velo_task_error_t *exception; /* retained frame in the tail, or NULL */
    uint8_t stack_count;
    velo_task_stack_t stacks[VELO_CONFIG_MAX_TASK_STACKS];
} velo_task_storage_block_t;

typedef struct velo_scheduler {
    velo_task_header_t header;

    /**
     * @brief Per-priority ready queues (strict priority bands).
     *
     * One intrusive-list sentinel per @ref velo_task_priority_t band;
     * @c ready_bands[0] is the highest priority. @ref velo_scheduler_pop_next
     * scans low index → high and runs the first non-empty band, so a
     * higher-priority ready task always preempts queuing order. Enqueue routes
     * a task to @c ready_bands[VELO_PRIORITY_BAND_INDEX(decoded band)]. (The @c
     * header above is not a list sentinel — it remains the scheduler's
     * coroutine identity / QSBR id / steal target.)
     */
    velo_task_header_t ready_bands[VELO_CONFIG_PRIORITY_BANDS];

    /**
     * @brief The maximum number of consecutive tasks processed during a
     * single coroutine slice before mandatory yielding triggers.
     */
    uint32_t quantum_ticks;
    atomic_flag queue_lock;

    /**
     * @brief Task slices this scheduler has dispatched (every @c run_fn call
     *        of its dispatch loop).
     *
     * OWNER-THREAD ONLY, plain: written by the dispatch loop, read after the
     * engine's thread has been joined (the lang cluster's teardown logs one
     * line per core from it — the discrimination line that proves placed
     * children RAN on other cores, which no checksum can). A diagnostic
     * count, never a scheduling input.
     */
    uint64_t dispatch_count;

    /**
     * @brief Sync-call children queued on this scheduler with a pending
     *        @c gate_pass (types.h @ref velo_credit_record_t), which the
     *        dispatch loop consumes at their first dispatch.
     *
     * OWNER-THREAD ONLY, plain. A hint that only gates the lookup: a child
     * torn down before its first dispatch leaves it high, which costs one
     * record lookup per dispatch and never a wrong band.
     */
    uint32_t gate_passes;

    /**
     * @brief Lock-free count of tasks currently in the ready queue.
     *
     * Maintained alongside the per-band intrusive lists under @c queue_lock:
     * incremented on enqueue and decremented on every front pop or work-steal.
     * Walking the lists from another thread is still unsafe (and O(n) across
     * bands); this atomic gives observers (e.g. the shell's `ps`) a race-free,
     * never-torn snapshot of the total queue depth. Relaxed ordering is
     * sufficient — it is a diagnostic counter, not a happens-before gate.
     */
    atomic_size_t ready_count;

    /**
     * @brief Per-band ready depth — the DISPATCHABILITY truth, unlike
     *        @ref ready_count above.
     *
     * @ref ready_count is a TOTAL and deliberately includes gated DEFERRED
     * work ("a cheap screen, not the dispatchability truth" — the stealer's
     * own comment), so the idle predicate cannot read it: a scheduler holding
     * only gated work must look IDLE. Per band, that question is answerable
     * with relaxed loads and no lock, and it stays answerable if a second band
     * ever becomes gateable — which a `total minus deferred` pair would not.
     *
     * WHY THIS EXISTS AT ALL: velo_scheduler_has_tasks must not walk
     * `ready_bands[]` with no lock while enqueuers mutate the same links
     * under `queue_lock` (a data race).
     *
     * WHAT IS LOAD-BEARING IS THE CRITICAL SECTION, NOT THE STATEMENT ORDER.
     * Every count update sits inside the SAME `queue_lock` section as the link
     * mutation it accounts for. That is what makes the unlocked reader
     * conservative, and it is the thing a future edit must not break: hoist an
     * update out of the lock and you get a genuine FALSE NEGATIVE — a count of
     * 0 while the task is linked and poppable, i.e. an engine concluding it is
     * idle with work queued (exit-with-work-pending, not a wasted spin).
     *
     * A RELAXED RMW FENCES NOTHING, so do not read the source order below as
     * a guarantee: `atomic_fetch_add_explicit(..., memory_order_relaxed)`
     * imposes no ordering on the surrounding plain stores in
     * velo_task_list_add_tail, and only the VELO_UNLOCK release edge bounds
     * it. The order is kept as an intention-revealing convention (increment
     * before the link, decrement after the pop), NOT as a mechanism — the
     * review that caught this noted the danger precisely: someone who believes
     * the order is already a fence is exactly who would move it out of the
     * lock.
     *
     * It does not need to be a mechanism, because AFTER Q1b slice 2 THERE IS
     * NO UNLOCKED READER OF ready_bands[] LEFT: has_tasks reads this counter,
     * while pop_next and steal read the lists under the lock. Nothing can
     * compare the two, so the intra-section order is unobservable — a locked
     * reader sees both mutations complete, an unlocked one sees only the
     * counter.
     *
     * ONE reader: velo_scheduler_has_tasks. THREE writers, all under
     * `queue_lock`: velo_scheduler_queue_task, velo_scheduler_pop_next,
     * velo_scheduler_steal. A fourth writer must join that list and stay
     * inside the lock. Both decrement sites take the band from the LIST THEY
     * POPPED FROM, never from a re-decode of task->priority, so a priority
     * mutated while a task is queued cannot mis-attribute a decrement.
     */
    atomic_size_t ready_band_count[VELO_CONFIG_PRIORITY_BANDS];

    /**
     * @brief MEASUREMENT PROTOTYPE (SCHED-REPORT): mailbox-parked tasks.
     *
     * A task parked on its mailbox is on no ready band and in NONE of the
     * three per-scheduler registries — the one hole in a scheduler's view of
     * the tasks it owns, and the reason ps reaches into foreign headers.
     * Chaining them here closes it at ZERO header cost: `next`/`prev` are the
     * ready-queue links and are free exactly while a task is parked.
     *
     * SYNCHRONISATION: OWNER THREAD ONLY. Both mutation sites run on the
     * scheduler's own thread — the link in its dispatch loop, the unlink in
     * velo_scheduler_queue_task, which every revival path funnels through
     * (message wake, receive-timeout drain, TERMINATE re-queue), each of which
     * is owner-thread by its own contract. The unlink happens to sit inside
     * queue_lock; that lock protects the READY BANDS and protects nothing
     * here. A future cross-thread waker for a mailbox-parked task would have
     * to take a lock at BOTH sites, not just inherit the one at the unlink.
     *
     * The unlink in velo_scheduler_queue_task is reached from FOREIGN threads
     * too — extern_pool.c, main.c, the work-steal re-queue, nursery
     * spawn all call it — and those calls do touch this list. They are safe
     * only because every one of them passes a task with NULL links, so the
     * `next != NULL` guard short-circuits before the walk or the splice runs.
     * THAT is the invariant a future caller must preserve: NEVER call
     * velo_scheduler_queue_task from a foreign thread with a task whose links
     * are set.
     */
    velo_task_header_t mbox_parked;

    /**
     * @brief A pending report request for THIS scheduler, or NULL.
     *
     * The scheduler-report API's inbox, and deliberately not a message: a
     * request carries a pointer to caller memory, must be answered on this
     * scheduler's own thread, and has exactly one outstanding slot -- none of
     * which the bus/mailbox path models (a scheduler id is not a task id, and
     * dispatch_inbound resolves target_task_id before reading message_type, so
     * a scheduler-targeted envelope aliases a registry index).
     *
     * Serviced at the per-slice quiescent boundary, where QSBR already reports
     * and no task run_fn is on the stack -- so a snapshot taken there is
     * coherent by construction rather than by luck. COSTS ONE RELAXED LOAD PER
     * SLICE when unused.
     *
     * Claimed by CAS from NULL, so a second requester is told "busy" rather
     * than silently overwriting the first one's answer.
     */
    _Atomic(velo_scheduler_report_req_t *) report_req;

    /**
     * @brief True while a slice of this scheduler is on some thread's stack.
     *
     * Exists so the report collector can tell its two SAFE callers apart from
     * the unsafe one. Collecting is safe when the calling thread is DRIVING
     * this scheduler (a task asking about its own), and equally safe when NO
     * thread is dispatching it at all (a test or single-threaded owner holding
     * it privately). It is unsafe only when ANOTHER thread is mid-slice.
     *
     * Advisory, and deliberately so: it backs a debug assert, not the gate. The
     * real gate is that velo_scheduler_request_report only collects inline when
     * this thread is the driver -- a flag read cannot be race-free against a
     * scheduler that starts a slice a nanosecond later.
     */
    atomic_bool dispatching;

    /**
     * @brief True while an engine thread is running this scheduler's loop.
     *
     * Distinct from @c dispatching, which is true only for the length of ONE
     * slice. This is the lifetime fact: does anybody drive this scheduler at
     * all? Needed because a scheduler outlives its driver -- a pairless
     * non-member engine CLEAN-EXITS when its queue drains (and, since gitea
     * #449, a termination group's members all end together), leaving the
     * scheduler registered in g_velo_schedulers[] with nothing to service it.
     *
     * Without this, a report request to such a scheduler cannot be answered and
     * cannot be known to be unanswerable, so every `ps` waited the full
     * per-scheduler timeout and then reported a false alarm. It is the THIRD
     * teardown point for a report obligation, alongside the slice boundary and
     * velo_scheduler_destroy.
     */
    atomic_bool driven;

    /**
     * @brief Deferred-free limbo for task headers retired on this thread
     * (velo_scheduler_qsbr_domain); reclaimed at slice boundaries. Ptrie
     * nodes go to @c gc_domain instead.
     *
     * A task header outlives its last reference by one grace period instead of
     * being freed at the drop. That is what makes reading a header found
     * through g_velo_task_registry safe: a consumer that resolves an id and
     * reads the header WITHIN ONE SLICE cannot observe reclaimed memory,
     * because reclamation only advances once every participant has passed a
     * quiescent state, and a slice boundary is exactly that point.
     *
     * Single-owner, like every QSBR domain: the RETIRING thread's domain, not
     * the task's home scheduler's -- whoever drops the last reference retires
     * into their own limbo, and the grace period covers all participants
     * regardless of which one frees. "Their own" means the scheduler the
     * thread OWNS (velo_scheduler_self_owned), not merely the one it attached:
     * a setup thread bound to a scheduler an engine thread runs must not touch
     * this.
     *
     * THE READER MUST BE A PARTICIPANT. A scheduler thread is (it goes online
     * in velo_scheduler_create); a bare thread that never attached is NOT, and
     * gets no protection -- see velo_task_release's doc.
     */
    velo_qsbr_domain_t *task_gc;

    /**
     * @brief Slices since this scheduler last ran a task-limbo reclaim.
     *
     * Reclaiming EVERY slice is what a naive wiring does and it is measurably
     * wrong: velo_qsbr_reclaim's empty-limbo fast path does not apply under
     * task churn, so each slice pays qsbr_safe_epoch's O(g_participant_hwm)
     * scan plus a contended fetch_add on the global epoch. MEASURED (Release,
     * 16 retires/slice, idle box, min of 3): 131 ns/task before retirement vs
     * 430 with a per-slice reclaim at 4095 participants -- and the high-water
     * mark is monotone and process-lifetime, so one big cluster or an extern
     * tier pins it there forever. That is the same per-slice O(MAX_SCHEDULERS)
     * sweep the S3 slice worked to remove. The tuned pair in scheduler.c makes
     * the cost FLAT in participant count instead (+27-29% everywhere).
     *
     * So reclaim on a cadence, or sooner if the limbo is deep. Correctness is
     * untouched: reclamation is always conservative, and deferring it only
     * delays a free.
     */
    uint32_t task_gc_slices;

    /** @brief Set once if creating @c task_gc failed, so the release path stops
     *  retrying a malloc per free while allocation is failing. */
    bool task_gc_failed;

    /**
     * @brief The GC task that reclaims @c gc_domain
     * (velo/collections/ptrie_gc.h), one per scheduler; NULL until one claims
     * it. Borrowed.
     */
    velo_task_header_t *gc_task;

    /**
     * @brief The future @c gc_task is parked on while @c gc_domain is empty, or
     * NULL. The SCHEDULER owns this reference: @ref velo_scheduler_gc_wake
     * fulfils and releases it, the GC task's terminate path releases one it
     * armed and never received, and velo_scheduler_destroy releases one still
     * armed at teardown.
     */
    velo_future_t *gc_wake;

    /**
     * @brief The GC task's limbo (velo_scheduler_gc_domain): every Ptrie node
     * retired on this thread. Apart from @c task_gc so that trie churn never
     * trips the slice-boundary reclaim's depth valve, which is sized for task
     * headers. Reclaimed by @c gc_task and by writer backpressure; drained at
     * teardown.
     */
    velo_qsbr_domain_t *gc_domain;

    /** @brief Set once if creating @c gc_domain failed (as @c task_gc_failed).
     */
    bool gc_domain_failed;

    /**
     * @brief The inbound SPSC bus table, sized to the CLUSTER and filled
     * LAZILY (scheduler-scale S1, 2026-08-18).
     *
     * NULL until @ref velo_scheduler_set_cluster_size — an unsized
     * scheduler refuses cross-core delivery, exactly the old unwired
     * posture. The TABLE pointer is written once, before any engine
     * thread starts (the boot's sizing loop). Each SLOT `[S]` is an
     * _Atomic bus pointer PUBLISHED BY CAS on first cross-core
     * send/signal and read by this scheduler's drain (acquire load).
     * Producing INTO the bus is single-writer per lane, but that rests on
     * "at most one live thread holds tl_velo_this_thread_scheduler_id ==
     * S" — a PRODUCTION property (one velo_worker_attach per engine
     * thread), which the unit suite deliberately breaks; hence the CAS
     * publish, not a bare store (velo_bus_lane_acquire). The old design
     * was a fixed [VELO_CONFIG_MAX_SCHEDULERS] array eagerly filled
     * N x (N-1): ~9.6 KiB per pair, ~87 GiB at the ~3072-scheduler
     * target, almost all of it dead weight (docs/scheduler-scale.md).
     */
    _Atomic(velo_zero_alloc_bus_t *) *inbound_buses;
    /** Entries in @c inbound_buses (the cluster size at sizing time);
     *  0 = unsized. */
    uint32_t cluster_size;

    /**
     * @brief The COMPLETION-CREDIT HINT STACK: nursery credit
     * blocks whose owner lives on this scheduler and whose counters moved on
     * another core. Pushed by any core (Treiber CAS, one node per block —
     * @c hint_queued coalesces), popped whole by this scheduler's
     * @c velo_scheduler_dispatch_inbound, which wakes each block's owner.
     * Unbounded by construction (at most one node per LIVE nursery), so
     * unlike a 64-slot bus lane it cannot fill. A term in
     * @c velo_scheduler_has_inbound, so an engine never commits to a deep
     * sleep over a pending hint. NULL from calloc; drained by
     * @c velo_scheduler_destroy.
     */
    _Atomic(velo_credit_block_t *) credit_hints;

    /**
     * @brief IO readiness registry: tasks parked on fd readiness via
     * @ref VELO_TASK_IO_WAIT, polled by the engine when this scheduler would
     * otherwise idle (see io.h).
     *
     * Single-owner: only the scheduler's own thread touches this — the task
     * run_fn that registers a waiter and the engine tick that polls/wakes both
     * run on this thread, so it needs no lock (same discipline as the mailbox).
     * Each live waiter holds one reference on its task;
     * @ref velo_scheduler_destroy releases any that remain.
     */
    velo_io_waiter_t *io_waiters; /* grown on demand; NULL until the first
                                     wait (single-owner, no lock) */
    int io_waiter_count;
    int io_waiter_cap;
    /* How many of io_waiters[] are fd-OR-message parks
     * (velo__io_wait_receive). A message wake cancels the fd half
     * of such a park; this count lets every OTHER message wake skip the
     * registry scan (0 = none parked that way). Single-owner like the
     * registry it counts. */
    int io_receive_waiters;
    /* How many of future_waiters[] (below) are future-OR-message parks
     * (velo_future_await_receive): io_receive_waiters' twin, so every other
     * message wake skips that registry's scan. Single-owner. Kept beside
     * io_receive_waiters, where it fills the int pair's padding. */
    int future_receive_waiters;

    /**
     * @brief Timer registry: tasks parked until a monotonic deadline via
     * @ref velo_task_sleep_ms, drained by the engine each tick (see timer.h).
     * A binary min-heap over @c timers[0 .. timer_count-1] keyed on
     * (@c wake_ns, arm @c seq), so @c timers[0] is always the soonest deadline
     * and equal deadlines pop in arm order.
     *
     * Single-owner like @c io_waiters: only this scheduler's own thread touches
     * it, so it needs no lock. Each live entry holds one reference on its task;
     * @ref velo_scheduler_timer_fini releases any that remain.
     */
    velo_timer_entry_t *timers; /* min-heap, grown on demand; NULL until the
                                   first arm (single-owner, no lock) */
    int timer_count;
    int timer_cap;
    uint64_t timer_seq; /* next arm sequence number; monotonic, never reused */

    /**
     * @brief Future-waiter registry: tasks parked awaiting a future via
     * @ref velo_future_await, woken when a producer resolves it (see future.h).
     *
     * Single-owner like @c io_waiters / @c timers: only this scheduler's own
     * thread touches it (the awaiting run_fn registers, the resolving run_fn
     * scans and wakes), so it needs no lock. Each live entry holds one
     * reference on its task; @ref velo_scheduler_future_fini releases any that
     * remain, and
     * @ref velo_scheduler_future_cancel drops one when a parked awaiter is
     * woken by a rival event (its termination) — wired into the terminate path
     * alongside the io/timer cancels.
     */
    velo_future_waiter_t *future_waiters; /* grown on demand; NULL until first
                                             await (single-owner, no lock) */
    int future_waiter_count;
    int future_waiter_cap;

    /**
     * @brief Send-space registry: the per-target wake cells that producers
     * parked by @ref velo_task_send_wait on a full mailbox share (see
     * @ref velo_send_waiter_t).
     *
     * Single-owner like the three above — only this scheduler's own thread
     * touches it — and structurally so, not by convention: an entry is only
     * ever made for a target whose home IS this scheduler (a cross-core route
     * declines to park), so the producer that registers and the consumer whose
     * drain clears it run on this one thread.
     *
     * It holds futures, never tasks, so it has no reference to release at
     * teardown beyond those cells: @ref velo_scheduler_send_fini frees them.
     * The parked TASKS belong to @c future_waiters above.
     */
    velo_send_waiter_t *send_waiters; /* grown on demand; NULL until the first
                                         full-mailbox park (no lock) */
    int send_waiter_count;
    int send_waiter_cap;

    /**
     * @brief Self-pipe that breaks this scheduler's blocking IO @c poll() on
     * a cross-core event (see io.h). @c [0] is the read end (added to the poll
     * set), @c [1] the write end (@ref velo_scheduler_io_wakeup_signal writes
     * one byte). Both @c -1 until @ref velo_scheduler_io_init succeeds; if
     * creation fails the IO poll degrades to a bounded timeout instead of
     * blocking. Owned by io.c. On Windows the two ends are a velo_ipc_pair
     * loopback socket pair (truncated SOCKETs, DEC-129-1), not a pipe.
     */
    int wakeup_pipe[2];
    /** A byte is in @c wakeup_pipe or about to be: a signal then writes
     *  none. Cleared by the poll after it drained the wakeup end (both
     *  backends, io.c). */
    _Atomic uint32_t wakeup_pending;
    /** The engine thread is (about to be) blocked on @c global_work_cond:
     *  set before its last predicate check, under the sync mutex. A remote
     *  future resolve broadcasts only when it is set. */
    _Atomic uint32_t cond_parked;

    /* SHRINK/WAKE COORDINATION SHIELDS */
    struct velo_mutex
        *global_sync_mutex; /**< Shared cross-core mutex handle. */
    struct velo_cond
        *global_work_cond; /**< Shared cross-core wake condition signal. */

    /**
     * @brief This scheduler's slot in a TERMINATION GROUP, or NULL
     * (velo/termination.h).
     *
     * Non-NULL makes a PAIRLESS scheduler a group member: when idle its
     * engine parks passive instead of clean-exiting, and returns only once
     * the whole group is quiescent. Written by velo_termination_add before
     * any engine thread starts (the bus table's written-once rule) and
     * cleared at teardown; read by any cross-thread producer
     * (velo_termination_notify), which is why the pairless enqueue path
     * tests it.
     */
    struct velo_termination_member *term_member;

    /**
     * @brief Per-scheduler scratch bump allocator (see arena.h). Single-owner
     * (only this scheduler's thread allocates from it), reset to empty each
     * slice at the quiescent boundary, so allocations are valid only within the
     * current task slice. No live consumer yet — reached via
     * @ref velo_scheduler_arena.
     */
    velo_arena_t scratch;
} velo_scheduler_t;

// ============================================================================
// 7. GLOBAL TOPOLOGY CONFIGURATIONS (Declaration array mappings)
// ============================================================================

#endif // VELO_TYPES_H
