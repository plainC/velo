/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file launcher_win.c
 * @brief The launcher on Windows: CreateProcess with pump and watch threads
 * (the POSIX side is launcher.c).
 */

#include "velo/core/launcher_internal.h"

#if defined(_WIN32)

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/ipc.h"
#include "velo/launcher.h"
#include "velo/session.h"

/* NO explicit <windows.h>: winsock2.h brings it, and a separate include sorts
 * ahead of it, where windows.h's legacy winsock.h collides (see ipc.c). */
#include <io.h>
#include <stdlib.h>
#include <winsock2.h>

/* The helper threads alive (pumps, watch threads). exit() runs the atexit
 * handlers, the CRT's last flush of stdio, then ExitProcess, which ends any
 * other thread inside whatever call it is in. The launcher's handler,
 * registered at the first spawn, flushes stdio and then stops every helper
 * within LAUNCHER_STOP_MS, so what runs after it runs with no helper mid-call;
 * a helper the bound misses is ended by ExitProcess
 * (docs/task-stdio-design.md, *Windows*). */
typedef struct launcher_helper {
    LPTHREAD_START_ROUTINE fn;
    void *arg;
    HANDLE thread;
    struct launcher_helper *prev;
    struct launcher_helper *next;
} launcher_helper_t;

static SRWLOCK g_helpers_lock = SRWLOCK_INIT;
static launcher_helper_t *g_helpers; /* Under g_helpers_lock. */
/* Manual-reset, set by the stop; made by the first helper's start. */
static HANDLE g_helpers_stop;
/* Set under g_helpers_lock: no helper starts after it. */
static atomic_bool g_helpers_stopping;
static atomic_flag g_launcher_exit_armed = ATOMIC_FLAG_INIT;

/* How long the exit waits for the helpers, all of them together. */
#define LAUNCHER_STOP_MS 500
/* How often the stop cancels a helper's blocking call while it waits: once is
 * not enough, as a cancel that lands between two calls cancels nothing. */
#define LAUNCHER_STOP_STEP_MS 5

static bool
launcher_stopping(void)
{
    return atomic_load(&g_helpers_stopping);
}

/* Stops every helper thread: each sees the stop at its next check (a pump's
 * socket waits are LAUNCHER_PUMP_POLL_MS steps), and a WriteFile or ReadFile
 * it is blocked in is cancelled. Waits at most @p bound_ms for all of them.
 * @return how many still ran at the bound. */
static int
launcher_stop_helpers(DWORD bound_ms)
{
    HANDLE self = GetCurrentProcess();
    AcquireSRWLockExclusive(&g_helpers_lock);
    atomic_store(&g_helpers_stopping, true);
    if (g_helpers_stop != NULL) {
        SetEvent(g_helpers_stop);
    }
    size_t count = 0;
    for (launcher_helper_t *h = g_helpers; h != NULL; h = h->next) {
        count++;
    }
    /* Duplicates: a helper that ends closes its own handle. */
    HANDLE *threads = count > 0 ? malloc(count * sizeof(*threads)) : NULL;
    size_t held = 0;
    for (launcher_helper_t *h = g_helpers; threads != NULL && h != NULL;
         h = h->next) {
        if (DuplicateHandle(self, h->thread, self, &threads[held], 0, FALSE,
                            DUPLICATE_SAME_ACCESS)) {
            held++;
        }
    }
    ReleaseSRWLockExclusive(&g_helpers_lock);
    int running = (int)(count - held);
    ULONGLONG deadline = GetTickCount64() + bound_ms;
    size_t pending = held;
    /* In rounds: one helper that cannot be cancelled must not keep the cancel
     * from the others. */
    while (pending > 0) {
        for (size_t i = 0; i < pending; i++) {
            CancelSynchronousIo(threads[i]);
        }
        ULONGLONG left = deadline - GetTickCount64();
        if (left > bound_ms) {
            left = 0; /* Past the deadline: the subtraction wrapped. */
        }
        DWORD step =
            left < LAUNCHER_STOP_STEP_MS ? (DWORD)left : LAUNCHER_STOP_STEP_MS;
        if (pending <= MAXIMUM_WAIT_OBJECTS) {
            (void)WaitForMultipleObjects((DWORD)pending, threads, FALSE, step);
        } else {
            Sleep(step);
        }
        for (size_t i = 0; i < pending;) {
            if (WaitForSingleObject(threads[i], 0) == WAIT_OBJECT_0) {
                CloseHandle(threads[i]);
                threads[i] = threads[--pending];
            } else {
                i++;
            }
        }
        if (step == 0) {
            break;
        }
    }
    running += (int)pending;
    for (size_t i = 0; i < pending; i++) {
        CloseHandle(threads[i]);
    }
    free(threads);
    return running;
}

