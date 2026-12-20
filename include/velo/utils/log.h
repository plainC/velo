/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file log.h
 * @brief Diagnostic logging framework and system reporting interface for the
 * Velo project.
 *
 * @details This module manages the generation, filtering, and formatting of
 * runtime execution logs. It isolates heavy structural dependencies (e.g.,
 * variadic formatting and I/O streams) away from core business models and
 * types.
 *
 * @note CRITICAL ARCHITECTURAL GUARDRAILS & CHECKPOINT CRITERIA:
 * To prevent namespace pollution, compilation bloat, and architectural
 * degradation, this module enforces the following strict "KEEP" rules:
 *
 * 1. BEHAVIORAL SUBSYSTEM ENCAPSULATION (Diagnostic Domain Only)
 *    - KEEP ALL logging enums, tracking configurations, and formatting macros
 *      strictly within this file or its internal source pairs.
 *    - FORBIDDEN: Exporting logging symbols, verbosity types, or format
 * structures into generic files like types.h or macros.h.
 *
 * 2. CONTROLLED DEPENDENCY FOOTPRINT (Isolated I/O)
 *    - Heavy standard library inclusions required for data serialization and
 * printing (e.g., <stdio.h>, <stdarg.h>) MUST be confined strictly to this
 * header and its implementation `.c` files.
 *
 * 3. ZERO-COST PRODUCTION TUNING (Compile-Time Pruning)
 *    - High-frequency diagnostic streams (e.g., Debug/Trace) MUST employ
 * compile-time preprocessor guards. This ensures that non-essential operations
 * are optimized out completely in production releases, maintaining a
 * zero-overhead runtime.
 *
 * 4. SIDE-EFFECT SUPPRESSION FOR ARGUMENTS
 *    - Logging helper macros must wrap string expansions safely. Evaluation of
 * inputs must be structured to avoid double-evaluation bugs or hidden state
 * mutations within the logging pipeline.
 */

#ifndef VELO_LOG_H
#define VELO_LOG_H

#include <stdarg.h> /* Required for variadic formatting support */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* ========================================================================== */
/* LOGGING TYPE DEFINITIONS                                                   */
/* ========================================================================== */

/**
 * @enum velo_log_level_t
 * @brief Diagnostic severity tiers for system filtering.
 */
typedef enum {
    VELO_LOG_LEVEL_DEBUG =
        0, /**< Fine-grained informational events for developer tracking. */
    VELO_LOG_LEVEL_INFO, /**< Normal, high-level operational system milestones.
                          */
    VELO_LOG_LEVEL_WARNING, /**< Anomalous events that do not halt standard
                               execution. */
    VELO_LOG_LEVEL_ERROR, /**< Operational faults requiring immediate attention.
                           */
    VELO_LOG_LEVEL_CRITICAL, /**< Severe errors that may still allow limited
                                continued execution. */
    VELO_LOG_LEVEL_FATAL,    /**< Unrecoverable system failure forcing imminent
                                shutdown. */
} velo_log_level_t;

/* ========================================================================== */
/* CORE LOGGING INTERFACE                                                     */
/* ========================================================================== */

/**
 * @brief Emits a log message if the runtime level permits it.
 *
 * Compares @p level against the global @ref g_velo_log_level filter. If the
 * message passes, it is forwarded to @ref velo_log_output with the call-site
 * file and line automatically injected via @c __FILE__ and @c __LINE__.
 *
 * Prefer the per-severity convenience macros (@ref VELO_DEBUG,
 * @ref VELO_INFO, etc.) over calling this directly.
 *
 * The format string is passed THROUGH the variadic list rather than as a named
 * parameter, so `...` always receives at least one argument and no trailing
 * comma is ever left dangling. The obvious spelling — a named `fmt` plus GNU's
 * comma-swallowing `, ##__VA_ARGS__` — is an extension `-Wpedantic` rejects,
 * and this is a PUBLIC header: it is compiled by plugin authors, and by the C
 * the codegen backend emits (whose parity suite pins it to ISO C11).
 *
 * @param level   Severity of this message (@ref velo_log_level_t value).
 * @param prefix  Short label string printed before the message (e.g. "WARN").
 * @param ...     Printf-style format string, then arguments matching it.
 */
