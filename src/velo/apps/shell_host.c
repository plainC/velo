/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/shell_host.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#endif

#include "velo/apps/builtins.h"
#include "velo/apps/debug_shell.h"
#include "velo/apps/linked_modules.h"
#include "velo/apps/module_stage.h"
#include "velo/core/lang_cluster.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/ipc.h"
#include "velo/launcher.h"
#include "velo/module.h"
#include "velo/scheduler.h"
#include "velo/session.h"
#include "velo/stop_signal.h"
#include "velo/subprocess.h"
#include "velo/task_stdio.h"
#include "velo/text_out.h"
#include "velo/timer.h"

#define SHELL_MODULE "vsh"

/* velo_apps_shell_read_line's answers, and the reader's own abort. */
#define SHELL_READ_LINE 0
#define SHELL_READ_EOF 1
#define SHELL_READ_REFUSED 2
#define SHELL_READ_ABORTED 3

/* One REPL per process: an `@extern` has no receiver to carry a session. Its
 * line is the REPL task's alone. */
static char g_line[VELO_APPS_SHELL_LINE_MAX];
static atomic_uint g_num_schedulers;
static atomic_int g_last_status;
static atomic_bool g_status_noted;
static atomic_bool g_line_noted;
static atomic_bool g_exit_asked;
/* The Ctrl-C state, in ONE word so that "arrive", "owe" and "take" are ordered
 * whichever comes first: bit 0 is a Ctrl-C the foreground line has not read;
 * bits 1-3 count the Ctrl-Cs a program's death vouched for that have not
 * arrived; the bits from INT_DEADLINE_SHIFT are the millisecond (monotonic) at
 * which the vouchers lapse. */
#define INT_FLAG 1ull
#define INT_OWED_SHIFT 1
#define INT_OWED_MAX 7ull
#define INT_DEADLINE_SHIFT 8
#define INT_NS_PER_MS 1000000ull
static atomic_ullong g_int_state;
static atomic_llong g_programs_started;
static atomic_llong g_waited_at;
static atomic_flag g_row_busy = ATOMIC_FLAG_INIT;
static atomic_bool g_interactive;
static atomic_bool g_repl;
/* velo_apps_shell_give_line's answer for the next read, or -1. */
static int64_t g_given = -1;

static void
shell_register(uint32_t num_schedulers)
{
    atomic_store(&g_num_schedulers, num_schedulers);
    (void)velo_apps_linked_module_register(SHELL_MODULE);
    velo_apps_builtin_register_stages();
}

velo_task_header_t *
velo_apps_shell_repl_create(uint32_t num_schedulers)
{
    /* A line's built-ins write through stdout while its stages write the
     * descriptor: unbuffered, the two keep their order, and a line's output
     * shows as it is written. A test may have written to stdout already;
     * glibc, MinGW and MSVC take a late setvbuf. */
    setvbuf(stdout, NULL, _IONBF, 0);
    shell_register(num_schedulers);
    velo_launcher_request();
    (void)velo_launcher_boot();
    return velo_module_make(SHELL_MODULE, "main", "");
}

velo_task_header_t *
velo_apps_shell_exec_create(const char *line, uint32_t num_schedulers)
{
    shell_register(num_schedulers);
    return velo_module_make(SHELL_MODULE, "exec", line);
}

velo_task_header_t *
velo_apps_shell_script_create(const char *path, uint32_t num_schedulers)
{
    shell_register(num_schedulers);
    return velo_module_make(SHELL_MODULE, "script", path);
}

/* The scheduler count a row is told. A shell the native host started recorded
 * it; one the VM hosts (`velo vsh.velo`) never ran shell_register, and its
 * cluster is the VM's own: --cores, else one. */
static uint32_t
shell_schedulers(void)
{
    uint32_t n = atomic_load(&g_num_schedulers);
    if (n == 0) {
        n = velo_lang_cluster_cores();
        if (n == 0) {
            n = 1;
        }
    }
    return n;
}

int64_t
velo_apps_shell_num_schedulers(void)
{
    return (int64_t)shell_schedulers();
}

int64_t
velo_apps_shell_last_status(void)
{
    return atomic_load(&g_last_status);
}

void
velo_apps_shell_note_status(int64_t status)
{
    atomic_store(&g_last_status, (int)status);
    atomic_store(&g_status_noted, true);
    atomic_store(&g_line_noted, true);
}