static void
launcher_at_exit(void)
{
    (void)fflush(NULL);
    (void)launcher_stop_helpers(LAUNCHER_STOP_MS);
}

/* The Win32 pipe a child's stream is, and the socket its pump feeds or drains:
 * the capture's, or a dup of a task's pipe end, which a child cannot use as a
 * stream. */
typedef struct {
    HANDLE pipe;
    int sock;
    bool to_child;
    HANDLE child; /* A stdin pump's child, owned: its exit ends the pump. */
    bool report;  /* A capture's: a failed stdin write is said to the writer. */
} launcher_pump_t;

/* One live child: what ends it and all it started, where its status goes, and
 * the event the caller's close of its reply end signals. */
typedef struct {
    HANDLE process;
    HANDLE job;
    int reply;
    WSAEVENT closed;
} launcher_watch_t;

/* How often a pump idle at a child's stdin asks whether the child is there. */
#define LAUNCHER_PUMP_POLL_MS 50

/* What a pump reads for the child: the bytes, 0 at EOF or once @p child (may be
 * NULL) has gone, or -1. A dead child's pump must not read on: what it took
 * from a task's pipe would be lost to the pipe's next reader. */
static long
launcher_pump_recv(int sock, char *buf, uint32_t cap, HANDLE child)
{
    for (;;) {
        int ready = velo_ipc_poll_in(sock, LAUNCHER_PUMP_POLL_MS);
        if (ready < 0) {
            return -1;
        }
        if (launcher_stopping()) {
            return -1;
        }
        if (child != NULL && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
            return 0;
        }
        if (ready == 0) {
            continue;
        }
        long n = velo_ipc_pipe_read(sock, buf, cap);
        if (n >= 0 || errno != EAGAIN) {
            return n;
        }
    }
}

/* All of @p len bytes to the program's side of a stream, @p sock non-blocking:
 * a full socket is waited for a poll step at a time, so that the stop ends the
 * wait. False on a failure or at the stop. */
static bool
launcher_pump_send(int sock, const char *buf, uint32_t len)
{
    bool pipe = velo_ipc_fd_is_pipe(sock);
    while (len > 0) {
        uint32_t sent = 0;
        if (pipe) {
            long n = velo_ipc_pipe_write(sock, buf, len);
            if (n < 0 && errno != EAGAIN) {
                return false;
            }
            sent = n > 0 ? (uint32_t)n : 0;
        } else if (velo_ipc_write_once(sock, buf, len, &sent) != 0) {
            return false;
        }
        buf += sent;
        len -= sent;
        if (sent == 0 && (launcher_stopping() ||
                          velo_ipc_poll_out(sock, LAUNCHER_PUMP_POLL_MS) < 0)) {
            return false;
        }
    }
    return true;
}

/* A write to a captured stdin that failed for a reason other than the child
 * closing it. The writer learns that at its next write; reading on to its EOF
 * keeps the close from resetting the news away. Not for a task's pipe, whose
 * stream others share: the byte would stay for good, and the reading take its
 * next reader's bytes. */
static void
launcher_pump_report_write(int sock)
{
    char sink[4096];
    velo_ipc_pipe_fail(sock);
    while (launcher_pump_recv(sock, sink, sizeof(sink), NULL) > 0) {
    }
}