#define VELO_LOG(level, prefix, ...)                                           \
    do {                                                                       \
        if (g_velo_log_level <= (level)) {                                     \
            velo_log_output(prefix, __FILE__, __LINE__, __VA_ARGS__);          \
        }                                                                      \
    } while (0)

/** @brief Logs a DEBUG-level message. Compiled out when level > DEBUG. */
#define VELO_DEBUG(...) VELO_LOG(VELO_LOG_LEVEL_DEBUG, "DEBUG", __VA_ARGS__)
/** @brief Logs an INFO-level operational milestone. */
#define VELO_INFO(...) VELO_LOG(VELO_LOG_LEVEL_INFO, "INFO", __VA_ARGS__)
/** @brief Logs a WARNING — anomalous but non-fatal condition. */
#define VELO_WARNING(...) VELO_LOG(VELO_LOG_LEVEL_WARNING, "WARN", __VA_ARGS__)
/** @brief Logs an ERROR — operational fault requiring attention. */
#define VELO_ERROR(...) VELO_LOG(VELO_LOG_LEVEL_ERROR, "ERROR", __VA_ARGS__)
/** @brief Logs a CRITICAL condition; system may still limp forward. */
#define VELO_CRITICAL(...)                                                     \
    VELO_LOG(VELO_LOG_LEVEL_CRITICAL, "CRIT", __VA_ARGS__)
/** @brief Logs a FATAL condition; process shutdown is expected to follow. */
#define VELO_FATAL(...) VELO_LOG(VELO_LOG_LEVEL_FATAL, "FATAL", __VA_ARGS__)

/**
 * @brief Dispatches a formatted message to the active system logging targets.
 * @param level  The severity threshold of the log entry.
 * @param fmt    Printf-style string specifying message layout.
 * @param ...    Variadic argument payload matching format specs.
 */
void velo_log_output(const char *prefix, const char *file, int line,
                     const char *fmt, ...);

/**
 * @brief Sets @ref g_velo_log_level from a severity name.
 *
 * Accepts "debug", "info", "warning", "error", "critical", or "fatal". An
 * unrecognised name prints a warning to @c stderr and selects
 * @c VELO_LOG_LEVEL_INFO. This is the string-driven seam the CLI uses to
 * configure logging without the log module depending on the CLI.
 *
 * @param name Severity name (case-sensitive).
 */
void velo_log_set_level_from_string(const char *name);

/**
 * @brief Points @ref g_velo_log_stream at a destination given by name.
 *
 * "stdout" and "stderr" select the matching standard stream; any other value is
 * treated as a path opened for writing. On open failure a warning is printed to
 * @c stderr and the stream is left at @c stdout.
 *
 * @param spec Destination: "stdout", "stderr", or a writable file path.
 */
void velo_log_set_destination(const char *spec);

/**
 * @brief Global minimum severity filter.
 *
 * Messages with a level below this threshold are discarded without formatting.
 * Defaults to @c VELO_LOG_LEVEL_DEBUG (emit everything). Adjust at runtime to
 * silence verbose levels in production builds.
 *
 * Defined in utils/log.c.
 */
extern velo_log_level_t g_velo_log_level;

/**
 * @brief Output stream for all log messages.
 *
 * Defaults to @c stderr. Redirect to a file stream before calling any logging
 * macro to capture output elsewhere. Must remain open for the lifetime of the
 * process.
 *
 * Defined in utils/log.c.
 */
extern FILE *g_velo_log_stream;

/**
 * @brief Closes the logging stream and resets it to NULL.
 *
 * Safely closes the current log file (if it's not stdout or stderr) and resets
 * the global log stream pointer. Call this during shutdown to ensure open files
 * are properly closed. Safe to call multiple times or when stream is already
 * NULL.
 *
 * Defined in utils/log.c.
 */