bool
velo_apps_shell_take_line_noted(void)
{
    return atomic_exchange(&g_line_noted, false);
}

bool
velo_apps_shell_status_noted(void)
{
    return atomic_load(&g_status_noted);
}

/* THE ONE C WRITER of the over-long-line refusal. The other spelling is
 * `vsh.velo`'s, for a script: test_shell_line_refusal_is_exact pins this one's
 * bytes and the system row `over_long_refused` that one's, to the same text. */
static void
shell_report_line_too_long(void)
{
    velo_text_printf(stdout, "velo: line too long (limit %d bytes)\n",
                     VELO_APPS_SHELL_LINE_MAX - 1);
}

/* A line of stdin as a stream, into g_line: what velo_apps_shell_read_line
 * returns. */
static int64_t
shell_read_stream(void)
{
    static bool unbuffered;
    if (!unbuffered) {
        /* fgets must take no more than a line out of the descriptor into a
         * hidden buffer, which a poll cannot see. */
        setvbuf(stdin, NULL, _IONBF, 0);
        unbuffered = true;
    }
#if !defined(_WIN32)
    /* A line's read of a stdin that is no terminal makes it non-blocking
     * (velo_lang_file_bind_fd, again at each bind), where fgets would take
     * EAGAIN for an EOF. Nothing else reads it between lines. */
    (void)velo_ipc_set_blocking(STDIN_FILENO);
#endif
    if (fgets(g_line, (int)sizeof(g_line), stdin) == NULL) {
        g_line[0] = '\0';
        return SHELL_READ_EOF;
    }
    /* A FULL buffer with no terminator is either a line of exactly the cap
     * (its terminator is the next byte) or a longer one; a lookahead byte tells
     * them apart. A bare CR as that byte is not recognised: a line of exactly
     * the cap ended by a classic-Mac CR is refused. */
    size_t n = strlen(g_line);
    if (n + 1 == sizeof(g_line) && g_line[n - 1] != '\n') {
        int c = getc(stdin);
        if (c == '\r') {
            c = getc(stdin);
        }
        if (c != '\n' && c != EOF) {
            /* Drained, or its tail would run as a line of its own. */
            while (c != '\n' && c != EOF) {
                c = getc(stdin);
            }
            g_line[0] = '\0';
            shell_report_line_too_long();
            return SHELL_READ_REFUSED;
        }
    }
    /* fgets NUL-terminates inside the buffer, so the cut is inside it. */
    size_t cut = strcspn(g_line, "\r\n");
    if (cut >= sizeof(g_line)) {
        cut = sizeof(g_line) - 1;
    }
    g_line[cut] = '\0';
    return SHELL_READ_LINE;
}

#if defined(_WIN32)

/* A console line through ReadConsoleW, into g_line as UTF-8. A Ctrl-C ends
 * the read with nothing read and ERROR_OPERATION_ABORTED, which is no EOF:
 * the CRT's fgets would take it for one and end the session. A Ctrl-Z at the
 * line's start is the console's EOF. */