static DWORD WINAPI
launcher_pump_main(LPVOID arg)
{
    launcher_pump_t pump = *(launcher_pump_t *)arg;
    free(arg);
    char buf[4096];
    bool lost = false;
    bool write_failed = false;
    if (!pump.to_child) {
        (void)velo_ipc_set_nonblocking(pump.sock);
    }
    while (!launcher_stopping()) {
        DWORD n = 0;
        if (pump.to_child) {
            long got =
                launcher_pump_recv(pump.sock, buf, sizeof(buf), pump.child);
            if (got <= 0) {
                break;
            }
            if (!WriteFile(pump.pipe, buf, (DWORD)got, &n, NULL)) {
                DWORD err = GetLastError();
                write_failed = pump.report && !launcher_stopping() &&
                               err != ERROR_BROKEN_PIPE && err != ERROR_NO_DATA;
                break;
            }
        } else if (!ReadFile(pump.pipe, buf, sizeof(buf), &n, NULL)) {
            lost = GetLastError() != ERROR_BROKEN_PIPE;
            break;
        } else if (n > 0 && !launcher_pump_send(pump.sock, buf, n)) {
            break;
        }
    }
    /* A stream the stop cut short is no EOF. */
    lost = lost || launcher_stopping();
    CloseHandle(pump.pipe);
    if (pump.child != NULL) {
        CloseHandle(pump.child);
    }
    if (write_failed) {
        launcher_pump_report_write(pump.sock);
    }
    if (lost) {
        velo_ipc_close_abortive(pump.sock);
    } else {
        velo_ipc_close(pump.sock);
    }
    return 0;
}

static void
launcher_send_reply(int fd, long long value)
{
    char line[32];
    int n = snprintf(line, sizeof(line), "%lld\n", value);
    uint32_t sent = 0;
    (void)velo_ipc_write(fd, line, (uint32_t)n, &sent);
    velo_ipc_close(fd);
}

/* The event a close of the caller's reply end signals, or WSA_INVALID_EVENT.
 * Made before the child: a child nothing can stop is one never started. */
static WSAEVENT
launcher_arm_stop(int reply)
{
    WSAEVENT closed = WSACreateEvent();
    if (closed != WSA_INVALID_EVENT &&
        WSAEventSelect((SOCKET)(uintptr_t)(unsigned)reply, closed, FD_CLOSE) !=
            0) {
        WSACloseEvent(closed);
        closed = WSA_INVALID_EVENT;
    }
    return closed;
}

/* The socket is blocking again afterwards: the reply line must get out. */
static void
launcher_disarm_stop(int reply, WSAEVENT closed)
{
    SOCKET sock = (SOCKET)(uintptr_t)(unsigned)reply;
    WSAEventSelect(sock, NULL, 0);
    WSACloseEvent(closed);
    u_long blocking = 0;
    ioctlsocket(sock, FIONBIO, &blocking);
}

/* The status a Windows exit code reports: a console program ended by Ctrl-C
 * exits STATUS_CONTROL_C_EXIT, which is 130 (128 + SIGINT) as on POSIX. Any
 * other code, an NTSTATUS after a crash included, is the code itself: no
 * signal number is claimed for a crash the program never took as one. */
static long long
launcher_win_status(DWORD code)
{
    return code == 0xC000013Au ? 130 : (long long)code;
}

/* A child that exits on its own leaves what it started running, as on POSIX. */
static void
launcher_release_job(HANDLE job)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    memset(&info, 0, sizeof(info));
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info,
                            sizeof(info));
    CloseHandle(job);
}

/* Waits for the child's exit or the caller's close of its reply end, which on
 * Windows has no SIGTERM to send: ending the child's job is the only stop, and
 * takes the whole tree. At the exit stop it leaves all it holds to the
 * process's end, whose close of the job (KILL_ON_JOB_CLOSE) ends the child. */
static DWORD WINAPI
launcher_watch_main(LPVOID arg)
{
    launcher_watch_t watch = *(launcher_watch_t *)arg;
    free(arg);
    HANDLE waits[3] = {watch.process, watch.closed, g_helpers_stop};
    DWORD hit = WaitForMultipleObjects(3, waits, FALSE, INFINITE);
    if (hit == WAIT_OBJECT_0 + 2) {
        return 0;
    }
    if (hit == WAIT_OBJECT_0 + 1) {
        TerminateJobObject(watch.job, 1);
        WaitForSingleObject(watch.process, INFINITE);
        CloseHandle(watch.job);
    } else {
        launcher_release_job(watch.job);
    }
    DWORD code = 0;
    BOOL known = GetExitCodeProcess(watch.process, &code);
    launcher_disarm_stop(watch.reply, watch.closed);
    if (known) {
        launcher_send_reply(watch.reply, launcher_win_status(code));
    } else {
        velo_ipc_close(watch.reply); /* EOF alone: the outcome is unknown. */
    }
    CloseHandle(watch.process);
    return 0;
}

