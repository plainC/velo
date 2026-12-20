/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/utils/log.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(_WIN32)
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <syslog.h>
#include <unistd.h>
#endif

#include "velo/core/thread.h"
#include "velo/text_out.h"
#include "velo/timer.h"

velo_log_level_t g_velo_log_level = VELO_LOG_LEVEL_INFO;
FILE *g_velo_log_stream = NULL;

typedef struct {
    const char *name;
    velo_log_level_t level;
} log_level_entry_t;

static const log_level_entry_t log_level_table[] = {
    {"debug", VELO_LOG_LEVEL_DEBUG},       {"info", VELO_LOG_LEVEL_INFO},
    {"warning", VELO_LOG_LEVEL_WARNING},   {"error", VELO_LOG_LEVEL_ERROR},
    {"critical", VELO_LOG_LEVEL_CRITICAL}, {"fatal", VELO_LOG_LEVEL_FATAL}};

void
velo_log_set_level_from_string(const char *name)
{
    size_t count = sizeof(log_level_table) / sizeof(log_level_table[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, log_level_table[i].name) == 0) {
            g_velo_log_level = log_level_table[i].level;
            return;
        }
    }
    velo_text_printf(
        stderr, "Warning: Unknown log level '%s'. Defaulting to info.\n", name);
    g_velo_log_level = VELO_LOG_LEVEL_INFO;
}

void
velo_log_set_destination(const char *spec)
{
    if (strcmp(spec, "stdout") == 0) {
        g_velo_log_stream = stdout;
    } else if (strcmp(spec, "stderr") == 0) {
        g_velo_log_stream = stderr;
#if !defined(_WIN32)
    } else if (strcmp(spec, "syslog") == 0) {
        velo_log_enable_syslog();
        g_velo_log_stream = stderr;
#endif
    } else {
        FILE *file = fopen(spec, "wb"); /* the writer says its line ends */
        if (file) {
            g_velo_log_stream = file;
        } else {
            g_velo_log_stream = stdout;
            velo_text_printf(
                stderr, "Error: Could not open log file '%s'. Using stdout.\n",
                spec);
        }
    }
}

bool
velo_log_line_write(FILE *stream, const char *line, size_t len)
{
    int rc = velo_text_write(line, len, stream);
    return fflush(stream) == 0 && rc != EOF;
}

/* The hold (velo_log_hold_begin): whole lines, oldest first, in a static
 * buffer, so that ending it from a signal handler allocates nothing. Every
 * field but g_holding is under g_hold_lock; a writer re-reads g_holding under
 * it, and the end clears it only after writing the held lines, so a line is
 * held or written, never both, and the held lines come out before any line
 * written after the end. */
static char g_hold_buf[VELO_LOG_HOLD_MAX];
static size_t g_hold_len;
static size_t g_hold_cap;
static uint64_t g_hold_dropped;
static FILE *g_hold_stream;
static int g_hold_fd = -1; /* g_hold_stream's descriptor; -1: use stdio */
static atomic_bool g_holding;
static atomic_flag g_hold_lock = ATOMIC_FLAG_INIT;

/* How long velo_log_hold_end_bounded waits for g_hold_lock. */
#define LOG_HOLD_WAIT_NS 50000000ull

static void
hold_lock(void)
{
    if (atomic_flag_test_and_set_explicit(&g_hold_lock, memory_order_acquire)) {
        velo_spin_lock_wait(&g_hold_lock);
    }
}

/* Takes g_hold_lock within LOG_HOLD_WAIT_NS, spinning only: a signal may
 * have stopped the thread that holds it, which then never lets go. */
static bool
hold_try_lock(void)
{
    uint64_t start = velo_clock_host_ns();
    while (
        atomic_flag_test_and_set_explicit(&g_hold_lock, memory_order_acquire)) {
        if (velo_clock_host_ns() - start > LOG_HOLD_WAIT_NS) {
            return false;
        }
        velo_thread_spin_pause();
    }
    return true;
}

static void
hold_unlock(void)
{
    atomic_flag_clear_explicit(&g_hold_lock, memory_order_release);
}

/* Appends one line under the lock, dropping the oldest lines to make room;
 * a line longer than the whole hold keeps its head, ending in a newline. */