static int64_t
shell_read_console(HANDLE in)
{
    DWORD mode = 0;
    if (GetConsoleMode(in, &mode)) {
        /* A program the last line ran may have left the console raw. */
        DWORD want = mode | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                     ENABLE_PROCESSED_INPUT;
        if (want != mode) {
            (void)SetConsoleMode(in, want);
        }
    }
    size_t len = 0;
    bool too_long = false;
    bool first = true;
    /* A high surrogate a read ended on, joined to the next read's low one. */
    wchar_t carry = 0;
    for (;;) {
        wchar_t wide[129];
        DWORD from = carry != 0 ? 1 : 0;
        wide[0] = carry;
        carry = 0;
        DWORD got = 0;
        SetLastError(ERROR_SUCCESS);
        if (!ReadConsoleW(in, wide + from, 128, &got, NULL)) {
            g_line[0] = '\0';
            return SHELL_READ_EOF;
        }
        if (got == 0) {
            g_line[0] = '\0';
            return GetLastError() == ERROR_OPERATION_ABORTED
                       ? SHELL_READ_ABORTED
                       : SHELL_READ_EOF;
        }
        if (first && wide[0] == 0x1a) {
            g_line[0] = '\0';
            return SHELL_READ_EOF;
        }
        first = false;
        got += from;
        /* Line input ends a line in CR LF, which may come in a later read
         * than the text: the LF ends it, and a CR is never the line's. */
        DWORD keep = got;
        bool ended = false;
        for (DWORD i = 0; i < got; i++) {
            if (wide[i] == L'\n') {
                keep = i;
                ended = true;
                break;
            }
        }
        while (keep > 0 && wide[keep - 1] == L'\r') {
            keep--;
        }
        if (!ended && keep > 0 && IS_HIGH_SURROGATE(wide[keep - 1])) {
            carry = wide[--keep];
        }
        if (keep > 0 && !too_long) {
            char bytes[sizeof(wide) / sizeof(wide[0]) * 4];
            int n = WideCharToMultiByte(CP_UTF8, 0, wide, (int)keep, bytes,
                                        (int)sizeof(bytes), NULL, NULL);
            if (n <= 0 || len + (size_t)n >= sizeof(g_line)) {
                too_long = true;
            } else {
                memcpy(g_line + len, bytes, (size_t)n);
                len += (size_t)n;
            }
        }
        if (ended) {
            break;
        }
    }
    if (too_long) {
        g_line[0] = '\0';
        shell_report_line_too_long();
        return SHELL_READ_REFUSED;
    }
    g_line[len] = '\0';
    return SHELL_READ_LINE;
}

/* THE PROMPT'S READ ON WINDOWS: no poll takes a console handle, so a read of
 * the next line runs on a thread of its own, started when the REPL asks for a
 * line and done once that line is read. Two ask: the prompt, between lines,
 * and a line's `read` of the console, from inside its line. So a foreground
 * program has the console to itself unless the same line's `read` is waiting
 * beside it (`read v | cmd /c pause`), and a read a cancelled `read` left
 * pending becomes the next prompt's. IDLE -> READING (an asker) -> DONE (the
 * reader, g_line and g_read_result written) -> IDLE (the asker, once it has
 * taken them). */
#define SHELL_READER_IDLE 0
#define SHELL_READER_READING 1
#define SHELL_READER_DONE 2
static atomic_int g_reader_state;
static int64_t g_read_result;

static void *
shell_reader_main(void *arg)
{
    (void)arg;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    g_read_result =
        in != INVALID_HANDLE_VALUE && in != NULL && GetConsoleMode(in, &mode)
            ? shell_read_console(in)
            : shell_read_stream();
    atomic_store_explicit(&g_reader_state, SHELL_READER_DONE,
                          memory_order_release);
    return NULL;
}

/* Starts a read; false when no thread could be had. */
static bool
shell_reader_start(void)
{
    atomic_store(&g_reader_state, SHELL_READER_READING);
    velo_thread_t thread;
    if (velo_thread_spawn(&thread, shell_reader_main, NULL) != 0) {
        atomic_store(&g_reader_state, SHELL_READER_IDLE);
        return false;
    }
    (void)velo_thread_detach(&thread);
    return true;
}

#endif /* _WIN32 */

int64_t
velo_apps_shell_input_ready(void)
{
#if !defined(_WIN32)
    /* POLLHUP is a drained pipe whose writer closed: ready, so the read sees
     * the EOF. No wait here: the REPL's loop parks between asks, so a prompt
     * holds no scheduler. */
    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
    int ready = poll(&pfd, 1, 0);
    return ready > 0 && (pfd.revents & (POLLIN | POLLHUP)) != 0;
#else
    for (;;) {
        int state = atomic_load_explicit(&g_reader_state, memory_order_acquire);
        if (state == SHELL_READER_READING) {
            return 0;
        }
        if (state == SHELL_READER_DONE) {
            if (g_read_result != SHELL_READ_ABORTED) {
                return 1;
            }
            /* A Ctrl-C at the prompt: the session's taker has it, and the
             * prompt reads again. */
            atomic_store(&g_reader_state, SHELL_READER_IDLE);
            continue;
        }
        if (!shell_reader_start()) {
            /* No thread: the read blocks this scheduler, as a last resort. */
            return 1;
        }
    }
#endif
}