static DWORD WINAPI
launcher_helper_main(LPVOID arg)
{
    launcher_helper_t *self = arg;
    DWORD rc = self->fn(self->arg);
    AcquireSRWLockExclusive(&g_helpers_lock);
    if (self->prev != NULL) {
        self->prev->next = self->next;
    } else {
        g_helpers = self->next;
    }
    if (self->next != NULL) {
        self->next->prev = self->prev;
    }
    ReleaseSRWLockExclusive(&g_helpers_lock);
    CloseHandle(self->thread);
    free(self);
    return rc;
}

/* Starts a helper thread the exit stop knows of; none once the stop began. */
static bool
launcher_detach(LPTHREAD_START_ROUTINE fn, void *arg)
{
    launcher_helper_t *helper = malloc(sizeof(*helper));
    if (helper == NULL) {
        return false;
    }
    *helper = (launcher_helper_t){fn, arg, NULL, NULL, NULL};
    /* Held across CreateThread: the helper unlinks itself under the lock, so
     * it cannot do that before its handle is stored. */
    AcquireSRWLockExclusive(&g_helpers_lock);
    if (!launcher_stopping() && g_helpers_stop == NULL) {
        g_helpers_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (!launcher_stopping() && g_helpers_stop != NULL) {
        helper->thread =
            CreateThread(NULL, 64 * 1024, launcher_helper_main, helper,
                         STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    }
    if (helper->thread != NULL) {
        helper->next = g_helpers;
        if (g_helpers != NULL) {
            g_helpers->prev = helper;
        }
        g_helpers = helper;
    }
    ReleaseSRWLockExclusive(&g_helpers_lock);
    if (helper->thread == NULL) {
        free(helper);
        return false;
    }
    return true;
}

/* Runs a pump, which owns @p child; on failure it releases all three itself. */
static void
launcher_start_pump(HANDLE pipe, int sock, bool to_child, HANDLE child,
                    bool report)
{
    launcher_pump_t *pump = malloc(sizeof(*pump));
    if (pump != NULL) {
        *pump = (launcher_pump_t){pipe, sock, to_child, child, report};
        if (launcher_detach(launcher_pump_main, pump)) {
            return;
        }
        free(pump);
    }
    if (child != NULL) {
        CloseHandle(child);
    }
    CloseHandle(pipe);
    velo_ipc_close(sock);
}

/* A job of one child: ending it takes what the child started, and closed with
 * the last handle, which this process's death is, it does the same. NULL when
 * there is none. */
static HANDLE
launcher_job(void)
{
    HANDLE made = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    memset(&info, 0, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (made != NULL &&
        !SetInformationJobObject(made, JobObjectExtendedLimitInformation, &info,
                                 sizeof(info))) {
        CloseHandle(made);
        made = NULL;
    }
    return made;
}

static int
launcher_errno_of(DWORD win)
{
    switch (win) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return ENOENT;
    case ERROR_ACCESS_DENIED:
        return EACCES;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        return ENOMEM;
    default:
        return EINVAL;
    }
}

/* The child's end of one stream, inheritable; the end that stays is not. */
static bool
launcher_win_stream(int slot, unsigned capture, int inherit, HANDLE *child,
                    HANDLE *ours)
{
    static const DWORD std_ids[3] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE,
                                     STD_ERROR_HANDLE};
    HANDLE self = GetCurrentProcess();
    *ours = NULL;
    if ((capture & (1u << slot)) == 0) {
        /* Not a task's pipe end: the caller pumps those, as a capture. */
        HANDLE std = inherit >= 0 ? (HANDLE)_get_osfhandle(inherit)
                                  : GetStdHandle(std_ids[slot]);
        if (std == NULL || std == INVALID_HANDLE_VALUE) {
            *child = NULL;
            return true; /* No such stream to inherit. */
        }
        return DuplicateHandle(self, std, self, child, 0, TRUE,
                               DUPLICATE_SAME_ACCESS) != 0;
    }
    HANDLE rd;
    HANDLE wr;
    if (!CreatePipe(&rd, &wr, NULL, 0)) {
        return false;
    }
    bool in = slot == VELO_LAUNCHER_SLOT_STDIN;
    *ours = in ? wr : rd;
    HANDLE theirs = in ? rd : wr;
    BOOL ok = DuplicateHandle(self, theirs, self, child, 0, TRUE,
                              DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    if (!ok) {
        CloseHandle(*ours);
        *ours = NULL;
    }
    return ok != 0;
}

/* cmd.exe would parse a .bat or .cmd's whole line by its own rules, which no
 * MSVCRT quoting survives: the arguments could run as commands. Win32 strips
 * trailing dots and spaces from a path, so they do not hide the extension. */
static bool
launcher_is_batch(const char *program)
{
    size_t n = strlen(program);
    while (n > 0 && (program[n - 1] == '.' || program[n - 1] == ' ')) {
        n--;
    }
    return n >= 4 && (_strnicmp(program + n - 4, ".bat", 4) == 0 ||
                      _strnicmp(program + n - 4, ".cmd", 4) == 0);
}

/* The blob as a UTF-16 command line, or NULL. */
static wchar_t *
launcher_command_line(const char *argv, size_t argv_len)
{
    char *line = malloc(argv_len * 5 + 1);
    if (line == NULL) {
        return NULL;
    }
    size_t len = 0;
    for (size_t off = 0; off < argv_len; off += strlen(argv + off) + 1) {
        if (off != 0) {
            line[len++] = ' ';
        }
        len += velo_launcher_quote_arg(line + len, argv + off);
    }
    line[len] = '\0';
    int wide = MultiByteToWideChar(CP_UTF8, 0, line, -1, NULL, 0);
    wchar_t *out = wide > 0 && wide <= 32767
                       ? malloc((size_t)wide * sizeof(wchar_t))
                       : NULL;
    if (out != NULL) {
        MultiByteToWideChar(CP_UTF8, 0, line, -1, out, wide);
    }
    free(line);
    return out;
}

/* One entry's name, `=` excluded, against another's: the case-insensitive
 * ordinal order CreateProcess wants a block sorted in. */
static int
launcher_env_order(const void *a, const void *b)
{
    const wchar_t *x = *(const wchar_t *const *)a;
    const wchar_t *y = *(const wchar_t *const *)b;
    int nx = (int)(wcschr(x, L'=') - x);
    int ny = (int)(wcschr(y, L'=') - y);
    return CompareStringOrdinal(x, nx, y, ny, TRUE) - CSTR_EQUAL;
}

/* @p env as a UTF-16 environment block sorted by name, or NULL. An empty one
 * is its two terminating NULs. */
static wchar_t *
launcher_env_block(const char *env, size_t env_len)
{
    size_t total = 2;
    size_t count = 0;
    for (size_t off = 0; off < env_len; off += strlen(env + off) + 1) {
        int wide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, env + off,
                                       -1, NULL, 0);
        if (wide <= 0) {
            return NULL;
        }
        total += (size_t)wide;
        count++;
    }
    wchar_t *block = malloc(total * sizeof(wchar_t));
    wchar_t *flat = malloc(total * sizeof(wchar_t));
    wchar_t **order = malloc((count + 1) * sizeof(*order));
    if (block == NULL || flat == NULL || order == NULL) {
        free(block);
        free(flat);
        free(order);
        return NULL;
    }
    size_t at = 0;
    size_t i = 0;
    for (size_t off = 0; off < env_len; off += strlen(env + off) + 1) {
        order[i++] = flat + at;
        at += (size_t)MultiByteToWideChar(CP_UTF8, 0, env + off, -1, flat + at,
                                          (int)(total - at));
    }
    qsort(order, count, sizeof(*order), launcher_env_order);
    at = 0;
    for (i = 0; i < count; i++) {
        size_t n = wcslen(order[i]) + 1;
        memcpy(block + at, order[i], n * sizeof(wchar_t));
        at += n;
    }
    free(flat);
    free(order);
    block[at] = L'\0';
    if (at == 0) {
        block[1] = L'\0';
    }
    return block;
}

/* Creates the child suspended, so that it is in the job before it can start
 * anything of its own. A child the job cannot hold would outlive this process,
 * so it never runs: ERROR_GEN_FAILURE, a start failure, whatever the cause
 * (an ERROR_ACCESS_DENIED here says nothing about the program). Only the
 * handles in @p stdio reach it. */
static DWORD
launcher_create(const wchar_t *app, wchar_t *line, wchar_t *env,
                const wchar_t *cwd, const HANDLE stdio[3], HANDLE *process_out,
                HANDLE *job_out)
{
    HANDLE inherit[3];
    DWORD ninherit = 0;
    for (int i = 0; i < 3; i++) {
        if (stdio[i] != NULL) {
            inherit[ninherit++] = stdio[i];
        }
    }
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(attr_size);
    if (attrs == NULL) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) {
        DWORD failed = GetLastError();
        free(attrs);
        return failed;
    }
    DWORD err = 0;
    if (ninherit > 0 && !UpdateProcThreadAttribute(
                            attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                            inherit, ninherit * sizeof(HANDLE), NULL, NULL)) {
        err = GetLastError();
    }
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof(si));
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = stdio[0];
    si.StartupInfo.hStdOutput = stdio[1];
    si.StartupInfo.hStdError = stdio[2];
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi;
    if (err == 0 &&
        !CreateProcessW(app, line, NULL, NULL, ninherit > 0,
                        CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT |
                            CREATE_UNICODE_ENVIRONMENT,
                        env, cwd, &si.StartupInfo, &pi)) {
        err = GetLastError();
    }
    DeleteProcThreadAttributeList(attrs);
    free(attrs);
    if (err != 0) {
        return err;
    }
    HANDLE job = launcher_job();
    bool held = job != NULL && AssignProcessToJobObject(job, pi.hProcess) &&
                ResumeThread(pi.hThread) != (DWORD)-1;
    CloseHandle(pi.hThread);
    if (!held) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        if (job != NULL) {
            CloseHandle(job);
        }
        return ERROR_GEN_FAILURE;
    }
    *process_out = pi.hProcess;
    *job_out = job;
    return 0;
}