static void
hold_append(const char *line, size_t len)
{
    if (len > g_hold_cap) {
        len = g_hold_cap;
    }
    size_t drop = 0;
    while (g_hold_len - drop + len > g_hold_cap) {
        const char *nl = memchr(g_hold_buf + drop, '\n', g_hold_len - drop);
        drop = nl != NULL ? (size_t)(nl - g_hold_buf) + 1 : g_hold_len;
        g_hold_dropped++;
    }
    if (drop > 0) {
        memmove(g_hold_buf, g_hold_buf + drop, g_hold_len - drop);
        g_hold_len -= drop;
    }
    memcpy(g_hold_buf + g_hold_len, line, len);
    g_hold_len += len;
    g_hold_buf[g_hold_len - 1] = '\n';
}

/* True when the hold took @p line: one bound for the stream the hold was
 * begun for (a line for a stream set since is written at once). */
static bool
hold_take(const char *line, size_t len)
{
    if (!atomic_load_explicit(&g_holding, memory_order_acquire)) {
        return false;
    }
    hold_lock();
    bool held = atomic_load_explicit(&g_holding, memory_order_relaxed) &&
                g_velo_log_stream == g_hold_stream;
    if (held) {
        hold_append(line, len);
    }
    hold_unlock();
    return held;
}

/* Every byte of @p s to the held stream: by write(2) alone where it has a
 * descriptor, else through stdio. */
static void
hold_write(const char *s, size_t len)
{
#if !defined(_WIN32)
    if (g_hold_fd >= 0) {
        while (len > 0) {
            ssize_t n = write(g_hold_fd, s, len);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return;
            }
            s += n;
            len -= (size_t)n;
        }
        return;
    }
#endif
    (void)velo_log_line_write(g_hold_stream, s, len);
}

bool
velo_log_hold_begin(size_t cap)
{
    if (cap == 0) {
        return false;
    }
    hold_lock();
    bool was = atomic_load_explicit(&g_holding, memory_order_relaxed);
    if (!was) {
        g_hold_cap = cap < VELO_LOG_HOLD_MAX ? cap : VELO_LOG_HOLD_MAX;
        g_hold_len = 0;
        g_hold_dropped = 0;
        g_hold_stream = g_velo_log_stream;
#if defined(_WIN32)
        g_hold_fd = -1;
#else
        g_hold_fd = g_hold_stream != NULL ? fileno(g_hold_stream) : -1;
#endif
        atomic_store_explicit(&g_holding, true, memory_order_release);
    }
    hold_unlock();
    return !was;
}

/* The dropped count's line, formatted without stdio (a signal handler). */
static void
hold_write_dropped(uint64_t dropped)
{
    static const char head[] = "velo: ";
    static const char tail[] =
        " log line(s) dropped while the terminal was held\n";
    char line[sizeof head + 20 + sizeof tail];
    char digits[20];
    size_t nd = 0;
    do {
        digits[nd++] = (char)('0' + (int)(dropped % 10));
        dropped /= 10;
    } while (dropped != 0);
    size_t at = sizeof head - 1;
    memcpy(line, head, at);
    while (nd > 0) {
        line[at++] = digits[--nd];
    }
    memcpy(line + at, tail, sizeof tail - 1);
    hold_write(line, at + sizeof tail - 1);
}

/* Ends the hold under its lock, which the bounded end gives up on. */
static void
hold_end(bool bounded)
{
    if (!atomic_load_explicit(&g_holding, memory_order_acquire)) {
        return;
    }
    if (bounded) {
        if (!hold_try_lock()) {
            return;
        }
    } else {
        hold_lock();
    }
    if (atomic_load_explicit(&g_holding, memory_order_relaxed)) {
        if (g_hold_stream != NULL && g_hold_dropped > 0) {
            hold_write_dropped(g_hold_dropped);
        }
        if (g_hold_stream != NULL && g_hold_len > 0) {
            hold_write(g_hold_buf, g_hold_len);
        }
        g_hold_len = 0;
        g_hold_dropped = 0;
        g_hold_stream = NULL;
        g_hold_fd = -1;
        atomic_store_explicit(&g_holding, false, memory_order_release);
    }
    hold_unlock();
}

void
velo_log_hold_end(void)
{
    hold_end(false);
}

void
velo_log_hold_end_bounded(void)
{
    hold_end(true);
}