void
velo_apps_shell_private_terminal(void)
{
#if !defined(_WIN32)
    /* A terminal's 0, 1 and 2 are one open file, and a task's read of stdin
     * makes its file non-blocking (velo_lang_file_bind_fd): on the shared one
     * that would reach stdout and outlive the process. A second open of the
     * terminal is the running task's alone. Left as it is when none can be had,
     * a pts another user owns among them. */
    if (velo_stdio_get(VELO_STDIO_IN) != NULL || !isatty(STDIN_FILENO)) {
        return;
    }
    char name[256];
    int fd = ttyname_r(STDIN_FILENO, name, sizeof(name)) == 0
                 ? open(name, O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC)
                 : -1;
    if (fd < 0) {
        return;
    }
    velo_stdio_stream_t *stream = velo_stdio_stream_of_fd(fd);
    if (stream == NULL) {
        close(fd);
        return;
    }
    (void)velo_stdio_set(VELO_STDIO_IN, stream);
    velo_stdio_stream_release(stream);
#endif
}

int64_t
velo_apps_shell_stdin_console(void)
{
#if defined(_WIN32)
    /* A line's stages get stdin() put back in the slot, a descriptor of the
     * console, so the slot's descriptor is what is asked. */
    velo_stdio_stream_t *s = velo_stdio_get(VELO_STDIO_IN);
    FILE *file = s != NULL ? velo_stdio_stream_file(s) : NULL;
    int fd = s == NULL ? 0 : velo_stdio_stream_fd(s);
    if (file != NULL) {
        fd = _fileno(file);
    }
    if (fd < 0 || velo_ipc_fd_is_pipe(fd)) {
        return 0;
    }
    HANDLE in = (HANDLE)_get_osfhandle(fd);
    DWORD mode = 0;
    return in != INVALID_HANDLE_VALUE && in != NULL &&
           GetConsoleMode(in, &mode);
#else
    return 0;
#endif
}

/* TEST SEAM, never a tuning knob: when the REPL reads a line equal to
 * `VELO_SHELL_TEST_HOLD_LINE`, it says `held` on stderr and holds the line
 * until a Ctrl-C has arrived (at most a minute), so a test lands one between
 * the read and the line's start. */
static void
shell_test_hold_line(void)
{
    const char *want = getenv("VELO_SHELL_TEST_HOLD_LINE");
    if (want == NULL || strcmp(want, g_line) != 0) {
        return;
    }
    (void)velo_text_puts("held\n", stderr);
    (void)fflush(stderr);
    uint64_t until = velo_clock_now_ns() + 60000000000ull;
    while (velo_clock_now_ns() < until) {
        if (atomic_load(&g_int_state) & INT_FLAG) {
            return;
        }
        velo_thread_sleep_ns(1000000u);
    }
}

int64_t
velo_apps_shell_read_line(void)
{
    if (g_given >= 0) {
        int64_t given = g_given;
        g_given = -1;
        return given;
    }
#if defined(_WIN32)
    int state = atomic_load_explicit(&g_reader_state, memory_order_acquire);
    if (state == SHELL_READER_DONE) {
        int64_t result = g_read_result;
        atomic_store(&g_reader_state, SHELL_READER_IDLE);
        return result;
    }
    if (state == SHELL_READER_READING) {
        /* Asked before the reader answered: never a second reader beside
         * it, and g_line is the reader's until it has. */
        return SHELL_READ_REFUSED;
    }
#endif
    int64_t got = shell_read_stream();
    if (got == SHELL_READ_LINE) {
        shell_test_hold_line();
    }
    return got;
}

const char *
velo_apps_shell_line(void)
{
    return g_line;
}

void
velo_apps_shell_give_line(const char *text, int64_t state)
{
    g_line[0] = '\0';
    if (state != SHELL_READ_LINE) {
        g_given =
            state == SHELL_READ_REFUSED ? SHELL_READ_REFUSED : SHELL_READ_EOF;
        return;
    }
    size_t n = strlen(text);
    if (n >= sizeof(g_line)) {
        shell_report_line_too_long();
        g_given = SHELL_READ_REFUSED;
        return;
    }
    memcpy(g_line, text, n + 1);
    g_given = SHELL_READ_LINE;
}

int64_t
velo_apps_shell_reader_idle(void)
{
#if defined(_WIN32)
    return atomic_load(&g_reader_state) == SHELL_READER_IDLE;
#else
    return 1;
#endif
}

static atomic_bool g_suspended;
static atomic_llong g_fg_programs;