bool
velo_launcher_boot(void)
{
    return true;
}

/* NULL path: this process's cwd, which CreateProcess takes as NULL. */
struct velo_launcher_dir {
    wchar_t *path;
};

/* @p text (UTF-8) as a full wide path, malloc'd; NULL with *err set. */
static wchar_t *
launcher_full_path(const char *text, int *err)
{
    int wide =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    wchar_t *rel = wide > 0 ? malloc((size_t)wide * sizeof(wchar_t)) : NULL;
    if (rel == NULL) {
        *err = wide > 0 ? ENOMEM : ENOENT;
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, -1, rel, wide);
    DWORD need = GetFullPathNameW(rel, 0, NULL, NULL);
    wchar_t *full = need > 0 ? malloc((size_t)need * sizeof(wchar_t)) : NULL;
    DWORD got = full != NULL ? GetFullPathNameW(rel, need, full, NULL) : 0;
    free(rel);
    if (got == 0 || got >= need) {
        free(full);
        *err = need == 0 ? ENOENT : ENOMEM;
        return NULL;
    }
    return full;
}

int
velo_launcher_dir_open(const char *path, velo_launcher_dir_t **out)
{
    velo_session_path_t sp;
    bool named = path != NULL && path[0] != '\0';
    velo_error_code_t began =
        velo_session_path_begin(&sp, NULL, named ? path : ".", 0);
    if (began != VELO_SUCCESS) {
        velo_session_path_end(&sp);
        return began == VELO_ERROR_OUT_OF_MEMORY ? ENOMEM : ENAMETOOLONG;
    }
    velo_launcher_dir_t *dir = calloc(1, sizeof(*dir));
    int err = dir == NULL ? ENOMEM : 0;
    /* The session's cwd left relative is this process's: NULL says so. */
    if (err == 0 && (named || strcmp(sp.path, ".") != 0)) {
        dir->path = launcher_full_path(sp.path, &err);
    }
    velo_session_path_end(&sp);
    if (err == 0 && dir->path != NULL) {
        DWORD attrs = GetFileAttributesW(dir->path);
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            DWORD why = GetLastError();
            err = why == ERROR_ACCESS_DENIED ? EACCES : ENOENT;
        } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            err = ENOTDIR;
        }
    }
    if (err != 0) {
        velo_launcher_dir_close(dir);
        return err;
    }
    *out = dir;
    return 0;
}