void
velo_log_output(const char *prefix, const char *file, int line, const char *fmt,
                ...)
{
    if (!g_velo_log_stream) {
        return;
    }

    // Get current time string
    time_t raw_time;
    struct tm time_info = {0};
    char time_buffer[20]; // Safely stores "YYYY-MM-DD HH:MM:SS"

    time(&raw_time);
    /* REENTRANT on POSIX: plain localtime() returns a pointer into ONE static
     * struct tm shared by every thread (and glibc's re-reads TZ, freeing and
     * re-strdup'ing its zone string, on every call) — a data race as soon as
     * two scheduler threads log at once, which the termination group's
     * per-scheduler deadlock warning does by design (TSan-reported
     * 20/20). The Windows CRTs keep localtime's buffer per thread, so the
     * standard call is already safe there. */
#if defined(_WIN32)
    const struct tm *now = localtime(&raw_time);
    if (now != NULL) {
        time_info = *now;
    }
#else
    localtime_r(&raw_time, &time_info);
#endif
    strftime(time_buffer, sizeof(time_buffer), "%Y-%m-%d %H:%M:%S", &time_info);

    /* ONE line, ONE write: the whole line -- metadata, message
     * and newline -- is formatted into a buffer and handed to the stream in a
     * single stdio call. Three stdio calls (the old shape) let two schedulers'
     * lines interleave mid-line on stderr under --cores N; one fwrite is
     * atomic against every other stdio call on the stream (its per-call
     * lock), and on the unbuffered stderr it reaches the kernel as one
     * write(2). A line past the stack buffer takes a heap buffer, so no
     * message is truncated. */
    char stack_buf[1024];
    char *buf = stack_buf;
    size_t cap = sizeof stack_buf;
    char *heap = NULL;

    for (;;) {
        int n = snprintf(buf, cap, "[%s] [%s] [%s:%d] ", time_buffer, prefix,
                         file, line);
        if (n < 0) {
            break;
        }
        size_t used = (size_t)n < cap ? (size_t)n : cap - 1;
        va_list args;
        va_start(args, fmt);
        /* False positive: va_start above initializes args. The batched
         * clang-tidy target (all of src/ in one invocation) intermittently
         * mis-models this and reports valist.Uninitialized; per-file runs are
         * clean. Suppress the one flaky diagnostic rather than let it
         * randomly fail the pre-commit hook. */
        // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
        int m = vsnprintf(buf + used, cap - used, fmt, args);
        va_end(args);
        if (m < 0) {
            break;
        }
        size_t need = (size_t)n + (size_t)m + 2; /* '\n' and the NUL */
        if (need <= cap) {
            size_t len = (size_t)n + (size_t)m;
            buf[len] = '\n';
            buf[len + 1] = '\0';
            if (!hold_take(buf, len + 1)) {
                (void)velo_log_line_write(g_velo_log_stream, buf, len + 1);
            }
            break;
        }
        char *bigger = realloc(heap, need);
        if (bigger == NULL) {
            /* Out of memory: write what fit, newline-terminated. */
            buf[cap - 2] = '\n';
            buf[cap - 1] = '\0';
            if (!hold_take(buf, cap - 1)) {
                (void)velo_log_line_write(g_velo_log_stream, buf, cap - 1);
            }
            break;
        }
        heap = bigger;
        buf = heap;
        cap = need;
    }
    free(heap);
}

#if defined(_WIN32)
bool
velo_log_enable_syslog(void)
{
    return false;
}

bool
velo_log_is_syslog_enabled(void)
{
    return false;
}

void
velo_log_set_syslog_sink_for_testing(velo_syslog_fn sink)
{
    (void)sink;
}

void
velo_log_cleanup(void)
{
    velo_logging_reset();
    // Safely close file stream if it's not system output channels
    if (g_velo_log_stream && g_velo_log_stream != stdout &&
        g_velo_log_stream != stderr) {
        velo_log_hold_end(); /* it may hold for this stream */
        fclose(g_velo_log_stream);
    }
    g_velo_log_stream = NULL;
}
#else
static bool s_syslog_enabled = false;
static bool s_syslog_thread_active = false;
static int s_saved_stderr_fd = -1;
static pthread_t s_syslog_thread;
static velo_syslog_fn s_syslog_sink = NULL;

static int
velo_determine_syslog_priority(const char *line)
{
    size_t len = strlen(line);
    if (len > 28 && line[0] == '[' && line[20] == ']' && line[21] == ' ' &&
        line[22] == '[') {
        const char *p = line + 23;
        if (strncmp(p, "DEBUG]", 6) == 0) {
            return LOG_DEBUG;
        }
        if (strncmp(p, "INFO]", 5) == 0) {
            return LOG_INFO;
        }
        if (strncmp(p, "WARN]", 5) == 0) {
            return LOG_WARNING;
        }
        if (strncmp(p, "CRIT]", 5) == 0) {
            return LOG_CRIT;
        }
        if (strncmp(p, "FATAL]", 6) == 0) {
            return LOG_ALERT;
        }
    }
    return LOG_ERR;
}