#if !defined(_WIN32)
static void
shell_on_tstp(int signo)
{
    (void)signo;
    atomic_store(&g_suspended, true);
}
#endif

void
velo_apps_shell_catch_suspend(void)
{
#if !defined(_WIN32)
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = shell_on_tstp;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    (void)sigaction(SIGTSTP, &sa, NULL);
#endif
}

bool
velo_apps_shell_take_suspend(void)
{
    return atomic_exchange(&g_suspended, false);
}

void
velo_apps_shell_continue_stopped(void)
{
#if !defined(_WIN32)
    (void)kill(0, SIGCONT);
#endif
}

void
velo_apps_shell_count_program(int64_t scope, int64_t delta)
{
    if (velo_apps_shell_scope_job(scope) == 0) {
        atomic_fetch_add(&g_fg_programs, (long long)delta);
        if (delta > 0) {
            atomic_fetch_add(&g_programs_started, 1);
        }
    }
}

int64_t
velo_apps_shell_fg_programs(void)
{
    return (int64_t)atomic_load(&g_fg_programs);
}

int64_t
velo_apps_shell_spawn_flags(int64_t scope)
{
#if !defined(_WIN32)
    if (velo_apps_shell_scope_job(scope) != 0) {
        return atomic_load(&g_interactive) ? VELO_LAUNCHER_OWN_GROUP
                                           : VELO_LAUNCHER_IGNORE_INT;
    }
#else
    (void)scope;
#endif
    return 0;
}

void
velo_apps_shell_set_interactive(int64_t on)
{
    atomic_store(&g_interactive, on != 0);
#if defined(_WIN32)
    /* A console session takes its Ctrl-C back, as an interactive sh does: a
     * parent that ignored it (a new process group, an ssh session) left the
     * inherited ignore flag set, which keeps every handler here from running
     * and passes to every program the session starts. */
    if (on != 0) {
        (void)SetConsoleCtrlHandler(NULL, FALSE);
    }
#endif
}

void
velo_apps_shell_set_repl(int64_t on)
{
    atomic_store(&g_repl, on != 0);
}

int64_t
velo_apps_shell_repl(void)
{
    return atomic_load(&g_repl) ? 1 : 0;
}

int64_t
velo_apps_shell_interactive(void)
{
    return atomic_load(&g_interactive) ? 1 : 0;
}

void
velo_apps_shell_finish(void)
{
    velo_engine_request_global_shutdown();
}

void
velo_apps_shell_flush(void)
{
    (void)fflush(stdout);
}

static unsigned long long
int_now_ms(void)
{
    return velo_clock_host_ns() / INT_NS_PER_MS;
}

/* On the watcher thread, so it only leaves a flag for a task to read. */
static bool
shell_take_signal(int signo, void *ctx)
{
    (void)ctx;
    if (signo != VELO_STOP_SIGNAL_INT) {
        return false;
    }
    unsigned long long now = int_now_ms();
    unsigned long long s = atomic_load(&g_int_state);
    for (;;) {
        unsigned long long owed = (s >> INT_OWED_SHIFT) & INT_OWED_MAX;
        unsigned long long next;
        if (owed > 0 && now < (s >> INT_DEADLINE_SHIFT)) {
            next = s - (1ull << INT_OWED_SHIFT);
        } else {
            next = (s & INT_FLAG) | INT_FLAG;
        }
        if (atomic_compare_exchange_weak(&g_int_state, &s, next)) {
            return true;
        }
    }
}

void
velo_apps_shell_catch_interrupts(void)
{
    velo_stop_signal_set_taker(shell_take_signal, NULL);
}

bool
velo_apps_shell_take_interrupt(void)
{
    return (atomic_fetch_and(&g_int_state, ~INT_FLAG) & INT_FLAG) != 0;
}

void
velo_apps_shell_owe_interrupt(int64_t ms)
{
    unsigned long long now = int_now_ms();
    unsigned long long until = now + (ms > 0 ? (unsigned long long)ms : 0);
    unsigned long long s = atomic_load(&g_int_state);
    for (;;) {
        unsigned long long owed = (s >> INT_OWED_SHIFT) & INT_OWED_MAX;
        unsigned long long next;
        if (s & INT_FLAG) {
            next = s & ~INT_FLAG;
        } else {
            if (now >= (s >> INT_DEADLINE_SHIFT)) {
                owed = 0;
            }
            if (owed < INT_OWED_MAX) {
                owed++;
            }
            next = (until << INT_DEADLINE_SHIFT) | (owed << INT_OWED_SHIFT);
        }
        if (atomic_compare_exchange_weak(&g_int_state, &s, next)) {
            return;
        }
    }
}