void velo_log_cleanup(void);

/**
 * @brief Writes one whole line in ONE stdio call, then flushes.
 *
 * @p line is @p len bytes (a NUL inside is written too) ending with its
 * newline; the single call is atomic against every
 * other stdio call on @p stream (its per-call lock), so two threads' lines
 * never interleave. @ref velo_log_output and the `logging` channel share it.
 *
 * @return True when the stream took the line.
 */
bool velo_log_line_write(FILE *stream, const char *line, size_t len);

/** The most bytes of lines @ref velo_log_hold_begin keeps. */
#define VELO_LOG_HOLD_MAX 65536

/**
 * @brief Keeps the diagnostics in memory instead of writing them, until
 *        @ref velo_log_hold_end.
 *
 * For a full-screen program on the terminal the stream writes to, where a
 * line would scroll the screen (velo/term.h's alternate screen holds them).
 * The last @p cap bytes of whole lines are kept (at most
 * @ref VELO_LOG_HOLD_MAX); an older line is dropped and counted. A line for
 * a stream set after the begin is written at once, and one another thread
 * was writing as the hold began may still reach the stream. Any thread.
 * @return False, holding nothing new, when already holding or @p cap is 0.
 */
bool velo_log_hold_begin(size_t cap);

/**
 * @brief Ends the hold: writes a line counting the dropped lines, if any, then
 *        the kept ones, to the stream that was current at
 *        @ref velo_log_hold_begin, before any line logged after the end.
 *        Nothing while not holding. Any thread.
 */
void velo_log_hold_end(void);

/**
 * @brief @ref velo_log_hold_end for a restore that may run in a signal
 *        handler before `_exit` (velo/exit_restore.h): async-signal-safe on
 *        POSIX (write(2) alone), and it waits at most about 50 ms for the
 *        hold's lock, which a thread the signal stopped may never release;
 *        then it gives up and the held lines are lost.
 */
void velo_log_hold_end_bounded(void);

/* ========================================================================== */
/* THE `logging` CHANNEL (docs/logging-design.md)                             */
/* ========================================================================== */

/* The program's own records, independent of the diagnostics above: its own
 * level, format and destination, set by the `logging` module's
 * basic_config on both backends and never by the CLI. Levels are Python's;
 * any other int is a level too. */
#define VELO_LOGGING_NOTSET 0
#define VELO_LOGGING_DEBUG 10
#define VELO_LOGGING_INFO 20
#define VELO_LOGGING_WARNING 30
#define VELO_LOGGING_ERROR 40
#define VELO_LOGGING_CRITICAL 50
/** A @ref velo_logging_configure level that leaves the current one (so -1 is
 *  reserved: it cannot be set as a level). */
#define VELO_LOGGING_UNSET (-1)
/** A record's message is cut past this many bytes until a configuration sets
 *  another bound (`basic_config(max_message_bytes=)`); 0 is none. */
#define VELO_LOGGING_MAX_MESSAGE_DEFAULT 16384

/**
 * @brief Configures the channel (Python's `basicConfig`).
 *
 * The first call configures; a later one does nothing unless @p force.
 * @p level is the threshold, or @ref VELO_LOGGING_UNSET to keep it
 * (WARNING until set). @p format is Python's `%(key)s` subset (keys
 * `asctime levelname levelno name message`, an optional `-` and width,
 * `%(levelno)d`, `%%`), NULL for `%(levelname)s:%(name)s:%(message)s`.
 * @p datefmt is a `strftime` pattern for `%(asctime)s` (C89's conversions
 * and `%%`, Python's meaning: the pattern alone, no milliseconds), NULL or ""
 * for Python's `2026-11-21 16:58:40,123`. A forced call replaces it too.
 * @p path is a file opened for append (@p mode "a") or truncated ("w"),
 * NULL or "" for the process's stderr (@p mode is then not read, as
 * Python ignores `filemode` without `filename`); any other mode is
 * refused. A record's message longer than @p max_message bytes is cut at a
 * UTF-8 character boundary at or below it and ends `... (N bytes cut)`;
 * 0 sets no bound.
 *
 * @return False, with the reason in @p err (at most @p errcap bytes), for an
 *         unknown key, a malformed format, a datefmt conversion outside the
 *         set above, a bad mode, an unopenable file or a negative
 *         @p max_message; the configuration is then unchanged.
 */