void
velo_launcher_dir_close(velo_launcher_dir_t *dir)
{
    if (dir != NULL) {
        free(dir->path);
        free(dir);
    }
}

/* The application a program name holding a separator names, joined with the
 * child's directory @p dir (NULL: this process's) and given `.exe` when its
 * last segment has no extension, as a search would; NULL for a bare or an
 * absolute name, which the command line resolves. *err is set on failure. */
static wchar_t *
launcher_app_path(const char *program, const velo_launcher_dir_t *dir, int *err)
{
    *err = 0;
    if (strpbrk(program, "/\\") == NULL ||
        velo_path_root_prefix_len(program) > 0) {
        return NULL;
    }
    int wide = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, program, -1,
                                   NULL, 0);
    size_t base = dir != NULL && dir->path != NULL ? wcslen(dir->path) : 0;
    wchar_t *joined =
        wide > 0 ? malloc((base + 1 + (size_t)wide + 4) * sizeof(wchar_t))
                 : NULL;
    if (joined == NULL) {
        *err = wide > 0 ? ENOMEM : EINVAL;
        return NULL;
    }
    size_t at = 0;
    if (base > 0) {
        memcpy(joined, dir->path, base * sizeof(wchar_t));
        at = base;
        if (joined[at - 1] != L'\\' && joined[at - 1] != L'/') {
            joined[at++] = L'\\';
        }
    }
    MultiByteToWideChar(CP_UTF8, 0, program, -1, joined + at, wide);
    const wchar_t *last = joined + at;
    for (const wchar_t *c = last; *c != L'\0'; c++) {
        if (*c == L'/' || *c == L'\\') {
            last = c + 1;
        }
    }
    if (wcschr(last, L'.') == NULL) {
        wcscat(joined, L".exe");
    }
    return joined;
}