int64_t
velo_apps_shell_claim_wait(int64_t started)
{
    long long now = atomic_load(&g_programs_started);
    if (now <= (long long)started || atomic_load(&g_waited_at) == now) {
        return 0;
    }
    atomic_store(&g_waited_at, now);
    return 1;
}

int64_t
velo_apps_shell_programs_started(void)
{
    return (int64_t)atomic_load(&g_programs_started);
}

bool
velo_apps_shell_cancel_stages(void)
{
    return velo_apps_stage_cancel_foreground();
}

bool
velo_apps_shell_cancel_job_stages(int64_t job)
{
    return velo_apps_stage_cancel_job(job);
}

void
velo_apps_shell_note_exit(void)
{
    velo_apps_debug_shell_shutdown();
    atomic_store(&g_exit_asked, true);
}

bool
velo_apps_shell_take_exit(void)
{
    return atomic_exchange(&g_exit_asked, false);
}

int64_t
velo_apps_shell_line_max(void)
{
    return VELO_APPS_SHELL_LINE_MAX;
}

const char *
velo_apps_shell_command_help(const char *name)
{
    const velo_apps_command_t *row = velo_apps_builtin_find(name);
    if (row == NULL || row->info_fn == NULL) {
        return "";
    }
    /* The query reads only the run_fn's static record, never an instance. */
    velo_task_header_t stub = {0};
    stub.run_fn = row->info_fn;
    const velo_task_info_t *info = velo_task_request_info(&stub);
    return info != NULL && info->help != NULL ? info->help : "";
}

/* The whole of a stream written from its start, as a string; NULL out of
 * memory. A stream rather than open_memstream: Windows has no such thing. */
static char *
row_read_back(FILE *mem)
{
    if (fflush(mem) != 0 || fseek(mem, 0, SEEK_END) != 0) {
        return NULL;
    }
    long size = ftell(mem);
    if (size < 0 || fseek(mem, 0, SEEK_SET) != 0) {
        return NULL;
    }
    char *text = malloc((size_t)size + 1);
    if (text != NULL) {
        text[fread(text, 1, (size_t)size, mem)] = '\0';
    }
    return text;
}

/* Runs @p row on this scheduler thread; its text, or NULL, and its status in
 * @p status. */
static char *
row_capture(const velo_apps_command_t *row, const char *args, int *status)
{
    FILE *mem = velo_apps_stage_tmpfile();
    if (mem == NULL) {
        return NULL;
    }
    *status = row->run(mem, shell_schedulers(), args);
    char *text = row_read_back(mem);
    (void)fclose(mem);
    return text;
}

/* This task's slots, as descriptors. */
static bool
stage_take_slots(velo_apps_stage_spec_t *spec)
{
    for (int i = 0; i < VELO_STDIO_SLOTS; i++) {
        if (velo_subprocess_slot_fd(i, &spec->stdio[i]) != 0) {
            return false;
        }
    }
    return true;
}

/* Starts @p spec; the subprocess id holding its reply socket. */
static int64_t
stage_launch(const velo_apps_stage_spec_t *spec)
{
    int ends[2];
    if (velo_ipc_pair(ends) != 0) {
        return -1;
    }
    int64_t id = velo_subprocess_new();
    if (id < 0 ||
        velo_subprocess_adopt(id, VELO_LAUNCHER_SLOT_REPLY, ends[0]) != 0) {
        velo_ipc_close(ends[0]);
        velo_ipc_close(ends[1]);
        return -1;
    }
    if (!velo_apps_stage_start_reply(spec, ends[1])) {
        velo_ipc_close(ends[1]);
        velo_subprocess_free(id);
        return -1;
    }
    return id;
}