static void
dispatch_to_syslog(int priority, const char *line)
{
    if (s_syslog_sink != NULL) {
        s_syslog_sink(priority, line);
    } else {
        syslog(priority, "%s", line);
    }
}

static void *
syslog_reader_thread(void *arg)
{
    int read_fd = (int)(intptr_t)arg;
    char buf[1024];
    char line[2048] = {0};
    size_t line_len = 0;

    ssize_t n;
    while ((n = read(read_fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                line[line_len] = '\0';
                if (line_len > 0 && line[line_len - 1] == '\r') {
                    line[line_len - 1] = '\0';
                }
                if (line[0] != '\0') {
                    dispatch_to_syslog(velo_determine_syslog_priority(line),
                                       line);
                }
                line_len = 0;
            } else {
                if (line_len < sizeof(line) - 1) {
                    line[line_len++] = c;
                } else {
                    line[line_len] = '\0';
                    dispatch_to_syslog(velo_determine_syslog_priority(line),
                                       line);
                    line_len = 0;
                    line[line_len++] = c;
                }
            }
        }
    }

    if (line_len > 0) {
        line[line_len] = '\0';
        if (line_len > 0 && line[line_len - 1] == '\r') {
            line[line_len - 1] = '\0';
        }
        if (line[0] != '\0') {
            dispatch_to_syslog(velo_determine_syslog_priority(line), line);
        }
    }

    close(read_fd);
    return NULL;
}

static void
syslog_atfork_child(void)
{
    s_syslog_thread_active = false;
}

bool
velo_log_enable_syslog(void)
{
    if (s_syslog_enabled) {
        return true;
    }

    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        return false;
    }

    s_saved_stderr_fd = dup(STDERR_FILENO);
    if (s_saved_stderr_fd < 0) {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return false;
    }

#if defined(FD_CLOEXEC)
    (void)fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(s_saved_stderr_fd, F_SETFD, FD_CLOEXEC);
#endif

    if (pthread_create(&s_syslog_thread, NULL, syslog_reader_thread,
                       (void *)(intptr_t)pipe_fds[0]) != 0) {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        close(s_saved_stderr_fd);
        s_saved_stderr_fd = -1;
        return false;
    }
    s_syslog_thread_active = true;

    openlog("velo", LOG_PID | LOG_NDELAY, LOG_USER);

    fflush(stderr);
    if (dup2(pipe_fds[1], STDERR_FILENO) < 0) {
        close(pipe_fds[1]);
        close(s_saved_stderr_fd);
        s_saved_stderr_fd = -1;
        s_syslog_thread_active = false;
        closelog();
        return false;
    }
    close(pipe_fds[1]);

    setvbuf(stderr, NULL, _IONBF, 0);

    static bool atfork_registered = false;
    if (!atfork_registered) {
        pthread_atfork(NULL, NULL, syslog_atfork_child);
        atfork_registered = true;
    }

    s_syslog_enabled = true;
    return true;
}

bool
velo_log_is_syslog_enabled(void)
{
    return s_syslog_enabled;
}

void
velo_log_set_syslog_sink_for_testing(velo_syslog_fn sink)
{
    s_syslog_sink = sink;
}

void
velo_log_cleanup(void)
{
    if (s_syslog_enabled) {
        fflush(stderr);
        if (s_saved_stderr_fd >= 0) {
            (void)dup2(s_saved_stderr_fd, STDERR_FILENO);
            close(s_saved_stderr_fd);
            s_saved_stderr_fd = -1;
        }
        if (s_syslog_thread_active) {
            pthread_join(s_syslog_thread, NULL);
            s_syslog_thread_active = false;
        }
        closelog();
        s_syslog_enabled = false;
    }

    velo_logging_reset();
    // Safely close file stream if it's not system output channels
    if (g_velo_log_stream && g_velo_log_stream != stdout &&
        g_velo_log_stream != stderr) {
        velo_log_hold_end(); /* it may hold for this stream */
        fclose(g_velo_log_stream);
    }
    g_velo_log_stream = NULL;
}
#endif /* !_WIN32 */