int
velo_launcher_spawn_in(const char *argv, size_t argv_len, const char *env,
                       size_t env_len, const velo_launcher_dir_t *dir,
                       unsigned capture, const int inherit[3],
                       int out_fds[VELO_LAUNCHER_SLOTS])
{
    if (!atomic_flag_test_and_set(&g_launcher_exit_armed)) {
        (void)atexit(launcher_at_exit);
    }
    if (argv_len == 0) {
        return EINVAL;
    }
    if (argv_len > VELO_LAUNCHER_MAX_ARGV_BYTES) {
        return E2BIG;
    }
    int checked = velo_launcher_env_check(argv, argv_len, env, env_len);
    if (checked != 0) {
        return checked;
    }
    velo_launcher_dir_t *own_dir = NULL;
    if (dir == NULL) {
        int opened = velo_launcher_dir_open(NULL, &own_dir);
        if (opened != 0) {
            return opened;
        }
        dir = own_dir;
    }
    int app_err = 0;
    wchar_t *app = launcher_app_path(argv, dir, &app_err);
    if (app_err != 0) {
        velo_launcher_dir_close(own_dir);
        return app_err;
    }
    wchar_t *line = launcher_command_line(argv, argv_len);
    if (line == NULL) {
        free(app);
        velo_launcher_dir_close(own_dir);
        return E2BIG;
    }
    wchar_t *block = NULL;
    if (env != NULL) {
        block = launcher_env_block(env, env_len);
        if (block == NULL) {
            free(line);
            free(app);
            velo_launcher_dir_close(own_dir);
            return EINVAL; /* An entry that is no UTF-8, or no memory. */
        }
    }
    bool refused = launcher_is_batch(argv);
    int mine[VELO_LAUNCHER_SLOTS] = {-1, -1, -1, -1};
    int peer[VELO_LAUNCHER_SLOTS] = {-1, -1, -1, -1};
    HANDLE child[3] = {NULL, NULL, NULL};
    HANDLE ours[3] = {NULL, NULL, NULL};
    int rc = 0;
    for (int i = 0; i < VELO_LAUNCHER_SLOTS && rc == 0; i++) {
        bool stream = i == VELO_LAUNCHER_SLOT_REPLY || (capture & (1u << i));
        bool to_child = stream && i == VELO_LAUNCHER_SLOT_STDIN;
        int pair[2];
        if (to_child) {
            /* A pipe, not a pair: its write end can tell a failed pump from a
             * child that closed its stdin. */
            if (velo_ipc_pipe(pair) != 0) {
                rc = EMFILE;
            } else {
                mine[i] = pair[1];
                peer[i] = pair[0];
            }
        } else if (stream && velo_ipc_pair(pair) != 0) {
            rc = EMFILE;
        } else if (stream) {
            mine[i] = pair[0];
            peer[i] = pair[1];
            velo_ipc_set_nonblocking(mine[i]);
        }
    }
    unsigned pumped = capture;
    for (int i = 0; i < 3 && rc == 0; i++) {
        int slot = inherit != NULL ? inherit[i] : -1;
        if (velo_ipc_fd_is_pipe(slot) && (capture & (1u << i)) == 0) {
            peer[i] = velo_ipc_fd_dup(slot);
            pumped |= 1u << i;
            rc = peer[i] >= 0 ? 0 : EMFILE;
        }
        if (rc == 0 &&
            !launcher_win_stream(i, pumped, slot, &child[i], &ours[i])) {
            rc = EMFILE;
        }
    }
    HANDLE process = NULL;
    HANDLE job = NULL;
    WSAEVENT closed = WSA_INVALID_EVENT;
    DWORD win = 0;
    if (rc == 0 && refused) {
        win = ERROR_INVALID_PARAMETER;
    } else if (rc == 0) {
        closed = launcher_arm_stop(peer[VELO_LAUNCHER_SLOT_REPLY]);
        win = closed == WSA_INVALID_EVENT
                  ? ERROR_GEN_FAILURE
                  : launcher_create(app, line, block, dir->path, child,
                                    &process, &job);
    }
    free(line);
    free(block);
    free(app);
    velo_launcher_dir_close(own_dir);
    /* Here, not at the pump's start: the watch thread owns and closes
     * `process` from the moment it runs. */
    HANDLE stdin_child = NULL;
    if (rc == 0 && win == 0 && ours[VELO_LAUNCHER_SLOT_STDIN] != NULL &&
        !DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(),
                         &stdin_child, SYNCHRONIZE, FALSE, 0)) {
        stdin_child = NULL;
    }
    for (int i = 0; i < 3; i++) {
        if (child[i] != NULL) {
            CloseHandle(child[i]);
        }
    }
    launcher_watch_t *watch =
        rc == 0 && win == 0 ? malloc(sizeof(*watch)) : NULL;
    if (watch != NULL) {
        *watch = (launcher_watch_t){process, job,
                                    peer[VELO_LAUNCHER_SLOT_REPLY], closed};
        if (!launcher_detach(launcher_watch_main, watch)) {
            free(watch);
            watch = NULL;
        }
    }
    if (rc == 0 && win == 0 && watch == NULL) {
        TerminateProcess(process, 1);
        CloseHandle(process);
        CloseHandle(job);
        win = ERROR_OUTOFMEMORY;
    }
    if (rc != 0) {
        for (int i = 0; i < VELO_LAUNCHER_SLOTS; i++) {
            velo_ipc_close(mine[i]);
            velo_ipc_close(peer[i]);
        }
        for (int i = 0; i < 3; i++) {
            if (ours[i] != NULL) {
                CloseHandle(ours[i]);
            }
        }
        return rc;
    }
    /* A child that never started leaves its streams at EOF and its error on the
     * reply socket. A stdin pump needs its child's handle, or it could not tell
     * when to stop reading a stream others share, so it goes without a pump. */
    for (int i = 0; i < 3; i++) {
        bool to_child = i == VELO_LAUNCHER_SLOT_STDIN;
        if (ours[i] != NULL && to_child && (win != 0 || stdin_child == NULL)) {
            if (stdin_child != NULL) {
                CloseHandle(stdin_child);
            }
            CloseHandle(ours[i]);
            velo_ipc_close(peer[i]);
        } else if (ours[i] != NULL) {
            launcher_start_pump(ours[i], peer[i], to_child,
                                to_child ? stdin_child : NULL,
                                to_child && (capture & (1u << i)) != 0);
        }
    }
    if (win != 0) {
        if (closed != WSA_INVALID_EVENT) {
            launcher_disarm_stop(peer[VELO_LAUNCHER_SLOT_REPLY], closed);
        }
        launcher_send_reply(peer[VELO_LAUNCHER_SLOT_REPLY],
                            VELO_LAUNCHER_REPLY_SPAWN_ERROR +
                                launcher_errno_of(win));
    }
    memcpy(out_fds, mine, sizeof(mine));
    return 0;
}

void
velo_launcher_stop(void)
{
}

#endif /* _WIN32 */