int64_t
velo_apps_shell_stage_start(const char *name, const char *args, int64_t scope)
{
    const velo_apps_command_t *row = velo_apps_builtin_find(name);
    const char *module = velo_apps_builtin_stage_module(name);
    if (row == NULL && module == NULL) {
        return -1;
    }
    velo_apps_builtin_register_stages();
    velo_apps_stage_spec_t spec = {
        .module = module,
        .task = "main",
        .text = NULL,
        .args = args,
        .stdio = {-1, -1, -1},
        .num_schedulers = shell_schedulers(),
        .job = velo_apps_shell_scope_job(scope),
        .session = velo_session_current(),
    };
    if (!stage_take_slots(&spec)) {
        return -1;
    }
    if (spec.module != NULL) {
        return stage_launch(&spec);
    }
    if (row != NULL && row->on_stage) {
        spec.task = NULL;
        spec.body = row->run;
        return stage_launch(&spec);
    }
    if (row == NULL || velo_scheduler_self() == NULL) {
        return -1;
    }
    if (atomic_flag_test_and_set(&g_row_busy)) {
        return VELO_APPS_SHELL_STAGE_BUSY;
    }
    char *text = row_capture(row, args, &spec.text_status);
    atomic_flag_clear(&g_row_busy);
    if (text == NULL) {
        return -1;
    }
    spec.task = NULL;
    spec.args = NULL;
    spec.text = text;
    int64_t id = stage_launch(&spec);
    free(text);
    return id;
}

#if !defined(_WIN32) && !defined(__linux__)
/* The shell's signal numbers are Linux's on every host; each with the host's
 * own. A row only where the host has the signal. */
static const struct {
    int shell;
    int host;
} k_signals[] = {
    {1, SIGHUP},     {2, SIGINT},   {3, SIGQUIT},   {4, SIGILL},
    {5, SIGTRAP},    {6, SIGABRT},  {7, SIGBUS},    {8, SIGFPE},
    {9, SIGKILL},    {10, SIGUSR1}, {11, SIGSEGV},  {12, SIGUSR2},
    {13, SIGPIPE},   {14, SIGALRM}, {15, SIGTERM},  {17, SIGCHLD},
    {18, SIGCONT},   {19, SIGSTOP}, {20, SIGTSTP},  {21, SIGTTIN},
    {22, SIGTTOU},   {23, SIGURG},  {24, SIGXCPU},  {25, SIGXFSZ},
    {26, SIGVTALRM}, {27, SIGPROF}, {28, SIGWINCH}, {29, SIGIO},
    {31, SIGSYS},
};
#endif

#if !defined(_WIN32)
/* The host's signal for the shell's @p sig, 0 for the probe, -1 for none. */
static int
shell_host_signal(int64_t sig)
{
#if defined(__linux__)
    return (int)sig;
#else
    if (sig == 0) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(k_signals) / sizeof(k_signals[0]); i++) {
        if (k_signals[i].shell == sig) {
            return k_signals[i].host;
        }
    }
    return -1;
#endif
}
#endif

int64_t
velo_apps_shell_signal_of_host(int64_t sig)
{
#if !defined(_WIN32) && !defined(__linux__)
    for (size_t i = 0; i < sizeof(k_signals) / sizeof(k_signals[0]); i++) {
        if (k_signals[i].host == sig) {
            return k_signals[i].shell;
        }
    }
#endif
    return sig;
}

int64_t
velo_apps_shell_kill_pid(int64_t pid, int64_t sig)
{
    if (pid <= 0 || pid > INT32_MAX || sig < 0 || sig > 64) {
        return 22;
    }
#if defined(_WIN32)
    if (sig != 0 && sig != 9 && sig != 15) {
        return 22;
    }
    HANDLE h = OpenProcess(sig == 0 ? PROCESS_QUERY_LIMITED_INFORMATION
                                    : PROCESS_TERMINATE,
                           FALSE, (DWORD)pid);
    if (h == NULL) {
        return GetLastError() == ERROR_ACCESS_DENIED ? 1 : 3;
    }
    int64_t rc = 0;
    if (sig == 0) {
        DWORD code = 0;
        if (!GetExitCodeProcess(h, &code) || code != STILL_ACTIVE) {
            rc = 3;
        }
    } else if (!TerminateProcess(h, (UINT)(128 + sig))) {
        rc = 1;
    }
    CloseHandle(h);
    return rc;
#else
    int host = shell_host_signal(sig);
    if (host < 0) {
        return 22;
    }
    if (kill((pid_t)pid, host) == 0) {
        return 0;
    }
    return errno == EPERM ? 1 : (errno == ESRCH ? 3 : 22);
#endif
}