bool velo_logging_configure(int64_t level, const char *format,
                            const char *datefmt, const char *path,
                            const char *mode, int64_t max_message, bool force,
                            char *err, size_t errcap);

/** @brief Would a root-logger record at @p level be written? One atomic
 *  load. */
bool velo_logging_enabled(int64_t level);

/**
 * @brief Would a record of the logger named @p name at @p level be written?
 *
 * It clears that logger's own level (@ref velo_logging_set_level), else the
 * root's. One atomic load while no logger has a level of its own.
 */
bool velo_logging_enabled_for(int64_t level, const char *name, size_t name_len);

/**
 * @brief Sets the logger named @p name's own level (`Logger.set_level`).
 *
 * Keyed by the exact name, with no hierarchy (`a.b` does not inherit from
 * `a`). @ref VELO_LOGGING_NOTSET removes it, so the root's level applies
 * again. The logger named `root` is the root: its level is the channel's
 * threshold, the one `basic_config(level=...)` sets.
 *
 * @return False when out of memory (the level is not set).
 */
bool velo_logging_set_level(const char *name, size_t name_len, int64_t level);

/** @brief The logger named @p name's own level, @ref VELO_LOGGING_NOTSET when
 *  it has none; the root's is the channel's threshold. */
int64_t velo_logging_level(const char *name, size_t name_len);

/**
 * @brief Renders and writes one record when @p level is enabled.
 *
 * @p name and @p msg are byte spans (not NUL-terminated). The line is
 * rendered and written under the channel's lock, in one stdio call; a
 * message past the configured bound is cut (@ref velo_logging_configure).
 */
void velo_logging_record(int64_t level, const char *name, size_t name_len,
                         const char *msg, size_t msg_len);

/**
 * @brief Back to the defaults: closes a configured file, WARNING, the
 *        default format and asctime, stderr, no logger's own level, the
 *        default message bound, unconfigured.
 *
 * The configuration belongs to one program run: the VM calls this before
 * and after each, and @ref velo_log_cleanup calls it.
 */
void velo_logging_reset(void);

/**
 * @brief Callback signature for intercepting syslog output during testing.
 *
 * @param priority Syslog severity tier (e.g. LOG_ERR, LOG_INFO).
 * @param msg      Null-terminated message without trailing newline.
 */
typedef void (*velo_syslog_fn)(int priority, const char *msg);

/**
 * @brief Redirects standard error (stderr) and diagnostic output to syslog.
 *
 * On POSIX systems, redirects file descriptor 2 (stderr) through a pipe to a
 * background reader thread that dispatches lines to syslog(3). Velo's
 * diagnostic log severity levels ([DEBUG], [INFO], [WARN], etc.) are mapped to
 * corresponding syslog priorities; all other standard error output is logged
 * with LOG_ERR priority.
 *
 * Safe to call multiple times (idempotent).
 *
 * @return true if redirection is active or was successfully established,
 *         false on platform failure or if unsupported (e.g. Windows).
 */
bool velo_log_enable_syslog(void);

/**
 * @brief Returns whether standard error is currently redirected to syslog.
 */
bool velo_log_is_syslog_enabled(void);

/**
 * @brief Test seam: redirect syslog messages to a test callback sink.
 *
 * When non-NULL, messages routed to syslog are dispatched to @p sink instead of
 * calling syslog(3). Pass NULL to restore default syslog dispatch.
 *
 * @param sink Custom callback or NULL to reset.
 */
void velo_log_set_syslog_sink_for_testing(velo_syslog_fn sink);

#endif /* VELO_LOG_H */
